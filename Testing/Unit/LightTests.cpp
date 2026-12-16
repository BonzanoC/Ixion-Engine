#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/Scene.h"
#include "ixion/render/ClusteredLightSystem.h"
#include "ixion/render/ForwardPlusPass.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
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

const RgCompiledPassInfo* FindPassInfo(std::span<const RgCompiledPassInfo> passes, const char* name) noexcept {
    for (const RgCompiledPassInfo& info : passes) {
        if (info.name != nullptr && std::strcmp(info.name, name) == 0) {
            return &info;
        }
    }
    return nullptr;
}

void TestAbiLayoutsAndOffsets() {
    static_assert(sizeof(GpuLightData) == 64 && alignof(GpuLightData) == 16);
    static_assert(sizeof(GpuClusterAabb) == 32 && alignof(GpuClusterAabb) == 16);
    static_assert(sizeof(GpuClusterLightCell) == 8 && alignof(GpuClusterLightCell) == 4);
    static_assert(sizeof(GpuClusterParams) == 192 && alignof(GpuClusterParams) == 16);

    IX_TEST_CHECK(offsetof(GpuLightData, positionAndRange) == 0U);
    IX_TEST_CHECK(offsetof(GpuLightData, colorAndIntensity) == 16U);
    IX_TEST_CHECK(offsetof(GpuLightData, directionAndOuterCos) == 32U);
    IX_TEST_CHECK(offsetof(GpuLightData, innerConeCos) == 48U);
    IX_TEST_CHECK(offsetof(GpuLightData, type) == 52U);
    IX_TEST_CHECK(offsetof(GpuLightData, flags) == 56U);
    IX_TEST_CHECK(offsetof(GpuLightData, padding) == 60U);

    IX_TEST_CHECK(offsetof(GpuClusterAabb, minPoint) == 0U);
    IX_TEST_CHECK(offsetof(GpuClusterAabb, maxPoint) == 16U);

    IX_TEST_CHECK(offsetof(GpuClusterLightCell, offset) == 0U);
    IX_TEST_CHECK(offsetof(GpuClusterLightCell, count) == 4U);

    IX_TEST_CHECK(offsetof(GpuClusterParams, invProj) == 0U);
    IX_TEST_CHECK(offsetof(GpuClusterParams, view) == 64U);
    IX_TEST_CHECK(offsetof(GpuClusterParams, gridDimX) == 128U);
    IX_TEST_CHECK(offsetof(GpuClusterParams, screenWidth) == 144U);
    IX_TEST_CHECK(offsetof(GpuClusterParams, zNear) == 160U);
    IX_TEST_CHECK(offsetof(GpuClusterParams, debugMode) == 176U);
}

void TestLightSanitizeAndSceneCollection() {
    LightComponent bad{};
    bad.color                 = Vec3{-1.0f, std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::infinity()};
    bad.intensity             = -5.0f;
    bad.range                 = 0.0f;
    bad.innerConeAngleRadians = math::ToRadians(60.0f);
    bad.outerConeAngleRadians = math::ToRadians(20.0f); // outer < inner
    bad.Sanitize();

    IX_TEST_CHECK(bad.color.x == 0.0f);
    IX_TEST_CHECK(bad.color.y == 1.0f);
    IX_TEST_CHECK(bad.color.z == 1.0f);
    IX_TEST_CHECK(bad.intensity == 0.0f);
    IX_TEST_CHECK(bad.range >= 0.01f);
    IX_TEST_CHECK(bad.outerConeAngleRadians > bad.innerConeAngleRadians);
    IX_TEST_CHECK(bad.outerConeAngleRadians <= kHalfPi);

    // Hierarchical Scene collection
    Scene scene;
    const Entity parent = scene.CreateEntity("LightRig");
    auto& parentTr      = scene.GetRegistry().get<TransformComponent>(parent);
    parentTr.local.position = Vec3{10.0f, 2.0f, 0.0f};
    parentTr.local.rotation = glm::angleAxis(kHalfPi, kWorldUp); // Rotate +90 deg around Y: -Z becomes -X
    scene.MarkTransformDirty(parent);

    // Child 1: Spot light inheriting parent's translation & rotation
    const Entity spotEntity = scene.CreateEntity("SpotChild");
    scene.SetParent(spotEntity, parent);
    auto& spotTr            = scene.GetRegistry().get<TransformComponent>(spotEntity);
    spotTr.local.position   = Vec3{0.0f, 0.0f, -2.0f}; // rotated +90Y -> (-2, 0, 0) + (10, 2, 0) = (8, 2, 0)
    scene.MarkTransformDirty(spotEntity);
    LightComponent spotLight{};
    spotLight.type                  = LightType::Spot;
    spotLight.color                 = Vec3{1.0f, 0.5f, 0.25f};
    spotLight.intensity             = 8.0f;
    spotLight.range                 = 15.0f;
    spotLight.innerConeAngleRadians = math::ToRadians(15.0f);
    spotLight.outerConeAngleRadians = math::ToRadians(30.0f);
    spotLight.castShadows           = true;
    scene.GetRegistry().emplace<LightComponent>(spotEntity, spotLight);

    // Child 2: Point light
    const Entity pointEntity = scene.CreateEntity("PointChild");
    scene.SetParent(pointEntity, parent);
    LightComponent pointLight{};
    pointLight.type      = LightType::Point;
    pointLight.intensity = 4.0f;
    pointLight.range     = 6.0f;
    scene.GetRegistry().emplace<LightComponent>(pointEntity, pointLight);

    // Disabled light (must be ignored)
    const Entity disabledEntity = scene.CreateEntity("DisabledPoint");
    LightComponent disabledLight{};
    disabledLight.type      = LightType::Point;
    disabledLight.intensity = 10.0f;
    disabledLight.enabled   = false;
    scene.GetRegistry().emplace<LightComponent>(disabledEntity, disabledLight);

    // Directional light (must populate outPrimaryDirectional, not outLocalLights)
    const Entity sunEntity = scene.CreateEntity("Sun");
    LightComponent sunLight{};
    sunLight.type        = LightType::Directional;
    sunLight.color       = Vec3{1.0f, 0.95f, 0.9f};
    sunLight.intensity   = 3.0f;
    sunLight.castShadows = true;
    scene.GetRegistry().emplace<LightComponent>(sunEntity, sunLight);

    scene.UpdateWorldTransforms();

    std::vector<GpuLightData> localLights;
    GpuLightData primaryDir{};
    const u32 count = CollectSceneLights(scene, localLights, &primaryDir);
    IX_TEST_CHECK(count == 2U);
    IX_TEST_CHECK(localLights.size() == 2U);
    IX_TEST_CHECK(primaryDir.type == static_cast<u32>(LightType::Directional));
    IX_TEST_CHECK(math::ApproxEqual(primaryDir.colorAndIntensity.w, 3.0f, 1e-4f));
    IX_TEST_CHECK((primaryDir.flags & static_cast<u32>(LightFlags::CastShadows)) != 0U);

    bool foundSpot = false;
    for (const GpuLightData& l : localLights) {
        if (l.type == static_cast<u32>(LightType::Spot)) {
            foundSpot = true;
            IX_TEST_CHECK(math::ApproxEqual(Vec3(l.positionAndRange), Vec3{8.0f, 2.0f, 0.0f}, 1e-3f));
            // Parent rotated +90 deg around Y maps kWorldForward (0,0,-1) to (-1,0,0)
            IX_TEST_CHECK(math::ApproxEqual(Vec3(l.directionAndOuterCos), Vec3{-1.0f, 0.0f, 0.0f}, 1e-3f));
            IX_TEST_CHECK(math::ApproxEqual(l.positionAndRange.w, 15.0f, 1e-4f));
            IX_TEST_CHECK((l.flags & static_cast<u32>(LightFlags::CastShadows)) != 0U);
        }
    }
    IX_TEST_CHECK(foundSpot);

    // Verify maxLocalLights cap
    const u32 capped = CollectSceneLights(scene, localLights, nullptr, 1U);
    IX_TEST_CHECK(capped == 1U && localLights.size() == 1U);
}

void TestClusterSliceMath() {
    constexpr u32 kGridZ = 24U;
    constexpr f32 kNear  = 0.1f;
    constexpr f32 kFar   = 100.0f;

    f32 scale = 0.0f;
    f32 bias  = 0.0f;
    ComputeClusterSliceScaleBias(kGridZ, kNear, kFar, scale, bias);
    IX_TEST_CHECK(scale > 0.0f);

    // zNear -> slice 0
    IX_TEST_CHECK(ComputeClusterZSlice(kNear, kGridZ, kNear, scale, bias) == 0U);
    IX_TEST_CHECK(ComputeClusterZSlice(kNear * 0.5f, kGridZ, kNear, scale, bias) == 0U);

    // Geometric midpoint sqrt(zNear * zFar) -> slice gridDimZ / 2
    const f32 geoMid = std::sqrt(kNear * kFar);
    IX_TEST_CHECK(ComputeClusterZSlice(geoMid, kGridZ, kNear, scale, bias) == (kGridZ / 2U));

    // zFar and beyond -> last slice (gridDimZ - 1)
    IX_TEST_CHECK(ComputeClusterZSlice(kFar, kGridZ, kNear, scale, bias) == (kGridZ - 1U));
    IX_TEST_CHECK(ComputeClusterZSlice(kFar * 2.0f, kGridZ, kNear, scale, bias) == (kGridZ - 1U));
}

void TestRenderGraphImrVsTbdrTopologyOnNullRhi() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionLightTests";
    devDesc.enableValidation = false;
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);

    // Minimal valid SPIR-V header accepted by NullRhiDevice::CreateShader
    const std::array<u32, 5> dummySpirv{kSpirvMagicNumber, 0x00010000U, 0U, 1U, 0U};

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;
    const TierPolicy policy = BuildTierPolicy(TierLevel::Tier1, hw);

    ClusteredLightSystem clusterSys;
    IX_TEST_CHECK(clusterSys.Initialize(*device, policy, dummySpirv, dummySpirv));

    ForwardPlusPass forwardPass;
    IX_TEST_CHECK(forwardPass.Initialize(*device, clusterSys, dummySpirv, dummySpirv, dummySpirv));

    const RhiTextureDesc hdrDesc{
        128U, 128U, 1U, RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "HdrOut"
    };
    const RhiTextureHandle hdrPhysical = device->CreateTexture(hdrDesc);
    IX_TEST_CHECK(hdrPhysical.IsValid());

    Camera cam;
    cam.SetPosition(Vec3{0.0f, 0.0f, 4.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetPerspective(math::ToRadians(60.0f), 1.0f, 0.1f, 100.0f);

    const SceneUniformData sceneUbo = BuildSceneUniform(
        cam, Vec3{0.4f, 0.8f, 0.4f}, Vec3{1.0f, 1.0f, 1.0f}, 2.0f, 0.15f);

    RenderGraph graph(*device);

    // 1. IMR mode (enableDepthPrepass = true)
    {
        graph.Reset();
        ClusteredPassHandles clusterHandles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, 0U, cam, 128U, 128U, {}, ForwardPlusDebugMode::Pbr, clusterHandles));
        IX_TEST_CHECK(clusterSys.WasClusterBuildDispatchedLastFrame());

        const RgTextureHandle rgHdr = graph.ImportTexture(
            "HdrColor", hdrPhysical, hdrDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);
        const RgTextureHandle rgDepth = graph.CreateTexture(
            "SceneDepth", RhiTextureDesc{128U, 128U, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});

        IX_TEST_CHECK(forwardPass.AddToRenderGraph(
            graph, 0U, sceneUbo, clusterHandles, rgHdr, rgDepth, {}, true));

        IX_TEST_CHECK(graph.Compile());
        const auto passes = graph.GetCompiledPasses();

        const RgCompiledPassInfo* buildInfo  = FindPassInfo(passes, "ClusterBuild");
        const RgCompiledPassInfo* resetInfo  = FindPassInfo(passes, "ClusterResetCounter");
        const RgCompiledPassInfo* cullInfo   = FindPassInfo(passes, "ClusterLightCull");
        const RgCompiledPassInfo* zPreInfo   = FindPassInfo(passes, "ZPrepass");
        const RgCompiledPassInfo* opaqueInfo = FindPassInfo(passes, "ForwardPlusOpaque");

        IX_TEST_CHECK(buildInfo != nullptr && !buildInfo->culled);
        IX_TEST_CHECK(resetInfo != nullptr && !resetInfo->culled);
        IX_TEST_CHECK(cullInfo != nullptr && !cullInfo->culled);
        IX_TEST_CHECK(zPreInfo != nullptr && !zPreInfo->culled);
        IX_TEST_CHECK(opaqueInfo != nullptr && !opaqueInfo->culled);

        if (zPreInfo != nullptr && opaqueInfo != nullptr) {
            IX_TEST_CHECK(zPreInfo->hasDepthAttachment);
            IX_TEST_CHECK(zPreInfo->depthLoadOp == RhiLoadOp::Clear);
            IX_TEST_CHECK(zPreInfo->depthStoreOp == RhiStoreOp::Store);

            IX_TEST_CHECK(opaqueInfo->hasDepthAttachment);
            IX_TEST_CHECK(opaqueInfo->depthLoadOp == RhiLoadOp::Load);
            IX_TEST_CHECK(opaqueInfo->depthStoreOp == RhiStoreOp::DontCare);
            IX_TEST_CHECK(zPreInfo->executionOrder < opaqueInfo->executionOrder);
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());
    }

    // 2. TBDR mode (enableDepthPrepass = false) on frame 1 (unchanged frustum -> ClusterBuild skipped)
    {
        graph.Reset();
        ClusteredPassHandles clusterHandles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, 1U, cam, 128U, 128U, {}, ForwardPlusDebugMode::Pbr, clusterHandles));
        IX_TEST_CHECK(!clusterSys.WasClusterBuildDispatchedLastFrame());

        const RgTextureHandle rgHdr = graph.ImportTexture(
            "HdrColor", hdrPhysical, hdrDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);
        const RgTextureHandle rgDepth = graph.CreateTexture(
            "SceneDepth", RhiTextureDesc{128U, 128U, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});

        IX_TEST_CHECK(forwardPass.AddToRenderGraph(
            graph, 1U, sceneUbo, clusterHandles, rgHdr, rgDepth, {}, false));

        IX_TEST_CHECK(graph.Compile());
        const auto passes = graph.GetCompiledPasses();

        IX_TEST_CHECK(FindPassInfo(passes, "ClusterBuild") == nullptr);
        IX_TEST_CHECK(FindPassInfo(passes, "ZPrepass") == nullptr);
        const RgCompiledPassInfo* opaqueInfo = FindPassInfo(passes, "ForwardPlusOpaque");
        IX_TEST_CHECK(opaqueInfo != nullptr && !opaqueInfo->culled);
        if (opaqueInfo != nullptr) {
            IX_TEST_CHECK(opaqueInfo->hasDepthAttachment);
            IX_TEST_CHECK(opaqueInfo->depthLoadOp == RhiLoadOp::Clear);
            IX_TEST_CHECK(opaqueInfo->depthStoreOp == RhiStoreOp::DontCare);
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 1U));
        IX_TEST_CHECK(cmd->End());
    }

    graph.Shutdown();
    device->DestroyTexture(hdrPhysical);
    forwardPass.Shutdown();
    clusterSys.Shutdown();

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Light & Clustered Forward+ (CPU / NullRHI) test suite...");

    TestAbiLayoutsAndOffsets();
    TestLightSanitizeAndSceneCollection();
    TestClusterSliceMath();
    TestRenderGraphImrVsTbdrTopologyOnNullRhi();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL LIGHT TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "LIGHT TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
