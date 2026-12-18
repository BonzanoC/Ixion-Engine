#include "ixion/baker/AssetBaker.h"
#include "ixion/baker/TextureBaker.h"
#include "ixion/core/Log.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/Scene.h"

#if defined(IXION_HAS_VULKAN_BAKER_GPU_TEST)
    #include "ixion/platform/Process.h"
    #include "ixion/render/ForwardPlusRenderer.h"
    #include "ixion/rhi/IRhiDevice.h"
#endif

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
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
    const ImageData normalImg = makeSolidOrGrad(32U, 32U, 128U, 128U, 255U, 255U);
    const ImageData mrImg     = makeSolidOrGrad(32U, 32U, 0U, 160U, 200U, 255U);
    const ImageData aoImg     = makeSolidOrGrad(32U, 32U, 220U, 220U, 220U, 255U);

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

bool WriteTempDenseSphereGltf(const std::filesystem::path& dir, std::filesystem::path& outGltfPath) {
    std::error_code ec{};
    std::filesystem::create_directories(dir, ec);

    ImageData albedoImg{};
    albedoImg.width    = 16U;
    albedoImg.height   = 16U;
    albedoImg.channels = 4U;
    albedoImg.pixels.resize(16U * 16U * 4U);
    for (u32 y = 0U; y < 16U; ++y) {
        for (u32 x = 0U; x < 16U; ++x) {
            const usize i = (static_cast<usize>(y) * 16U + x) * 4U;
            albedoImg.pixels[i + 0U] = static_cast<u8>((120U + x * 8U) & 0xFFU);
            albedoImg.pixels[i + 1U] = static_cast<u8>((80U + y * 10U) & 0xFFU);
            albedoImg.pixels[i + 2U] = 190U;
            albedoImg.pixels[i + 3U] = 255U;
        }
    }
    if (!WriteUncompressedRgbaPng(dir / "sphere_albedo.png", albedoImg)) {
        return false;
    }

    const MeshData sphere = CreateUvSphereMesh(24U, 48U, 0.5f);
    std::vector<f32> positions{};
    std::vector<f32> normals{};
    std::vector<f32> uvs{};
    positions.reserve(sphere.vertices.size() * 3U);
    normals.reserve(sphere.vertices.size() * 3U);
    uvs.reserve(sphere.vertices.size() * 2U);
    for (const Vertex3D& v : sphere.vertices) {
        positions.push_back(v.position.x);
        positions.push_back(v.position.y);
        positions.push_back(v.position.z);
        normals.push_back(v.normal.x);
        normals.push_back(v.normal.y);
        normals.push_back(v.normal.z);
        uvs.push_back(v.uv.x);
        uvs.push_back(v.uv.y);
    }

    const usize posBytes = positions.size() * sizeof(f32);
    const usize nrmBytes = normals.size() * sizeof(f32);
    const usize uvBytes  = uvs.size() * sizeof(f32);
    const usize idxBytes = sphere.indices.size() * sizeof(u32);
    const usize totBytes = posBytes + nrmBytes + uvBytes + idxBytes;

    {
        std::ofstream bin(dir / "dense_sphere.bin", std::ios::binary | std::ios::trunc);
        if (!bin.is_open()) {
            return false;
        }
        bin.write(reinterpret_cast<const char*>(positions.data()), static_cast<std::streamsize>(posBytes));
        bin.write(reinterpret_cast<const char*>(normals.data()), static_cast<std::streamsize>(nrmBytes));
        bin.write(reinterpret_cast<const char*>(uvs.data()), static_cast<std::streamsize>(uvBytes));
        bin.write(reinterpret_cast<const char*>(sphere.indices.data()), static_cast<std::streamsize>(idxBytes));
        if (!bin.good()) {
            return false;
        }
    }

    outGltfPath = dir / "dense_sphere.gltf";
    std::ofstream gltf(outGltfPath, std::ios::binary | std::ios::trunc);
    if (!gltf.is_open()) {
        return false;
    }
    gltf.imbue(std::locale::classic());
    gltf << std::setprecision(7);
    gltf << "{\n"
         << "  \"asset\": { \"version\": \"2.0\" },\n"
         << "  \"scene\": 0,\n"
         << "  \"scenes\": [ { \"nodes\": [0] } ],\n"
         << "  \"nodes\": [ { \"name\": \"DenseSphere\", \"mesh\": 0 } ],\n"
         << "  \"buffers\": [ { \"uri\": \"dense_sphere.bin\", \"byteLength\": " << totBytes << " } ],\n"
         << "  \"bufferViews\": [\n"
         << "    { \"buffer\": 0, \"byteOffset\": 0, \"byteLength\": " << posBytes << " },\n"
         << "    { \"buffer\": 0, \"byteOffset\": " << posBytes << ", \"byteLength\": " << nrmBytes << " },\n"
         << "    { \"buffer\": 0, \"byteOffset\": " << (posBytes + nrmBytes) << ", \"byteLength\": " << uvBytes << " },\n"
         << "    { \"buffer\": 0, \"byteOffset\": " << (posBytes + nrmBytes + uvBytes) << ", \"byteLength\": " << idxBytes << " }\n"
         << "  ],\n"
         << "  \"accessors\": [\n"
         << "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": " << sphere.vertices.size()
         << ", \"type\": \"VEC3\", \"min\": [" << sphere.localBounds.min.x << "," << sphere.localBounds.min.y << "," << sphere.localBounds.min.z
         << "], \"max\": [" << sphere.localBounds.max.x << "," << sphere.localBounds.max.y << "," << sphere.localBounds.max.z << "] },\n"
         << "    { \"bufferView\": 1, \"componentType\": 5126, \"count\": " << sphere.vertices.size() << ", \"type\": \"VEC3\" },\n"
         << "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": " << sphere.vertices.size() << ", \"type\": \"VEC2\" },\n"
         << "    { \"bufferView\": 3, \"componentType\": 5125, \"count\": " << sphere.indices.size() << ", \"type\": \"SCALAR\" }\n"
         << "  ],\n"
         << "  \"images\": [ { \"uri\": \"sphere_albedo.png\" } ],\n"
         << "  \"textures\": [ { \"source\": 0 } ],\n"
         << "  \"materials\": [\n"
         << "    {\n"
         << "      \"name\": \"DenseSphereMat\",\n"
         << "      \"pbrMetallicRoughness\": {\n"
         << "        \"baseColorTexture\": { \"index\": 0 },\n"
         << "        \"metallicFactor\": 0.25,\n"
         << "        \"roughnessFactor\": 0.45\n"
         << "      }\n"
         << "    }\n"
         << "  ],\n"
         << "  \"meshes\": [\n"
         << "    {\n"
         << "      \"name\": \"DenseSphereMesh\",\n"
         << "      \"primitives\": [\n"
         << "        {\n"
         << "          \"attributes\": { \"POSITION\": 0, \"NORMAL\": 1, \"TEXCOORD_0\": 2 },\n"
         << "          \"indices\": 3,\n"
         << "          \"material\": 0\n"
         << "        }\n"
         << "      ]\n"
         << "    }\n"
         << "  ]\n"
         << "}\n";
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

void TestDenseMeshV2BakeAndGpuEndToEnd() {
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "ixion_asset_baker_m74_dense_dir";
    std::error_code ec{};
    std::filesystem::remove_all(tmpDir, ec);

    std::filesystem::path gltfPath{};
    IX_TEST_CHECK(WriteTempDenseSphereGltf(tmpDir, gltfPath));

    const std::filesystem::path bc7PakPath    = tmpDir / "dense_bc7_v2.pak";
    const std::filesystem::path astcPakPath   = tmpDir / "dense_astc_v2.pak";
    const std::filesystem::path legacyPakPath = tmpDir / "dense_legacy_v1.pak";

    std::string err{};

    // 1. Desktop BC7 + .ixmesh v2 (default)
    SceneBakeOptions bc7Opts{};
    bc7Opts.target               = BakeTargetProfile::DesktopX64_BC7;
    bc7Opts.maxTextureDim        = 2048U;
    bc7Opts.packOrm              = true;
    bc7Opts.fastQuality          = true;
    bc7Opts.buildMeshletsAndLods = true;

    SceneBakeStats bc7Stats{};
    IX_TEST_CHECK(BakeGltfSceneToPak(gltfPath, bc7PakPath, bc7Opts, &bc7Stats, &err));
    IX_TEST_CHECK(bc7Stats.bakedMeshes == 1U);
    IX_TEST_CHECK(bc7Stats.bakedMeshV2Count == 1U);
    IX_TEST_CHECK(bc7Stats.totalBakedLods >= 3U);
    IX_TEST_CHECK(bc7Stats.totalBakedMeshlets > 10U);

    // 2. Embedded ARM64 ASTC 6x6 + .ixmesh v2 (default)
    SceneBakeOptions astcOpts{};
    astcOpts.target               = BakeTargetProfile::EmbeddedArm64_ASTC;
    astcOpts.colorAstcBlock       = AstcBlockSize::Block6x6;
    astcOpts.normalAstcBlock      = AstcBlockSize::Block4x4;
    astcOpts.maxTextureDim        = 1024U;
    astcOpts.packOrm              = true;
    astcOpts.fastQuality          = true;
    astcOpts.buildMeshletsAndLods = true;

    SceneBakeStats astcStats{};
    IX_TEST_CHECK(BakeGltfSceneToPak(gltfPath, astcPakPath, astcOpts, &astcStats, &err));
    IX_TEST_CHECK(astcStats.bakedMeshes == 1U);
    IX_TEST_CHECK(astcStats.bakedMeshV2Count == 1U);
    IX_TEST_CHECK(astcStats.totalBakedLods >= 3U);
    IX_TEST_CHECK(astcStats.totalBakedMeshlets > 10U);

    // 3. Legacy v1 mode (buildMeshletsAndLods = false)
    SceneBakeOptions legacyOpts = bc7Opts;
    legacyOpts.buildMeshletsAndLods = false;

    SceneBakeStats legacyStats{};
    IX_TEST_CHECK(BakeGltfSceneToPak(gltfPath, legacyPakPath, legacyOpts, &legacyStats, &err));
    IX_TEST_CHECK(legacyStats.bakedMeshes == 1U);
    IX_TEST_CHECK(legacyStats.bakedMeshV2Count == 0U);
    IX_TEST_CHECK(legacyStats.totalBakedMeshlets == 0U);

    // Verify all 3 .pak archives via PakArchive (mmap)
    {
        PakArchive bc7Pak{};
        IX_TEST_CHECK(bc7Pak.Open(bc7PakPath, &err));
        BakedMeshView mv{};
        IX_TEST_CHECK(bc7Pak.ReadMeshView("meshes/prim_0.ixmesh", mv));
        IX_TEST_CHECK(mv.formatVersion == kIxMeshFormatVersionV2);
        IX_TEST_CHECK(mv.HasMeshletsAndLods());
        IX_TEST_CHECK(mv.lods.size() >= 3U);
        IX_TEST_CHECK(mv.meshlets.size() > 10U);
        IX_TEST_CHECK((reinterpret_cast<uintptr_t>(mv.meshlets.data()) % alignof(MeshletDescriptor)) == 0U);
    }
    {
        PakArchive astcPak{};
        IX_TEST_CHECK(astcPak.Open(astcPakPath, &err));
        BakedMeshView mv{};
        IX_TEST_CHECK(astcPak.ReadMeshView("meshes/prim_0.ixmesh", mv));
        IX_TEST_CHECK(mv.formatVersion == kIxMeshFormatVersionV2);
        IX_TEST_CHECK(mv.HasMeshletsAndLods());
        IX_TEST_CHECK(mv.lods.size() >= 3U);
        IX_TEST_CHECK(mv.meshlets.size() > 10U);
        BakedTextureView tv{};
        IX_TEST_CHECK(astcPak.ReadTextureView("textures/tex_0.ixtex", tv));
        IX_TEST_CHECK(tv.pixelFormat == IxTexPixelFormat::ASTC_6x6_SRGB);
    }
    {
        PakArchive legacyPak{};
        IX_TEST_CHECK(legacyPak.Open(legacyPakPath, &err));
        BakedMeshView mv{};
        IX_TEST_CHECK(legacyPak.ReadMeshView("meshes/prim_0.ixmesh", mv));
        IX_TEST_CHECK(mv.formatVersion == kIxMeshFormatVersionV1);
        IX_TEST_CHECK(!mv.HasMeshletsAndLods());
    }

    // Verify InspectPakFile output format for v2 vs v1
    {
        std::string reportV2{};
        IX_TEST_CHECK(InspectPakFile(bc7PakPath, reportV2, &err));
        IX_TEST_CHECK(reportV2.find("| v2 |") != std::string::npos);
        IX_TEST_CHECK(reportV2.find("lods=") != std::string::npos);
        IX_TEST_CHECK(reportV2.find("meshlets=") != std::string::npos);

        std::string reportV1{};
        IX_TEST_CHECK(InspectPakFile(legacyPakPath, reportV1, &err));
        IX_TEST_CHECK(reportV1.find("| v1 |") != std::string::npos);
    }

#if defined(IXION_HAS_VULKAN_BAKER_GPU_TEST)
    // 4. Real Vulkan GPU End-to-End (Validation Layers ON): BC7 + .ixmesh v2 via UploadBakedPakScene
    {
        PakArchive bc7Pak{};
        IX_TEST_CHECK(bc7Pak.Open(bc7PakPath, &err));
        BakedMeshView denseMeshView{};
        IX_TEST_CHECK(bc7Pak.ReadMeshView("meshes/prim_0.ixmesh", denseMeshView));

        RhiDeviceDesc devDesc{};
        devDesc.preferredBackend  = RhiBackend::Vulkan;
        devDesc.appName           = "IxionAssetBakerM74V2GpuTest";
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

                ForwardPlusRendererConfig rCfg{};
                rCfg.width               = 256U;
                rCfg.height              = 256U;
                rCfg.outputFormat        = RhiFormat::RGBA8_SRGB;
                rCfg.tierPolicy          = tier2Policy;
                rCfg.bloomMipCount       = 2U;
                rCfg.enableGpuTimestamps = false;

                ForwardPlusRenderer renderer{};
                IX_TEST_CHECK(renderer.Initialize(*device, rCfg, shaderStorage.View()));

                u32 totalMipSkips = 0U;
                const GltfUploadResult upRes = renderer.UploadBakedPakScene(bc7Pak, tier2Policy, &totalMipSkips);
                IX_TEST_CHECK(upRes.success);
                IX_TEST_CHECK(upRes.uploadedMeshes >= 1U);
                IX_TEST_CHECK(upRes.uploadedMeshV2Count >= 1U);
                IX_TEST_CHECK(upRes.uploadedLodCount >= 3U);
                IX_TEST_CHECK(upRes.uploadedMeshletCount > 10U);
                IX_TEST_CHECK(renderer.GetMeshLodCount(1U) >= 3U);
                IX_TEST_CHECK(renderer.GetMeshTotalMeshletCount(1U) == denseMeshView.meshlets.size());

                Scene scene{};
                const Entity e = scene.CreateEntity("DenseBakedSphere");
                scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{1U, 1U, denseMeshView.localBounds, true});
                const Entity sun = scene.CreateEntity("Sun");
                LightComponent lc{};
                lc.type      = LightType::Directional;
                lc.color     = Vec3{1.0f, 0.96f, 0.90f};
                lc.intensity = 3.0f;
                lc.enabled   = true;
                scene.GetRegistry().emplace<LightComponent>(sun, lc);
                scene.UpdateWorldTransforms();

                Camera cam{};
                (void)cam.SetPerspective(math::ToRadians(60.0f), 1.0f, 0.1f, 100.0f);
                cam.SetPosition(Vec3{0.0f, 0.0f, 2.5f});
                cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});

                const RhiTextureDesc rtDesc{
                    256U, 256U, 1U, RhiFormat::RGBA8_SRGB,
                    RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
                    "BakerV2GpuTestTarget"
                };
                const RhiTextureHandle rt = device->CreateTexture(rtDesc);
                IX_TEST_CHECK(rt.IsValid());

                auto renderAndCheck = [&](u32 frameSlot, const ForwardPlusFrameConfig& fc, ForwardPlusFrameMetrics& outMetrics) {
                    IRhiCommandList* cmd = device->BeginCommandList();
                    IX_TEST_CHECK(cmd != nullptr);
                    if (cmd == nullptr) return;
                    IX_TEST_CHECK(renderer.RenderToTexture(*cmd, frameSlot, rt, rtDesc,
                                                           RhiTextureLayout::Undefined,
                                                           RhiTextureLayout::ShaderReadOnly,
                                                           scene, cam, fc));
                    IX_TEST_CHECK(cmd->End());
                    IX_TEST_CHECK(device->SubmitCommandList(cmd));
                    device->WaitIdle();
                    IX_TEST_CHECK(renderer.CollectFrameMetrics(frameSlot, outMetrics));
                };

                // 1) PrimaryVertex + Pbr
                {
                    ForwardPlusFrameConfig fc{};
                    fc.enableIbl                = false;
                    fc.shadows.enabled          = false;
                    fc.postProcess.bloomEnabled = false;
                    fc.geometryPath             = GeometryPipelinePath::PrimaryVertex;
                    fc.debugMode                = ForwardPlusDebugMode::Pbr;
                    ForwardPlusFrameMetrics m{};
                    renderAndCheck(0U, fc, m);
                    IX_TEST_CHECK(!m.meshShaderPathActive);
                    IX_TEST_CHECK(m.submittedMeshletDraws > 0U);
                }

                // 2) PrimaryVertex + MeshletId
                {
                    ForwardPlusFrameConfig fc{};
                    fc.enableIbl                = false;
                    fc.shadows.enabled          = false;
                    fc.postProcess.bloomEnabled = false;
                    fc.geometryPath             = GeometryPipelinePath::PrimaryVertex;
                    fc.debugMode                = ForwardPlusDebugMode::MeshletId;
                    ForwardPlusFrameMetrics m{};
                    renderAndCheck(1U, fc, m);
                    IX_TEST_CHECK(!m.meshShaderPathActive);
                    IX_TEST_CHECK(m.submittedMeshletDraws > 0U);
                }

                // 3) PrimaryVertex + LodLevel + forcedLod = 2
                {
                    ForwardPlusFrameConfig fc{};
                    fc.enableIbl                = false;
                    fc.shadows.enabled          = false;
                    fc.postProcess.bloomEnabled = false;
                    fc.geometryPath             = GeometryPipelinePath::PrimaryVertex;
                    fc.debugMode                = ForwardPlusDebugMode::LodLevel;
                    fc.forcedLod                = 2;
                    ForwardPlusFrameMetrics m{};
                    renderAndCheck(0U, fc, m);
                    IX_TEST_CHECK(!m.meshShaderPathActive);
                    IX_TEST_CHECK(m.lodEntityCounts[2] == 1U);
                }

                // 4) OpportunisticMeshShader (if supported by active GPU)
                if (gpu.supportsMeshShaders) {
                    ForwardPlusFrameConfig fc{};
                    fc.enableIbl                = false;
                    fc.shadows.enabled          = false;
                    fc.postProcess.bloomEnabled = false;
                    fc.geometryPath             = GeometryPipelinePath::OpportunisticMeshShader;
                    fc.debugMode                = ForwardPlusDebugMode::Pbr;
                    ForwardPlusFrameMetrics m{};
                    renderAndCheck(1U, fc, m);
                    IX_TEST_CHECK(m.meshShaderPathActive);
                    IX_TEST_CHECK(m.submittedMeshTaskDispatches > 0U);
                }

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

void TestBuiltinValidationSceneAndOffscreenRuntime() {
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "ixion_asset_baker_m75_builtin_dir";
    std::error_code ec{};
    std::filesystem::remove_all(tmpDir, ec);

    const std::filesystem::path bc7PakPath  = tmpDir / "builtin_bc7.pak";
    const std::filesystem::path astcPakPath = tmpDir / "builtin_astc.pak";
    const std::filesystem::path ppmPath     = tmpDir / "win_offscreen_frame.ppm";
    std::string err{};

    // 1. Bake builtin sphere for DesktopX64_BC7
    SceneBakeOptions bc7Opts{};
    bc7Opts.target               = BakeTargetProfile::DesktopX64_BC7;
    bc7Opts.maxTextureDim        = 2048U;
    bc7Opts.fastQuality          = true;
    bc7Opts.buildMeshletsAndLods = true;

    SceneBakeStats bc7Stats{};
    IX_TEST_CHECK(BakeBuiltinValidationSceneToPak(bc7PakPath, bc7Opts, &bc7Stats, &err));
    IX_TEST_CHECK(bc7Stats.bakedMeshes == 1U);
    IX_TEST_CHECK(bc7Stats.bakedMeshV2Count == 1U);
    IX_TEST_CHECK(bc7Stats.totalBakedLods == 4U);
    IX_TEST_CHECK(bc7Stats.totalBakedMeshlets >= 40U);
    IX_TEST_CHECK(bc7Stats.bakedTextures == 1U);

    // 2. Bake builtin sphere for EmbeddedArm64_ASTC (6x6)
    SceneBakeOptions astcOpts{};
    astcOpts.target               = BakeTargetProfile::EmbeddedArm64_ASTC;
    astcOpts.colorAstcBlock       = AstcBlockSize::Block6x6;
    astcOpts.maxTextureDim        = 1024U;
    astcOpts.fastQuality          = true;
    astcOpts.buildMeshletsAndLods = true;

    SceneBakeStats astcStats{};
    IX_TEST_CHECK(BakeBuiltinValidationSceneToPak(astcPakPath, astcOpts, &astcStats, &err));
    IX_TEST_CHECK(astcStats.bakedMeshes == 1U);
    IX_TEST_CHECK(astcStats.bakedMeshV2Count == 1U);
    IX_TEST_CHECK(astcStats.totalBakedLods == 4U);
    IX_TEST_CHECK(astcStats.totalBakedMeshlets == bc7Stats.totalBakedMeshlets);
    IX_TEST_CHECK(astcStats.bakedTextures == 1U);

    // 3. Validate both .pak archives via mmap
    auto verifyPak = [&](const std::filesystem::path& pakFile, IxTexPixelFormat expectedFmt) {
        PakArchive pak{};
        IX_TEST_CHECK(pak.Open(pakFile, &err));
        BakedMeshView mv{};
        IX_TEST_CHECK(pak.ReadMeshView("meshes/prim_0.ixmesh", mv));
        IX_TEST_CHECK(mv.formatVersion == kIxMeshFormatVersionV2);
        IX_TEST_CHECK(mv.HasMeshletsAndLods());
        IX_TEST_CHECK(mv.lods.size() == 4U);
        IX_TEST_CHECK(mv.meshlets.size() == bc7Stats.totalBakedMeshlets);

        BakedTextureView tv{};
        IX_TEST_CHECK(pak.ReadTextureView("textures/tex_0.ixtex", tv));
        IX_TEST_CHECK(tv.pixelFormat == expectedFmt);
        IX_TEST_CHECK(tv.width == 64U && tv.height == 64U && tv.mipCount == 7U);

        PakEntryView manifestEntry{};
        PakEntryView sceneEntry{};
        IX_TEST_CHECK(pak.FindEntry("manifest.ixbake", manifestEntry));
        IX_TEST_CHECK(pak.FindEntry("scene/main.ixscene", sceneEntry));
        IX_TEST_CHECK(!sceneEntry.bytes.empty());
    };
    verifyPak(bc7PakPath, IxTexPixelFormat::BC7_SRGB);
    verifyPak(astcPakPath, IxTexPixelFormat::ASTC_6x6_SRGB);

#if defined(IXION_HAS_VULKAN_BAKER_GPU_TEST)
    // 4. Launch IxionRuntime.exe --offscreen on real Vulkan GPU (Tier 1 -> PrimaryVertex + PPM readback)
    {
        i32 exitCode = -1;
        const std::array<std::string, 8> runArgs{{
            "--offscreen",
            "--pak=" + bc7PakPath.string(),
            std::string("--shaders=") + IXION_RENDER_SHADER_DIR,
            "--tier=1",
            "--width=256",
            "--height=144",
            "--max-frames=3",
            "--output-ppm=" + ppmPath.string()
        }};
        IX_TEST_CHECK(RunProcessAndWait(IXION_RUNTIME_EXECUTABLE_PATH, runArgs, exitCode, tmpDir, 30000U));
        IX_TEST_CHECK(exitCode == 0);
        IX_TEST_CHECK(std::filesystem::is_regular_file(ppmPath, ec));
        const auto ppmSize = std::filesystem::file_size(ppmPath, ec);
        IX_TEST_CHECK(!ec && ppmSize > 110000U);

        std::ifstream ifs(ppmPath, std::ios::binary);
        IX_TEST_CHECK(ifs.is_open());
        if (ifs.is_open()) {
            std::string header(15U, '\0');
            ifs.read(header.data(), static_cast<std::streamsize>(header.size()));
            IX_TEST_CHECK(header == "P6\n256 144\n255\n");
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
    TestDenseMeshV2BakeAndGpuEndToEnd();
    TestBuiltinValidationSceneAndOffscreenRuntime();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL ASSET BAKER TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "ASSET BAKER TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
