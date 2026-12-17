#include "ixion/baker/AssetBaker.h"
#include "ixion/baker/TextureBaker.h"
#include "ixion/core/Log.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/Scene.h"

#if defined(IXION_HAS_VULKAN_BAKER_GPU_TEST)
    #include "ixion/render/ForwardPlusRenderer.h"
    #include "ixion/rhi/IRhiDevice.h"
#endif

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ixion;
using namespace ixion::tools;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* expr, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", expr, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

// Minimal dependency-free valid RGBA8 uncompressed-DEFLATE PNG writer for synthetic test fixtures
u32 ComputeCrc32(const u8* data, usize len) noexcept {
    u32 crc = 0xFFFFFFFFU;
    for (usize i = 0U; i < len; ++i) {
        crc ^= data[i];
        for (u32 b = 0U; b < 8U; ++b) {
            crc = (crc & 1U) ? ((crc >> 1U) ^ 0xEDB88320U) : (crc >> 1U);
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

u32 ComputeAdler32(const u8* data, usize len) noexcept {
    u32 s1 = 1U;
    u32 s2 = 0U;
    for (usize i = 0U; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521U;
        s2 = (s2 + s1) % 65521U;
    }
    return (s2 << 16U) | s1;
}

void AppendBe32(std::vector<u8>& dst, u32 val) {
    dst.push_back(static_cast<u8>((val >> 24U) & 0xFFU));
    dst.push_back(static_cast<u8>((val >> 16U) & 0xFFU));
    dst.push_back(static_cast<u8>((val >> 8U) & 0xFFU));
    dst.push_back(static_cast<u8>(val & 0xFFU));
}

void AppendPngChunk(std::vector<u8>& dst, const char type[4], const std::vector<u8>& payload) {
    AppendBe32(dst, static_cast<u32>(payload.size()));
    const usize typeOffset = dst.size();
    dst.insert(dst.end(), type, type + 4);
    dst.insert(dst.end(), payload.begin(), payload.end());
    const u32 crc = ComputeCrc32(dst.data() + typeOffset, 4U + payload.size());
    AppendBe32(dst, crc);
}

bool WriteUncompressedRgbaPng(const std::filesystem::path& path, const ImageData& img) {
    if (!img.IsValid()) {
        return false;
    }

    std::vector<u8> png{0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU};

    std::vector<u8> ihdr{};
    AppendBe32(ihdr, img.width);
    AppendBe32(ihdr, img.height);
    ihdr.push_back(8U); // bit depth
    ihdr.push_back(6U); // color type RGBA
    ihdr.push_back(0U); // compression
    ihdr.push_back(0U); // filter
    ihdr.push_back(0U); // interlace
    AppendPngChunk(png, "IHDR", ihdr);

    // Raw scanlines (filter byte 0 per row)
    std::vector<u8> raw{};
    raw.reserve(static_cast<usize>(img.height) * (1U + static_cast<usize>(img.width) * 4U));
    for (u32 y = 0U; y < img.height; ++y) {
        raw.push_back(0U);
        const u8* row = img.pixels.data() + static_cast<usize>(y) * static_cast<usize>(img.width) * 4U;
        raw.insert(raw.end(), row, row + static_cast<usize>(img.width) * 4U);
    }

    // Zlib stream with stored (uncompressed) DEFLATE block (works for raw.size() <= 65535)
    std::vector<u8> idat{};
    idat.push_back(0x78U);
    idat.push_back(0x01U);
    idat.push_back(0x01U); // BFINAL=1, BTYPE=00 (stored)
    const u16 len  = static_cast<u16>(raw.size());
    const u16 nlen = static_cast<u16>(~len);
    idat.push_back(static_cast<u8>(len & 0xFFU));
    idat.push_back(static_cast<u8>((len >> 8U) & 0xFFU));
    idat.push_back(static_cast<u8>(nlen & 0xFFU));
    idat.push_back(static_cast<u8>((nlen >> 8U) & 0xFFU));
    idat.insert(idat.end(), raw.begin(), raw.end());
    AppendBe32(idat, ComputeAdler32(raw.data(), raw.size()));
    AppendPngChunk(png, "IDAT", idat);

    AppendPngChunk(png, "IEND", {});

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return ofs.good();
}

bool WriteTempGltfWithTextures(const std::filesystem::path& dir, std::filesystem::path& outGltfPath) {
    std::error_code ec{};
    std::filesystem::create_directories(dir, ec);

    // 1. 16x16 Albedo PNG + 16x16 Normal PNG + 16x16 MR PNG + 16x16 AO PNG
    auto makeSolidOrGrad = [](u32 w, u32 h, u8 r, u8 g, u8 b, u8 a) {
        ImageData img{};
        img.width    = w;
        img.height   = h;
        img.channels = 4U;
        img.pixels.resize(static_cast<usize>(w) * static_cast<usize>(h) * 4ULL);
        for (u32 y = 0U; y < h; ++y) {
            for (u32 x = 0U; x < w; ++x) {
                const usize i = (static_cast<usize>(y) * w + x) * 4ULL;
                img.pixels[i + 0U] = static_cast<u8>((static_cast<u32>(r) + x * 4U) & 0xFFU);
                img.pixels[i + 1U] = static_cast<u8>((static_cast<u32>(g) + y * 4U) & 0xFFU);
                img.pixels[i + 2U] = b;
                img.pixels[i + 3U] = a;
            }
        }
        return img;
    };

    const ImageData albedoImg = makeSolidOrGrad(16U, 16U, 180U, 90U, 45U, 255U);
    const ImageData normalImg = makeSolidOrGrad(16U, 16U, 128U, 128U, 255U, 255U);
    const ImageData mrImg     = makeSolidOrGrad(16U, 16U, 0U, 160U, 200U, 255U);
    const ImageData aoImg     = makeSolidOrGrad(16U, 16U, 220U, 220U, 220U, 255U);

    if (!WriteUncompressedRgbaPng(dir / "albedo.png", albedoImg) ||
        !WriteUncompressedRgbaPng(dir / "normal.png", normalImg) ||
        !WriteUncompressedRgbaPng(dir / "mr.png", mrImg) ||
        !WriteUncompressedRgbaPng(dir / "ao.png", aoImg)) {
        return false;
    }

    // 2. Binary geometry buffer for a single triangle (pos 36 B + norm 36 B + uv 24 B + indices 12 B = 108 B)
    const f32 positions[9] = {
        -0.5f, -0.5f, 0.0f,
         0.5f, -0.5f, 0.0f,
         0.0f,  0.5f, 0.0f
    };
    const f32 normals[9] = {
        0.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 1.0f
    };
    const f32 uvs[6] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        0.5f, 1.0f
    };
    const u32 indices[3] = {0U, 1U, 2U};

    {
        std::ofstream bin(dir / "mesh.bin", std::ios::binary | std::ios::trunc);
        if (!bin.is_open()) {
            return false;
        }
        bin.write(reinterpret_cast<const char*>(positions), sizeof(positions));
        bin.write(reinterpret_cast<const char*>(normals), sizeof(normals));
        bin.write(reinterpret_cast<const char*>(uvs), sizeof(uvs));
        bin.write(reinterpret_cast<const char*>(indices), sizeof(indices));
        if (!bin.good()) {
            return false;
        }
    }

    // 3. Minimal valid glTF 2.0 JSON referencing mesh.bin and the 4 PNG textures
    outGltfPath = dir / "baked_fixture.gltf";
    std::ofstream gltf(outGltfPath, std::ios::binary | std::ios::trunc);
    if (!gltf.is_open()) {
        return false;
    }
    gltf << R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [0] } ],
  "nodes": [ { "name": "TestTri", "mesh": 0 } ],
  "buffers": [ { "uri": "mesh.bin", "byteLength": 108 } ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,  "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 12 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-0.5,-0.5,0.0], "max": [0.5,0.5,0.0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5125, "count": 3, "type": "SCALAR" }
  ],
  "images": [
    { "uri": "albedo.png" },
    { "uri": "normal.png" },
    { "uri": "mr.png" },
    { "uri": "ao.png" }
  ],
  "textures": [
    { "source": 0 },
    { "source": 1 },
    { "source": 2 },
    { "source": 3 }
  ],
  "materials": [
    {
      "name": "PbrFixtureMat",
      "pbrMetallicRoughness": {
        "baseColorTexture": { "index": 0 },
        "metallicRoughnessTexture": { "index": 2 },
        "metallicFactor": 0.5,
        "roughnessFactor": 0.6
      },
      "normalTexture": { "index": 1 },
      "occlusionTexture": { "index": 3 }
    }
  ],
  "meshes": [
    {
      "name": "TriMesh",
      "primitives": [
        {
          "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 },
          "indices": 3,
          "material": 0
        }
      ]
    }
  ]
})";
    return gltf.good();
}

void TestMipmapsLinearVsUnormAndOrmPacker() {
    // 1. sRGB vs linear mipmap averaging on a 2x2 black/white checkerboard
    // Linear average of (0.0 + 1.0) / 2 = 0.5 -> sRGB ~188; naive sRGB average would be ~128!
    ImageData checker{};
    checker.width    = 2U;
    checker.height   = 2U;
    checker.channels = 4U;
    checker.pixels   = {
        0U,   0U,   0U,   255U,   255U, 255U, 255U, 255U,
        255U, 255U, 255U, 255U,   0U,   0U,   0U,   255U
    };

    const std::vector<ImageData> srgbMips  = GenerateMipChain(checker, true, 4096U, false);
    const std::vector<ImageData> unormMips = GenerateMipChain(checker, false, 4096U, false);
    IX_TEST_CHECK(srgbMips.size() == 2U);
    IX_TEST_CHECK(unormMips.size() == 2U);
    IX_TEST_CHECK(srgbMips[1].width == 1U && srgbMips[1].height == 1U);
    // Linear-space average 0.5 encoded back to sRGB is ~188 (186..190)
    IX_TEST_CHECK(srgbMips[1].pixels[0] >= 184U && srgbMips[1].pixels[0] <= 192U);
    // UNORM linear average is ~128 (126..130)
    IX_TEST_CHECK(unormMips[1].pixels[0] >= 126U && unormMips[1].pixels[0] <= 130U);

    // 2. PackOrmTexture (R=AO, G=Roughness, B=Metallic, A=255) with mismatched input sizes
    ImageData occ{};
    occ.width    = 4U;
    occ.height   = 4U;
    occ.channels = 4U;
    occ.pixels.resize(4U * 4U * 4U);
    for (usize i = 0U; i < occ.pixels.size(); i += 4U) {
        occ.pixels[i + 0U] = 200U;
        occ.pixels[i + 1U] = 10U;
        occ.pixels[i + 2U] = 20U;
        occ.pixels[i + 3U] = 255U;
    }

    ImageData mr{};
    mr.width    = 8U;
    mr.height   = 8U;
    mr.channels = 4U;
    mr.pixels.resize(8U * 8U * 4U);
    for (usize i = 0U; i < mr.pixels.size(); i += 4U) {
        mr.pixels[i + 0U] = 0U;
        mr.pixels[i + 1U] = 140U; // Roughness in G
        mr.pixels[i + 2U] = 230U; // Metallic in B
        mr.pixels[i + 3U] = 123U;
    }

    const ImageData orm = PackOrmTexture(&occ, &mr);
    IX_TEST_CHECK(orm.IsValid());
    IX_TEST_CHECK(orm.width == 8U && orm.height == 8U);
    IX_TEST_CHECK(orm.pixels[0] == 200U); // R = AO
    IX_TEST_CHECK(orm.pixels[1] == 140U); // G = Roughness
    IX_TEST_CHECK(orm.pixels[2] == 230U); // B = Metallic
    IX_TEST_CHECK(orm.pixels[3] == 255U); // A = 255
}

void TestBakeAllProfilesAndGpuEndToEnd() {
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "ixion_asset_baker_test_dir";
    std::error_code ec{};
    std::filesystem::remove_all(tmpDir, ec);

    std::filesystem::path gltfPath{};
    IX_TEST_CHECK(WriteTempGltfWithTextures(tmpDir, gltfPath));

    const std::filesystem::path bc7PakPath  = tmpDir / "scene_bc7.pak";
    const std::filesystem::path astcPakPath = tmpDir / "scene_astc.pak";
    const std::filesystem::path rawPakPath  = tmpDir / "scene_raw.pak";

    // 1. Desktop BC7 profile
    SceneBakeOptions bc7Opts{};
    bc7Opts.target        = BakeTargetProfile::DesktopX64_BC7;
    bc7Opts.maxTextureDim = 2048U;
    bc7Opts.packOrm       = true;
    bc7Opts.fastQuality   = true;

    SceneBakeStats bc7Stats{};
    std::string    err{};
    IX_TEST_CHECK(BakeGltfSceneToPak(gltfPath, bc7PakPath, bc7Opts, &bc7Stats, &err));
    IX_TEST_CHECK(bc7Stats.bakedMeshes == 1U);
    IX_TEST_CHECK(bc7Stats.packedOrmTextures == 1U);
    IX_TEST_CHECK(bc7Stats.bakedTextures >= 5U); // 4 scene textures + 1 packed ORM
    IX_TEST_CHECK(bc7Stats.bakedPakBytes > 0U);
    IX_TEST_CHECK(bc7Stats.bakedPakBytes < bc7Stats.sourceRawBytes); // Compressed smaller than raw RGBA8 source

    // 2. Embedded ARM64 ASTC profile (color 6x6, normal 4x4)
    SceneBakeOptions astcOpts{};
    astcOpts.target          = BakeTargetProfile::EmbeddedArm64_ASTC;
    astcOpts.colorAstcBlock  = AstcBlockSize::Block6x6;
    astcOpts.normalAstcBlock = AstcBlockSize::Block4x4;
    astcOpts.maxTextureDim   = 2048U;
    astcOpts.packOrm         = true;
    astcOpts.fastQuality     = true;

    SceneBakeStats astcStats{};
    IX_TEST_CHECK(BakeGltfSceneToPak(gltfPath, astcPakPath, astcOpts, &astcStats, &err));
    IX_TEST_CHECK(astcStats.bakedMeshes == 1U);
    IX_TEST_CHECK(astcStats.packedOrmTextures == 1U);
    IX_TEST_CHECK(astcStats.bakedPakBytes > 0U);
    IX_TEST_CHECK(astcStats.bakedPakBytes < bc7Stats.sourceRawBytes);

    // 3. Raw RGBA8 fallback profile
    SceneBakeOptions rawOpts{};
    rawOpts.target        = BakeTargetProfile::RawRgba8;
    rawOpts.maxTextureDim = 2048U;
    rawOpts.packOrm       = true;

    SceneBakeStats rawStats{};
    IX_TEST_CHECK(BakeGltfSceneToPak(gltfPath, rawPakPath, rawOpts, &rawStats, &err));
    IX_TEST_CHECK(rawStats.bakedMeshes == 1U);
    IX_TEST_CHECK(rawStats.packedOrmTextures == 1U);

    // Validate ASTC pak via PakArchive (mmap)
    {
        PakArchive astcArchive{};
        IX_TEST_CHECK(astcArchive.Open(astcPakPath, &err));
        BakedMeshView meshView{};
        IX_TEST_CHECK(astcArchive.ReadMeshView("meshes/prim_0.ixmesh", meshView));
        IX_TEST_CHECK(meshView.vertices.size() == 3U && meshView.indices.size() == 3U);

        BakedTextureView albedoAstc{};
        IX_TEST_CHECK(astcArchive.ReadTextureView("textures/tex_0.ixtex", albedoAstc));
        IX_TEST_CHECK(albedoAstc.pixelFormat == IxTexPixelFormat::ASTC_6x6_SRGB);
        IX_TEST_CHECK(albedoAstc.width == 16U && albedoAstc.height == 16U && albedoAstc.mipCount == 5U);

        BakedTextureView normalAstc{};
        IX_TEST_CHECK(astcArchive.ReadTextureView("textures/tex_1.ixtex", normalAstc));
        IX_TEST_CHECK(normalAstc.pixelFormat == IxTexPixelFormat::ASTC_4x4_UNORM);

        BakedTextureView ormAstc{};
        IX_TEST_CHECK(astcArchive.ReadTextureView("textures/orm_0.ixtex", ormAstc));
        IX_TEST_CHECK(ormAstc.pixelFormat == IxTexPixelFormat::ASTC_6x6_UNORM);
        IX_TEST_CHECK(HasFlag(static_cast<IxTexFlags>(ormAstc.flags), IxTexFlags::IsOrmPacked));
    }

    // Validate InspectPakFile
    std::string inspectReport{};
    IX_TEST_CHECK(InspectPakFile(bc7PakPath, inspectReport, &err));
    IX_TEST_CHECK(inspectReport.find("BC7_SRGB") != std::string::npos);
    IX_TEST_CHECK(inspectReport.find("meshes/prim_0.ixmesh") != std::string::npos);

#if defined(IXION_HAS_VULKAN_BAKER_GPU_TEST)
    // 4. End-to-End real Vulkan GPU upload + RenderToTexture from mmap .pak (BC7_SRGB multi-mip + mip-skip)
    {
        PakArchive bc7Archive{};
        IX_TEST_CHECK(bc7Archive.Open(bc7PakPath, &err));

        BakedMeshView meshView{};
        BakedTextureView albedoBc7{};
        IX_TEST_CHECK(bc7Archive.ReadMeshView("meshes/prim_0.ixmesh", meshView));
        IX_TEST_CHECK(bc7Archive.ReadTextureView("textures/tex_0.ixtex", albedoBc7));
        IX_TEST_CHECK(albedoBc7.pixelFormat == IxTexPixelFormat::BC7_SRGB);
        IX_TEST_CHECK(albedoBc7.width == 16U && albedoBc7.height == 16U && albedoBc7.mipCount == 5U);

        RhiDeviceDesc devDesc{};
        devDesc.preferredBackend  = RhiBackend::Vulkan;
        devDesc.appName           = "IxionAssetBakerGpuTest";
        devDesc.enableValidation  = true;
        devDesc.preferDiscreteGpu = true;

        auto device = CreateRhiDevice(devDesc);
        IX_TEST_CHECK(device != nullptr);
        if (device != nullptr) {
            const GpuCapabilities gpu = device->GetGpuCapabilities();
            if (gpu.supportsBcCompression) {
                ForwardPlusShaderStorage shaderStorage{};
                std::string shaderErr{};
                IX_TEST_CHECK(LoadForwardPlusShadersFromDirectory(IXION_RENDER_SHADER_DIR, shaderStorage, &shaderErr));

                HardwareCapabilities hw = ProbeHardwareCapabilities();
                hw.gpu = gpu;
                const TierPolicy tier2Policy = BuildTierPolicy(TierLevel::Tier2, hw);
                TierPolicy       simTier0    = BuildTierPolicy(TierLevel::Tier0, hw);
                simTier0.maxTextureDimension = 8U; // Forces mipSkip == 1 on 16x16 texture

                ForwardPlusRendererConfig rCfg{};
                rCfg.width               = 128U;
                rCfg.height              = 128U;
                rCfg.outputFormat        = RhiFormat::RGBA8_SRGB;
                rCfg.tierPolicy          = tier2Policy;
                rCfg.bloomMipCount       = 2U;
                rCfg.enableGpuTimestamps = false;

                ForwardPlusRenderer renderer{};
                IX_TEST_CHECK(renderer.Initialize(*device, rCfg, shaderStorage.View()));

                const u32 meshId = renderer.RegisterBakedMesh(meshView);
                IX_TEST_CHECK(meshId > 0U);

                u32 skipFull = 99U;
                u32 skipHalf = 99U;
                const u32 texSlotFull = renderer.RegisterBakedTexture(albedoBc7, tier2Policy, "BakedBC7Full", &skipFull);
                const u32 texSlotHalf = renderer.RegisterBakedTexture(albedoBc7, simTier0, "BakedBC7Half", &skipHalf);
                IX_TEST_CHECK(texSlotFull != kInvalidBindlessSlot);
                IX_TEST_CHECK(texSlotHalf != kInvalidBindlessSlot);
                IX_TEST_CHECK(skipFull == 0U);
                IX_TEST_CHECK(skipHalf == 1U);

                MaterialData mat{};
                mat.name = "BakedMat";
                const u32 matId = renderer.RegisterMaterial(mat, texSlotFull);
                IX_TEST_CHECK(matId > 0U);

                Scene scene{};
                const Entity e = scene.CreateEntity("BakedTri");
                scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{meshId, matId, meshView.localBounds, true});
                scene.UpdateWorldTransforms();

                Camera cam{};
                (void)cam.SetPerspective(math::ToRadians(60.0f), 1.0f, 0.1f, 100.0f);
                cam.SetPosition(Vec3{0.0f, 0.0f, 3.0f});
                cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});

                const RhiTextureDesc rtDesc{
                    128U, 128U, 1U, RhiFormat::RGBA8_SRGB,
                    RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
                    "BakerGpuTestTarget"
                };
                const RhiTextureHandle rt = device->CreateTexture(rtDesc);
                IX_TEST_CHECK(rt.IsValid());

                IRhiCommandList* cmd = device->BeginCommandList();
                IX_TEST_CHECK(cmd != nullptr);
                ForwardPlusFrameConfig frameCfg{};
                frameCfg.enableIbl            = false;
                frameCfg.shadows.enabled      = false;
                frameCfg.postProcess.bloomEnabled = false;
                IX_TEST_CHECK(renderer.RenderToTexture(*cmd, 0U, rt, rtDesc,
                                                       RhiTextureLayout::Undefined,
                                                       RhiTextureLayout::ShaderReadOnly,
                                                       scene, cam, frameCfg));
                IX_TEST_CHECK(cmd->End());
                IX_TEST_CHECK(device->SubmitCommandList(cmd));
                device->WaitIdle();

                device->DestroyTexture(rt);
                renderer.Shutdown();

                const RhiResourceStats stats = device->GetResourceStats();
                IX_TEST_CHECK(!stats.HasLeaks());
                IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
            }
        }
    }
#endif

    std::filesystem::remove_all(tmpDir, ec);
    IX_TEST_CHECK(!std::filesystem::exists(tmpDir));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion AssetBaker (BC7 / ASTC / ORM / Mipmaps / GPU) test suite...");

    TestMipmapsLinearVsUnormAndOrmPacker();
    TestBakeAllProfilesAndGpuEndToEnd();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL ASSET BAKER TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "ASSET BAKER TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
