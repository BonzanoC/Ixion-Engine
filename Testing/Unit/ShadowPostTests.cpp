#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshData.h"
#include "ixion/render/BindlessMaterialRegistry.h"
#include "ixion/render/ClusteredLightSystem.h"
#include "ixion/render/ForwardPlusPass.h"
#include "ixion/render/IblBuilder.h"
#include "ixion/render/PostProcessPass.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/render/ShadowMapPass.h"
#include "ixion/rhi/IRhiDevice.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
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

// Compile-time ABI & std140/std430 offset verification
static_assert(sizeof(GpuShadowData) == 304 && alignof(GpuShadowData) == 16);
static_assert(offsetof(GpuShadowData, lightViewProj) == 0);
static_assert(offsetof(GpuShadowData, cascadeSplits) == 256);
static_assert(offsetof(GpuShadowData, shadowParams) == 272);
static_assert(offsetof(GpuShadowData, cascadeCount) == 288);
static_assert(offsetof(GpuShadowData, enabled) == 292);
static_assert(offsetof(GpuShadowData, debugCascades) == 296);
static_assert(offsetof(GpuShadowData, padding) == 300);

static_assert(sizeof(ShadowDrawPushConstants) == 128 && alignof(ShadowDrawPushConstants) == 16);
static_assert(offsetof(ShadowDrawPushConstants, lightViewProj) == 0);
static_assert(offsetof(ShadowDrawPushConstants, model) == 64);

static_assert(sizeof(GpuPostProcessParams) == 32 && alignof(GpuPostProcessParams) == 16);
static_assert(offsetof(GpuPostProcessParams, exposure) == 0);
static_assert(offsetof(GpuPostProcessParams, bloomIntensity) == 4);
static_assert(offsetof(GpuPostProcessParams, bloomEnabled) == 8);
static_assert(offsetof(GpuPostProcessParams, tonemapOperator) == 12);
static_assert(offsetof(GpuPostProcessParams, bloomThreshold) == 16);
static_assert(offsetof(GpuPostProcessParams, bloomSoftKnee) == 20);
static_assert(offsetof(GpuPostProcessParams, bloomFilterRadius) == 24);
static_assert(offsetof(GpuPostProcessParams, padding) == 28);

bool IsMat4Finite(const Mat4& m) noexcept {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) {
                return false;
            }
        }
    }
    return true;
}

bool HasExecutedPass(const RenderGraph& graph, const char* name) noexcept {
    for (const RgCompiledPassInfo& info : graph.GetCompiledPasses()) {
        if (!info.culled && info.name != nullptr && std::strcmp(info.name, name) == 0) {
            return true;
        }
    }
    return false;
}

const RgCompiledPassInfo* FindCompiledPass(const RenderGraph& graph, const char* name) noexcept {
    for (const RgCompiledPassInfo& info : graph.GetCompiledPasses()) {
        if (info.name != nullptr && std::strcmp(info.name, name) == 0) {
            return &info;
        }
    }
    return nullptr;
}

void CheckNoLeaks(const IRhiDevice& device) {
    const RhiResourceStats s = device.GetResourceStats();
    IX_TEST_CHECK(!s.HasLeaks());
    IX_TEST_CHECK(s.liveBuffers == 0U);
    IX_TEST_CHECK(s.liveTextures == 0U);
    IX_TEST_CHECK(s.liveShaders == 0U);
    IX_TEST_CHECK(s.livePipelines == 0U);
    IX_TEST_CHECK(s.liveSamplers == 0U);
    IX_TEST_CHECK(s.liveDescriptorLayouts == 0U);
    IX_TEST_CHECK(s.liveDescriptorSets == 0U);
    IX_TEST_CHECK(s.liveQueryPools == 0U);
    IX_TEST_CHECK(s.allocatedGpuBytes == 0U);
}

void TestPssmSplits() {
    std::array<f32, kMaxShadowCascades> splitsUni{};
    std::array<f32, kMaxShadowCascades> splitsPssm{};
    std::array<f32, kMaxShadowCascades> splitsLog{};

    ComputeCascadedShadowSplits(0.1f, 500.0f, 120.0f, 4U, 0.0f, splitsUni);
    ComputeCascadedShadowSplits(0.1f, 500.0f, 120.0f, 4U, 0.65f, splitsPssm);
    ComputeCascadedShadowSplits(0.1f, 500.0f, 120.0f, 4U, 1.0f, splitsLog);

    for (const auto& splits : {splitsUni, splitsPssm, splitsLog}) {
        IX_TEST_CHECK(splits[0] > 0.1f);
        IX_TEST_CHECK(splits[0] < splits[1]);
        IX_TEST_CHECK(splits[1] < splits[2]);
        IX_TEST_CHECK(splits[2] < splits[3]);
        IX_TEST_CHECK(std::fabs(splits[3] - 120.0f) < 1e-3f);
    }

    // Intermediate splits under practical PSSM must lie strictly between log and uniform
    for (u32 i = 0U; i < 3U; ++i) {
        IX_TEST_CHECK(splitsLog[i] < splitsPssm[i]);
        IX_TEST_CHECK(splitsPssm[i] < splitsUni[i]);
    }

    // Two cascades clamped by zFar < maxShadowDistance
    std::array<f32, kMaxShadowCascades> splits2{};
    ComputeCascadedShadowSplits(0.2f, 50.0f, 200.0f, 2U, 0.5f, splits2);
    IX_TEST_CHECK(splits2[0] > 0.2f && splits2[0] < splits2[1]);
    IX_TEST_CHECK(std::fabs(splits2[1] - 50.0f) < 1e-3f);
}

void TestBuildCascadedShadowDataAndTexelSnapping() {
    Camera cam;
    cam.SetPosition(Vec3{0.0f, 3.0f, 8.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetPerspective(math::ToRadians(60.0f), 16.0f / 9.0f, 0.1f, 200.0f);

    ShadowSettings settings{};
    settings.maxShadowDistance = 100.0f;
    settings.splitLambda       = 0.65f;
    settings.normalBias        = 0.02f;
    settings.shadowStrength    = 0.9f;
    settings.enabled           = true;
    settings.debugCascades     = true;

    const u32 resolution = 1024U;
    const GpuShadowData data = BuildCascadedShadowData(cam, Vec3{0.4f, 0.8f, 0.35f}, resolution, 4U, settings);
    IX_TEST_CHECK(data.enabled == 1U);
    IX_TEST_CHECK(data.cascadeCount == 4U);
    IX_TEST_CHECK(data.debugCascades == 1U);
    IX_TEST_CHECK(std::fabs(data.shadowParams.x - 0.02f) < 1e-5f);
    IX_TEST_CHECK(std::fabs(data.shadowParams.y - (1.0f / 1024.0f)) < 1e-6f);
    IX_TEST_CHECK(std::fabs(data.shadowParams.z - 0.9f) < 1e-5f);
    IX_TEST_CHECK(std::fabs(data.shadowParams.w - 100.0f) < 1e-3f);

    // Every cascade's sub-frustum center must project strictly inside Vulkan clip volume [-1,1]^2 x [0,1]
    const Vec3 forward = cam.GetForward();
    const Vec3 camPos  = cam.GetPosition();
    f32 prevSplit = cam.GetNearPlane();
    const std::array<f32, 4> splitArr{
        data.cascadeSplits.x, data.cascadeSplits.y, data.cascadeSplits.z, data.cascadeSplits.w
    };
    for (u32 c = 0U; c < 4U; ++c) {
        IX_TEST_CHECK(IsMat4Finite(data.lightViewProj[c]));
        const f32  midDist   = 0.5f * (prevSplit + splitArr[c]);
        const Vec3 midWorld  = camPos + forward * midDist;
        const Vec4 clip      = data.lightViewProj[c] * Vec4(midWorld, 1.0f);
        IX_TEST_CHECK(clip.w > 0.0f);
        const Vec3 ndc = Vec3(clip) / clip.w;
        IX_TEST_CHECK(ndc.x >= -1.0f && ndc.x <= 1.0f);
        IX_TEST_CHECK(ndc.y >= -1.0f && ndc.y <= 1.0f);
        IX_TEST_CHECK(ndc.z >= 0.0f && ndc.z <= 1.0f);
        prevSplit = splitArr[c];
    }

    // Texel snapping check: translating the camera shifts light-space projection origin in exact texel steps
    // (delta in NDC XY must be an integer multiple of 2 / resolution)
    Camera camShifted = cam;
    camShifted.SetPosition(cam.GetPosition() + Vec3{1.37f, 0.21f, -0.83f});
    const GpuShadowData dataShifted = BuildCascadedShadowData(camShifted, Vec3{0.4f, 0.8f, 0.35f}, resolution, 4U, settings);
    const f32 ndcStep = 2.0f / static_cast<f32>(resolution);
    for (u32 c = 0U; c < 4U; ++c) {
        const f32 dxSteps = (dataShifted.lightViewProj[c][3][0] - data.lightViewProj[c][3][0]) / ndcStep;
        const f32 dySteps = (dataShifted.lightViewProj[c][3][1] - data.lightViewProj[c][3][1]) / ndcStep;
        IX_TEST_CHECK(std::fabs(dxSteps - std::round(dxSteps)) < 1e-2f);
        IX_TEST_CHECK(std::fabs(dySteps - std::round(dySteps)) < 1e-2f);
    }

    // Degenerate sunDirection fallback & disabled state
    const GpuShadowData degSun = BuildCascadedShadowData(cam, Vec3{0.0f, 0.0f, 0.0f}, 512U, 2U, settings);
    IX_TEST_CHECK(degSun.enabled == 1U && degSun.cascadeCount == 2U);
    IX_TEST_CHECK(IsMat4Finite(degSun.lightViewProj[0]) && IsMat4Finite(degSun.lightViewProj[1]));

    ShadowSettings disabledSettings = settings;
    disabledSettings.enabled = false;
    const GpuShadowData disabledData = BuildCascadedShadowData(cam, Vec3{0.4f, 0.8f, 0.35f}, 1024U, 4U, disabledSettings);
    IX_TEST_CHECK(disabledData.enabled == 0U && disabledData.cascadeCount == 0U);
}

void TestPostProcessSanitize() {
    PostProcessSettings s{};
    s.exposure          = std::numeric_limits<f32>::quiet_NaN();
    s.bloomThreshold    = -5.0f;
    s.bloomSoftKnee     = 4.0f;
    s.bloomIntensity    = std::numeric_limits<f32>::infinity();
    s.bloomFilterRadius = -2.0f;
    s.Sanitize();

    IX_TEST_CHECK(std::isfinite(s.exposure) && s.exposure > 0.0f);
    IX_TEST_CHECK(s.bloomThreshold >= 0.0f);
    IX_TEST_CHECK(s.bloomSoftKnee >= 0.0f && s.bloomSoftKnee <= 1.0f);
    IX_TEST_CHECK(std::isfinite(s.bloomIntensity) && s.bloomIntensity >= 0.0f);
    IX_TEST_CHECK(std::isfinite(s.bloomFilterRadius) && s.bloomFilterRadius >= 0.0f);
}

void TestNullRhiMultiTierTopologiesAndResize() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionShadowPostTests";
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (device == nullptr) {
        return;
    }

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};

    auto runTier = [&](TierLevel tier, bool isTbdr) {
        HardwareCapabilities hw{};
        hw.gpu.probed         = true;
        hw.gpu.supportsVulkan = true;
        hw.gpu.isTbdr         = isTbdr;
        const TierPolicy policy = BuildTierPolicy(tier, hw);

        ClusteredLightSystem clusterSys;
        IX_TEST_CHECK(clusterSys.Initialize(*device, policy, dummySpirv, dummySpirv));

        BindlessMaterialRegistry materials;
        IX_TEST_CHECK(materials.Initialize(*device, 16U));

        ShadowMapPass shadowPass;
        IX_TEST_CHECK(shadowPass.Initialize(*device, policy, dummySpirv));
        IX_TEST_CHECK(shadowPass.IsActive() == (policy.enableShadows && policy.shadowCascadeCount > 0U));
        IX_TEST_CHECK(shadowPass.GetCascadeCount() == (shadowPass.IsActive() ? policy.shadowCascadeCount : 0U));

        ForwardPlusPass forwardPass;
        IX_TEST_CHECK(forwardPass.Initialize(
            *device, clusterSys, dummySpirv, dummySpirv, dummySpirv,
            RhiFormat::RGBA16_FLOAT, RhiFormat::D32_FLOAT));
        IX_TEST_CHECK(forwardPass.InitializeBindlessIbl(
            materials.GetLayout(), dummySpirv, dummySpirv, shadowPass.GetSetLayout()));

        // Minimal dummy IblResources for NullRHI binding
        const HdrImageData sky = CreateProceduralSkyHdrImage(16U, 8U);
        IblBuildDesc iblDesc{};
        iblDesc.envCubemapSize     = 32U;
        iblDesc.irradianceSize     = 16U;
        iblDesc.prefilterSize      = 32U;
        iblDesc.prefilterMipLevels = 4U;
        iblDesc.brdfLutSize        = 32U;
        IblResources ibl{};
        IX_TEST_CHECK(IblBuilder::BuildFromHdrImage(
            *device, sky, iblDesc, IblShaderBytecode{dummySpirv, dummySpirv, dummySpirv, dummySpirv}, ibl));
        IX_TEST_CHECK(forwardPass.BindIblResources(ibl, 1.0f, true));

        constexpr u32 kW = 320U;
        constexpr u32 kH = 180U;

        PostProcessPass postPass;
        IX_TEST_CHECK(postPass.Initialize(
            *device, RhiFormat::BGRA8_SRGB,
            PostProcessShaderBytecode{dummySpirv, dummySpirv, dummySpirv, dummySpirv},
            kW, kH, policy.enableBloom ? 5U : 0U));

        const RhiTextureDesc outDesc{
            kW, kH, 1U, RhiFormat::BGRA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "TierOut"
        };
        const RhiTextureHandle outTex = device->CreateTexture(outDesc);
        IX_TEST_CHECK(outTex.IsValid());

        Camera cam;
        cam.SetPosition(Vec3{0.0f, 2.0f, 5.0f});
        cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
        cam.SetPerspective(math::ToRadians(60.0f), static_cast<f32>(kW) / static_cast<f32>(kH), 0.1f, 150.0f);

        const SceneUniformData sceneUbo = BuildSceneUniform(
            cam, Vec3{0.4f, 0.8f, 0.4f}, Vec3{1.0f, 0.98f, 0.95f}, 2.0f, 0.1f);

        RenderGraph graph(*device);
        graph.Reset();

        RgTextureHandle rgShadow{};
        ShadowSettings shadowSettings{};
        shadowSettings.enabled = policy.enableShadows;
        IX_TEST_CHECK(shadowPass.AddToRenderGraph(
            graph, 0U, cam, Vec3{0.4f, 0.8f, 0.4f}, shadowSettings, {}, rgShadow));

        ClusteredPassHandles clusterHandles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, 0U, cam, kW, kH, {}, ForwardPlusDebugMode::Pbr, clusterHandles));

        const RgTextureHandle rgHdr = graph.CreateTexture(
            "SceneHdr", RhiTextureDesc{kW, kH, 1U, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::None, "SceneHdr"});
        const RgTextureHandle rgDepth = graph.CreateTexture(
            "SceneDepth", RhiTextureDesc{kW, kH, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});
        const RgTextureHandle rgOut = graph.ImportTexture(
            "SwapOut", outTex, outDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);

        IX_TEST_CHECK(forwardPass.AddBindlessToRenderGraph(
            graph, 0U, sceneUbo, clusterHandles, materials,
            rgHdr, rgDepth, {}, policy.enableDepthPrepass, {}, &shadowPass, rgShadow));

        PostProcessSettings postSettings{};
        postSettings.bloomEnabled = policy.enableBloom;
        IX_TEST_CHECK(postPass.AddToRenderGraph(graph, 0U, rgHdr, rgOut, postSettings));

        IX_TEST_CHECK(graph.Compile());

        if (tier == TierLevel::Tier2) {
            IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade0"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade1"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade2"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade3"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ZPrepass"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ForwardPlusOpaque"));
            IX_TEST_CHECK(HasExecutedPass(graph, "BloomDownsample0"));
            IX_TEST_CHECK(HasExecutedPass(graph, "BloomUpsample0"));
            IX_TEST_CHECK(HasExecutedPass(graph, "TonemapComposite"));
        } else if (tier == TierLevel::Tier1) {
            IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade0"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade1"));
            IX_TEST_CHECK(!HasExecutedPass(graph, "ShadowCascade2"));
            IX_TEST_CHECK(!HasExecutedPass(graph, "ShadowCascade3"));
            IX_TEST_CHECK(!HasExecutedPass(graph, "ZPrepass")); // TBDR disables ZPrepass
            IX_TEST_CHECK(HasExecutedPass(graph, "ForwardPlusOpaque"));
            IX_TEST_CHECK(HasExecutedPass(graph, "BloomDownsample0"));
            IX_TEST_CHECK(HasExecutedPass(graph, "TonemapComposite"));
        } else {
            IX_TEST_CHECK(!HasExecutedPass(graph, "ShadowCascade0"));
            IX_TEST_CHECK(!HasExecutedPass(graph, "ZPrepass"));
            IX_TEST_CHECK(HasExecutedPass(graph, "ForwardPlusOpaque"));
            IX_TEST_CHECK(!HasExecutedPass(graph, "BloomDownsample0"));
            IX_TEST_CHECK(!HasExecutedPass(graph, "BloomUpsample0"));
            IX_TEST_CHECK(HasExecutedPass(graph, "TonemapComposite"));
        }

        // Verify TonemapComposite uses TBDR-optimal LoadOp::DontCare on its color target
        const RgCompiledPassInfo* tonemapInfo = FindCompiledPass(graph, "TonemapComposite");
        IX_TEST_CHECK(tonemapInfo != nullptr && !tonemapInfo->culled);
        if (tonemapInfo != nullptr) {
            IX_TEST_CHECK(tonemapInfo->colorAttachmentCount == 1U);
            IX_TEST_CHECK(tonemapInfo->colorLoadOps[0] == RhiLoadOp::DontCare);
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

        // Teardown in deterministic reverse order
        graph.Shutdown();
        device->DestroyTexture(outTex);
        postPass.Shutdown();
        forwardPass.Shutdown();
        shadowPass.Shutdown();
        clusterSys.Shutdown();
        materials.Shutdown();
        ibl.Destroy(*device);
        CheckNoLeaks(*device);
    };

    runTier(TierLevel::Tier2, false); // IMR workstation: 4 cascades + ZPrepass + Bloom
    runTier(TierLevel::Tier1, true);  // TBDR industrial: 2 cascades + no ZPrepass + Bloom
    runTier(TierLevel::Tier0, true);  // Constrained HMI: 0 cascades + no ZPrepass + no Bloom

    // Verify repeated PostProcessPass::Resize leaves zero resource leaks
    {
        PostProcessPass postPass;
        IX_TEST_CHECK(postPass.Initialize(
            *device, RhiFormat::BGRA8_SRGB,
            PostProcessShaderBytecode{dummySpirv, dummySpirv, dummySpirv, dummySpirv},
            1280U, 720U, 5U));
        IX_TEST_CHECK(postPass.GetActiveBloomMipCount() == 5U);

        IX_TEST_CHECK(postPass.Resize(640U, 360U));
        IX_TEST_CHECK(postPass.GetWidth() == 640U && postPass.GetHeight() == 360U);

        IX_TEST_CHECK(postPass.Resize(800U, 450U));
        IX_TEST_CHECK(postPass.GetWidth() == 800U && postPass.GetHeight() == 450U);

        // Degenerate resize must be rejected safely without corrupting state
        IX_TEST_CHECK(!postPass.Resize(0U, 450U));
        IX_TEST_CHECK(postPass.GetWidth() == 800U && postPass.GetHeight() == 450U);

        postPass.Shutdown();
        CheckNoLeaks(*device);
    }
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion CSM + PostProcess (CPU / NullRHI) test suite...");

    TestPssmSplits();
    TestBuildCascadedShadowDataAndTexelSnapping();
    TestPostProcessSanitize();
    TestNullRhiMultiTierTopologiesAndResize();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL SHADOW & POST-PROCESS UNIT TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "SHADOW & POST-PROCESS UNIT TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
