#include <ixion/core/Capabilities.h>
#include <ixion/core/Log.h>
#include <ixion/core/MathUtils.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshComponent.h>
#include <ixion/engine/MeshData.h>
#include <ixion/engine/MeshOptimizer.h>
#include <ixion/engine/Scene.h>
#include <ixion/engine/ScenePicking.h>
#include <ixion/engine/SceneSerializer.h>
#include <ixion/render/ForwardPlusRenderer.h>
#include <ixion/render/GpuCullingSystem.h>
#include <ixion/render/HiZPyramidPass.h>
#include <ixion/render/IndustrialStressScene.h>
#include <ixion/rhi/IRhiDevice.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace ixion;

int g_failedChecks = 0;

#define IX_TEST_CHECK(cond)                                                                         \
    do {                                                                                            \
        if (!(cond)) {                                                                              \
            IX_LOG_ERROR("GpuCullTests", "Check failed at line %d: %s", __LINE__, #cond);           \
            ++g_failedChecks;                                                                       \
        }                                                                                           \
    } while (false)

// ABI static assertions (always compiled on Windows + ARM64 Headless)
static_assert(sizeof(GpuCullParams) == 416 && alignof(GpuCullParams) == 16 &&
                  std::is_trivially_copyable_v<GpuCullParams>,
              "GpuCullParams ABI mismatch");
static_assert(sizeof(GpuCullInstance) == 160 && alignof(GpuCullInstance) == 16 &&
                  std::is_trivially_copyable_v<GpuCullInstance>,
              "GpuCullInstance ABI mismatch");
static_assert(sizeof(GpuCullMeshInfo) == 80 && alignof(GpuCullMeshInfo) == 16 &&
                  std::is_trivially_copyable_v<GpuCullMeshInfo>,
              "GpuCullMeshInfo ABI mismatch");
static_assert(sizeof(GpuVisibleDrawData) == 16 && alignof(GpuVisibleDrawData) == 16 &&
                  std::is_trivially_copyable_v<GpuVisibleDrawData>,
              "GpuVisibleDrawData ABI mismatch");
static_assert(sizeof(GpuCullStats) == 64 && alignof(GpuCullStats) == 4 &&
                  std::is_trivially_copyable_v<GpuCullStats>,
              "GpuCullStats ABI mismatch");
static_assert(offsetof(GpuCullStats, hiZDisoccludedMeshletCount) == 40,
              "GpuCullStats::hiZDisoccludedMeshletCount must be at offset 40");
static_assert(offsetof(GpuCullStats, phase2DrawCount) == 44,
              "GpuCullStats::phase2DrawCount must be at offset 44");

void TestGpuCullingSystemAndRendererNullRhi() {
    IX_LOG_INFO("GpuCullTests", "Running TestGpuCullingSystemAndRendererNullRhi...");

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionGpuCullNullTests";
    devDesc.enableValidation = false;

    std::unique_ptr<IRhiDevice> device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};

    // 1. Standalone GpuCullingSystem + RenderGraph lifecycle (both indirectCount and fallback modes)
    {
        GpuCullingSystem::Config cullCfg{};
        cullCfg.maxInstances      = 64U;
        cullCfg.maxDrawsPerBucket = 256U;

        GpuCullingSystem cullSys{};
        IX_TEST_CHECK(cullSys.Initialize(*device, dummySpirv, cullCfg));
        IX_TEST_CHECK(cullSys.IsInitialized());
        IX_TEST_CHECK(!cullSys.HasGeometryBindings());

        const RhiBufferHandle meshInfoBuf = device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullMeshInfo), RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly, "NullMeshInfo"
        });
        const RhiBufferHandle meshletBuf = device->CreateBuffer(RhiBufferDesc{
            sizeof(MeshletDescriptor), RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly, "NullMeshlet"
        });
        const RhiBufferHandle firstIdxBuf = device->CreateBuffer(RhiBufferDesc{
            sizeof(u32), RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly, "NullFirstIdx"
        });
        IX_TEST_CHECK(meshInfoBuf.IsValid() && meshletBuf.IsValid() && firstIdxBuf.IsValid());
        IX_TEST_CHECK(cullSys.UpdateGeometryBindings(meshInfoBuf, meshletBuf, firstIdxBuf));
        IX_TEST_CHECK(cullSys.HasGeometryBindings());

        RenderGraph rg(*device);
        std::array<GpuCullInstance, 2> instances{};
        instances[0].flags = GpuCullInstanceFlags::UniformScale;
        instances[1].flags = GpuCullInstanceFlags::DoubleSided | GpuCullInstanceFlags::UniformScale;

        for (u32 f = 0U; f < 2U; ++f) {
            rg.Reset();
            GpuCullParams params{};
            params.flags = GpuCullFlags::EnableFrustumCulling | GpuCullFlags::EnableLodSelection |
                           GpuCullFlags::EnableMeshletCulling | GpuCullFlags::EnableConeCulling;
            GpuCullPassHandles handles{};
            const bool fallback = (f == 1U);
            IX_TEST_CHECK(cullSys.AddToRenderGraph(rg, f, params, instances, fallback, handles));
            IX_TEST_CHECK(handles.IsValid());
            IX_TEST_CHECK(handles.meshTaskIndirectBuffer.IsValid());
            IX_TEST_CHECK(handles.useIndirectCount == !fallback);
            IX_TEST_CHECK(handles.singleSidedIndirectOffset == 0U);
            IX_TEST_CHECK(handles.doubleSidedIndirectOffset ==
                          static_cast<usize>(cullCfg.maxDrawsPerBucket) * sizeof(RhiDrawIndexedIndirectCommand));
            IX_TEST_CHECK(handles.singleSidedCountOffset == 0U);
            IX_TEST_CHECK(handles.doubleSidedCountOffset == 4U);

            IX_TEST_CHECK(rg.Compile());
            IRhiCommandList* cmd = device->BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            IX_TEST_CHECK(rg.Execute(*cmd, f));
            IX_TEST_CHECK(cmd->End());
            IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

            GpuCullStats stats{};
            IX_TEST_CHECK(cullSys.ReadbackStats(f, stats));
        }

        rg.Shutdown();
        cullSys.Shutdown();
        device->DestroyBuffer(firstIdxBuf);
        device->DestroyBuffer(meshletBuf);
        device->DestroyBuffer(meshInfoBuf);

        const RhiResourceStats rs = device->GetResourceStats();
        IX_TEST_CHECK(!rs.HasLeaks());
        IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
    }

    // 2. ForwardPlusRenderer in PrimaryVertexGpuDriven on NullRhiDevice (indirectCount + fallback)
    {
        ForwardPlusShaderBytecode shaders{};
        shaders.clusterBuild              = dummySpirv;
        shaders.clusterCull               = dummySpirv;
        shaders.depthPrepassVert          = dummySpirv;
        shaders.forwardPlusVert           = dummySpirv;
        shaders.forwardPlusFrag           = dummySpirv;
        shaders.forwardPlusBindlessVert   = dummySpirv;
        shaders.forwardPlusBindlessFrag   = dummySpirv;
        shaders.iblBrdfLut                = dummySpirv;
        shaders.iblEquirectToCube         = dummySpirv;
        shaders.iblIrradiance             = dummySpirv;
        shaders.iblPrefilter              = dummySpirv;
        shaders.shadowDepthVert           = dummySpirv;
        shaders.bloomDownsample           = dummySpirv;
        shaders.bloomUpsample             = dummySpirv;
        shaders.tonemapVert               = dummySpirv;
        shaders.tonemapFrag               = dummySpirv;
        shaders.gpuCullMeshletsComp       = dummySpirv;
        shaders.forwardPlusGpuDrivenVert  = dummySpirv;
        shaders.depthPrepassGpuDrivenVert = dummySpirv;
        IX_TEST_CHECK(shaders.IsValid());
        IX_TEST_CHECK(shaders.HasGpuDrivenShaders());
        IX_TEST_CHECK(std::strcmp(ToString(GeometryPipelinePath::PrimaryVertexGpuDriven),
                                  "PrimaryVertexGpuDriven") == 0);

        HardwareCapabilities hw{};
        hw.gpu.probed         = true;
        hw.gpu.supportsVulkan = true;

        ForwardPlusRendererConfig cfg{};
        cfg.width                      = 640U;
        cfg.height                     = 360U;
        cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
        cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
        cfg.bloomMipCount              = 3U;
        cfg.iblDesc.envCubemapSize     = 32U;
        cfg.iblDesc.irradianceSize     = 16U;
        cfg.iblDesc.prefilterSize      = 32U;
        cfg.iblDesc.prefilterMipLevels = 4U;
        cfg.iblDesc.brdfLutSize        = 32U;
        cfg.enableGpuTimestamps        = true;

        ForwardPlusRenderer renderer{};
        IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));
        IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());

        const MeshData sphere = CreateUvSphereMesh(16U, 32U, 0.5f);
        const u32      meshId = renderer.RegisterMesh(sphere);
        IX_TEST_CHECK(meshId > 0U);

        Scene scene{};
        const Entity ent = scene.CreateEntity("GpuDrivenNullSphere");
        scene.GetRegistry().emplace<MeshComponent>(ent, MeshComponent{meshId, 0U, sphere.localBounds, true});
        scene.UpdateWorldTransforms();

        Camera cam{};
        cam.SetPosition(Vec3{0.0f, 0.0f, 3.0f});
        cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
        cam.SetPerspective(math::ToRadians(60.0f), 640.0f / 360.0f, 0.1f, 300.0f);

        const RhiTextureDesc targetDesc{
            640U, 360U, 1U, RhiFormat::RGBA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "NullGpuDrivenTarget"
        };
        const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
        IX_TEST_CHECK(targetTex.IsValid());

        auto runFrame = [&](u32 frameIdx, bool forceFallback) {
            ForwardPlusFrameConfig fc{};
            fc.geometryPath          = GeometryPipelinePath::PrimaryVertexGpuDriven;
            fc.forceIndirectFallback = forceFallback;
            fc.enableDepthPrepass    = true;
            fc.enableMeshletCulling  = true;

            IRhiCommandList* cmd = device->BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            IX_TEST_CHECK(renderer.RenderToTexture(
                *cmd, frameIdx, targetTex, targetDesc,
                RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
                scene, cam, fc));
            IX_TEST_CHECK(cmd->End());
            IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

            ForwardPlusFrameMetrics metrics{};
            IX_TEST_CHECK(renderer.CollectFrameMetrics(frameIdx, metrics));
            IX_TEST_CHECK(metrics.gpuDrivenPathActive);
            IX_TEST_CHECK(!metrics.meshShaderPathActive);
            IX_TEST_CHECK(metrics.submittedIndirectDraws == 2U);
            IX_TEST_CHECK(metrics.submittedMeshes == 1U);
        };

        runFrame(0U, false);
        runFrame(1U, true);

        GpuCullStats latestStats{};
        IX_TEST_CHECK(renderer.ReadbackLatestGpuCullStats(latestStats));

        device->DestroyTexture(targetTex);
        renderer.Shutdown();

        const RhiResourceStats rs = device->GetResourceStats();
        IX_TEST_CHECK(!rs.HasLeaks());
        IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
    }
}

void TestHiZPyramidAndTwoPhaseNullRhi() {
    IX_LOG_INFO("GpuCullTests", "Running TestHiZPyramidAndTwoPhaseNullRhi...");

    // 1. Deterministic mip count helper checks
    IX_TEST_CHECK(ComputeHiZMipCount(1U, 1U) == 1U);
    IX_TEST_CHECK(ComputeHiZMipCount(2U, 2U) == 2U);
    IX_TEST_CHECK(ComputeHiZMipCount(3U, 2U) == 2U);
    IX_TEST_CHECK(ComputeHiZMipCount(135U, 77U) == 8U);
    IX_TEST_CHECK(ComputeHiZMipCount(1280U, 720U) == 11U);
    IX_TEST_CHECK(ComputeHiZMipCount(8192U, 8192U) == kMaxHiZMipLevels);
    IX_TEST_CHECK(ComputeHiZMipCount(16384U, 16384U) == kMaxHiZMipLevels);

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionHiZNullTests";
    devDesc.enableValidation = false;

    std::unique_ptr<IRhiDevice> device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};

    // 2. Standalone HiZPyramidPass Initialize / AddBuildToRenderGraph / Resize / InvalidateHistory / Shutdown
    {
        HiZPyramidPass hiZPass{};
        IX_TEST_CHECK(hiZPass.Initialize(*device, dummySpirv, 135U, 77U));
        IX_TEST_CHECK(hiZPass.IsInitialized());
        IX_TEST_CHECK(hiZPass.GetWidth() == 135U);
        IX_TEST_CHECK(hiZPass.GetHeight() == 77U);
        IX_TEST_CHECK(hiZPass.GetMipCount() == 8U);
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(0U));
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(1U));
        IX_TEST_CHECK(hiZPass.GetPyramidTexture(0U).IsValid());
        IX_TEST_CHECK(hiZPass.GetPyramidTexture(1U).IsValid());
        IX_TEST_CHECK(hiZPass.GetFallbackTexture().IsValid());
        IX_TEST_CHECK(hiZPass.GetSampler().IsValid());

        RenderGraph rg(*device);
        rg.Reset();
        const RgTextureHandle depthRg = rg.CreateTexture(
            "NullDepth", RhiTextureDesc{135U, 77U, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "NullDepth"});
        IX_TEST_CHECK(rg.AddPass(
            "NullZPrepass",
            RgPassType::Graphics,
            [&](RgPassBuilder& b) {
                b.WriteTexture(depthRg, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            },
            [](const RgPassContext&) {}));

        RgTextureHandle hiZRg{};
        IX_TEST_CHECK(hiZPass.AddBuildToRenderGraph(rg, 0U, depthRg, hiZRg));
        IX_TEST_CHECK(hiZRg.IsValid());
        IX_TEST_CHECK(hiZPass.IsPyramidValid(0U));
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(1U));

        IX_TEST_CHECK(rg.Compile());
        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(rg.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

        // Resize no-op preserves validity; actual resize resets validity and updates mip count
        IX_TEST_CHECK(hiZPass.Resize(135U, 77U));
        IX_TEST_CHECK(hiZPass.IsPyramidValid(0U));
        IX_TEST_CHECK(hiZPass.Resize(320U, 180U));
        IX_TEST_CHECK(hiZPass.GetWidth() == 320U);
        IX_TEST_CHECK(hiZPass.GetHeight() == 180U);
        IX_TEST_CHECK(hiZPass.GetMipCount() == 9U);
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(0U));
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(1U));

        hiZPass.InvalidateHistory();
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(0U));
        IX_TEST_CHECK(!hiZPass.IsPyramidValid(1U));

        rg.Shutdown();
        hiZPass.Shutdown();
        IX_TEST_CHECK(!hiZPass.IsInitialized());

        const RhiResourceStats rs = device->GetResourceStats();
        IX_TEST_CHECK(!rs.HasLeaks());
        IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
    }

    // 3. ForwardPlusRenderer with PrimaryVertexGpuDriven + Hi-Z + Two-Phase + Freeze Culling Camera on NullRHI
    {
        ForwardPlusShaderBytecode shaders{};
        shaders.clusterBuild              = dummySpirv;
        shaders.clusterCull               = dummySpirv;
        shaders.depthPrepassVert          = dummySpirv;
        shaders.forwardPlusVert           = dummySpirv;
        shaders.forwardPlusFrag           = dummySpirv;
        shaders.forwardPlusBindlessVert   = dummySpirv;
        shaders.forwardPlusBindlessFrag   = dummySpirv;
        shaders.iblBrdfLut                = dummySpirv;
        shaders.iblEquirectToCube         = dummySpirv;
        shaders.iblIrradiance             = dummySpirv;
        shaders.iblPrefilter              = dummySpirv;
        shaders.shadowDepthVert           = dummySpirv;
        shaders.bloomDownsample           = dummySpirv;
        shaders.bloomUpsample             = dummySpirv;
        shaders.tonemapVert               = dummySpirv;
        shaders.tonemapFrag               = dummySpirv;
        shaders.gpuCullMeshletsComp       = dummySpirv;
        shaders.forwardPlusGpuDrivenVert  = dummySpirv;
        shaders.depthPrepassGpuDrivenVert = dummySpirv;
        shaders.hiZDownsampleComp         = dummySpirv;
        IX_TEST_CHECK(shaders.HasHiZShader());

        HardwareCapabilities hw{};
        hw.gpu.probed         = true;
        hw.gpu.supportsVulkan = true;

        ForwardPlusRendererConfig cfg{};
        cfg.width                      = 320U;
        cfg.height                     = 180U;
        cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
        cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
        cfg.tierPolicy.enableBloom     = false;
        cfg.bloomMipCount              = 0U;
        cfg.iblDesc.envCubemapSize     = 32U;
        cfg.iblDesc.irradianceSize     = 16U;
        cfg.iblDesc.prefilterSize      = 32U;
        cfg.iblDesc.prefilterMipLevels = 4U;
        cfg.iblDesc.brdfLutSize        = 32U;
        cfg.enableGpuTimestamps        = false;

        ForwardPlusRenderer renderer{};
        IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));
        IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());
        IX_TEST_CHECK(renderer.SupportsHiZCulling());

        const MeshData sphere = CreateUvSphereMesh(16U, 32U, 0.5f);
        const u32      meshId = renderer.RegisterMesh(sphere);
        IX_TEST_CHECK(meshId > 0U);

        Scene scene{};
        const Entity ent = scene.CreateEntity("NullHiZSphere");
        scene.GetRegistry().emplace<MeshComponent>(ent, MeshComponent{meshId, 0U, sphere.localBounds, true});
        scene.UpdateWorldTransforms();

        Camera cam{};
        cam.SetPosition(Vec3{0.0f, 0.0f, 3.0f});
        cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
        cam.SetPerspective(math::ToRadians(60.0f), 320.0f / 180.0f, 0.1f, 300.0f);

        const RhiTextureDesc targetDesc{
            320U, 180U, 1U, RhiFormat::RGBA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "NullHiZTarget"
        };
        const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
        IX_TEST_CHECK(targetTex.IsValid());

        auto runFrame = [&](u32 frameIdx, bool prepass, bool enableHiZ, bool twoPhase, bool freeze,
                            ForwardPlusFrameMetrics& outM) {
            ForwardPlusFrameConfig fc{};
            fc.geometryPath           = GeometryPipelinePath::PrimaryVertexGpuDriven;
            fc.enableDepthPrepass     = prepass;
            fc.enableMeshletCulling   = true;
            fc.enableHiZCulling       = enableHiZ;
            fc.enableTwoPhaseHiZ      = twoPhase;
            fc.freezeCullingCamera    = freeze;
            fc.postProcess.bloomEnabled = false;

            IRhiCommandList* cmd = device->BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            IX_TEST_CHECK(renderer.RenderToTexture(
                *cmd, frameIdx, targetTex, targetDesc,
                RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
                scene, cam, fc));
            IX_TEST_CHECK(cmd->End());
            IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));
            IX_TEST_CHECK(renderer.CollectFrameMetrics(frameIdx, outM));
        };

        ForwardPlusFrameMetrics m0{}, m1{}, m2{}, m3{}, m4{};
        // Frame 0 (IMR): builds Hi-Z[0], no prevHiZ yet -> Phase 1 only
        runFrame(0U, true, true, true, false, m0);
        IX_TEST_CHECK(m0.gpuDrivenPathActive && m0.hiZCullingActive && !m0.hiZTwoPhaseActive && !m0.cullingCameraFrozen);
        IX_TEST_CHECK(m0.submittedIndirectDraws == 2U);

        // Frame 1 (IMR): prevHiZ[0] valid -> Two-Phase active
        runFrame(1U, true, true, true, false, m1);
        IX_TEST_CHECK(m1.gpuDrivenPathActive && m1.hiZCullingActive && m1.hiZTwoPhaseActive && !m1.cullingCameraFrozen);
        IX_TEST_CHECK(m1.submittedIndirectDraws == 4U);

        // Frame 2 (IMR): freezeCullingCamera = true -> frozen, Phase 2 skipped to preserve frozen Hi-Z
        runFrame(2U, true, true, true, true, m2);
        IX_TEST_CHECK(m2.hiZCullingActive && !m2.hiZTwoPhaseActive && m2.cullingCameraFrozen);

        // Frame 3 (TBDR): unfreeze -> history invalidated, rebuilds Hi-Z[1]
        runFrame(3U, false, true, true, false, m3);
        IX_TEST_CHECK(m3.hiZCullingActive && !m3.hiZTwoPhaseActive && !m3.cullingCameraFrozen);

        // Frame 4 (TBDR): prevHiZ[1] valid -> Two-Phase active in TBDR mode
        runFrame(4U, false, true, true, false, m4);
        IX_TEST_CHECK(m4.hiZCullingActive && m4.hiZTwoPhaseActive && !m4.cullingCameraFrozen);
        IX_TEST_CHECK(m4.submittedIndirectDraws == 4U);

        device->DestroyTexture(targetTex);
        renderer.Shutdown();

        const RhiResourceStats rs = device->GetResourceStats();
        IX_TEST_CHECK(!rs.HasLeaks());
        IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
    }
}

void TestIndustrialStressSceneIxSceneRoundtripNullRhi() {
    IX_LOG_INFO("GpuCullTests", "Running TestIndustrialStressSceneIxSceneRoundtripNullRhi...");

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionStressIxSceneRoundtripTests";
    devDesc.enableValidation = false;

    std::unique_ptr<IRhiDevice> device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};
    ForwardPlusShaderBytecode shaders{};
    shaders.clusterBuild              = dummySpirv;
    shaders.clusterCull               = dummySpirv;
    shaders.depthPrepassVert          = dummySpirv;
    shaders.forwardPlusVert           = dummySpirv;
    shaders.forwardPlusFrag           = dummySpirv;
    shaders.forwardPlusBindlessVert   = dummySpirv;
    shaders.forwardPlusBindlessFrag   = dummySpirv;
    shaders.iblBrdfLut                = dummySpirv;
    shaders.iblEquirectToCube         = dummySpirv;
    shaders.iblIrradiance             = dummySpirv;
    shaders.iblPrefilter              = dummySpirv;
    shaders.shadowDepthVert           = dummySpirv;
    shaders.bloomDownsample           = dummySpirv;
    shaders.bloomUpsample             = dummySpirv;
    shaders.tonemapVert               = dummySpirv;
    shaders.tonemapFrag               = dummySpirv;

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = 256U;
    cfg.height                     = 144U;
    cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier1, hw);
    cfg.bloomMipCount              = 0U;
    cfg.iblDesc.envCubemapSize     = 32U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 32U;
    cfg.enableGpuTimestamps        = false;

    ForwardPlusRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));

    // Register canonical built-in primitives matching EditorApp & IxionRuntime: ID 1=sphere, 2=cube, 3=plane
    const u32 sphereId = renderer.RegisterMesh(CreateUvSphereMesh(24U, 48U, 0.5f));
    const u32 cubeId   = renderer.RegisterMesh(CreateUnitCubeMesh());
    const u32 planeId  = renderer.RegisterMesh(CreatePlaneMesh(24.0f, 24.0f, 8.0f));
    IX_TEST_CHECK(sphereId == 1U && cubeId == 2U && planeId == 3U);

    Scene                     scene{};
    IndustrialStressSceneDesc desc{};
    desc.gridX                     = 4U;
    desc.gridZ                     = 4U;
    desc.levelsY                   = 1U;
    desc.occluderWallCount         = 4U;
    desc.dynamicPointLights        = 4U;
    desc.includeFloorAndBeacons    = true;
    desc.existingSphereMeshAssetId = sphereId;
    desc.existingCubeMeshAssetId   = cubeId;

    IndustrialStressSceneSummary summary{};
    IX_TEST_CHECK(BuildIndustrialStressScene(scene, renderer, desc, &summary));
    IX_TEST_CHECK(renderer.GetMeshCount() == 3U); // Reused canonical IDs, zero duplicates
    IX_TEST_CHECK(summary.sphereMeshAssetId == 1U);
    IX_TEST_CHECK(summary.cubeMeshAssetId == 2U);
    IX_TEST_CHECK(summary.registeredMaterialIds.size() == 12U);

    SceneSerializationMetadata meta{};
    meta.proceduralPreset = "industrial_stress_2048";
    meta.meshPrimitiveKinds.emplace_back(sphereId, "sphere");
    meta.meshPrimitiveKinds.emplace_back(cubeId, "cube");
    meta.meshPrimitiveKinds.emplace_back(planeId, "plane");
    for (u32 id = 1U; id < renderer.GetMaterialCount(); ++id) {
        if (const MaterialData* m = renderer.GetMaterialData(id)) {
            SerializedMaterialEntry entry{};
            entry.materialAssetId   = id;
            entry.name              = m->name;
            entry.baseColorFactor   = m->baseColorFactor;
            entry.metallicFactor    = m->metallicFactor;
            entry.roughnessFactor   = m->roughnessFactor;
            entry.emissiveFactor    = m->emissiveFactor;
            entry.occlusionStrength = m->occlusionStrength;
            entry.alphaMode         = m->alphaMode;
            entry.alphaCutoff       = m->alphaCutoff;
            entry.doubleSided       = m->doubleSided;
            entry.proceduralTexture = "none";
            meta.materials.push_back(std::move(entry));
        }
    }

    std::string ixSceneText{};
    std::string serErr{};
    IX_TEST_CHECK(SerializeSceneToString(scene, ixSceneText, &meta, &serErr));
    IX_TEST_CHECK(!ixSceneText.empty());

    Scene                      loadedScene{};
    SceneSerializationMetadata loadedMeta{};
    std::string                loadErr{};
    IX_TEST_CHECK(DeserializeSceneFromString(ixSceneText, loadedScene, &loadedMeta, &loadErr));
    IX_TEST_CHECK(loadedMeta.materials.size() == 12U);

    u32 emissiveMatCount = 0U;
    for (const SerializedMaterialEntry& entry : loadedMeta.materials) {
        if (entry.emissiveFactor.x > 1.0f || entry.emissiveFactor.y > 1.0f || entry.emissiveFactor.z > 1.0f) {
            ++emissiveMatCount;
        }
    }
    IX_TEST_CHECK(emissiveMatCount == 2U);

    u32  loadedMeshEntities = 0U;
    bool allCanonicalMeshId = true;
    const auto meshView = loadedScene.GetRegistry().view<const MeshComponent>();
    for (const Entity e : meshView) {
        const auto& mc = meshView.get<const MeshComponent>(e);
        ++loadedMeshEntities;
        if (mc.meshAssetId != 1U && mc.meshAssetId != 2U) {
            allCanonicalMeshId = false;
        }
    }
    IX_TEST_CHECK(loadedMeshEntities == summary.totalMeshEntities);
    IX_TEST_CHECK(allCanonicalMeshId);

    loadedScene.UpdateWorldTransforms();
    Camera resolvedCam{};
    IX_TEST_CHECK(ResolvePrimarySceneCamera(loadedScene, 16.0f / 9.0f, resolvedCam));

    renderer.Shutdown();
    const RhiResourceStats rs = device->GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

#if defined(IXION_GPU_CULL_HAS_VULKAN)

struct UploadedTestGeometry {
    OptimizedMeshData optMesh{};
    RhiBufferHandle   meshInfoBuf{};
    RhiBufferHandle   meshletBuf{};
    RhiBufferHandle   firstIdxBuf{};
    u32               totalGlobalIndices = 0U;

    void Destroy(IRhiDevice& device) noexcept {
        if (firstIdxBuf.IsValid()) { device.DestroyBuffer(firstIdxBuf); firstIdxBuf = {}; }
        if (meshletBuf.IsValid())  { device.DestroyBuffer(meshletBuf);  meshletBuf  = {}; }
        if (meshInfoBuf.IsValid()) { device.DestroyBuffer(meshInfoBuf); meshInfoBuf = {}; }
    }
};

bool BuildAndUploadSphereGeometry(IRhiDevice& device, UploadedTestGeometry& outGeom) {
    const MeshData sphere = CreateUvSphereMesh(24U, 48U, 0.5f);
    MeshOptimizeOptions opts{};
    if (!BuildOptimizedMesh(sphere, outGeom.optMesh, opts)) {
        return false;
    }

    std::vector<u32> firstIndices{};
    firstIndices.reserve(outGeom.optMesh.meshlets.size());
    u32 cursor = 0U;
    for (const MeshletDescriptor& desc : outGeom.optMesh.meshlets) {
        firstIndices.push_back(cursor);
        cursor += desc.triangleCount * 3U;
    }
    outGeom.totalGlobalIndices = cursor;

    GpuCullMeshInfo info{};
    info.globalVertexOffset  = 0U;
    info.lodCount            = std::min<u32>(static_cast<u32>(outGeom.optMesh.lods.size()), kMaxMeshLodLevels);
    info.localBoundingSphere = outGeom.optMesh.boundingSphere;
    for (u32 l = 0U; l < info.lodCount; ++l) {
        info.lodMeshletOffset[l] = outGeom.optMesh.lods[l].meshletOffset;
        info.lodMeshletCount[l]  = outGeom.optMesh.lods[l].meshletCount;
        info.lodScreenError[l]   = outGeom.optMesh.lods[l].screenError;
    }

    const usize infoBytes = sizeof(GpuCullMeshInfo);
    const usize mBytes    = outGeom.optMesh.meshlets.size() * sizeof(MeshletDescriptor);
    const usize fiBytes   = firstIndices.size() * sizeof(u32);

    outGeom.meshInfoBuf = device.CreateBuffer(RhiBufferDesc{
        infoBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "TestMeshInfo"
    });
    outGeom.meshletBuf = device.CreateBuffer(RhiBufferDesc{
        mBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "TestMeshlets"
    });
    outGeom.firstIdxBuf = device.CreateBuffer(RhiBufferDesc{
        fiBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "TestFirstIndices"
    });

    if (!outGeom.meshInfoBuf.IsValid() || !outGeom.meshletBuf.IsValid() || !outGeom.firstIdxBuf.IsValid()) {
        outGeom.Destroy(device);
        return false;
    }

    if (!device.UploadBufferData(outGeom.meshInfoBuf, &info, infoBytes, 0U) ||
        !device.UploadBufferData(outGeom.meshletBuf, outGeom.optMesh.meshlets.data(), mBytes, 0U) ||
        !device.UploadBufferData(outGeom.firstIdxBuf, firstIndices.data(), fiBytes, 0U)) {
        outGeom.Destroy(device);
        return false;
    }

    return true;
}

GpuCullParams BuildCullParamsFromCamera(const Camera& cam,
                                        f32 viewportH,
                                        f32 maxPixelError,
                                        f32 hysteresis,
                                        u32 instanceCount,
                                        u32 maxDrawsPerBucket,
                                        i32 forcedLod,
                                        u32 flags) {
    const Frustum frustum = cam.ComputeFrustum();
    GpuCullParams params{};
    for (u32 p = 0U; p < 6U; ++p) {
        params.frustumPlanes[p] = Vec4{
            frustum.planes[p].normal.x,
            frustum.planes[p].normal.y,
            frustum.planes[p].normal.z,
            frustum.planes[p].distance
        };
    }
    const Vec3 camPos       = cam.GetPosition();
    params.cameraPosAndNear = Vec4{camPos.x, camPos.y, camPos.z, cam.GetNearPlane()};
    const f32 tanHalfFov    = std::tan(cam.GetFovYRadians() * 0.5f);
    params.lodParams        = Vec4{viewportH, 1.0f / (2.0f * tanHalfFov), maxPixelError, hysteresis};
    params.instanceCount     = instanceCount;
    params.maxDrawsPerBucket = maxDrawsPerBucket;
    params.forcedLod         = forcedLod;
    params.flags             = flags;
    return params;
}

void TestGpuCullDeterministicComputeVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestGpuCullDeterministicComputeVulkan...");

    UploadedTestGeometry geom{};
    IX_TEST_CHECK(BuildAndUploadSphereGeometry(device, geom));
    IX_TEST_CHECK(geom.optMesh.lods.size() == 4U);
    if (geom.optMesh.lods.size() < 4U) {
        geom.Destroy(device);
        return;
    }

    GpuCullingSystem::Config cullCfg{};
    cullCfg.maxInstances      = 512U;
    cullCfg.maxDrawsPerBucket = 8192U;

    GpuCullingSystem cullSys{};
    IX_TEST_CHECK(cullSys.Initialize(device, shaders.gpuCullMeshletsComp, cullCfg));
    IX_TEST_CHECK(cullSys.UpdateGeometryBindings(geom.meshInfoBuf, geom.meshletBuf, geom.firstIdxBuf));

    constexpr f32 kViewportH     = 720.0f;
    constexpr f32 kMaxPixelError = 1.5f;
    constexpr f32 kHysteresis    = 0.15f;
    constexpr f32 kFovY          = math::ToRadians(60.0f);

    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, -1.0f});
    cam.SetPerspective(kFovY, 16.0f / 9.0f, 0.1f, 500.0f);

    // Find deterministic camera distances that trigger each of LOD 0, 1, 2, 3
    const f32 sphereRadius = geom.optMesh.boundingSphere.w;
    std::array<f32, 4> lodZDistances{2.5f, 10.0f, 35.0f, 140.0f};
    for (u32 targetLod = 0U; targetLod < 4U; ++targetLod) {
        bool found = false;
        for (f32 z = 1.2f; z <= 420.0f; z *= 1.12f) {
            const f32 surfaceDist = std::max(z - sphereRadius, 0.05f);
            const u32 selected = SelectMeshLodByProjectedError(
                geom.optMesh, surfaceDist, 1.0f, kFovY, kViewportH, kMaxPixelError, 0U, kHysteresis);
            if (selected == targetLod) {
                lodZDistances[targetLod] = z;
                found = true;
                break;
            }
        }
        IX_TEST_CHECK(found);
    }

    // Build 256 instances: 128 in frustum (32 per LOD 0..3) + 128 behind camera (+Z)
    std::vector<GpuCullInstance> instances{};
    instances.reserve(256U);

    const Vec3 localCenter{geom.optMesh.boundingSphere.x, geom.optMesh.boundingSphere.y, geom.optMesh.boundingSphere.z};
    for (u32 targetLod = 0U; targetLod < 4U; ++targetLod) {
        const f32 zDist = lodZDistances[targetLod];
        // Keep tiny lateral offset well inside the 60-deg frustum cone at zDist
        const f32 maxLat = std::min(zDist * 0.25f, 2.0f);
        for (u32 i = 0U; i < 32U; ++i) {
            const f32 x = (static_cast<f32>(i % 8U) - 3.5f) * (maxLat * 0.2f);
            const f32 y = (static_cast<f32>(i / 8U) - 1.5f) * (maxLat * 0.2f);
            const Vec3 pos{x, y, -zDist};

            Mat4 model(1.0f);
            model[3] = Vec4{pos.x, pos.y, pos.z, 1.0f};
            const Vec3 worldCenter = Vec3(model * Vec4(localCenter, 1.0f));

            GpuCullInstance inst{};
            inst.model             = model;
            inst.normalMatrix      = Mat4(1.0f);
            inst.worldBoundsSphere = Vec4{worldCenter.x, worldCenter.y, worldCenter.z, sphereRadius};
            inst.meshIndex         = 0U;
            inst.materialId        = 0U;
            inst.flags             = GpuCullInstanceFlags::UniformScale;
            inst.prevLod           = 0xFFFFFFFFU;
            instances.push_back(inst);
        }
    }

    for (u32 i = 0U; i < 128U; ++i) {
        const Vec3 pos{static_cast<f32>(i % 16U) - 7.5f, 0.0f, 15.0f + static_cast<f32>(i / 16U) * 4.0f};
        Mat4 model(1.0f);
        model[3] = Vec4{pos.x, pos.y, pos.z, 1.0f};
        const Vec3 worldCenter = Vec3(model * Vec4(localCenter, 1.0f));

        GpuCullInstance inst{};
        inst.model             = model;
        inst.normalMatrix      = Mat4(1.0f);
        inst.worldBoundsSphere = Vec4{worldCenter.x, worldCenter.y, worldCenter.z, sphereRadius};
        inst.meshIndex         = 0U;
        inst.materialId        = 0U;
        inst.flags             = GpuCullInstanceFlags::UniformScale;
        inst.prevLod           = 0xFFFFFFFFU;
        instances.push_back(inst);
    }

    IX_TEST_CHECK(instances.size() == 256U);

    const usize cmdReadbackBytes = static_cast<usize>(cullCfg.maxDrawsPerBucket) * sizeof(RhiDrawIndexedIndirectCommand);
    const RhiBufferHandle cmdReadbackBuf = device.CreateBuffer(RhiBufferDesc{
        cmdReadbackBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "TestCmdReadback"
    });
    IX_TEST_CHECK(cmdReadbackBuf.IsValid());

    const GpuCullParams params = BuildCullParamsFromCamera(
        cam,
        kViewportH,
        kMaxPixelError,
        kHysteresis,
        static_cast<u32>(instances.size()),
        cullCfg.maxDrawsPerBucket,
        -1,
        GpuCullFlags::EnableFrustumCulling | GpuCullFlags::EnableLodSelection |
            GpuCullFlags::EnableMeshletCulling | GpuCullFlags::EnableConeCulling);

    RenderGraph rg(device);
    rg.Reset();
    GpuCullPassHandles handles{};
    IX_TEST_CHECK(cullSys.AddToRenderGraph(rg, 0U, params, instances, false, handles));
    IX_TEST_CHECK(handles.IsValid());
    IX_TEST_CHECK(handles.useIndirectCount);

    const RgBufferHandle cmdReadbackRg = rg.ImportBuffer(
        "TestCmdReadback",
        cmdReadbackBuf,
        RhiBufferDesc{cmdReadbackBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "TestCmdReadback"});

    struct CopyCmdsData {
        RgBufferHandle src;
        RgBufferHandle dst;
        usize          bytes;
    };
    IX_TEST_CHECK(rg.AddPass<CopyCmdsData>(
        "CopyIndirectForReadback",
        RgPassType::Transfer,
        [&](RgPassBuilder& b, CopyCmdsData& d) {
            d.src   = handles.indirectCommandBuffer;
            d.dst   = cmdReadbackRg;
            d.bytes = cmdReadbackBytes;
            b.ReadBuffer(handles.indirectCommandBuffer, RgBufferUsage::TransferRead);
            b.WriteBuffer(cmdReadbackRg, RgBufferUsage::TransferWrite);
            b.SetSideEffect(true);
        },
        [](const CopyCmdsData& d, const RgPassContext& ctx) {
            ctx.GetCommandList().CopyBuffer(ctx.GetBuffer(d.src), 0U, ctx.GetBuffer(d.dst), 0U, d.bytes);
        }));

    IX_TEST_CHECK(rg.Compile());
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(rg.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
    device.WaitIdle();

    GpuCullStats stats{};
    IX_TEST_CHECK(cullSys.ReadbackStats(0U, stats));
    IX_LOG_INFO("GpuCullTests",
                "Deterministic Compute: visibleInst=%u culledInst=%u lods=[%u,%u,%u,%u] "
                "candMeshlets=%u visMeshlets=%u frustumMeshlets=%u coneMeshlets=%u single=%u double=%u overflow=%u",
                stats.visibleInstanceCount,
                stats.frustumCulledInstanceCount,
                stats.lodInstanceCounts[0], stats.lodInstanceCounts[1],
                stats.lodInstanceCounts[2], stats.lodInstanceCounts[3],
                stats.totalCandidateMeshlets,
                stats.visibleMeshletCount,
                stats.frustumCulledMeshletCount,
                stats.coneCulledMeshletCount,
                stats.singleSidedDrawCount,
                stats.doubleSidedDrawCount,
                stats.overflowedDrawCount);

    IX_TEST_CHECK(stats.visibleInstanceCount == 128U);
    IX_TEST_CHECK(stats.frustumCulledInstanceCount == 128U);
    IX_TEST_CHECK(stats.lodInstanceCounts[0] > 0U);
    IX_TEST_CHECK(stats.lodInstanceCounts[1] > 0U);
    IX_TEST_CHECK(stats.lodInstanceCounts[2] > 0U);
    IX_TEST_CHECK(stats.lodInstanceCounts[3] > 0U);
    IX_TEST_CHECK((stats.lodInstanceCounts[0] + stats.lodInstanceCounts[1] +
                   stats.lodInstanceCounts[2] + stats.lodInstanceCounts[3]) == 128U);
    IX_TEST_CHECK(stats.coneCulledMeshletCount > 0U);
    IX_TEST_CHECK(stats.singleSidedDrawCount == stats.visibleMeshletCount);
    IX_TEST_CHECK(stats.doubleSidedDrawCount == 0U);
    IX_TEST_CHECK(stats.overflowedDrawCount == 0U);

    if (stats.singleSidedDrawCount > 0U && stats.singleSidedDrawCount <= cullCfg.maxDrawsPerBucket) {
        std::vector<RhiDrawIndexedIndirectCommand> cmds(stats.singleSidedDrawCount);
        IX_TEST_CHECK(device.ReadbackBufferData(
            cmdReadbackBuf, cmds.data(), cmds.size() * sizeof(RhiDrawIndexedIndirectCommand), 0U));

        bool allCmdsValid = true;
        for (u32 i = 0U; i < stats.singleSidedDrawCount; ++i) {
            const RhiDrawIndexedIndirectCommand& c = cmds[i];
            if (c.instanceCount != 1U ||
                c.indexCount == 0U ||
                (c.indexCount % 3U) != 0U ||
                c.indexCount > 124U * 3U ||
                (c.firstIndex + c.indexCount) > geom.totalGlobalIndices) {
                allCmdsValid = false;
                IX_LOG_ERROR("GpuCullTests",
                             "Invalid indirect cmd[%u]: idxCnt=%u instCnt=%u firstIdx=%u vtxOff=%d firstInst=%u",
                             i, c.indexCount, c.instanceCount, c.firstIndex, c.vertexOffset, c.firstInstance);
                break;
            }
        }
        IX_TEST_CHECK(allCmdsValid);
    }

    rg.Shutdown();
    device.DestroyBuffer(cmdReadbackBuf);
    cullSys.Shutdown();
    geom.Destroy(device);

    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

void TestGpuCullDoubleSidedAndFallbackVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestGpuCullDoubleSidedAndFallbackVulkan...");

    UploadedTestGeometry geom{};
    IX_TEST_CHECK(BuildAndUploadSphereGeometry(device, geom));

    GpuCullingSystem::Config cullCfg{};
    cullCfg.maxInstances      = 64U;
    cullCfg.maxDrawsPerBucket = 1024U;

    GpuCullingSystem cullSys{};
    IX_TEST_CHECK(cullSys.Initialize(device, shaders.gpuCullMeshletsComp, cullCfg));
    IX_TEST_CHECK(cullSys.UpdateGeometryBindings(geom.meshInfoBuf, geom.meshletBuf, geom.firstIdxBuf));

    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, -1.0f});
    cam.SetPerspective(math::ToRadians(60.0f), 16.0f / 9.0f, 0.1f, 300.0f);

    const f32  radius = geom.optMesh.boundingSphere.w;
    const Vec3 localCenter{geom.optMesh.boundingSphere.x, geom.optMesh.boundingSphere.y, geom.optMesh.boundingSphere.z};

    std::vector<GpuCullInstance> instances{};
    instances.reserve(16U);
    for (u32 i = 0U; i < 16U; ++i) {
        const f32 x = (static_cast<f32>(i % 4U) - 1.5f) * 1.4f;
        const f32 y = (static_cast<f32>(i / 4U) - 1.5f) * 1.4f;
        Mat4 model(1.0f);
        model[3] = Vec4{x, y, -8.0f, 1.0f};
        const Vec3 wc = Vec3(model * Vec4(localCenter, 1.0f));

        GpuCullInstance inst{};
        inst.model             = model;
        inst.normalMatrix      = Mat4(1.0f);
        inst.worldBoundsSphere = Vec4{wc.x, wc.y, wc.z, radius};
        inst.meshIndex         = 0U;
        inst.materialId        = (i >= 8U) ? 1U : 0U;
        inst.flags             = GpuCullInstanceFlags::UniformScale |
                                 ((i >= 8U) ? GpuCullInstanceFlags::DoubleSided : GpuCullInstanceFlags::None);
        inst.prevLod           = 0xFFFFFFFFU;
        instances.push_back(inst);
    }

    const usize totalCmdSlots    = static_cast<usize>(cullCfg.maxDrawsPerBucket) * 2U;
    const usize cmdReadbackBytes = totalCmdSlots * sizeof(RhiDrawIndexedIndirectCommand);
    const RhiBufferHandle cmdReadbackBuf = device.CreateBuffer(RhiBufferDesc{
        cmdReadbackBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "FallbackCmdReadback"
    });
    IX_TEST_CHECK(cmdReadbackBuf.IsValid());

    const GpuCullParams params = BuildCullParamsFromCamera(
        cam, 720.0f, 1.5f, 0.15f,
        static_cast<u32>(instances.size()), cullCfg.maxDrawsPerBucket, 0,
        GpuCullFlags::EnableFrustumCulling | GpuCullFlags::EnableLodSelection |
            GpuCullFlags::EnableMeshletCulling | GpuCullFlags::EnableConeCulling);

    RenderGraph rg(device);
    rg.Reset();
    GpuCullPassHandles handles{};
    IX_TEST_CHECK(cullSys.AddToRenderGraph(rg, 0U, params, instances, true /*clearIndirectCommandsForFallback*/, handles));
    IX_TEST_CHECK(handles.IsValid());
    IX_TEST_CHECK(!handles.useIndirectCount);

    const RgBufferHandle cmdReadbackRg = rg.ImportBuffer(
        "FallbackCmdReadback",
        cmdReadbackBuf,
        RhiBufferDesc{cmdReadbackBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "FallbackCmdReadback"});

    struct CopyAllCmds {
        RgBufferHandle src;
        RgBufferHandle dst;
        usize          bytes;
    };
    IX_TEST_CHECK(rg.AddPass<CopyAllCmds>(
        "CopyAllFallbackIndirect",
        RgPassType::Transfer,
        [&](RgPassBuilder& b, CopyAllCmds& d) {
            d.src   = handles.indirectCommandBuffer;
            d.dst   = cmdReadbackRg;
            d.bytes = cmdReadbackBytes;
            b.ReadBuffer(handles.indirectCommandBuffer, RgBufferUsage::TransferRead);
            b.WriteBuffer(cmdReadbackRg, RgBufferUsage::TransferWrite);
            b.SetSideEffect(true);
        },
        [](const CopyAllCmds& d, const RgPassContext& ctx) {
            ctx.GetCommandList().CopyBuffer(ctx.GetBuffer(d.src), 0U, ctx.GetBuffer(d.dst), 0U, d.bytes);
        }));

    IX_TEST_CHECK(rg.Compile());
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(rg.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
    device.WaitIdle();

    GpuCullStats stats{};
    IX_TEST_CHECK(cullSys.ReadbackStats(0U, stats));
    IX_LOG_INFO("GpuCullTests",
                "DoubleSided+Fallback: singleSided=%u doubleSided=%u visibleMeshlets=%u coneCulled=%u",
                stats.singleSidedDrawCount, stats.doubleSidedDrawCount,
                stats.visibleMeshletCount, stats.coneCulledMeshletCount);

    IX_TEST_CHECK(stats.singleSidedDrawCount > 0U);
    IX_TEST_CHECK(stats.doubleSidedDrawCount > 0U);
    IX_TEST_CHECK(stats.singleSidedDrawCount + stats.doubleSidedDrawCount == stats.visibleMeshletCount);
    IX_TEST_CHECK(stats.doubleSidedDrawCount > stats.singleSidedDrawCount); // Double-sided disables cone culling

    std::vector<RhiDrawIndexedIndirectCommand> allCmds(totalCmdSlots);
    IX_TEST_CHECK(device.ReadbackBufferData(cmdReadbackBuf, allCmds.data(), cmdReadbackBytes, 0U));

    bool unusedSlotsZeroed = true;
    for (u32 i = 0U; i < cullCfg.maxDrawsPerBucket; ++i) {
        const u32 expectedInst0 = (i < stats.singleSidedDrawCount) ? 1U : 0U;
        const u32 expectedInst1 = (i < stats.doubleSidedDrawCount) ? 1U : 0U;
        if (allCmds[i].instanceCount != expectedInst0 ||
            allCmds[static_cast<usize>(cullCfg.maxDrawsPerBucket) + i].instanceCount != expectedInst1) {
            unusedSlotsZeroed = false;
            break;
        }
    }
    IX_TEST_CHECK(unusedSlotsZeroed);

    rg.Shutdown();
    device.DestroyBuffer(cmdReadbackBuf);
    cullSys.Shutdown();
    geom.Destroy(device);

    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

struct ImageDiffMetrics {
    f64 meanChannelDiff = 1.0; // Normalized [0, 1]
    u32 nonBgCountA     = 0U;
    u32 nonBgCountB     = 0U;
};

ImageDiffMetrics CompareRgbaImages(const std::vector<u8>& a, const std::vector<u8>& b) {
    ImageDiffMetrics m{};
    if (a.size() != b.size() || a.empty() || (a.size() % 4U) != 0U) {
        return m;
    }

    // Top-left corner pixel acts as background reference (clearColor after tonemap)
    const u8 bgR = a[0];
    const u8 bgG = a[1];
    const u8 bgB = a[2];
    auto isNonBg = [&](const std::vector<u8>& img, usize idx) -> bool {
        const int dr = std::abs(static_cast<int>(img[idx + 0U]) - static_cast<int>(bgR));
        const int dg = std::abs(static_cast<int>(img[idx + 1U]) - static_cast<int>(bgG));
        const int db = std::abs(static_cast<int>(img[idx + 2U]) - static_cast<int>(bgB));
        return (dr + dg + db) > 12;
    };

    const usize pixelCount = a.size() / 4U;
    u64         sumAbsDiff = 0ULL;
    for (usize p = 0U; p < pixelCount; ++p) {
        const usize idx = p * 4U;
        if (isNonBg(a, idx)) { ++m.nonBgCountA; }
        if (isNonBg(b, idx)) { ++m.nonBgCountB; }
        sumAbsDiff += static_cast<u64>(std::abs(static_cast<int>(a[idx + 0U]) - static_cast<int>(b[idx + 0U])));
        sumAbsDiff += static_cast<u64>(std::abs(static_cast<int>(a[idx + 1U]) - static_cast<int>(b[idx + 1U])));
        sumAbsDiff += static_cast<u64>(std::abs(static_cast<int>(a[idx + 2U]) - static_cast<int>(b[idx + 2U])));
    }

    m.meanChannelDiff = static_cast<f64>(sumAbsDiff) / (static_cast<f64>(pixelCount) * 3.0 * 255.0);
    return m;
}

void TestGpuDrivenVisualParityVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestGpuDrivenVisualParityVulkan...");

    constexpr u32   kW     = 256U;
    constexpr u32   kH     = 144U;
    constexpr usize kBytes = static_cast<usize>(kW) * static_cast<usize>(kH) * 4U;

    HardwareCapabilities hw{};
    hw.gpu = device.GetGpuCapabilities();

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = kW;
    cfg.height                     = kH;
    cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
    cfg.tierPolicy.enableBloom     = false;
    cfg.bloomMipCount              = 0U;
    cfg.iblDesc.envCubemapSize     = 32U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 32U;
    cfg.enableGpuTimestamps        = false;

    ForwardPlusRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(device, cfg, shaders.View()));
    IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());
    if (!renderer.SupportsGpuDrivenPath()) {
        renderer.Shutdown();
        return;
    }

    const MeshData sphere = CreateUvSphereMesh(24U, 48U, 0.55f);
    const MeshData plane  = CreatePlaneMesh(5.0f, 5.0f);
    const u32      sphereMeshId = renderer.RegisterMesh(sphere);
    const u32      planeMeshId  = renderer.RegisterMesh(plane);
    IX_TEST_CHECK(sphereMeshId > 0U && planeMeshId > 0U);
    IX_TEST_CHECK(renderer.GetMeshLodCount(sphereMeshId) == 4U);

    MaterialData metalMat{};
    metalMat.baseColorFactor = Vec4{0.82f, 0.35f, 0.22f, 1.0f};
    metalMat.metallicFactor  = 0.75f;
    metalMat.roughnessFactor = 0.30f;
    metalMat.doubleSided     = false;
    const u32 singleSidedMat = renderer.RegisterMaterial(metalMat);

    MaterialData doubleSidedMatData{};
    doubleSidedMatData.baseColorFactor = Vec4{0.25f, 0.65f, 0.45f, 1.0f};
    doubleSidedMatData.metallicFactor  = 0.10f;
    doubleSidedMatData.roughnessFactor = 0.70f;
    doubleSidedMatData.doubleSided     = true;
    const u32 doubleSidedMat = renderer.RegisterMaterial(doubleSidedMatData);
    IX_TEST_CHECK(singleSidedMat > 0U && doubleSidedMat > 0U);

    Scene scene{};
    const std::array<Vec3, 4> spherePositions{{
        Vec3{-1.1f,  0.1f, -2.6f},
        Vec3{ 1.1f,  0.2f, -4.5f},
        Vec3{-0.4f,  0.6f, -9.0f},
        Vec3{ 0.9f, -0.3f, -18.0f}
    }};
    for (usize i = 0U; i < spherePositions.size(); ++i) {
        const Entity e = scene.CreateEntity("ParitySphere");
        TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(e);
        tf.local.position = spherePositions[i];
        tf.dirty          = true;
        scene.GetRegistry().emplace<MeshComponent>(
            e, MeshComponent{sphereMeshId, singleSidedMat, sphere.localBounds, true});
    }

    // Tilted double-sided plane visible from both orientations
    {
        const Entity e = scene.CreateEntity("ParityDoubleSidedPlane");
        TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(e);
        tf.local.position = Vec3{0.0f, -1.05f, -4.8f};
        tf.local.rotation = glm::quat(Vec3{math::ToRadians(18.0f), 0.0f, 0.0f});
        tf.dirty          = true;
        scene.GetRegistry().emplace<MeshComponent>(
            e, MeshComponent{planeMeshId, doubleSidedMat, plane.localBounds, true});
    }

    // Directional sun light
    {
        const Entity sun = scene.CreateEntity("ParitySun");
        LightComponent lc{};
        lc.type        = LightType::Directional;
        lc.color       = Vec3{1.0f, 0.96f, 0.90f};
        lc.intensity   = 3.2f;
        lc.castShadows = true;
        TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(sun);
        tf.local.rotation = glm::quat(Vec3{math::ToRadians(-45.0f), math::ToRadians(30.0f), 0.0f});
        tf.dirty          = true;
        scene.GetRegistry().emplace<LightComponent>(sun, lc);
    }
    scene.UpdateWorldTransforms();

    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.25f, 0.5f});
    cam.LookAt(Vec3{0.0f, -0.1f, -5.0f});
    cam.SetPerspective(math::ToRadians(55.0f), static_cast<f32>(kW) / static_cast<f32>(kH), 0.1f, 200.0f);

    const RhiTextureDesc rtDesc{
        kW, kH, 1U, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "ParityTarget"
    };
    const RhiTextureHandle texCpu = device.CreateTexture(rtDesc);
    const RhiTextureHandle texGpu = device.CreateTexture(rtDesc);
    IX_TEST_CHECK(texCpu.IsValid() && texGpu.IsValid());

    u32 frameCursor = 0U;
    auto renderAndReadback = [&](RhiTextureHandle target,
                                 GeometryPipelinePath path,
                                 ForwardPlusDebugMode debugMode,
                                 bool enableDepthPrepass,
                                 i32 forcedLod,
                                 bool wireframe,
                                 bool forceIndirectFallback,
                                 std::vector<u8>& outPixels,
                                 ForwardPlusFrameMetrics& outMetrics) {
        ForwardPlusFrameConfig fc{};
        fc.geometryPath               = path;
        fc.debugMode                  = debugMode;
        fc.enableDepthPrepass         = enableDepthPrepass;
        fc.forcedLod                  = forcedLod;
        fc.wireframe                  = wireframe;
        fc.forceIndirectFallback      = forceIndirectFallback;
        fc.enableFrustumCulling       = true;
        fc.enableLodSelection         = true;
        fc.enableMeshletCulling       = true;
        fc.postProcess.bloomEnabled   = false;

        const u32 fIdx = frameCursor++;
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, fIdx, target, rtDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, cam, fc));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        IX_TEST_CHECK(renderer.CollectFrameMetrics(fIdx, outMetrics));
        outPixels.assign(kBytes, 0U);
        IX_TEST_CHECK(device.ReadbackTextureData(target, outPixels.data(), outPixels.size(), RhiTextureLayout::ShaderReadOnly));
    };

    auto verifyModeParity = [&](const char* label,
                                ForwardPlusDebugMode debugMode,
                                bool enableDepthPrepass,
                                i32 forcedLod,
                                bool wireframe,
                                bool forceIndirectFallback) {
        std::vector<u8>         pixCpu{};
        std::vector<u8>         pixGpu{};
        ForwardPlusFrameMetrics mCpu{};
        ForwardPlusFrameMetrics mGpu{};

        renderAndReadback(texCpu, GeometryPipelinePath::PrimaryVertex, debugMode,
                          enableDepthPrepass, forcedLod, wireframe, false, pixCpu, mCpu);
        renderAndReadback(texGpu, GeometryPipelinePath::PrimaryVertexGpuDriven, debugMode,
                          enableDepthPrepass, forcedLod, wireframe, forceIndirectFallback, pixGpu, mGpu);

        const ImageDiffMetrics diff = CompareRgbaImages(pixCpu, pixGpu);
        const u32 covDelta = (diff.nonBgCountA > diff.nonBgCountB)
                                 ? (diff.nonBgCountA - diff.nonBgCountB)
                                 : (diff.nonBgCountB - diff.nonBgCountA);
        const f64 covTol = std::max<f64>(16.0, static_cast<f64>(diff.nonBgCountA) * 0.02);

        IX_LOG_INFO("GpuCullTests",
                    "Parity [%s]: meanDiff=%.6f (limit %.6f) nonBgCpu=%u nonBgGpu=%u "
                    "gpuVisInst=%u single=%u double=%u indirectDraws=%u",
                    label, diff.meanChannelDiff, 2.0 / 255.0,
                    diff.nonBgCountA, diff.nonBgCountB,
                    mGpu.gpuCullStats.visibleInstanceCount,
                    mGpu.gpuCullStats.singleSidedDrawCount,
                    mGpu.gpuCullStats.doubleSidedDrawCount,
                    mGpu.submittedIndirectDraws);

        IX_TEST_CHECK(!mCpu.gpuDrivenPathActive);
        IX_TEST_CHECK(mGpu.gpuDrivenPathActive);
        IX_TEST_CHECK(mGpu.submittedIndirectDraws == 2U);
        IX_TEST_CHECK(mGpu.gpuCullStats.visibleInstanceCount == 5U);
        IX_TEST_CHECK(mGpu.gpuCullStats.singleSidedDrawCount > 0U);
        IX_TEST_CHECK(mGpu.gpuCullStats.doubleSidedDrawCount > 0U);
        IX_TEST_CHECK(diff.nonBgCountA > 100U);
        IX_TEST_CHECK(diff.nonBgCountB > 100U);
        IX_TEST_CHECK(static_cast<f64>(covDelta) <= covTol);
        IX_TEST_CHECK(diff.meanChannelDiff < (2.0 / 255.0));

        if (forcedLod == 2) {
            IX_TEST_CHECK(mGpu.gpuCullStats.lodInstanceCounts[2] == 4U);
        }
    };

    verifyModeParity("Pbr+ZPrepass", ForwardPlusDebugMode::Pbr, true, -1, false, false);
    verifyModeParity("Pbr+TBDR", ForwardPlusDebugMode::Pbr, false, -1, false, false);
    verifyModeParity("MeshletId", ForwardPlusDebugMode::MeshletId, true, 0, false, false);
    verifyModeParity("LodLevel(forced=2)", ForwardPlusDebugMode::LodLevel, true, 2, false, false);
    if (renderer.SupportsWireframe()) {
        verifyModeParity("Wireframe", ForwardPlusDebugMode::Pbr, false, -1, true, false);
    }
    verifyModeParity("Pbr+ZPrepass+IndirectFallback", ForwardPlusDebugMode::Pbr, true, -1, false, true);

    device.DestroyTexture(texGpu);
    device.DestroyTexture(texCpu);
    renderer.Shutdown();

    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

void TestHiZPyramidOddResolutionVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestHiZPyramidOddResolutionVulkan (135x77)...");

    if (!shaders.HasHiZShader()) {
        IX_LOG_ERROR("GpuCullTests", "hiz_downsample.comp.spv not loaded.");
        ++g_failedChecks;
        return;
    }

    constexpr u32 kW = 135U;
    constexpr u32 kH = 77U;
    const u32 expectedMips = ComputeHiZMipCount(kW, kH);
    IX_TEST_CHECK(expectedMips == 8U);

    // 1. Minimal depth-only pipeline using depth_prepass.vert to render non-trivial depth into 135x77 D32_FLOAT
    const RhiShaderHandle depthVs = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, shaders.depthPrepassVert, "main", "OddHiZDepthVS"
    });
    RhiDescriptorSetLayoutDesc sceneLayoutDesc{};
    sceneLayoutDesc.bindingCount = 1U;
    sceneLayoutDesc.debugName    = "OddHiZSceneLayout";
    sceneLayoutDesc.bindings[0]  = RhiDescriptorBinding{
        0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Vertex
    };
    const RhiDescriptorSetLayoutHandle sceneLayout = device.CreateDescriptorSetLayout(sceneLayoutDesc);

    const RhiVertexBinding   vtxBinding{0U, static_cast<u32>(sizeof(Vertex3D)), false};
    const RhiVertexAttribute posAttr{0U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))};
    const RhiPushConstantRange pushRange{
        RhiShaderStageFlags::Vertex, 0U, static_cast<u32>(sizeof(ObjectPushConstants))
    };
    RhiGraphicsPipelineDesc depthPipeDesc{};
    depthPipeDesc.vertexShader         = depthVs;
    depthPipeDesc.vertexBindings       = std::span<const RhiVertexBinding>(&vtxBinding, 1U);
    depthPipeDesc.vertexAttributes     = std::span<const RhiVertexAttribute>(&posAttr, 1U);
    depthPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&sceneLayout, 1U);
    depthPipeDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&pushRange, 1U);
    depthPipeDesc.cullMode             = RhiCullMode::None;
    depthPipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    depthPipeDesc.colorFormat          = RhiFormat::Unknown;
    depthPipeDesc.depthFormat          = RhiFormat::D32_FLOAT;
    depthPipeDesc.depthTestEnable      = true;
    depthPipeDesc.depthWriteEnable     = true;
    depthPipeDesc.depthCompareOp       = RhiCompareOp::Less;
    depthPipeDesc.debugName            = "OddHiZDepthPipeline";
    const RhiPipelineHandle depthPipe  = device.CreateGraphicsPipeline(depthPipeDesc);

    const RhiBufferHandle sceneUboBuf = device.CreateBuffer(RhiBufferDesc{
        sizeof(SceneUniformData), RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "OddHiZSceneUBO"
    });
    const RhiDescriptorSetHandle sceneSet = device.CreateDescriptorSet(sceneLayout);
    IX_TEST_CHECK(depthVs.IsValid() && sceneLayout.IsValid() && depthPipe.IsValid() &&
                  sceneUboBuf.IsValid() && sceneSet.IsValid());

    RhiDescriptorWrite wScene{};
    wScene.set     = sceneSet;
    wScene.binding = 0U;
    wScene.type    = RhiDescriptorType::UniformBuffer;
    wScene.buffer  = sceneUboBuf;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wScene));

    // Geometry: tilted full-screen backdrop plane (all pixels < 1.0, deepest pixel on odd bottom-right corner)
    // + foreground sphere at center
    const MeshData backdrop = CreateUnitCubeMesh();
    const MeshData sphere   = CreateUvSphereMesh(16U, 32U, 0.55f);

    const RhiBufferHandle bgVb = device.CreateBuffer(RhiBufferDesc{
        backdrop.vertices.size() * sizeof(Vertex3D), RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "OddHiZBgVB"
    });
    const RhiBufferHandle bgIb = device.CreateBuffer(RhiBufferDesc{
        backdrop.indices.size() * sizeof(u32), RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "OddHiZBgIB"
    });
    const RhiBufferHandle spVb = device.CreateBuffer(RhiBufferDesc{
        sphere.vertices.size() * sizeof(Vertex3D), RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "OddHiZSpVB"
    });
    const RhiBufferHandle spIb = device.CreateBuffer(RhiBufferDesc{
        sphere.indices.size() * sizeof(u32), RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "OddHiZSpIB"
    });
    IX_TEST_CHECK(bgVb.IsValid() && bgIb.IsValid() && spVb.IsValid() && spIb.IsValid());
    IX_TEST_CHECK(device.UploadBufferData(bgVb, backdrop.vertices.data(), backdrop.vertices.size() * sizeof(Vertex3D), 0U));
    IX_TEST_CHECK(device.UploadBufferData(bgIb, backdrop.indices.data(), backdrop.indices.size() * sizeof(u32), 0U));
    IX_TEST_CHECK(device.UploadBufferData(spVb, sphere.vertices.data(), sphere.vertices.size() * sizeof(Vertex3D), 0U));
    IX_TEST_CHECK(device.UploadBufferData(spIb, sphere.indices.data(), sphere.indices.size() * sizeof(u32), 0U));

    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, -1.0f});
    cam.SetPerspective(math::ToRadians(55.0f), static_cast<f32>(kW) / static_cast<f32>(kH), 0.1f, 50.0f);

    const SceneUniformData sceneUbo = BuildSceneUniform(
        cam, Vec3{0.0f, 1.0f, 0.0f}, Vec3{1.0f, 1.0f, 1.0f}, 1.0f, 0.1f, 0.0f);
    IX_TEST_CHECK(device.UploadBufferData(sceneUboBuf, &sceneUbo, sizeof(SceneUniformData), 0U));

    // Tilted slab covering 100% of the 135x77 viewport so the deepest pixel lands on the odd edge (x=134, y=76)
    Mat4 bgModel(1.0f);
    bgModel = glm::translate(bgModel, Vec3{0.0f, 0.0f, -8.0f});
    bgModel = glm::rotate(bgModel, math::ToRadians(12.0f), Vec3{0.0f, 1.0f, 0.0f});
    bgModel = glm::rotate(bgModel, math::ToRadians(10.0f), Vec3{1.0f, 0.0f, 0.0f});
    bgModel = glm::scale(bgModel, Vec3{48.0f, 36.0f, 0.1f});

    Mat4 spModel(1.0f);
    spModel = glm::translate(spModel, Vec3{0.0f, 0.0f, -2.5f});

    const ObjectPushConstants bgPc = BuildObjectPushConstants(bgModel);
    const ObjectPushConstants spPc = BuildObjectPushConstants(spModel);

    HiZPyramidPass hiZPass{};
    IX_TEST_CHECK(hiZPass.Initialize(device, shaders.hiZDownsampleComp, kW, kH));
    IX_TEST_CHECK(hiZPass.GetMipCount() == expectedMips);

    // Auxiliary 1x1 copy pipeline (reusing hiz_downsample.comp with isCopyFromDepth=1) to readback mip[last]
    const RhiShaderHandle copyShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Compute, shaders.hiZDownsampleComp, "main", "OddHiZLastMipCopyCS"
    });
    RhiDescriptorSetLayoutDesc copyLayoutDesc{};
    copyLayoutDesc.bindingCount = 2U;
    copyLayoutDesc.debugName    = "OddHiZCopyLayout";
    copyLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    copyLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    const RhiDescriptorSetLayoutHandle copyLayout = device.CreateDescriptorSetLayout(copyLayoutDesc);

    struct CopyPush {
        u32 srcW;
        u32 srcH;
        u32 dstW;
        u32 dstH;
        u32 isCopy;
        u32 pad;
    };
    const RhiPushConstantRange copyPushRange{RhiShaderStageFlags::Compute, 0U, sizeof(CopyPush)};
    const RhiPipelineHandle copyPipe = device.CreateComputePipeline(RhiComputePipelineDesc{
        copyShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&copyLayout, 1U),
        std::span<const RhiPushConstantRange>(&copyPushRange, 1U),
        "OddHiZCopyPipeline"
    });
    const RhiTextureHandle lastMipStaging = device.CreateTexture(RhiTextureDesc{
        1U, 1U, 1U, RhiFormat::R32_FLOAT,
        RhiTextureUsage::Storage | RhiTextureUsage::TransferSrc,
        "OddHiZLastMipStaging"
    });
    const RhiDescriptorSetHandle copySet = device.CreateDescriptorSet(copyLayout);
    IX_TEST_CHECK(copyShader.IsValid() && copyLayout.IsValid() && copyPipe.IsValid() &&
                  lastMipStaging.IsValid() && copySet.IsValid());

    const RhiTextureHandle hiZTex = hiZPass.GetPyramidTexture(0U);
    {
        RhiDescriptorWrite wSrc{};
        wSrc.set             = copySet;
        wSrc.binding         = 0U;
        wSrc.type            = RhiDescriptorType::CombinedImageSampler;
        wSrc.texture         = hiZTex;
        wSrc.sampler         = hiZPass.GetSampler();
        wSrc.mipLevel        = expectedMips - 1U;
        wSrc.mipLevelCount   = 1U;
        wSrc.baseArrayLayer  = 0U;
        wSrc.arrayLayerCount = 1U;

        RhiDescriptorWrite wDst{};
        wDst.set             = copySet;
        wDst.binding         = 1U;
        wDst.type            = RhiDescriptorType::StorageImage;
        wDst.texture         = lastMipStaging;
        wDst.mipLevel        = 0U;
        wDst.mipLevelCount   = 1U;
        wDst.baseArrayLayer  = 0U;
        wDst.arrayLayerCount = 1U;

        IX_TEST_CHECK(device.UpdateDescriptorSet(wSrc));
        IX_TEST_CHECK(device.UpdateDescriptorSet(wDst));
    }

    // Build depth + Hi-Z pyramid + copy mip[last] in one RenderGraph
    RenderGraph rg(device);
    rg.Reset();

    const RgTextureHandle depthRg = rg.CreateTexture(
        "OddDepth", RhiTextureDesc{kW, kH, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "OddDepth"});

    struct OddDepthPassData {
        RhiPipelineHandle          pipe;
        RhiDescriptorSetHandle     sceneSet;
        RhiBufferHandle            bgVb;
        RhiBufferHandle            bgIb;
        u32                        bgIdxCount;
        const ObjectPushConstants* bgPc;
        RhiBufferHandle            spVb;
        RhiBufferHandle            spIb;
        u32                        spIdxCount;
        const ObjectPushConstants* spPc;
    };
    IX_TEST_CHECK(rg.AddPass<OddDepthPassData>(
        "OddZPrepass",
        RgPassType::Graphics,
        [&](RgPassBuilder& b, OddDepthPassData& d) {
            d.pipe       = depthPipe;
            d.sceneSet   = sceneSet;
            d.bgVb       = bgVb;
            d.bgIb       = bgIb;
            d.bgIdxCount = static_cast<u32>(backdrop.indices.size());
            d.bgPc       = &bgPc;
            d.spVb       = spVb;
            d.spIb       = spIb;
            d.spIdxCount = static_cast<u32>(sphere.indices.size());
            d.spPc       = &spPc;
            b.WriteTexture(depthRg, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
        },
        [](const OddDepthPassData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            cmd.BindPipeline(d.pipe);
            cmd.BindDescriptorSet(0U, d.pipe, d.sceneSet);

            cmd.PushConstants(d.pipe, RhiShaderStageFlags::Vertex, 0U, sizeof(ObjectPushConstants), d.bgPc);
            cmd.BindVertexBuffer(0U, d.bgVb, 0U);
            cmd.BindIndexBuffer(d.bgIb, 0U, false);
            cmd.DrawIndexed(d.bgIdxCount, 1U, 0U, 0, 0U);

            cmd.PushConstants(d.pipe, RhiShaderStageFlags::Vertex, 0U, sizeof(ObjectPushConstants), d.spPc);
            cmd.BindVertexBuffer(0U, d.spVb, 0U);
            cmd.BindIndexBuffer(d.spIb, 0U, false);
            cmd.DrawIndexed(d.spIdxCount, 1U, 0U, 0, 0U);
        }));

    RgTextureHandle hiZRg{};
    IX_TEST_CHECK(hiZPass.AddBuildToRenderGraph(rg, 0U, depthRg, hiZRg));
    IX_TEST_CHECK(hiZRg.IsValid());

    const RgTextureHandle lastMipStagingRg = rg.ImportTexture(
        "OddHiZLastMipStaging",
        lastMipStaging,
        RhiTextureDesc{1U, 1U, 1U, RhiFormat::R32_FLOAT, RhiTextureUsage::Storage | RhiTextureUsage::TransferSrc, "OddHiZLastMipStaging"},
        RhiTextureLayout::Undefined,
        RhiTextureLayout::TransferSrc);

    struct CopyLastMipData {
        RhiPipelineHandle      pipe;
        RhiDescriptorSetHandle set;
    };
    IX_TEST_CHECK(rg.AddPass<CopyLastMipData>(
        "CopyHiZLastMip",
        RgPassType::Compute,
        [&](RgPassBuilder& b, CopyLastMipData& d) {
            d.pipe = copyPipe;
            d.set  = copySet;
            b.ReadTexture(hiZRg, RgTextureUsage::SampledCompute, RhiTextureSubresourceRange{0U, kAllSubresources, 0U, 1U});
            b.WriteTexture(lastMipStagingRg, RgTextureUsage::StorageWriteCompute, RhiTextureSubresourceRange{0U, 1U, 0U, 1U});
            b.SetSideEffect(true);
        },
        [](const CopyLastMipData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            const CopyPush push{1U, 1U, 1U, 1U, 1U, 0U};
            cmd.BindComputePipeline(d.pipe);
            cmd.BindComputeDescriptorSet(0U, d.pipe, d.set);
            cmd.PushConstants(d.pipe, RhiShaderStageFlags::Compute, 0U, sizeof(CopyPush), &push);
            cmd.Dispatch(1U, 1U, 1U);
        }));

    IX_TEST_CHECK(rg.Compile());
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(rg.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
    device.WaitIdle();

    std::vector<f32> mip0Data(static_cast<usize>(kW) * static_cast<usize>(kH), 0.0f);
    f32              gpuLastMipMax = -1.0f;
    IX_TEST_CHECK(device.ReadbackTextureData(
        hiZTex, mip0Data.data(), mip0Data.size() * sizeof(f32), RhiTextureLayout::ShaderReadOnly));
    IX_TEST_CHECK(device.ReadbackTextureData(
        lastMipStaging, &gpuLastMipMax, sizeof(f32), RhiTextureLayout::TransferSrc));

    f32 cpuMin = 2.0f;
    f32 cpuMax = -1.0f;
    u32 maxX   = 0U;
    u32 maxY   = 0U;
    for (u32 y = 0U; y < kH; ++y) {
        for (u32 x = 0U; x < kW; ++x) {
            const f32 v = mip0Data[static_cast<usize>(y) * kW + x];
            if (v < cpuMin) {
                cpuMin = v;
            }
            if (v > cpuMax) {
                cpuMax = v;
                maxX   = x;
                maxY   = y;
            }
        }
    }

    IX_LOG_INFO("GpuCullTests",
                "OddHiZ (135x77, %u mips): cpuMin=%.6f cpuMax=%.6f at (%u,%u) gpuMipLast=%.6f",
                expectedMips, cpuMin, cpuMax, maxX, maxY, gpuLastMipMax);

    IX_TEST_CHECK(cpuMin > 0.0f && cpuMin < cpuMax);
    IX_TEST_CHECK(cpuMax < 0.9999f); // Proves real rasterized depth, not background clear 1.0
    IX_TEST_CHECK(maxX == (kW - 1U) && maxY == (kH - 1U)); // Exercises odd-dimension 3x3 border taps
    IX_TEST_CHECK(gpuLastMipMax == cpuMax);

    rg.Shutdown();
    device.DestroyDescriptorSet(copySet);
    device.DestroyTexture(lastMipStaging);
    device.DestroyPipeline(copyPipe);
    device.DestroyDescriptorSetLayout(copyLayout);
    device.DestroyShader(copyShader);
    hiZPass.Shutdown();
    device.DestroyBuffer(spIb);
    device.DestroyBuffer(spVb);
    device.DestroyBuffer(bgIb);
    device.DestroyBuffer(bgVb);
    device.DestroyDescriptorSet(sceneSet);
    device.DestroyBuffer(sceneUboBuf);
    device.DestroyPipeline(depthPipe);
    device.DestroyDescriptorSetLayout(sceneLayout);
    device.DestroyShader(depthVs);

    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

struct HiZTestSceneContext {
    ForwardPlusRenderer renderer{};
    Scene               scene{};
    Camera              cam{};
    Entity              wallEntity = entt::null;
    RhiTextureHandle    targetTex{};
    RhiTextureDesc      targetDesc{};
    u32                 width       = 256U;
    u32                 height      = 144U;
    u32                 frameCursor = 0U;

    bool Setup(IRhiDevice& device, const ForwardPlusShaderStorage& shaders, u32 w = 256U, u32 h = 144U) {
        width  = w;
        height = h;

        HardwareCapabilities hw{};
        hw.gpu = device.GetGpuCapabilities();

        ForwardPlusRendererConfig cfg{};
        cfg.width                      = width;
        cfg.height                     = height;
        cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
        cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
        cfg.tierPolicy.enableBloom     = false;
        cfg.bloomMipCount              = 0U;
        cfg.iblDesc.envCubemapSize     = 32U;
        cfg.iblDesc.irradianceSize     = 16U;
        cfg.iblDesc.prefilterSize      = 32U;
        cfg.iblDesc.prefilterMipLevels = 4U;
        cfg.iblDesc.brdfLutSize        = 32U;
        cfg.enableGpuTimestamps        = false;

        if (!renderer.Initialize(device, cfg, shaders.View()) || !renderer.SupportsHiZCulling()) {
            return false;
        }

        const MeshData wallMesh   = CreateUnitCubeMesh();
        const MeshData sphereMesh = CreateUvSphereMesh(24U, 48U, 0.30f);
        const u32      wallId     = renderer.RegisterMesh(wallMesh);
        const u32      sphereId   = renderer.RegisterMesh(sphereMesh);
        if (wallId == 0U || sphereId == 0U) {
            return false;
        }

        MaterialData wallMat{};
        wallMat.baseColorFactor = Vec4{0.45f, 0.48f, 0.52f, 1.0f};
        wallMat.metallicFactor  = 0.1f;
        wallMat.roughnessFactor = 0.75f;
        const u32 wallMatId     = renderer.RegisterMaterial(wallMat);

        MaterialData sphereMat{};
        sphereMat.baseColorFactor = Vec4{0.85f, 0.32f, 0.18f, 1.0f};
        sphereMat.metallicFactor  = 0.65f;
        sphereMat.roughnessFactor = 0.32f;
        const u32 sphereMatId     = renderer.RegisterMaterial(sphereMat);
        if (wallMatId == 0U || sphereMatId == 0U) {
            return false;
        }

        // Large opaque occluder wall at z = -3.0 covering central viewport
        wallEntity = scene.CreateEntity("HiZWallOccluder");
        {
            TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(wallEntity);
            tf.local.position = Vec3{0.0f, 0.0f, -3.0f};
            tf.local.scale    = Vec3{4.0f, 3.0f, 0.2f};
            tf.dirty          = true;
            scene.GetRegistry().emplace<MeshComponent>(
                wallEntity, MeshComponent{wallId, wallMatId, wallMesh.localBounds, true});
        }

        // 16 dense spheres completely occluded behind the wall at z = -8.0
        for (u32 row = 0U; row < 4U; ++row) {
            for (u32 col = 0U; col < 4U; ++col) {
                const Entity e = scene.CreateEntity("OccludedSphere");
                TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(e);
                tf.local.position = Vec3{
                    (static_cast<f32>(col) - 1.5f) * 0.50f,
                    (static_cast<f32>(row) - 1.5f) * 0.36f,
                    -8.0f
                };
                tf.dirty = true;
                scene.GetRegistry().emplace<MeshComponent>(
                    e, MeshComponent{sphereId, sphereMatId, sphereMesh.localBounds, true});
            }
        }

        // 4 visible spheres (2 in front of wall, 2 outside wall sides)
        const std::array<Vec3, 4> visiblePositions{{
            Vec3{-0.65f,  0.10f, -1.6f},
            Vec3{ 0.65f, -0.10f, -1.6f},
            Vec3{-2.75f,  0.15f, -3.5f},
            Vec3{ 2.75f, -0.15f, -3.5f}
        }};
        for (const Vec3& pos : visiblePositions) {
            const Entity e = scene.CreateEntity("VisibleSphere");
            TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(e);
            tf.local.position = pos;
            tf.dirty          = true;
            scene.GetRegistry().emplace<MeshComponent>(
                e, MeshComponent{sphereId, sphereMatId, sphereMesh.localBounds, true});
        }

        // Directional light
        {
            const Entity sun = scene.CreateEntity("HiZSun");
            LightComponent lc{};
            lc.type        = LightType::Directional;
            lc.color       = Vec3{1.0f, 0.97f, 0.92f};
            lc.intensity   = 3.0f;
            lc.castShadows = false;
            TransformComponent& tf = scene.GetRegistry().get<TransformComponent>(sun);
            tf.local.rotation = glm::quat(Vec3{math::ToRadians(-35.0f), math::ToRadians(25.0f), 0.0f});
            tf.dirty          = true;
            scene.GetRegistry().emplace<LightComponent>(sun, lc);
        }

        scene.UpdateWorldTransforms();

        cam.SetPosition(Vec3{0.0f, 0.0f, 1.0f});
        cam.LookAt(Vec3{0.0f, 0.0f, -5.0f});
        cam.SetPerspective(math::ToRadians(55.0f), static_cast<f32>(width) / static_cast<f32>(height), 0.1f, 200.0f);

        targetDesc = RhiTextureDesc{
            width, height, 1U, RhiFormat::RGBA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
            "HiZTestTarget"
        };
        targetTex = device.CreateTexture(targetDesc);
        return targetTex.IsValid();
    }

    bool RenderFrame(IRhiDevice& device,
                     bool enableDepthPrepass,
                     bool enableHiZ,
                     bool enableTwoPhase,
                     bool freezeCamera,
                     std::vector<u8>& outPixels,
                     ForwardPlusFrameMetrics& outMetrics,
                     GpuCullStats& outLatestStats) {
        ForwardPlusFrameConfig fc{};
        fc.geometryPath             = GeometryPipelinePath::PrimaryVertexGpuDriven;
        fc.enableDepthPrepass       = enableDepthPrepass;
        fc.enableFrustumCulling     = true;
        fc.enableLodSelection       = true;
        fc.enableMeshletCulling     = true;
        fc.enableHiZCulling         = enableHiZ;
        fc.enableTwoPhaseHiZ        = enableTwoPhase;
        fc.freezeCullingCamera      = freezeCamera;
        fc.shadows.enabled          = false;
        fc.postProcess.bloomEnabled = false;

        const u32        fIdx = frameCursor++;
        IRhiCommandList* cmd  = device.BeginCommandList();
        if (cmd == nullptr) {
            return false;
        }
        const bool ok = renderer.RenderToTexture(
                            *cmd, fIdx, targetTex, targetDesc,
                            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
                            scene, cam, fc) &&
                        cmd->End() &&
                        device.SubmitCommandList(cmd, nullptr, 0U);
        if (!ok) {
            return false;
        }
        device.WaitIdle();

        if (!renderer.CollectFrameMetrics(fIdx, outMetrics) ||
            !renderer.ReadbackLatestGpuCullStats(outLatestStats)) {
            return false;
        }

        const usize byteSize = static_cast<usize>(width) * static_cast<usize>(height) * 4U;
        outPixels.assign(byteSize, 0U);
        return device.ReadbackTextureData(targetTex, outPixels.data(), outPixels.size(), RhiTextureLayout::ShaderReadOnly);
    }

    void Teardown(IRhiDevice& device) {
        if (targetTex.IsValid()) {
            device.DestroyTexture(targetTex);
            targetTex = {};
        }
        renderer.Shutdown();
    }
};

void TestHiZOcclusionCullingDeterministicVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestHiZOcclusionCullingDeterministicVulkan...");

    HiZTestSceneContext ctx{};
    IX_TEST_CHECK(ctx.Setup(device, shaders));
    if (!ctx.renderer.SupportsHiZCulling()) {
        ctx.Teardown(device);
        return;
    }

    std::vector<u8>         refPixels{}, f0Pixels{}, f1Pixels{};
    ForwardPlusFrameMetrics refM{}, f0M{}, f1M{};
    GpuCullStats            refS{}, f0S{}, f1S{};

    // Reference without Hi-Z
    IX_TEST_CHECK(ctx.RenderFrame(device, true, false, false, false, refPixels, refM, refS));

    // Frame 0: builds Hi-Z pyramid (no prevHiZ yet)
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, f0Pixels, f0M, f0S));
    const ImageDiffMetrics diff0 = CompareRgbaImages(refPixels, f0Pixels);
    IX_TEST_CHECK(f0M.hiZCullingActive);
    IX_TEST_CHECK(!f0M.hiZTwoPhaseActive);
    IX_TEST_CHECK(diff0.meanChannelDiff == 0.0);

    // Frame 1: steady state with Hi-Z + Two-Phase active
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, f1Pixels, f1M, f1S));
    const ImageDiffMetrics diff1 = CompareRgbaImages(refPixels, f1Pixels);

    IX_LOG_INFO("GpuCullTests",
                "HiZ Occlusion: totalCand=%u visMeshlets=%u hiZCulled=%u hiZDisoccluded=%u "
                "phase2Draws=%u meanDiff=%.6f",
                f1S.totalCandidateMeshlets,
                f1S.visibleMeshletCount,
                f1S.hiZCulledMeshletCount,
                f1S.hiZDisoccludedMeshletCount,
                f1S.phase2DrawCount,
                diff1.meanChannelDiff);

    IX_TEST_CHECK(f1M.hiZCullingActive);
    IX_TEST_CHECK(f1M.hiZTwoPhaseActive);
    IX_TEST_CHECK(f1S.hiZCulledMeshletCount > 0U);
    IX_TEST_CHECK(f1M.hiZCulledMeshlets == f1S.hiZCulledMeshletCount);
    IX_TEST_CHECK(f1S.hiZDisoccludedMeshletCount == 0U);
    IX_TEST_CHECK(f1M.hiZDisoccludedMeshlets == 0U);
    IX_TEST_CHECK(diff1.nonBgCountB > 200U);
    IX_TEST_CHECK(diff1.meanChannelDiff == 0.0);

    ctx.Teardown(device);
    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

void TestHiZTwoPhaseDisocclusionRecoveryVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestHiZTwoPhaseDisocclusionRecoveryVulkan...");

    HiZTestSceneContext ctx{};
    IX_TEST_CHECK(ctx.Setup(device, shaders));
    if (!ctx.renderer.SupportsHiZCulling()) {
        ctx.Teardown(device);
        return;
    }

    auto setWallVisible = [&](bool visible) {
        MeshComponent& mc = ctx.scene.GetRegistry().get<MeshComponent>(ctx.wallEntity);
        mc.visible        = visible;
    };

    // 1. Capture ground-truth reference with wall hidden (no Hi-Z) for both IMR and TBDR
    std::vector<u8>         refNoWallImr{}, refNoWallTbdr{};
    ForwardPlusFrameMetrics tmpM{};
    GpuCullStats            tmpS{};
    setWallVisible(false);
    IX_TEST_CHECK(ctx.RenderFrame(device, true, false, false, false, refNoWallImr, tmpM, tmpS));
    IX_TEST_CHECK(ctx.RenderFrame(device, false, false, false, false, refNoWallTbdr, tmpM, tmpS));

    // 2. IMR Two-Phase disocclusion test: establish occluded state -> remove wall -> 1-frame recovery
    setWallVisible(true);
    std::vector<u8>         f0Pix{}, f1Pix{}, f2Pix{};
    ForwardPlusFrameMetrics f0M{}, f1M{}, f2M{};
    GpuCullStats            f0S{}, f1S{}, f2S{};

    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, f0Pix, f0M, f0S));
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, f1Pix, f1M, f1S));
    IX_TEST_CHECK(f1S.hiZCulledMeshletCount > 0U);

    setWallVisible(false);
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, f2Pix, f2M, f2S));
    const ImageDiffMetrics diffImr = CompareRgbaImages(refNoWallImr, f2Pix);

    IX_LOG_INFO("GpuCullTests",
                "Two-Phase Disocclusion [IMR]: disoccluded=%u phase2Draws=%u finalHiZCulled=%u meanDiff=%.6f",
                f2S.hiZDisoccludedMeshletCount,
                f2S.phase2DrawCount,
                f2S.hiZCulledMeshletCount,
                diffImr.meanChannelDiff);

    IX_TEST_CHECK(f2M.hiZCullingActive && f2M.hiZTwoPhaseActive);
    IX_TEST_CHECK(f2S.hiZDisoccludedMeshletCount > 0U);
    IX_TEST_CHECK(f2M.hiZDisoccludedMeshlets == f2S.hiZDisoccludedMeshletCount);
    IX_TEST_CHECK(f2S.phase2DrawCount > 0U);
    IX_TEST_CHECK(diffImr.meanChannelDiff == 0.0);

    // 3. TBDR Two-Phase disocclusion test (enableDepthPrepass = false, 0 Validation Layer errors)
    setWallVisible(true);
    std::vector<u8>         t0Pix{}, t1Pix{}, t2Pix{};
    ForwardPlusFrameMetrics t0M{}, t1M{}, t2M{};
    GpuCullStats            t0S{}, t1S{}, t2S{};

    IX_TEST_CHECK(ctx.RenderFrame(device, false, true, true, false, t0Pix, t0M, t0S));
    IX_TEST_CHECK(ctx.RenderFrame(device, false, true, true, false, t1Pix, t1M, t1S));
    IX_TEST_CHECK(t1S.hiZCulledMeshletCount > 0U);

    setWallVisible(false);
    IX_TEST_CHECK(ctx.RenderFrame(device, false, true, true, false, t2Pix, t2M, t2S));
    const ImageDiffMetrics diffTbdr = CompareRgbaImages(refNoWallTbdr, t2Pix);

    IX_LOG_INFO("GpuCullTests",
                "Two-Phase Disocclusion [TBDR]: disoccluded=%u phase2Draws=%u finalHiZCulled=%u meanDiff=%.6f",
                t2S.hiZDisoccludedMeshletCount,
                t2S.phase2DrawCount,
                t2S.hiZCulledMeshletCount,
                diffTbdr.meanChannelDiff);

    IX_TEST_CHECK(t2M.hiZCullingActive && t2M.hiZTwoPhaseActive);
    IX_TEST_CHECK(t2S.hiZDisoccludedMeshletCount > 0U);
    IX_TEST_CHECK(t2S.phase2DrawCount > 0U);
    IX_TEST_CHECK(diffTbdr.meanChannelDiff == 0.0);

    ctx.Teardown(device);
    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

void TestFreezeCullingCameraVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestFreezeCullingCameraVulkan...");

    HiZTestSceneContext ctx{};
    IX_TEST_CHECK(ctx.Setup(device, shaders));
    if (!ctx.renderer.SupportsHiZCulling()) {
        ctx.Teardown(device);
        return;
    }

    std::vector<u8>         pix{};
    ForwardPlusFrameMetrics m0{}, m1{}, m2{}, m3{}, m4{};
    GpuCullStats            s0{}, s1{}, s2{}, s3{}, s4{};

    // Establish valid Hi-Z & culling baseline looking at scene
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, pix, m0, s0));
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, pix, m1, s1));
    IX_TEST_CHECK(s1.visibleInstanceCount == 21U); // 1 wall + 16 occluded + 4 visible
    IX_TEST_CHECK(s1.hiZCulledMeshletCount > 0U);

    // Freeze culling camera on current view (false -> true captures snapshot)
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, true, pix, m2, s2));
    IX_TEST_CHECK(m2.cullingCameraFrozen);
    IX_TEST_CHECK(s2.visibleInstanceCount == s1.visibleInstanceCount);
    IX_TEST_CHECK(s2.hiZCulledMeshletCount == s1.hiZCulledMeshletCount);

    // Rotate live camera 180 degrees away into empty space while culling remains frozen
    ctx.cam.SetPosition(Vec3{0.0f, 0.0f, 5.0f});
    ctx.cam.LookAt(Vec3{0.0f, 0.0f, 20.0f});
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, true, pix, m3, s3));

    IX_LOG_INFO("GpuCullTests",
                "Freeze Culling [180-deg away, frozen]: visInst=%u (expected %u) hiZCulled=%u (expected %u)",
                s3.visibleInstanceCount, s1.visibleInstanceCount,
                s3.hiZCulledMeshletCount, s1.hiZCulledMeshletCount);

    IX_TEST_CHECK(m3.cullingCameraFrozen);
    IX_TEST_CHECK(s3.visibleInstanceCount == s1.visibleInstanceCount);
    IX_TEST_CHECK(s3.hiZCulledMeshletCount == s1.hiZCulledMeshletCount);

    // Unfreeze while still looking away into empty space -> culling resumes on live camera (0 visible)
    IX_TEST_CHECK(ctx.RenderFrame(device, true, true, true, false, pix, m4, s4));

    IX_LOG_INFO("GpuCullTests",
                "Freeze Culling [unfrozen, looking away]: visInst=%u culledInst=%u",
                s4.visibleInstanceCount, s4.frustumCulledInstanceCount);

    IX_TEST_CHECK(!m4.cullingCameraFrozen);
    IX_TEST_CHECK(s4.visibleInstanceCount == 0U);
    IX_TEST_CHECK(s4.frustumCulledInstanceCount == 21U);

    ctx.Teardown(device);
    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

void TestIndirectMeshShaderParityVulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestIndirectMeshShaderParityVulkan...");

    if (!device.GetGpuCapabilities().supportsMeshShaders) {
        IX_LOG_INFO("GpuCullTests", "GPU lacks VK_EXT_mesh_shader; skipping TestIndirectMeshShaderParityVulkan.");
        return;
    }
    IX_TEST_CHECK(shaders.HasMeshShaders());
    IX_TEST_CHECK(shaders.HasIndirectMeshShaders());
    if (!shaders.HasMeshShaders() || !shaders.HasIndirectMeshShaders()) {
        return;
    }

    constexpr u32   kW     = 256U;
    constexpr u32   kH     = 144U;
    constexpr usize kBytes = static_cast<usize>(kW) * static_cast<usize>(kH) * 4U;

    HardwareCapabilities hw{};
    hw.gpu = device.GetGpuCapabilities();

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = kW;
    cfg.height                     = kH;
    cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
    cfg.tierPolicy.enableBloom     = false;
    cfg.bloomMipCount              = 0U;
    cfg.iblDesc.envCubemapSize     = 32U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 32U;
    cfg.enableGpuTimestamps        = false;

    ForwardPlusRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(device, cfg, shaders.View()));
    IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());
    IX_TEST_CHECK(renderer.SupportsIndirectMeshShaderPath());
    IX_TEST_CHECK(renderer.SupportsHiZCulling());
    if (!renderer.SupportsIndirectMeshShaderPath()) {
        renderer.Shutdown();
        return;
    }

    const MeshData wallMesh   = CreateUnitCubeMesh();
    const MeshData sphereMesh = CreateUvSphereMesh(24U, 48U, 0.35f);
    const MeshData planeMesh  = CreatePlaneMesh(5.0f, 5.0f);
    const u32      wallId     = renderer.RegisterMesh(wallMesh);
    const u32      sphereId   = renderer.RegisterMesh(sphereMesh);
    const u32      planeId    = renderer.RegisterMesh(planeMesh);
    IX_TEST_CHECK(wallId > 0U && sphereId > 0U && planeId > 0U);

    MaterialData wallMat{};
    wallMat.baseColorFactor = Vec4{0.42f, 0.45f, 0.50f, 1.0f};
    wallMat.metallicFactor  = 0.1f;
    wallMat.roughnessFactor = 0.78f;
    const u32 wallMatId     = renderer.RegisterMaterial(wallMat);

    MaterialData sphereMat{};
    sphereMat.baseColorFactor = Vec4{0.84f, 0.34f, 0.20f, 1.0f};
    sphereMat.metallicFactor  = 0.70f;
    sphereMat.roughnessFactor = 0.30f;
    const u32 sphereMatId     = renderer.RegisterMaterial(sphereMat);

    MaterialData dsMat{};
    dsMat.baseColorFactor = Vec4{0.22f, 0.68f, 0.46f, 1.0f};
    dsMat.metallicFactor  = 0.12f;
    dsMat.roughnessFactor = 0.65f;
    dsMat.doubleSided     = true;
    const u32 dsMatId     = renderer.RegisterMaterial(dsMat);

    Scene scene{};
    // Central occluder wall
    {
        const Entity e = scene.CreateEntity("ParityOccluderWall");
        auto& tf = scene.GetRegistry().get<TransformComponent>(e);
        tf.local.position = Vec3{0.0f, 0.0f, -3.2f};
        tf.local.scale    = Vec3{3.8f, 2.8f, 0.25f};
        tf.dirty          = true;
        scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{wallId, wallMatId, wallMesh.localBounds, true});
    }
    // 16 occluded spheres behind the wall
    for (u32 r = 0U; r < 4U; ++r) {
        for (u32 c = 0U; c < 4U; ++c) {
            const Entity e = scene.CreateEntity("ParityOccludedSphere");
            auto& tf = scene.GetRegistry().get<TransformComponent>(e);
            tf.local.position = Vec3{
                (static_cast<f32>(c) - 1.5f) * 0.48f,
                (static_cast<f32>(r) - 1.5f) * 0.35f,
                -8.5f
            };
            tf.dirty = true;
            scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{sphereId, sphereMatId, sphereMesh.localBounds, true});
        }
    }
    // 4 visible spheres at varying distances (triggers multiple LODs)
    const std::array<Vec3, 4> visPos{{
        Vec3{-0.75f,  0.15f, -1.7f},
        Vec3{ 0.75f, -0.10f, -1.9f},
        Vec3{-2.60f,  0.20f, -5.0f},
        Vec3{ 2.60f, -0.15f, -11.0f}
    }};
    for (const Vec3& p : visPos) {
        const Entity e = scene.CreateEntity("ParityVisibleSphere");
        auto& tf = scene.GetRegistry().get<TransformComponent>(e);
        tf.local.position = p;
        tf.dirty          = true;
        scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{sphereId, sphereMatId, sphereMesh.localBounds, true});
    }
    // Double-sided tilted floor plane (exercises Bucket 1)
    {
        const Entity e = scene.CreateEntity("ParityDoubleSidedPlane");
        auto& tf = scene.GetRegistry().get<TransformComponent>(e);
        tf.local.position = Vec3{0.0f, -1.15f, -4.5f};
        tf.local.rotation = glm::quat(Vec3{math::ToRadians(14.0f), 0.0f, 0.0f});
        tf.dirty          = true;
        scene.GetRegistry().emplace<MeshComponent>(e, MeshComponent{planeId, dsMatId, planeMesh.localBounds, true});
    }
    // Sun light
    {
        const Entity sun = scene.CreateEntity("ParityIndirectSun");
        LightComponent lc{};
        lc.type        = LightType::Directional;
        lc.color       = Vec3{1.0f, 0.96f, 0.90f};
        lc.intensity   = 3.0f;
        lc.castShadows = true;
        auto& tf       = scene.GetRegistry().get<TransformComponent>(sun);
        tf.local.rotation = glm::quat(Vec3{math::ToRadians(-40.0f), math::ToRadians(28.0f), 0.0f});
        tf.dirty          = true;
        scene.GetRegistry().emplace<LightComponent>(sun, lc);
    }
    scene.UpdateWorldTransforms();

    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.15f, 1.0f});
    cam.LookAt(Vec3{0.0f, -0.05f, -5.0f});
    cam.SetPerspective(math::ToRadians(55.0f), static_cast<f32>(kW) / static_cast<f32>(kH), 0.1f, 200.0f);

    const RhiTextureDesc rtDesc{
        kW, kH, 1U, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "IndirectMeshParityTarget"
    };
    const RhiTextureHandle texGpuVert = device.CreateTexture(rtDesc);
    const RhiTextureHandle texIndMesh = device.CreateTexture(rtDesc);
    IX_TEST_CHECK(texGpuVert.IsValid() && texIndMesh.IsValid());

    u32 frameCursor = 0U;
    auto renderSingle = [&](RhiTextureHandle target,
                            GeometryPipelinePath path,
                            ForwardPlusDebugMode debugMode,
                            bool enableDepthPrepass,
                            bool enableHiZ,
                            bool enableTwoPhase,
                            i32 forcedLod,
                            std::vector<u8>& outPixels,
                            ForwardPlusFrameMetrics& outMetrics) {
        ForwardPlusFrameConfig fc{};
        fc.geometryPath             = path;
        fc.debugMode                = debugMode;
        fc.enableDepthPrepass       = enableDepthPrepass;
        fc.enableHiZCulling         = enableHiZ;
        fc.enableTwoPhaseHiZ        = enableTwoPhase;
        fc.forcedLod                = forcedLod;
        fc.enableFrustumCulling     = true;
        fc.enableLodSelection       = true;
        fc.enableMeshletCulling     = true;
        fc.postProcess.bloomEnabled = false;

        const u32 fIdx = frameCursor++;
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, fIdx, target, rtDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, cam, fc));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        IX_TEST_CHECK(renderer.CollectFrameMetrics(fIdx, outMetrics));
        outPixels.assign(kBytes, 0U);
        IX_TEST_CHECK(device.ReadbackTextureData(target, outPixels.data(), outPixels.size(), RhiTextureLayout::ShaderReadOnly));
    };

    // 1. Parity WITHOUT Hi-Z across Pbr+ZPrepass, Pbr+TBDR, MeshletId, and LodLevel
    auto checkNoHiZMode = [&](const char* label, ForwardPlusDebugMode mode, bool prepass, i32 forcedLod) {
        std::vector<u8>         pixVert{}, pixMesh{};
        ForwardPlusFrameMetrics mVert{}, mMesh{};
        renderSingle(texGpuVert, GeometryPipelinePath::PrimaryVertexGpuDriven, mode, prepass, false, false, forcedLod, pixVert, mVert);
        renderSingle(texIndMesh, GeometryPipelinePath::OpportunisticMeshShaderIndirect, mode, prepass, false, false, forcedLod, pixMesh, mMesh);

        const ImageDiffMetrics diff = CompareRgbaImages(pixVert, pixMesh);
        IX_LOG_INFO("GpuCullTests",
                    "IndirectMesh Parity [%s, HiZ=OFF]: meanDiff=%.6f nonBg=%u/%u dispatches=%u single=%u double=%u",
                    label, diff.meanChannelDiff, diff.nonBgCountA, diff.nonBgCountB,
                    mMesh.submittedIndirectMeshTaskDispatches,
                    mMesh.gpuCullStats.singleSidedDrawCount,
                    mMesh.gpuCullStats.doubleSidedDrawCount);

        IX_TEST_CHECK(mVert.gpuDrivenPathActive && !mVert.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mMesh.gpuDrivenPathActive && mMesh.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mMesh.submittedIndirectMeshTaskDispatches == 2U);
        IX_TEST_CHECK(mMesh.gpuCullStats.singleSidedDrawCount > 0U);
        IX_TEST_CHECK(mMesh.gpuCullStats.doubleSidedDrawCount > 0U);
        IX_TEST_CHECK(diff.nonBgCountA > 150U && diff.nonBgCountB > 150U);
        IX_TEST_CHECK(diff.meanChannelDiff == 0.0);
    };

    checkNoHiZMode("Pbr+ZPrepass", ForwardPlusDebugMode::Pbr, true, -1);
    checkNoHiZMode("Pbr+TBDR", ForwardPlusDebugMode::Pbr, false, -1);
    checkNoHiZMode("MeshletId", ForwardPlusDebugMode::MeshletId, true, 0);
    checkNoHiZMode("LodLevel(forced=2)", ForwardPlusDebugMode::LodLevel, true, 2);

    // 2. Parity WITH Hi-Z Two-Phase across Pbr+ZPrepass (IMR) and Pbr+TBDR
    auto checkHiZTwoPhaseMode = [&](const char* label, bool prepass) {
        std::vector<u8>         pixVert0{}, pixVert1{}, pixMesh0{}, pixMesh1{};
        ForwardPlusFrameMetrics mVert0{}, mVert1{}, mMesh0{}, mMesh1{};

        renderer.InvalidateHiZHistory();
        renderSingle(texGpuVert, GeometryPipelinePath::PrimaryVertexGpuDriven, ForwardPlusDebugMode::Pbr, prepass, true, true, -1, pixVert0, mVert0);
        renderSingle(texGpuVert, GeometryPipelinePath::PrimaryVertexGpuDriven, ForwardPlusDebugMode::Pbr, prepass, true, true, -1, pixVert1, mVert1);

        renderer.InvalidateHiZHistory();
        renderSingle(texIndMesh, GeometryPipelinePath::OpportunisticMeshShaderIndirect, ForwardPlusDebugMode::Pbr, prepass, true, true, -1, pixMesh0, mMesh0);
        renderSingle(texIndMesh, GeometryPipelinePath::OpportunisticMeshShaderIndirect, ForwardPlusDebugMode::Pbr, prepass, true, true, -1, pixMesh1, mMesh1);

        const ImageDiffMetrics diff = CompareRgbaImages(pixVert1, pixMesh1);
        IX_LOG_INFO("GpuCullTests",
                    "IndirectMesh Parity [%s, HiZ=2Phase]: meanDiff=%.6f hiZCulled=%u dispatches=(f0=%u,f1=%u)",
                    label, diff.meanChannelDiff, mMesh1.hiZCulledMeshlets,
                    mMesh0.submittedIndirectMeshTaskDispatches,
                    mMesh1.submittedIndirectMeshTaskDispatches);

        IX_TEST_CHECK(mMesh0.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mMesh0.submittedIndirectMeshTaskDispatches == 2U);
        IX_TEST_CHECK(mMesh1.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mMesh1.hiZCullingActive && mMesh1.hiZTwoPhaseActive);
        IX_TEST_CHECK(mMesh1.submittedIndirectMeshTaskDispatches == 4U);
        IX_TEST_CHECK(mMesh1.hiZCulledMeshlets > 0U);
        IX_TEST_CHECK(diff.nonBgCountA > 150U && diff.nonBgCountB > 150U);
        IX_TEST_CHECK(diff.meanChannelDiff == 0.0);
    };

    checkHiZTwoPhaseMode("Pbr+ZPrepass", true);
    checkHiZTwoPhaseMode("Pbr+TBDR", false);

    device.DestroyTexture(texIndMesh);
    device.DestroyTexture(texGpuVert);
    renderer.Shutdown();

    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

void TestIndustrialStressScene2048Vulkan(IRhiDevice& device, const ForwardPlusShaderStorage& shaders) {
    IX_LOG_INFO("GpuCullTests", "Running TestIndustrialStressScene2048Vulkan (2,048+ instances)...");

    constexpr u32 kW = 256U;
    constexpr u32 kH = 144U;

    HardwareCapabilities hw{};
    hw.gpu = device.GetGpuCapabilities();

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = kW;
    cfg.height                     = kH;
    cfg.outputFormat               = RhiFormat::RGBA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
    cfg.tierPolicy.enableBloom     = false;
    cfg.bloomMipCount              = 0U;
    cfg.iblDesc.envCubemapSize     = 32U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 32U;
    cfg.enableGpuTimestamps        = false;

    ForwardPlusRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(device, cfg, shaders.View()));
    IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());
    IX_TEST_CHECK(renderer.SupportsHiZCulling());

    Scene                        scene{};
    IndustrialStressSceneSummary summary{};
    IX_TEST_CHECK(BuildIndustrialStressScene(scene, renderer, IndustrialStressSceneDesc{}, &summary));
    IX_TEST_CHECK(summary.denseSphereEntities == 2048U);
    IX_TEST_CHECK(summary.occluderWallEntities == 16U);
    IX_TEST_CHECK(summary.totalMeshEntities >= 2064U);

    Camera cam{};
    cam.SetPosition(summary.recommendedCameraPos);
    cam.LookAt(summary.recommendedCameraTarget);
    cam.SetPerspective(math::ToRadians(55.0f), static_cast<f32>(kW) / static_cast<f32>(kH), 0.1f, 300.0f);

    const RhiTextureDesc rtDesc{
        kW, kH, 1U, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "IndustrialStress2048Target"
    };
    const RhiTextureHandle targetTex = device.CreateTexture(rtDesc);
    IX_TEST_CHECK(targetTex.IsValid());

    auto submitFrame = [&](u32 frameIdx, GeometryPipelinePath path, ForwardPlusFrameMetrics& outMetrics) {
        ForwardPlusFrameConfig fc{};
        fc.geometryPath             = path;
        fc.enableDepthPrepass       = true;
        fc.enableFrustumCulling     = true;
        fc.enableLodSelection       = true;
        fc.enableMeshletCulling     = true;
        fc.enableHiZCulling         = true;
        fc.enableTwoPhaseHiZ        = true;
        fc.shadows.enabled          = true;
        fc.postProcess.bloomEnabled = false;

        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, frameIdx, targetTex, rtDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, cam, fc));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();
        IX_TEST_CHECK(renderer.CollectFrameMetrics(frameIdx, outMetrics));
    };

    // 3 frames in PrimaryVertexGpuDriven + Hi-Z Two-Phase
    ForwardPlusFrameMetrics m0{}, m1{}, m2{};
    submitFrame(0U, GeometryPipelinePath::PrimaryVertexGpuDriven, m0);
    submitFrame(1U, GeometryPipelinePath::PrimaryVertexGpuDriven, m1);
    submitFrame(2U, GeometryPipelinePath::PrimaryVertexGpuDriven, m2);

    GpuCullStats stats{};
    IX_TEST_CHECK(renderer.ReadbackLatestGpuCullStats(stats));

    IX_LOG_INFO("GpuCullTests",
                "IndustrialStress 2048 [GpuDriven]: meshes=%u visInst=%u frustumCulledInst=%u "
                "candMeshlets=%u visMeshlets=%u hiZCulled=%u disocc=%u overflow=%u indirectDraws=(f0=%u,f2=%u) "
                "lods=[%u/%u/%u/%u]",
                summary.totalMeshEntities,
                stats.visibleInstanceCount,
                stats.frustumCulledInstanceCount,
                stats.totalCandidateMeshlets,
                stats.visibleMeshletCount,
                stats.hiZCulledMeshletCount,
                stats.hiZDisoccludedMeshletCount,
                stats.overflowedDrawCount,
                m0.submittedIndirectDraws,
                m2.submittedIndirectDraws,
                stats.lodInstanceCounts[0], stats.lodInstanceCounts[1],
                stats.lodInstanceCounts[2], stats.lodInstanceCounts[3]);

    IX_TEST_CHECK(m0.gpuDrivenPathActive && m0.submittedIndirectDraws == 2U);
    IX_TEST_CHECK(m2.gpuDrivenPathActive && m2.hiZCullingActive && m2.hiZTwoPhaseActive);
    IX_TEST_CHECK(m2.submittedIndirectDraws == 4U);
    IX_TEST_CHECK(stats.overflowedDrawCount == 0U);
    IX_TEST_CHECK(stats.visibleInstanceCount > 0U);
    IX_TEST_CHECK(stats.frustumCulledInstanceCount > 0U);
    IX_TEST_CHECK(stats.hiZCulledMeshletCount > 0U);

    // Optional 1 frame in OpportunisticMeshShaderIndirect + Hi-Z if GPU supports VK_EXT_mesh_shader
    if (device.GetGpuCapabilities().supportsMeshShaders && renderer.SupportsIndirectMeshShaderPath()) {
        ForwardPlusFrameMetrics mInd{};
        submitFrame(3U, GeometryPipelinePath::OpportunisticMeshShaderIndirect, mInd);

        GpuCullStats indStats{};
        IX_TEST_CHECK(renderer.ReadbackLatestGpuCullStats(indStats));
        IX_LOG_INFO("GpuCullTests",
                    "IndustrialStress 2048 [MeshShaderIndirect]: visInst=%u hiZCulled=%u overflow=%u dispatches=%u",
                    indStats.visibleInstanceCount,
                    indStats.hiZCulledMeshletCount,
                    indStats.overflowedDrawCount,
                    mInd.submittedIndirectMeshTaskDispatches);

        IX_TEST_CHECK(mInd.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mInd.hiZCullingActive);
        IX_TEST_CHECK(mInd.submittedIndirectMeshTaskDispatches >= 2U);
        IX_TEST_CHECK(indStats.overflowedDrawCount == 0U);
        IX_TEST_CHECK(indStats.visibleInstanceCount > 0U);
        IX_TEST_CHECK(indStats.hiZCulledMeshletCount > 0U);
    }

    device.DestroyTexture(targetTex);
    renderer.Shutdown();

    const RhiResourceStats rs = device.GetResourceStats();
    IX_TEST_CHECK(!rs.HasLeaks());
    IX_TEST_CHECK(rs.allocatedGpuBytes == 0U);
}

#endif // IXION_GPU_CULL_HAS_VULKAN

} // namespace

int main() {
    IX_LOG_INFO("GpuCullTests", "Running Ixion GPU-Driven Culling test suite...");

    TestGpuCullingSystemAndRendererNullRhi();
    TestHiZPyramidAndTwoPhaseNullRhi();
    TestIndustrialStressSceneIxSceneRoundtripNullRhi();

#if defined(IXION_GPU_CULL_HAS_VULKAN)
    {
        ForwardPlusShaderStorage shaders{};
        std::string                loadErr{};
        const bool loaded = LoadForwardPlusShadersFromDirectory(
            std::filesystem::path(IXION_RENDER_SHADER_DIR), shaders, &loadErr);
        IX_TEST_CHECK(loaded);
        IX_TEST_CHECK(shaders.HasGpuDrivenShaders());
        IX_TEST_CHECK(shaders.HasHiZShader());

        if (loaded && shaders.HasGpuDrivenShaders()) {
            RhiDeviceDesc vkDesc{};
            vkDesc.preferredBackend  = RhiBackend::Vulkan;
            vkDesc.appName           = "IxionGpuCullVulkanTests";
            vkDesc.enableValidation  = true;
            vkDesc.preferDiscreteGpu = true;

            std::unique_ptr<IRhiDevice> vkDevice = CreateRhiDevice(vkDesc);
            if (vkDevice && vkDevice->GetBackend() == RhiBackend::Vulkan) {
                TestGpuCullDeterministicComputeVulkan(*vkDevice, shaders);
                TestGpuCullDoubleSidedAndFallbackVulkan(*vkDevice, shaders);
                TestGpuDrivenVisualParityVulkan(*vkDevice, shaders);
                TestHiZPyramidOddResolutionVulkan(*vkDevice, shaders);
                TestHiZOcclusionCullingDeterministicVulkan(*vkDevice, shaders);
                TestHiZTwoPhaseDisocclusionRecoveryVulkan(*vkDevice, shaders);
                TestFreezeCullingCameraVulkan(*vkDevice, shaders);
                TestIndirectMeshShaderParityVulkan(*vkDevice, shaders);
                TestIndustrialStressScene2048Vulkan(*vkDevice, shaders);
            } else {
                IX_LOG_WARN("GpuCullTests", "Vulkan device unavailable; skipping GPU Vulkan sub-tests.");
            }
        }
    }
#endif

    if (g_failedChecks == 0) {
        IX_LOG_INFO("GpuCullTests", "ALL GPU CULL TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("GpuCullTests", "GPU CULL TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
