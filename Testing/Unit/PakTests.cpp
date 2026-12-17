#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MappedFile.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/PakFormat.h"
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

    // Zero-copy mesh view validation
    BakedMeshView meshView{};
    IX_TEST_CHECK(archive.ReadMeshView("meshes/cube.ixmesh", meshView));
    IX_TEST_CHECK(meshView.IsValid());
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

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion MappedFile & PakArchive test suite...");

    TestMappedFileLifecycleAndErrors();
    TestPakWriterArchiveAlignmentAndViews();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL PAK & MAPPED FILE TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "PAK & MAPPED FILE TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
