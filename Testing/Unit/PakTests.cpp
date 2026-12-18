#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MappedFile.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/MeshOptimizer.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/PakFormat.h"
#include "ixion/engine/Scene.h"
#include "ixion/render/ForwardPlusRenderer.h"
#include "ixion/rhi/IRhiDevice.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* expr, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", expr, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

// Compile-time cross-platform ABI layout guards
static_assert(sizeof(IxPakHeader) == 32 && alignof(IxPakHeader) == 8);
static_assert(sizeof(IxPakEntry) == 40 && alignof(IxPakEntry) == 8);
static_assert(sizeof(IxMeshHeader) == 64 && alignof(IxMeshHeader) == 4);
static_assert(sizeof(IxMeshV2ExtHeader) == 64 && alignof(IxMeshV2ExtHeader) == 4);
static_assert(sizeof(IxMeshHeader) + sizeof(IxMeshV2ExtHeader) == 128);
static_assert(sizeof(IxTexHeader) == 32 && alignof(IxTexHeader) == 4);
static_assert(sizeof(IxTexMipDesc) == 24 && alignof(IxTexMipDesc) == 4);

std::vector<u8> BuildSyntheticIxTexBlob(u32 baseWidth,
                                        u32 baseHeight,
                                        IxTexPixelFormat pixelFormat) {
    const RhiFormat rhiFmt = ToRhiFormat(pixelFormat);
    std::vector<u32> mipW{};
    std::vector<u32> mipH{};
    std::vector<u32> mipSz{};

    u32 w = baseWidth;
    u32 h = baseHeight;
    while (mipW.size() < kMaxBakedTextureMips) {
        mipW.push_back(w);
        mipH.push_back(h);
        mipSz.push_back(static_cast<u32>(ComputeTextureMipSizeBytes(rhiFmt, w, h)));
        if (w == 1U && h == 1U) {
            break;
        }
        w = std::max(w >> 1U, 1U);
        h = std::max(h >> 1U, 1U);
    }

    const u32 mipCount = static_cast<u32>(mipW.size());
    IxTexHeader header{};
    header.magic       = kIxTexMagic;
    header.version     = kIxPakFormatVersion;
    header.width       = baseWidth;
    header.height      = baseHeight;
    header.mipCount    = mipCount;
    header.pixelFormat = static_cast<u32>(pixelFormat);
    header.flags       = 0U;

    std::vector<IxTexMipDesc> descs(mipCount);
    u32 cursor = static_cast<u32>(sizeof(IxTexHeader) + static_cast<usize>(mipCount) * sizeof(IxTexMipDesc));
    for (u32 m = 0U; m < mipCount; ++m) {
        cursor = (cursor + kIxPakDataAlignment - 1U) & ~(kIxPakDataAlignment - 1U);
        descs[m].width      = mipW[m];
        descs[m].height     = mipH[m];
        descs[m].dataOffset = cursor;
        descs[m].dataSize   = mipSz[m];
        descs[m].rowPitch   = mipSz[m];
        cursor += mipSz[m];
    }

    std::vector<u8> blob(cursor, 0xA5U);
    std::memcpy(blob.data(), &header, sizeof(IxTexHeader));
    std::memcpy(blob.data() + sizeof(IxTexHeader), descs.data(), static_cast<usize>(mipCount) * sizeof(IxTexMipDesc));
    return blob;
}

void TestMappedFileLifecycleAndErrors() {
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path();
    const std::filesystem::path dataFile  = tmpDir / "ixion_mapped_file_test.bin";
    const std::filesystem::path emptyFile = tmpDir / "ixion_mapped_file_empty.bin";
    std::error_code ec{};
    std::filesystem::remove(dataFile, ec);
    std::filesystem::remove(emptyFile, ec);

    // Write deterministic pattern
    std::vector<u8> expected(4099U);
    for (usize i = 0U; i < expected.size(); ++i) {
        expected[i] = static_cast<u8>((i * 31U + 7U) & 0xFFU);
    }
    {
        std::ofstream ofs(dataFile, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(expected.data()), static_cast<std::streamsize>(expected.size()));
    }
    {
        std::ofstream ofs(emptyFile, std::ios::binary | std::ios::trunc);
    }

    // 1. Open and verify byte-for-byte
    MappedFile mf{};
    std::string err{};
    IX_TEST_CHECK(mf.OpenReadOnly(dataFile, &err));
    IX_TEST_CHECK(mf.IsOpen());
    IX_TEST_CHECK(mf.Size() == expected.size());
    IX_TEST_CHECK(mf.Data() != nullptr);
    IX_TEST_CHECK(mf.Bytes().size() == expected.size());
    IX_TEST_CHECK(std::memcmp(mf.Data(), expected.data(), expected.size()) == 0);

    // 2. Move construction & assignment
    MappedFile moved(std::move(mf));
    IX_TEST_CHECK(!mf.IsOpen());
    IX_TEST_CHECK(moved.IsOpen());
    IX_TEST_CHECK(moved.Size() == expected.size());
    IX_TEST_CHECK(std::memcmp(moved.Data(), expected.data(), expected.size()) == 0);

    moved.Close();
    IX_TEST_CHECK(!moved.IsOpen());
    IX_TEST_CHECK(moved.Data() == nullptr);
    IX_TEST_CHECK(moved.Size() == 0U);

    // 3. Reject nonexistent & 0-byte files cleanly
    MappedFile bad{};
    IX_TEST_CHECK(!bad.OpenReadOnly(tmpDir / "ixion_missing_mapped_file_9999.bin", &err));
    IX_TEST_CHECK(!err.empty());
    IX_TEST_CHECK(!bad.IsOpen());

    IX_TEST_CHECK(!bad.OpenReadOnly(emptyFile, &err));
    IX_TEST_CHECK(!err.empty());
    IX_TEST_CHECK(!bad.IsOpen());

    std::filesystem::remove(dataFile, ec);
    std::filesystem::remove(emptyFile, ec);
}

void TestPakWriterArchiveAlignmentAndViews() {
    IX_TEST_CHECK(HashPakPath("meshes\\cube.ixmesh") == HashPakPath("meshes/cube.ixmesh"));

    const MeshData cube = CreateUnitCubeMesh();
    std::vector<u8> meshBlob{};
    std::string err{};
    IX_TEST_CHECK(PakWriter::BuildMeshBlob(cube, meshBlob, &err));

    const std::vector<u8> bc7Blob  = BuildSyntheticIxTexBlob(16U, 16U, IxTexPixelFormat::BC7_SRGB);
    const std::vector<u8> astcBlob = BuildSyntheticIxTexBlob(16U, 16U, IxTexPixelFormat::ASTC_6x6_UNORM);
    const std::vector<u8> rgbaBlob = BuildSyntheticIxTexBlob(16U, 16U, IxTexPixelFormat::RGBA8_SRGB);
    const std::string     rawText  = "ixbake_version=1\n";

    PakWriter writer{};
    IX_TEST_CHECK(writer.AddEntry("meshes\\cube.ixmesh", IxPakAssetType::Mesh, meshBlob));
    IX_TEST_CHECK(writer.AddEntry("textures/albedo_bc7.ixtex", IxPakAssetType::Texture, bc7Blob));
    IX_TEST_CHECK(writer.AddEntry("textures/orm_astc.ixtex", IxPakAssetType::Texture, astcBlob));
    IX_TEST_CHECK(writer.AddEntry("textures/fallback_rgba.ixtex", IxPakAssetType::Texture, rgbaBlob));
    IX_TEST_CHECK(writer.AddEntry("manifest.ixbake", IxPakAssetType::Manifest,
                                  std::span<const u8>(reinterpret_cast<const u8*>(rawText.data()), rawText.size())));
    IX_TEST_CHECK(writer.GetEntryCount() == 5U);

    const std::filesystem::path pakPath = std::filesystem::temp_directory_path() / "ixion_pak_unit_test.pak";
    std::error_code ec{};
    std::filesystem::remove(pakPath, ec);

    IX_TEST_CHECK(writer.WriteToFile(pakPath, &err));
    IX_TEST_CHECK(std::filesystem::exists(pakPath));

    PakArchive archive{};
    IX_TEST_CHECK(archive.Open(pakPath, &err));
    IX_TEST_CHECK(archive.IsOpen());
    IX_TEST_CHECK(archive.GetEntryCount() == 5U);

    // Every entry payload pointer inside mmap must be 16-byte aligned
    for (u32 i = 0U; i < archive.GetEntryCount(); ++i) {
        PakEntryView ev{};
        IX_TEST_CHECK(archive.GetEntry(i, ev));
        IX_TEST_CHECK((reinterpret_cast<uintptr_t>(ev.bytes.data()) % kIxPakDataAlignment) == 0U);
    }

    // Lookup with normalized slash or backslash
    PakEntryView found{};
    IX_TEST_CHECK(archive.FindEntry("meshes/cube.ixmesh", found));
    IX_TEST_CHECK(found.assetType == IxPakAssetType::Mesh);
    IX_TEST_CHECK(archive.FindEntry("meshes\\cube.ixmesh", found));

    // Zero-copy mesh view validation (.ixmesh v1 backwards compatibility)
    BakedMeshView meshView{};
    IX_TEST_CHECK(archive.ReadMeshView("meshes/cube.ixmesh", meshView));
    IX_TEST_CHECK(meshView.IsValid());
    IX_TEST_CHECK(meshView.formatVersion == kIxMeshFormatVersionV1);
    IX_TEST_CHECK(!meshView.HasMeshletsAndLods());
    IX_TEST_CHECK(meshView.vertices.size() == cube.vertices.size());
    IX_TEST_CHECK(meshView.indices.size() == cube.indices.size());
    IX_TEST_CHECK(std::memcmp(meshView.vertices.data(), cube.vertices.data(), cube.vertices.size() * sizeof(Vertex3D)) == 0);
    IX_TEST_CHECK(std::memcmp(meshView.indices.data(), cube.indices.data(), cube.indices.size() * sizeof(u32)) == 0);
    IX_TEST_CHECK(meshView.localBounds.min.x == cube.localBounds.min.x);
    IX_TEST_CHECK(meshView.localBounds.max.z == cube.localBounds.max.z);

    // Zero-copy texture view validation
    BakedTextureView bc7View{};
    IX_TEST_CHECK(archive.ReadTextureView("textures/albedo_bc7.ixtex", bc7View));
    IX_TEST_CHECK(bc7View.IsValid());
    IX_TEST_CHECK(bc7View.width == 16U && bc7View.height == 16U);
    IX_TEST_CHECK(bc7View.mipCount == 5U);
    IX_TEST_CHECK(bc7View.pixelFormat == IxTexPixelFormat::BC7_SRGB);
    IX_TEST_CHECK(bc7View.mips[0].bytes.size() == 256U); // 4x4 blocks * 16 B
    IX_TEST_CHECK(bc7View.mips[4].width == 1U && bc7View.mips[4].bytes.size() == 16U);

    // ComputeMipSkipForTier on synthetic 2048x2048 (12 mips)
    BakedTextureView bigTex{};
    bigTex.width       = 2048U;
    bigTex.height      = 2048U;
    bigTex.pixelFormat = IxTexPixelFormat::BC7_SRGB;
    bigTex.mipCount    = 12U;
    for (u32 m = 0U; m < 12U; ++m) {
        bigTex.mips[m].width  = 2048U >> m;
        bigTex.mips[m].height = 2048U >> m;
    }

    HardwareCapabilities dummyHw{};
    const TierPolicy tier2 = BuildTierPolicy(TierLevel::Tier2, dummyHw);
    const TierPolicy tier1 = BuildTierPolicy(TierLevel::Tier1, dummyHw);
    const TierPolicy tier0 = BuildTierPolicy(TierLevel::Tier0, dummyHw);
    IX_TEST_CHECK(tier2.maxTextureDimension == 4096U);
    IX_TEST_CHECK(tier1.maxTextureDimension == 1024U);
    IX_TEST_CHECK(tier0.maxTextureDimension == 512U);
    IX_TEST_CHECK(ComputeMipSkipForTier(bigTex, tier2) == 0U);
    IX_TEST_CHECK(ComputeMipSkipForTier(bigTex, tier1) == 1U); // 1024x1024
    IX_TEST_CHECK(ComputeMipSkipForTier(bigTex, tier0) == 2U); // 512x512

    TierPolicy customSkip = tier1;
    customSkip.textureMipSkip = 2U;
    IX_TEST_CHECK(ComputeMipSkipForTier(bigTex, customSkip) == 3U); // 1 + 2 = 3 (256x256)

    // Integration over NullRhiDevice + ForwardPlusRenderer (BC7, ASTC 6x6, RGBA8 + zero leaks)
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        IX_TEST_CHECK(device->GetGpuCapabilities().supportsBcCompression);
        IX_TEST_CHECK(device->GetGpuCapabilities().supportsAstcLdr);

        const std::array<u32, 4> dummySpirv{kSpirvMagicNumber, 0x00010600U, 0U, 0U};
        ForwardPlusShaderBytecode shaders{};
        shaders.clusterBuild            = dummySpirv;
        shaders.clusterCull             = dummySpirv;
        shaders.depthPrepassVert        = dummySpirv;
        shaders.forwardPlusVert         = dummySpirv;
        shaders.forwardPlusFrag         = dummySpirv;
        shaders.forwardPlusBindlessVert = dummySpirv;
        shaders.forwardPlusBindlessFrag = dummySpirv;
        shaders.iblBrdfLut              = dummySpirv;
        shaders.iblEquirectToCube       = dummySpirv;
        shaders.iblIrradiance           = dummySpirv;
        shaders.iblPrefilter            = dummySpirv;
        shaders.shadowDepthVert         = dummySpirv;
        shaders.bloomDownsample         = dummySpirv;
        shaders.bloomUpsample           = dummySpirv;
        shaders.tonemapVert             = dummySpirv;
        shaders.tonemapFrag             = dummySpirv;

        ForwardPlusRendererConfig cfg{};
        cfg.width               = 128U;
        cfg.height              = 128U;
        cfg.outputFormat        = RhiFormat::RGBA8_SRGB;
        cfg.bloomMipCount       = 2U;
        cfg.enableGpuTimestamps = false;

        ForwardPlusRenderer renderer{};
        IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));

        const u32 bakedMeshId = renderer.RegisterBakedMesh(meshView);
        IX_TEST_CHECK(bakedMeshId == 1U);

        BakedTextureView astcView{};
        BakedTextureView rgbaView{};
        IX_TEST_CHECK(archive.ReadTextureView("textures/orm_astc.ixtex", astcView));
        IX_TEST_CHECK(archive.ReadTextureView("textures/fallback_rgba.ixtex", rgbaView));

        TierPolicy smallCap = tier0;
        smallCap.maxTextureDimension = 8U;

        u32 skipBc7  = 99U;
        u32 skipAstc = 99U;
        u32 skipRgba = 99U;
        const u32 slotBc7  = renderer.RegisterBakedTexture(bc7View, tier2, "BakedBC7", &skipBc7);
        const u32 slotAstc = renderer.RegisterBakedTexture(astcView, smallCap, "BakedASTC", &skipAstc);
        const u32 slotRgba = renderer.RegisterBakedTexture(rgbaView, tier2, "BakedRGBA", &skipRgba);

        IX_TEST_CHECK(slotBc7 != kInvalidBindlessSlot);
        IX_TEST_CHECK(slotAstc != kInvalidBindlessSlot);
        IX_TEST_CHECK(slotRgba != kInvalidBindlessSlot);
        IX_TEST_CHECK(skipBc7 == 0U);
        IX_TEST_CHECK(skipAstc == 1U); // 16 -> 8
        IX_TEST_CHECK(skipRgba == 0U);

        renderer.Shutdown();
        const RhiResourceStats stats = device->GetResourceStats();
        IX_TEST_CHECK(!stats.HasLeaks());
        IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
    }

    archive.Close();
    std::filesystem::remove(pakPath, ec);
    IX_TEST_CHECK(!std::filesystem::exists(pakPath));
}

void TestIxMeshV2RoundTripCorruptionAndNullRhi() {
    const MeshData sphere = CreateUvSphereMesh(32U, 64U, 0.5f);
    OptimizedMeshData opt{};
    MeshOptimizeOptions optOpts{};
    std::string err{};
    IX_TEST_CHECK(BuildOptimizedMesh(sphere, opt, optOpts, &err));
    IX_TEST_CHECK(opt.IsValid());
    IX_TEST_CHECK(opt.GetLodCount() >= 3U);
    IX_TEST_CHECK(opt.GetTotalMeshletCount() > 10U);

    std::vector<u8> v2Blob{};
    IX_TEST_CHECK(PakWriter::BuildOptimizedMeshBlob(opt, v2Blob, &err));
    IX_TEST_CHECK(v2Blob.size() >= sizeof(IxMeshHeader) + sizeof(IxMeshV2ExtHeader));

    // Write .ixmesh v2 into a real .pak on disk and read zero-copy via mmap
    const std::filesystem::path pakPath = std::filesystem::temp_directory_path() / "ixion_pak_v2_meshlet_test.pak";
    std::error_code ec{};
    std::filesystem::remove(pakPath, ec);

    PakWriter writer{};
    IX_TEST_CHECK(writer.AddEntry("meshes/sphere_v2.ixmesh", IxPakAssetType::Mesh, v2Blob));
    IX_TEST_CHECK(writer.WriteToFile(pakPath, &err));

    PakArchive archive{};
    IX_TEST_CHECK(archive.Open(pakPath, &err));

    BakedMeshView v2View{};
    IX_TEST_CHECK(archive.ReadMeshView("meshes/sphere_v2.ixmesh", v2View));
    IX_TEST_CHECK(v2View.IsValid());
    IX_TEST_CHECK(v2View.formatVersion == kIxMeshFormatVersionV2);
    IX_TEST_CHECK(v2View.HasMeshletsAndLods());
    IX_TEST_CHECK((reinterpret_cast<uintptr_t>(v2View.meshlets.data()) % alignof(MeshletDescriptor)) == 0U);
    IX_TEST_CHECK(v2View.vertices.size() == opt.vertices.size());
    IX_TEST_CHECK(std::memcmp(v2View.vertices.data(), opt.vertices.data(), opt.vertices.size() * sizeof(Vertex3D)) == 0);
    IX_TEST_CHECK(v2View.lods.size() == opt.lods.size());
    IX_TEST_CHECK(v2View.lods.size() >= 3U);
    IX_TEST_CHECK(v2View.meshlets.size() == opt.meshlets.size());
    IX_TEST_CHECK(std::memcmp(v2View.meshlets.data(), opt.meshlets.data(), opt.meshlets.size() * sizeof(MeshletDescriptor)) == 0);
    IX_TEST_CHECK(v2View.meshletVertices.size() == opt.meshletVertices.size());
    IX_TEST_CHECK(std::memcmp(v2View.meshletVertices.data(), opt.meshletVertices.data(), opt.meshletVertices.size() * sizeof(u32)) == 0);
    IX_TEST_CHECK(v2View.meshletTriangles.size() == opt.meshletTriangles.size());
    IX_TEST_CHECK(std::memcmp(v2View.meshletTriangles.data(), opt.meshletTriangles.data(), opt.meshletTriangles.size()) == 0);
    IX_TEST_CHECK(std::memcmp(&v2View.localBounds, &opt.localBounds, sizeof(AABB)) == 0);
    IX_TEST_CHECK(std::memcmp(&v2View.boundingSphere, &opt.boundingSphere, sizeof(Vec4)) == 0);

    for (usize l = 0U; l < opt.lods.size(); ++l) {
        IX_TEST_CHECK(v2View.lods[l].meshletOffset == opt.lods[l].meshletOffset);
        IX_TEST_CHECK(v2View.lods[l].meshletCount == opt.lods[l].meshletCount);
        IX_TEST_CHECK(v2View.lods[l].screenError == opt.lods[l].screenError);
        IX_TEST_CHECK(v2View.lods[l].indexCount == opt.lods[l].indexCount);
    }

    // Negative corruption tests on .ixmesh v2 blobs
    {
        BakedMeshView badView{};

        // 1. Truncated header (< 128 B)
        std::vector<u8> truncBlob(v2Blob.begin(), v2Blob.begin() + 100);
        IX_TEST_CHECK(!PakArchive::ParseMeshView(truncBlob, badView));

        // 2. Out-of-range section offset
        std::vector<u8> oobBlob = v2Blob;
        IxMeshV2ExtHeader ext{};
        std::memcpy(&ext, oobBlob.data() + sizeof(IxMeshHeader), sizeof(ext));
        ext.meshletTriangleOffset = 0x7FFFFFF0U;
        std::memcpy(oobBlob.data() + sizeof(IxMeshHeader), &ext, sizeof(ext));
        IX_TEST_CHECK(!PakArchive::ParseMeshView(oobBlob, badView));

        // 3. Misaligned meshletTableOffset (not multiple of 16)
        std::vector<u8> unalignedBlob = v2Blob;
        std::memcpy(&ext, unalignedBlob.data() + sizeof(IxMeshHeader), sizeof(ext));
        ext.meshletTableOffset += 4U;
        std::memcpy(unalignedBlob.data() + sizeof(IxMeshHeader), &ext, sizeof(ext));
        IX_TEST_CHECK(!PakArchive::ParseMeshView(unalignedBlob, badView));

        // 4. lodCount == 0 and lodCount > kMaxMeshLodLevels
        std::vector<u8> zeroLodBlob = v2Blob;
        std::memcpy(&ext, zeroLodBlob.data() + sizeof(IxMeshHeader), sizeof(ext));
        ext.lodCount = 0U;
        std::memcpy(zeroLodBlob.data() + sizeof(IxMeshHeader), &ext, sizeof(ext));
        IX_TEST_CHECK(!PakArchive::ParseMeshView(zeroLodBlob, badView));

        ext.lodCount = kMaxMeshLodLevels + 1U;
        std::memcpy(zeroLodBlob.data() + sizeof(IxMeshHeader), &ext, sizeof(ext));
        IX_TEST_CHECK(!PakArchive::ParseMeshView(zeroLodBlob, badView));

        // 5. Mismatch between lod.indexCount and sum(meshlet.triangleCount * 3)
        std::vector<u8> mismatchBlob = v2Blob;
        std::memcpy(&ext, mismatchBlob.data() + sizeof(IxMeshHeader), sizeof(ext));
        MeshLodLevel lod0{};
        std::memcpy(&lod0, mismatchBlob.data() + ext.lodTableOffset, sizeof(lod0));
        lod0.indexCount = (lod0.indexCount >= 6U) ? (lod0.indexCount - 3U) : 0U;
        std::memcpy(mismatchBlob.data() + ext.lodTableOffset, &lod0, sizeof(lod0));
        IX_TEST_CHECK(!PakArchive::ParseMeshView(mismatchBlob, badView));
    }

    // Integration over NullRhiDevice + ForwardPlusRenderer (zero-copy v2 upload, LOD selection, PrimaryVertex & OpportunisticMeshShader + Tier 1 fallback)
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        const std::array<u32, 4> dummySpirv{kSpirvMagicNumber, 0x00010600U, 0U, 0U};
        ForwardPlusShaderBytecode shaders{};
        shaders.clusterBuild            = dummySpirv;
        shaders.clusterCull             = dummySpirv;
        shaders.depthPrepassVert        = dummySpirv;
        shaders.forwardPlusVert         = dummySpirv;
        shaders.forwardPlusFrag         = dummySpirv;
        shaders.forwardPlusBindlessVert = dummySpirv;
        shaders.forwardPlusBindlessFrag = dummySpirv;
        shaders.iblBrdfLut              = dummySpirv;
        shaders.iblEquirectToCube       = dummySpirv;
        shaders.iblIrradiance           = dummySpirv;
        shaders.iblPrefilter            = dummySpirv;
        shaders.shadowDepthVert         = dummySpirv;
        shaders.bloomDownsample         = dummySpirv;
        shaders.bloomUpsample           = dummySpirv;
        shaders.tonemapVert             = dummySpirv;
        shaders.tonemapFrag             = dummySpirv;
        shaders.meshletTask             = dummySpirv;
        shaders.meshletMesh             = dummySpirv;
        shaders.meshletDepthMesh        = dummySpirv;

        HardwareCapabilities hw{};
        hw.gpu = device->GetGpuCapabilities();
        const TierPolicy tier2Policy = BuildTierPolicy(TierLevel::Tier2, hw);
        const TierPolicy tier1Policy = BuildTierPolicy(TierLevel::Tier1, hw);

        const RhiTextureDesc rtDesc{
            1280U, 720U, 1U, RhiFormat::RGBA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
            "PakV2NullRt"
        };

        // Tier 2: near/far LOD selection, PrimaryVertex & OpportunisticMeshShader
        {
            ForwardPlusRendererConfig cfg{};
            cfg.width               = 1280U;
            cfg.height              = 720U;
            cfg.outputFormat        = RhiFormat::RGBA8_SRGB;
            cfg.tierPolicy          = tier2Policy;
            cfg.bloomMipCount       = 2U;
            cfg.enableGpuTimestamps = false;

            ForwardPlusRenderer renderer{};
            IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));

            const u32 meshId = renderer.RegisterBakedMesh(v2View);
            IX_TEST_CHECK(meshId > 0U);
            IX_TEST_CHECK(renderer.GetMeshLodCount(meshId) >= 3U);
            IX_TEST_CHECK(renderer.GetMeshLodCount(meshId) == opt.GetLodCount());
            IX_TEST_CHECK(renderer.GetMeshTotalMeshletCount(meshId) == opt.GetTotalMeshletCount());

            MaterialData mat{};
            mat.name = "V2Mat";
            const u32 matId = renderer.RegisterMaterial(mat);
            IX_TEST_CHECK(matId > 0U);

            Scene scene{};
            const Entity e = scene.CreateEntity("V2Sphere");
            scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{meshId, matId, v2View.localBounds, true});
            scene.UpdateWorldTransforms();

            const RhiTextureHandle rt = device->CreateTexture(rtDesc);
            IX_TEST_CHECK(rt.IsValid());

            Camera cam{};
            (void)cam.SetPerspective(math::ToRadians(60.0f), 1280.0f / 720.0f, 0.1f, 200.0f);

            // Near camera -> LOD0 in PrimaryVertex
            cam.SetPosition(Vec3{0.0f, 0.0f, 1.2f});
            cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
            {
                IRhiCommandList* cmd = device->BeginCommandList();
                IX_TEST_CHECK(cmd != nullptr);
                ForwardPlusFrameConfig fc{};
                fc.enableIbl                = false;
                fc.shadows.enabled          = false;
                fc.postProcess.bloomEnabled = false;
                fc.geometryPath             = GeometryPipelinePath::PrimaryVertex;
                IX_TEST_CHECK(renderer.RenderToTexture(*cmd, 0U, rt, rtDesc,
                                                       RhiTextureLayout::Undefined,
                                                       RhiTextureLayout::ShaderReadOnly,
                                                       scene, cam, fc));
                IX_TEST_CHECK(cmd->End());
                IX_TEST_CHECK(device->SubmitCommandList(cmd));
                ForwardPlusFrameMetrics m{};
                IX_TEST_CHECK(renderer.CollectFrameMetrics(0U, m));
                IX_TEST_CHECK(!m.meshShaderPathActive);
                IX_TEST_CHECK(m.lodEntityCounts[0] == 1U);
                IX_TEST_CHECK(m.submittedMeshletDraws > 0U);
            }

            // Far camera -> coarser LOD (> 0) in PrimaryVertex
            cam.SetPosition(Vec3{0.0f, 0.0f, 60.0f});
            cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
            {
                IRhiCommandList* cmd = device->BeginCommandList();
                IX_TEST_CHECK(cmd != nullptr);
                ForwardPlusFrameConfig fc{};
                fc.enableIbl                = false;
                fc.shadows.enabled          = false;
                fc.postProcess.bloomEnabled = false;
                fc.geometryPath             = GeometryPipelinePath::PrimaryVertex;
                IX_TEST_CHECK(renderer.RenderToTexture(*cmd, 1U, rt, rtDesc,
                                                       RhiTextureLayout::Undefined,
                                                       RhiTextureLayout::ShaderReadOnly,
                                                       scene, cam, fc));
                IX_TEST_CHECK(cmd->End());
                IX_TEST_CHECK(device->SubmitCommandList(cmd));
                ForwardPlusFrameMetrics m{};
                IX_TEST_CHECK(renderer.CollectFrameMetrics(1U, m));
                IX_TEST_CHECK(!m.meshShaderPathActive);
                IX_TEST_CHECK(m.lodEntityCounts[0] == 0U);
                IX_TEST_CHECK((m.lodEntityCounts[1] + m.lodEntityCounts[2] + m.lodEntityCounts[3]) == 1U);
            }

            // Tier 2 OpportunisticMeshShader
            cam.SetPosition(Vec3{0.0f, 0.0f, 2.0f});
            cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
            {
                IRhiCommandList* cmd = device->BeginCommandList();
                IX_TEST_CHECK(cmd != nullptr);
                ForwardPlusFrameConfig fc{};
                fc.enableIbl                = false;
                fc.shadows.enabled          = false;
                fc.postProcess.bloomEnabled = false;
                fc.geometryPath             = GeometryPipelinePath::OpportunisticMeshShader;
                IX_TEST_CHECK(renderer.RenderToTexture(*cmd, 0U, rt, rtDesc,
                                                       RhiTextureLayout::Undefined,
                                                       RhiTextureLayout::ShaderReadOnly,
                                                       scene, cam, fc));
                IX_TEST_CHECK(cmd->End());
                IX_TEST_CHECK(device->SubmitCommandList(cmd));
                ForwardPlusFrameMetrics m{};
                IX_TEST_CHECK(renderer.CollectFrameMetrics(0U, m));
                if (hw.gpu.supportsMeshShaders) {
                    IX_TEST_CHECK(m.meshShaderPathActive);
                    IX_TEST_CHECK(m.submittedMeshTaskDispatches > 0U);
                }
            }

            device->DestroyTexture(rt);
            renderer.Shutdown();

            const RhiResourceStats stats = device->GetResourceStats();
            IX_TEST_CHECK(!stats.HasLeaks());
            IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
        }

        // Tier 1 fallback: requesting OpportunisticMeshShader falls back cleanly to PrimaryVertex
        {
            ForwardPlusRendererConfig cfg{};
            cfg.width               = 1280U;
            cfg.height              = 720U;
            cfg.outputFormat        = RhiFormat::RGBA8_SRGB;
            cfg.tierPolicy          = tier1Policy;
            cfg.bloomMipCount       = 0U;
            cfg.enableGpuTimestamps = false;

            ForwardPlusRenderer renderer{};
            IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));

            const u32 meshId = renderer.RegisterBakedMesh(v2View);
            IX_TEST_CHECK(meshId > 0U);

            MaterialData mat{};
            mat.name = "V2Tier1Mat";
            const u32 matId = renderer.RegisterMaterial(mat);
            IX_TEST_CHECK(matId > 0U);

            Scene scene{};
            const Entity e = scene.CreateEntity("V2SphereTier1");
            scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{meshId, matId, v2View.localBounds, true});
            scene.UpdateWorldTransforms();

            const RhiTextureHandle rt = device->CreateTexture(rtDesc);
            IX_TEST_CHECK(rt.IsValid());

            Camera cam{};
            (void)cam.SetPerspective(math::ToRadians(60.0f), 1.0f, 0.1f, 200.0f);
            cam.SetPosition(Vec3{0.0f, 0.0f, 2.0f});
            cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});

            IRhiCommandList* cmd = device->BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            ForwardPlusFrameConfig fc{};
            fc.enableIbl                = false;
            fc.shadows.enabled          = false;
            fc.postProcess.bloomEnabled = false;
            fc.geometryPath             = GeometryPipelinePath::OpportunisticMeshShader;
            IX_TEST_CHECK(renderer.RenderToTexture(*cmd, 0U, rt, rtDesc,
                                                   RhiTextureLayout::Undefined,
                                                   RhiTextureLayout::ShaderReadOnly,
                                                   scene, cam, fc));
            IX_TEST_CHECK(cmd->End());
            IX_TEST_CHECK(device->SubmitCommandList(cmd));
            ForwardPlusFrameMetrics m{};
            IX_TEST_CHECK(renderer.CollectFrameMetrics(0U, m));
            IX_TEST_CHECK(!m.meshShaderPathActive);
            IX_TEST_CHECK(m.submittedMeshletDraws > 0U);

            device->DestroyTexture(rt);
            renderer.Shutdown();

            const RhiResourceStats stats = device->GetResourceStats();
            IX_TEST_CHECK(!stats.HasLeaks());
            IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
        }
    }

    archive.Close();
    std::filesystem::remove(pakPath, ec);
    IX_TEST_CHECK(!std::filesystem::exists(pakPath));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion MappedFile & PakArchive test suite...");

    TestMappedFileLifecycleAndErrors();
    TestPakWriterArchiveAlignmentAndViews();
    TestIxMeshV2RoundTripCorruptionAndNullRhi();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL PAK & MAPPED FILE TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "PAK & MAPPED FILE TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
