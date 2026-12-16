#include "ixion/core/Log.h"
#include "ixion/engine/Material.h"
#include "ixion/render/BindlessMaterialRegistry.h"
#include "ixion/render/IblBuilder.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstddef>
#include <cstdio>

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

void TestAbiLayouts() {
    static_assert(sizeof(GpuBindlessMaterialData) == 80 && alignof(GpuBindlessMaterialData) == 16);
    static_assert(offsetof(GpuBindlessMaterialData, baseColorFactor) == 0U);
    static_assert(offsetof(GpuBindlessMaterialData, emissiveFactorAndOcclusionStrength) == 16U);
    static_assert(offsetof(GpuBindlessMaterialData, metallicFactor) == 32U);
    static_assert(offsetof(GpuBindlessMaterialData, roughnessFactor) == 36U);
    static_assert(offsetof(GpuBindlessMaterialData, alphaCutoff) == 40U);
    static_assert(offsetof(GpuBindlessMaterialData, flags) == 44U);
    static_assert(offsetof(GpuBindlessMaterialData, baseColorTexIndex) == 48U);
    static_assert(offsetof(GpuBindlessMaterialData, normalTexIndex) == 52U);
    static_assert(offsetof(GpuBindlessMaterialData, metallicRoughnessTexIndex) == 56U);
    static_assert(offsetof(GpuBindlessMaterialData, emissiveTexIndex) == 60U);
    static_assert(offsetof(GpuBindlessMaterialData, occlusionTexIndex) == 64U);

    static_assert(sizeof(GpuIblParams) == 16 && alignof(GpuIblParams) == 16);
    static_assert(offsetof(GpuIblParams, intensity) == 0U);
    static_assert(offsetof(GpuIblParams, maxReflectionLod) == 4U);
    static_assert(offsetof(GpuIblParams, enabled) == 8U);
    static_assert(offsetof(GpuIblParams, padding) == 12U);
}

void TestBindlessRegistryOnNullRhi() {
    RhiDeviceDesc desc{};
    desc.preferredBackend = RhiBackend::Null;
    desc.appName          = "IxionBindlessMaterialTests";
    desc.enableValidation = false;
    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);

    BindlessMaterialRegistry registry;
    // Reject maxMaterials == 0
    IX_TEST_CHECK(!registry.Initialize(*device, 0U));
    IX_TEST_CHECK(!registry.IsInitialized());

    // Initialize with small material cap (3) to test overflow rejection
    IX_TEST_CHECK(registry.Initialize(*device, 3U));
    IX_TEST_CHECK(registry.IsInitialized());
    IX_TEST_CHECK(registry.GetLayout().IsValid());
    IX_TEST_CHECK(registry.GetDescriptorSet().IsValid());
    IX_TEST_CHECK(registry.GetMaterialBuffer().IsValid());
    IX_TEST_CHECK(registry.GetMaxTextures() == kDefaultMaxBindlessTextures);
    IX_TEST_CHECK(registry.GetRegisteredTextureCount() == 4U); // 4 permanent fallback slots 0..3
    IX_TEST_CHECK(registry.GetRegisteredMaterialCount() == 0U);

    // Create and register a custom texture
    const ImageData checker = CreateCheckerboardImage(16U, 16U, 4U);
    const u32 checkerSlot   = registry.CreateAndRegisterTexture(checker, RhiFormat::RGBA8_SRGB, "Checker");
    IX_TEST_CHECK(checkerSlot == 4U);
    IX_TEST_CHECK(registry.GetRegisteredTextureCount() == 5U);

    // Reject invalid texture registration
    IX_TEST_CHECK(registry.RegisterTexture(RhiTextureHandle{}, false) == kInvalidBindlessSlot);
    IX_TEST_CHECK(registry.CreateAndRegisterTexture(ImageData{}, RhiFormat::RGBA8_SRGB) == kInvalidBindlessSlot);

    // Register 3 materials (capacity = 3)
    MaterialData mat{};
    mat.baseColorFactor   = Vec4{0.8f, 0.2f, 0.2f, 1.0f};
    mat.metallicFactor    = 0.7f;
    mat.roughnessFactor   = 0.3f;
    mat.occlusionStrength = 0.8f;

    const u32 m0 = registry.RegisterMaterial(mat, checkerSlot);
    const u32 m1 = registry.RegisterMaterial(mat);
    const u32 m2 = registry.RegisterMaterial(mat,
                                             BindlessMaterialRegistry::kDefaultWhiteSlot,
                                             BindlessMaterialRegistry::kDefaultFlatNormalSlot,
                                             BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
                                             BindlessMaterialRegistry::kDefaultBlackSlot,
                                             checkerSlot);
    IX_TEST_CHECK(m0 == 0U && m1 == 1U && m2 == 2U);
    IX_TEST_CHECK(registry.GetRegisteredMaterialCount() == 3U);

    // Exceeding maxMaterials must fail cleanly
    IX_TEST_CHECK(registry.RegisterMaterial(mat) == kInvalidBindlessSlot);
    // Out-of-range texture slot must fail cleanly
    IX_TEST_CHECK(registry.RegisterMaterial(mat, 999U) == kInvalidBindlessSlot);

    // UpdateMaterial valid vs out-of-range
    mat.roughnessFactor = 0.6f;
    IX_TEST_CHECK(registry.UpdateMaterial(m0, mat, checkerSlot));
    IX_TEST_CHECK(!registry.UpdateMaterial(99U, mat, checkerSlot));
    IX_TEST_CHECK(!registry.UpdateMaterial(m0, mat, 999U));

    registry.Shutdown();
    IX_TEST_CHECK(!registry.IsInitialized());

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestIblBuilderOnNullRhi() {
    RhiDeviceDesc desc{};
    desc.preferredBackend = RhiBackend::Null;
    desc.appName          = "IxionIblNullTests";
    desc.enableValidation = false;
    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);

    const std::array<u32, 5> dummySpirv{kSpirvMagicNumber, 0x00010000U, 0U, 1U, 0U};
    const IblShaderBytecode  shaders{dummySpirv, dummySpirv, dummySpirv, dummySpirv};
    const HdrImageData       sky = CreateProceduralSkyHdrImage(32U, 16U);
    IX_TEST_CHECK(sky.IsValid());

    IblResources ibl{};

    // Reject invalid HdrImageData
    IblBuildDesc validDesc{32U, 8U, 16U, 3U, 32U};
    IX_TEST_CHECK(!IblBuilder::BuildFromHdrImage(*device, HdrImageData{}, validDesc, shaders, ibl));
    IX_TEST_CHECK(!ibl.IsValid());

    // Reject non-power-of-two size
    IblBuildDesc nonPow2 = validDesc;
    nonPow2.envCubemapSize = 24U;
    IX_TEST_CHECK(!IblBuilder::BuildFromHdrImage(*device, sky, nonPow2, shaders, ibl));
    IX_TEST_CHECK(!ibl.IsValid());

    // Reject excessive mip levels
    IblBuildDesc badMips = validDesc;
    badMips.prefilterMipLevels = 10U;
    IX_TEST_CHECK(!IblBuilder::BuildFromHdrImage(*device, sky, badMips, shaders, ibl));
    IX_TEST_CHECK(!ibl.IsValid());

    // Valid build on NullRhiDevice
    IX_TEST_CHECK(IblBuilder::BuildFromHdrImage(*device, sky, validDesc, shaders, ibl));
    IX_TEST_CHECK(ibl.IsValid());
    IX_TEST_CHECK(ibl.prefilterMipLevels == 3U);

    // Destroy all output IBL resources -> 0 leaks
    ibl.Destroy(*device);
    IX_TEST_CHECK(!ibl.IsValid());

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Bindless Material Registry & IBL (CPU / NullRHI) test suite...");

    TestAbiLayouts();
    TestBindlessRegistryOnNullRhi();
    TestIblBuilderOnNullRhi();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL BINDLESS MATERIAL TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "BINDLESS MATERIAL TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
