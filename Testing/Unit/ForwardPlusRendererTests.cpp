#include <ixion/core/Capabilities.h>
#include <ixion/core/Log.h>
#include <ixion/core/MathUtils.h>
#include <ixion/engine/AssetLoader.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshComponent.h>
#include <ixion/engine/MeshData.h>
#include <ixion/engine/MeshOptimizer.h>
#include <ixion/engine/MeshletData.h>
#include <ixion/engine/Scene.h>
#include <ixion/render/ForwardPlusRenderer.h>
#include <ixion/render/IndustrialStressScene.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <cstdio>
#include <cstring>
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

constexpr const char* kMinimalSceneGltf = R"json({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "name": "NullTestScene", "nodes": [0] } ],
  "nodes": [
    { "name": "RootTri", "translation": [0.0, 0.0, 0.0], "mesh": 0 }
  ],
  "buffers": [
    {
      "byteLength": 104,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAgD8AAIA/AACAPwAAAAAAAAAAAAABAAIAAAA="
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,  "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 6,  "target": 34963 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "materials": [
    {
      "name": "NullPbrMat",
      "pbrMetallicRoughness": {
        "baseColorFactor": [0.9, 0.5, 0.2, 1.0],
        "metallicFactor": 0.5,
        "roughnessFactor": 0.4
      }
    }
  ],
  "meshes": [
    {
      "name": "NullTriMesh",
      "primitives": [
        { "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 }, "indices": 3, "material": 0 }
      ]
    }
  ]
})json";

void TestForwardPlusRendererNullRhi() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionForwardPlusRendererTests";
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }

    // Swapchain with enableDepth = false (matches ForwardPlusSandbox contract)
    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle.backend = WsiBackend::Headless;
    scDesc.width                = 640U;
    scDesc.height               = 360U;
    scDesc.preferredFormat      = RhiFormat::BGRA8_SRGB;
    scDesc.presentMode          = RhiPresentMode::Mailbox;
    scDesc.enableDepth          = false;

    auto swapchain = device->CreateSwapchain(scDesc);
    IX_TEST_CHECK(swapchain != nullptr);
    if (!swapchain) {
        return;
    }
    IX_TEST_CHECK(!swapchain->HasDepthBuffer());

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};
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

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = 640U;
    cfg.height                     = 360U;
    cfg.outputFormat               = RhiFormat::BGRA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
    cfg.bloomMipCount              = 4U;
    cfg.iblDesc.envCubemapSize     = 32U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 32U;
    cfg.enableGpuTimestamps        = true;

    ForwardPlusRenderer renderer;
    IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));
    IX_TEST_CHECK(renderer.IsInitialized());
    IX_TEST_CHECK(renderer.GetMaterialCount() == 1U); // Default material at slot 0

    // Load glTF scene, upload assets, populate ECS, and swap HDR environment
    GltfSceneData gltfScene{};
    std::string   err{};
    IX_TEST_CHECK(LoadGltfSceneFromMemory(
        std::span<const u8>(reinterpret_cast<const u8*>(kMinimalSceneGltf), std::strlen(kMinimalSceneGltf)),
        {},
        gltfScene,
        &err));

    const GltfUploadResult upload = renderer.UploadGltfSceneAssets(gltfScene);
    IX_TEST_CHECK(upload.success);
    IX_TEST_CHECK(upload.uploadedMeshes == 1U);
    IX_TEST_CHECK(upload.uploadedMaterials == 1U);

    Scene scene{};
    IX_TEST_CHECK(PopulateSceneFromGltf(gltfScene, scene));

    // Add a procedural UV sphere and local point lights + directional sun
    const MeshData sphereMesh = CreateUvSphereMesh(12U, 16U, 0.5f);
    const u32      sphereId   = renderer.RegisterMesh(sphereMesh);
    IX_TEST_CHECK(sphereId == 2U);

    const Entity sphereEnt = scene.CreateEntity("TestSphere");
    scene.GetRegistry().get<TransformComponent>(sphereEnt).local.position = Vec3{0.5f, 0.5f, 0.0f};
    scene.GetRegistry().emplace<MeshComponent>(sphereEnt, MeshComponent{sphereId, 0U, sphereMesh.localBounds, true});

    const Entity farCulledEnt = scene.CreateEntity("BehindCameraSphere");
    scene.GetRegistry().get<TransformComponent>(farCulledEnt).local.position = Vec3{0.0f, 0.0f, 40.0f};
    scene.GetRegistry().emplace<MeshComponent>(farCulledEnt, MeshComponent{sphereId, 0U, sphereMesh.localBounds, true});

    const Entity pointLightEnt = scene.CreateEntity("PointLight");
    scene.GetRegistry().get<TransformComponent>(pointLightEnt).local.position = Vec3{0.0f, 2.0f, 1.0f};
    LightComponent pl{};
    pl.type      = LightType::Point;
    pl.intensity = 5.0f;
    pl.range     = 10.0f;
    scene.GetRegistry().emplace<LightComponent>(pointLightEnt, pl);
    scene.UpdateWorldTransforms();

    IX_TEST_CHECK(renderer.SetEnvironmentHdr(CreateProceduralSkyHdrImage(32U, 16U)));

    Camera camera;
    camera.SetPosition(Vec3{0.5f, 0.5f, 4.0f});
    camera.LookAt(Vec3{0.5f, 0.5f, 0.0f});
    camera.SetPerspective(math::ToRadians(60.0f), 640.0f / 360.0f, 0.1f, 100.0f);

    ForwardPlusFrameConfig frameCfg{};
    frameCfg.enableDepthPrepass       = true;
    frameCfg.shadows.enabled          = true;
    frameCfg.postProcess.bloomEnabled = true;

    // 1. RenderToSwapchain (IMR mode)
    {
        u32 imgIdx = 0U;
        IX_TEST_CHECK(swapchain->AcquireNextImage(imgIdx) == RhiResult::Success);
        const u32 fIdx = swapchain->GetCurrentFrameIndex();
        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToSwapchain(*cmd, *swapchain, imgIdx, scene, camera, frameCfg));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, swapchain.get(), imgIdx));
        IX_TEST_CHECK(swapchain->Present(imgIdx) == RhiResult::Success);

        ForwardPlusFrameMetrics metrics{};
        IX_TEST_CHECK(renderer.CollectFrameMetrics(fIdx, metrics));
        IX_TEST_CHECK(metrics.submittedMeshes == 2U);
        IX_TEST_CHECK(metrics.culledMeshes == 1U);
        IX_TEST_CHECK(metrics.shadowCasters == 3U);
        IX_TEST_CHECK(metrics.activeLocalLights == 1U);
        IX_TEST_CHECK(metrics.executedGraphPasses >= 10U);
    }

    // 2. RenderToSwapchain (TBDR mode, ZPrepass OFF)
    {
        frameCfg.enableDepthPrepass = false;
        u32 imgIdx = 0U;
        IX_TEST_CHECK(swapchain->AcquireNextImage(imgIdx) == RhiResult::Success);
        const u32 fIdx = swapchain->GetCurrentFrameIndex();
        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToSwapchain(*cmd, *swapchain, imgIdx, scene, camera, frameCfg));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, swapchain.get(), imgIdx));
        IX_TEST_CHECK(swapchain->Present(imgIdx) == RhiResult::Success);

        ForwardPlusFrameMetrics metrics{};
        IX_TEST_CHECK(renderer.CollectFrameMetrics(fIdx, metrics));
        IX_TEST_CHECK(metrics.executedGraphPasses >= 9U);
    }

    // 3. OnResize(800, 600) + RenderToTexture (Editor Viewport path)
    IX_TEST_CHECK(renderer.OnResize(800U, 600U));
    IX_TEST_CHECK(renderer.GetWidth() == 800U && renderer.GetHeight() == 600U);
    IX_TEST_CHECK(!renderer.OnResize(0U, 600U)); // Degenerate resize rejected cleanly
    camera.SetAspectRatio(800.0f / 600.0f);

    const RhiTextureDesc offscreenDesc{
        800U, 600U, 1U, RhiFormat::BGRA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "EditorViewportTarget"
    };
    const RhiTextureHandle offscreenTex = device->CreateTexture(offscreenDesc);
    IX_TEST_CHECK(offscreenTex.IsValid());

    {
        frameCfg.enableDepthPrepass = true;
        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, 0U, offscreenTex, offscreenDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, camera, frameCfg));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

        ForwardPlusFrameMetrics metrics{};
        IX_TEST_CHECK(renderer.CollectFrameMetrics(0U, metrics));
        IX_TEST_CHECK(metrics.submittedMeshes == 2U);
        IX_TEST_CHECK(metrics.executedGraphPasses >= 10U);
    }

    // 4. M6-2: SupportsWireframe, RenderToTexture with wireframe=true, and live GetMaterialData / UpdateMaterial
    IX_TEST_CHECK(renderer.SupportsWireframe());
    IX_TEST_CHECK(renderer.GetMaterialData(0U) == nullptr);
    IX_TEST_CHECK(renderer.GetMaterialData(999U) == nullptr);
    const MaterialData* mat1 = renderer.GetMaterialData(1U);
    IX_TEST_CHECK(mat1 != nullptr);
    if (mat1 != nullptr) {
        MaterialData edited    = *mat1;
        edited.metallicFactor  = 2.5f;  // Out-of-range -> sanitized to 1.0f
        edited.roughnessFactor = 0.0f;  // Below kMinMaterialRoughness -> sanitized
        edited.emissiveFactor  = Vec3{3.0f, 1.5f, 0.5f};
        edited.doubleSided     = true;
        IX_TEST_CHECK(renderer.UpdateMaterial(1U, edited));
        IX_TEST_CHECK(!renderer.UpdateMaterial(0U, edited));
        IX_TEST_CHECK(!renderer.UpdateMaterial(999U, edited));

        const MaterialData* updated = renderer.GetMaterialData(1U);
        IX_TEST_CHECK(updated != nullptr);
        if (updated != nullptr) {
            IX_TEST_CHECK(updated->metallicFactor == 1.0f);
            IX_TEST_CHECK(updated->roughnessFactor >= kMinMaterialRoughness);
            IX_TEST_CHECK(updated->emissiveFactor.x == 3.0f);
            IX_TEST_CHECK(updated->doubleSided);
        }
    }

    {
        frameCfg.enableDepthPrepass = true;
        frameCfg.wireframe          = true;
        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, 1U, offscreenTex, offscreenDesc,
            RhiTextureLayout::ShaderReadOnly, RhiTextureLayout::ShaderReadOnly,
            scene, camera, frameCfg));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

        ForwardPlusFrameMetrics metrics{};
        IX_TEST_CHECK(renderer.CollectFrameMetrics(1U, metrics));
        IX_TEST_CHECK(metrics.submittedMeshes == 2U);
    }

    // Strict teardown and zero-leak verification
    device->DestroyTexture(offscreenTex);
    renderer.Shutdown();
    swapchain.reset();

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.liveBuffers == 0U);
    IX_TEST_CHECK(stats.liveTextures == 0U);
    IX_TEST_CHECK(stats.liveShaders == 0U);
    IX_TEST_CHECK(stats.livePipelines == 0U);
    IX_TEST_CHECK(stats.liveSamplers == 0U);
    IX_TEST_CHECK(stats.liveDescriptorLayouts == 0U);
    IX_TEST_CHECK(stats.liveDescriptorSets == 0U);
    IX_TEST_CHECK(stats.liveQueryPools == 0U);
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestMeshletLodAndCullingNullRhi() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionMeshletLodNullTests";
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};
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

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = 1280U;
    cfg.height                     = 720U;
    cfg.outputFormat               = RhiFormat::BGRA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
    cfg.bloomMipCount              = 4U;
    cfg.iblDesc.envCubemapSize     = 32U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 32U;
    cfg.enableGpuTimestamps        = true;

    ForwardPlusRenderer renderer;
    IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));

    // Reject invalid OptimizedMeshData cleanly
    {
        OptimizedMeshData invalidOpt{};
        IX_TEST_CHECK(renderer.RegisterOptimizedMesh(invalidOpt) == 0U);
    }

    // Build & register dense UV sphere (32x64)
    const MeshData    denseSphere = CreateUvSphereMesh(32U, 64U, 0.5f);
    OptimizedMeshData optSphere{};
    std::string       optErr{};
    IX_TEST_CHECK(BuildOptimizedMesh(denseSphere, optSphere, {}, &optErr));
    const u32 optSphereId = renderer.RegisterOptimizedMesh(optSphere);
    IX_TEST_CHECK(optSphereId > 0U);
    IX_TEST_CHECK(renderer.GetMeshLodCount(optSphereId) >= 3U);
    IX_TEST_CHECK(renderer.GetMeshTotalMeshletCount(optSphereId) > 10U);
    IX_TEST_CHECK(renderer.GetMeshLodMeshletCount(optSphereId, 0U) > 1U);
    IX_TEST_CHECK(renderer.GetMeshLodCount(0U) == 0U);
    IX_TEST_CHECK(renderer.GetMeshLodCount(999U) == 0U);

    Scene scene{};
    const Entity sphereEnt = scene.CreateEntity("DenseOptSphere");
    scene.GetRegistry().emplace<MeshComponent>(sphereEnt, MeshComponent{optSphereId, 0U, optSphere.localBounds, true});
    scene.UpdateWorldTransforms();

    const RhiTextureDesc targetDesc{
        1280U, 720U, 1U, RhiFormat::BGRA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "MeshletNullTarget"
    };
    const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
    IX_TEST_CHECK(targetTex.IsValid());

    Camera cam{};
    cam.SetPerspective(math::ToRadians(60.0f), 1280.0f / 720.0f, 0.1f, 300.0f);

    auto runFrame = [&](u32 frameIdx, const Vec3& camPos, const ForwardPlusFrameConfig& fc, ForwardPlusFrameMetrics& outM) {
        cam.SetPosition(camPos);
        cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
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

    // 1. Close camera (z = 2.0f) in PBR mode with meshlet culling ON -> LOD 0 + backface cone culling + coalesced draws
    ForwardPlusFrameConfig fc{};
    fc.debugMode            = ForwardPlusDebugMode::Pbr;
    fc.enableDepthPrepass   = true;
    fc.enableLodSelection   = true;
    fc.forcedLod            = -1;
    fc.enableMeshletCulling = true;

    ForwardPlusFrameMetrics mClosePbr{};
    runFrame(0U, Vec3{0.0f, 0.0f, 2.0f}, fc, mClosePbr);
    IX_TEST_CHECK(mClosePbr.submittedMeshes == 1U);
    IX_TEST_CHECK(mClosePbr.lodEntityCounts[0] == 1U);
    IX_TEST_CHECK(mClosePbr.totalMeshlets == renderer.GetMeshLodMeshletCount(optSphereId, 0U));
    IX_TEST_CHECK(mClosePbr.totalMeshlets > 0U);
    IX_TEST_CHECK(mClosePbr.visibleMeshlets > 0U);
    IX_TEST_CHECK(mClosePbr.culledMeshlets > 0U);
    IX_TEST_CHECK(mClosePbr.visibleMeshlets + mClosePbr.culledMeshlets == mClosePbr.totalMeshlets);
    IX_TEST_CHECK(mClosePbr.submittedMeshletDraws > 0U);

    // 2. Same close camera in MeshletId mode -> 1 draw per visible meshlet (> coalesced PBR draws)
    fc.debugMode = ForwardPlusDebugMode::MeshletId;
    ForwardPlusFrameMetrics mCloseMeshletId{};
    runFrame(1U, Vec3{0.0f, 0.0f, 2.0f}, fc, mCloseMeshletId);
    IX_TEST_CHECK(mCloseMeshletId.visibleMeshlets == mClosePbr.visibleMeshlets);
    IX_TEST_CHECK(mCloseMeshletId.submittedMeshletDraws == mCloseMeshletId.visibleMeshlets);
    IX_TEST_CHECK(mClosePbr.submittedMeshletDraws < mCloseMeshletId.submittedMeshletDraws);

    // 3. Same close camera in PBR mode with meshlet culling OFF -> 0 culled, single coalesced draw
    fc.debugMode            = ForwardPlusDebugMode::Pbr;
    fc.enableMeshletCulling = false;
    ForwardPlusFrameMetrics mNoCull{};
    runFrame(0U, Vec3{0.0f, 0.0f, 2.0f}, fc, mNoCull);
    IX_TEST_CHECK(mNoCull.culledMeshlets == 0U);
    IX_TEST_CHECK(mNoCull.visibleMeshlets == mNoCull.totalMeshlets);
    IX_TEST_CHECK(mNoCull.submittedMeshletDraws == 1U);

    // 4. Far camera (z = 80.0f) -> automatic selection picks coarse LOD > 0
    fc.enableMeshletCulling = true;
    ForwardPlusFrameMetrics mFar{};
    runFrame(1U, Vec3{0.0f, 0.0f, 80.0f}, fc, mFar);
    const u32 coarseCount = mFar.lodEntityCounts[1] + mFar.lodEntityCounts[2] + mFar.lodEntityCounts[3];
    IX_TEST_CHECK(mFar.lodEntityCounts[0] == 0U);
    IX_TEST_CHECK(coarseCount == 1U);

    // 5. Forced LOD = 2 at close camera overrides automatic selection
    fc.forcedLod = 2;
    fc.debugMode = ForwardPlusDebugMode::LodLevel;
    ForwardPlusFrameMetrics mForcedLod2{};
    runFrame(0U, Vec3{0.0f, 0.0f, 2.0f}, fc, mForcedLod2);
    IX_TEST_CHECK(mForcedLod2.lodEntityCounts[2] == 1U);
    IX_TEST_CHECK(mForcedLod2.totalMeshlets == renderer.GetMeshLodMeshletCount(optSphereId, 2U));

    IX_LOG_INFO("Tests",
                "[MeshletLodNullRHI] close(LOD0): meshlets=%u/%u (culled=%u) pbrDraws=%u meshletIdDraws=%u | farLods=[%u/%u/%u/%u] | forcedLod2Meshlets=%u",
                mClosePbr.visibleMeshlets,
                mClosePbr.totalMeshlets,
                mClosePbr.culledMeshlets,
                mClosePbr.submittedMeshletDraws,
                mCloseMeshletId.submittedMeshletDraws,
                mFar.lodEntityCounts[0],
                mFar.lodEntityCounts[1],
                mFar.lodEntityCounts[2],
                mFar.lodEntityCounts[3],
                mForcedLod2.totalMeshlets);

    device->DestroyTexture(targetTex);
    renderer.Shutdown();

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.liveBuffers == 0U);
    IX_TEST_CHECK(stats.liveTextures == 0U);
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestMeshShaderOpportunisticAndTierFallbackNullRhi() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionMeshShaderPolicyTests";
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }
    IX_TEST_CHECK(device->GetGpuCapabilities().supportsMeshShaders);

    const std::array<u32, 4> dummySpirv{0x07230203U, 0x00010600U, 0U, 0U};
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
    shaders.meshletTask               = dummySpirv;
    shaders.meshletMesh               = dummySpirv;
    shaders.meshletDepthMesh          = dummySpirv;
    shaders.gpuCullMeshletsComp       = dummySpirv;
    shaders.forwardPlusGpuDrivenVert  = dummySpirv;
    shaders.depthPrepassGpuDrivenVert = dummySpirv;
    shaders.hiZDownsampleComp         = dummySpirv;
    shaders.meshletIndirectTask       = dummySpirv;
    shaders.meshletIndirectMesh       = dummySpirv;
    shaders.meshletIndirectDepthMesh  = dummySpirv;
    IX_TEST_CHECK(shaders.IsValid());
    IX_TEST_CHECK(shaders.HasMeshShaders());
    IX_TEST_CHECK(shaders.HasGpuDrivenShaders());
    IX_TEST_CHECK(shaders.HasIndirectMeshShaders());
    IX_TEST_CHECK(std::strcmp(ToString(GeometryPipelinePath::OpportunisticMeshShaderIndirect),
                              "MeshShaderIndirect") == 0);

    const MeshData denseSphere = CreateUvSphereMesh(32U, 64U, 0.5f);
    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 2.5f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetPerspective(math::ToRadians(60.0f), 1280.0f / 720.0f, 0.1f, 300.0f);

    const RhiTextureDesc targetDesc{
        1280U, 720U, 1U, RhiFormat::BGRA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "MeshPolicyTarget"
    };

    // Case A: Tier 2 (allowMeshShaders = true) -> OpportunisticMeshShader active, PrimaryVertex switches cleanly
    {
        HardwareCapabilities hw{};
        hw.gpu.probed              = true;
        hw.gpu.supportsVulkan      = true;
        hw.gpu.supportsMeshShaders = true;
        hw.gpu.isTbdr              = false;

        ForwardPlusRendererConfig cfg{};
        cfg.width                      = 1280U;
        cfg.height                     = 720U;
        cfg.outputFormat               = RhiFormat::BGRA8_SRGB;
        cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
        cfg.bloomMipCount              = 4U;
        cfg.iblDesc.envCubemapSize     = 32U;
        cfg.iblDesc.irradianceSize     = 16U;
        cfg.iblDesc.prefilterSize      = 32U;
        cfg.iblDesc.prefilterMipLevels = 4U;
        cfg.iblDesc.brdfLutSize        = 32U;
        cfg.enableGpuTimestamps        = true;
        IX_TEST_CHECK(cfg.tierPolicy.allowMeshShaders);

        ForwardPlusRenderer renderer{};
        IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));
        IX_TEST_CHECK(renderer.SupportsMeshShaderPath());
        IX_TEST_CHECK(renderer.SupportsIndirectMeshShaderPath());
        IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());

        const u32 sphereId = renderer.RegisterMesh(denseSphere);
        IX_TEST_CHECK(sphereId > 0U);

        Scene scene{};
        const Entity ent = scene.CreateEntity("Tier2Sphere");
        scene.GetRegistry().emplace<MeshComponent>(ent, MeshComponent{sphereId, 0U, denseSphere.localBounds, true});
        scene.UpdateWorldTransforms();

        const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
        IX_TEST_CHECK(targetTex.IsValid());

        auto runPath = [&](u32 frameIdx, GeometryPipelinePath path, ForwardPlusFrameMetrics& outM) {
            ForwardPlusFrameConfig fc{};
            fc.geometryPath         = path;
            fc.enableDepthPrepass   = true;
            fc.enableMeshletCulling = true;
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

        ForwardPlusFrameMetrics mMesh{};
        runPath(0U, GeometryPipelinePath::OpportunisticMeshShader, mMesh);
        IX_TEST_CHECK(mMesh.meshShaderPathActive);
        IX_TEST_CHECK(mMesh.submittedMeshTaskDispatches >= 1U);
        IX_TEST_CHECK(mMesh.totalMeshlets > 0U);
        IX_TEST_CHECK(mMesh.visibleMeshlets == mMesh.totalMeshlets);

        ForwardPlusFrameMetrics mPrimary{};
        runPath(1U, GeometryPipelinePath::PrimaryVertex, mPrimary);
        IX_TEST_CHECK(!mPrimary.meshShaderPathActive);
        IX_TEST_CHECK(!mPrimary.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mPrimary.submittedMeshTaskDispatches == 0U);
        IX_TEST_CHECK(mPrimary.submittedMeshletDraws > 0U);

        ForwardPlusFrameMetrics mIndirectMesh{};
        runPath(0U, GeometryPipelinePath::OpportunisticMeshShaderIndirect, mIndirectMesh);
        IX_TEST_CHECK(mIndirectMesh.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mIndirectMesh.gpuDrivenPathActive);
        IX_TEST_CHECK(!mIndirectMesh.meshShaderPathActive);
        IX_TEST_CHECK(mIndirectMesh.submittedIndirectMeshTaskDispatches == 2U);
        IX_TEST_CHECK(mIndirectMesh.submittedIndirectDraws == 0U);

        device->DestroyTexture(targetTex);
        renderer.Shutdown();

        const RhiResourceStats stats = device->GetResourceStats();
        IX_TEST_CHECK(!stats.HasLeaks());
        IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
    }

    // Case B: Tier 1 with allowMeshShaders = false -> Mandatory automatic fallback (ADR-004 / ADR-005)
    {
        HardwareCapabilities hw{};
        hw.gpu.probed              = true;
        hw.gpu.supportsVulkan      = true;
        hw.gpu.supportsMeshShaders = false;
        hw.gpu.isTbdr              = true;

        ForwardPlusRendererConfig cfg{};
        cfg.width                      = 1280U;
        cfg.height                     = 720U;
        cfg.outputFormat               = RhiFormat::BGRA8_SRGB;
        cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier1, hw);
        cfg.bloomMipCount              = 4U;
        cfg.iblDesc.envCubemapSize     = 32U;
        cfg.iblDesc.irradianceSize     = 16U;
        cfg.iblDesc.prefilterSize      = 32U;
        cfg.iblDesc.prefilterMipLevels = 4U;
        cfg.iblDesc.brdfLutSize        = 32U;
        cfg.enableGpuTimestamps        = true;
        IX_TEST_CHECK(!cfg.tierPolicy.allowMeshShaders);

        ForwardPlusRenderer renderer{};
        IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));
        IX_TEST_CHECK(!renderer.SupportsMeshShaderPath());
        IX_TEST_CHECK(!renderer.SupportsIndirectMeshShaderPath());

        const u32 sphereId = renderer.RegisterMesh(denseSphere);
        IX_TEST_CHECK(sphereId > 0U);

        Scene scene{};
        const Entity ent = scene.CreateEntity("Tier1Sphere");
        scene.GetRegistry().emplace<MeshComponent>(ent, MeshComponent{sphereId, 0U, denseSphere.localBounds, true});
        scene.UpdateWorldTransforms();

        const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
        IX_TEST_CHECK(targetTex.IsValid());

        auto runPath = [&](u32 frameIdx, GeometryPipelinePath path, ForwardPlusFrameMetrics& outM) {
            ForwardPlusFrameConfig fc{};
            fc.geometryPath         = path;
            fc.enableDepthPrepass   = false;
            fc.enableMeshletCulling = true;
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

        ForwardPlusFrameMetrics mAuto{};
        runPath(0U, GeometryPipelinePath::Auto, mAuto);
        IX_TEST_CHECK(!mAuto.meshShaderPathActive);
        IX_TEST_CHECK(mAuto.submittedMeshTaskDispatches == 0U);

        ForwardPlusFrameMetrics mForcedMeshFallback{};
        runPath(1U, GeometryPipelinePath::OpportunisticMeshShader, mForcedMeshFallback);
        IX_TEST_CHECK(!mForcedMeshFallback.meshShaderPathActive);
        IX_TEST_CHECK(mForcedMeshFallback.submittedMeshTaskDispatches == 0U);
        IX_TEST_CHECK(mForcedMeshFallback.submittedMeshletDraws > 0U);

        // Tier 1 also supports the universal PrimaryVertexGpuDriven compute path
        IX_TEST_CHECK(renderer.SupportsGpuDrivenPath());
        ForwardPlusFrameMetrics mGpuDriven{};
        runPath(0U, GeometryPipelinePath::PrimaryVertexGpuDriven, mGpuDriven);
        IX_TEST_CHECK(mGpuDriven.gpuDrivenPathActive);
        IX_TEST_CHECK(!mGpuDriven.meshShaderPathActive);
        IX_TEST_CHECK(!mGpuDriven.indirectMeshShaderPathActive);
        IX_TEST_CHECK(mGpuDriven.submittedIndirectDraws == 2U);

        // Requesting OpportunisticMeshShaderIndirect on Tier 1 falls back cleanly to PrimaryVertexGpuDriven
        ForwardPlusFrameMetrics mIndFallback{};
        runPath(1U, GeometryPipelinePath::OpportunisticMeshShaderIndirect, mIndFallback);
        IX_TEST_CHECK(!mIndFallback.indirectMeshShaderPathActive);
        IX_TEST_CHECK(!mIndFallback.meshShaderPathActive);
        IX_TEST_CHECK(mIndFallback.gpuDrivenPathActive);
        IX_TEST_CHECK(mIndFallback.submittedIndirectDraws == 2U);
        IX_TEST_CHECK(mIndFallback.submittedIndirectMeshTaskDispatches == 0U);

        device->DestroyTexture(targetTex);
        renderer.Shutdown();

        const RhiResourceStats stats = device->GetResourceStats();
        IX_TEST_CHECK(!stats.HasLeaks());
        IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
    }
}

void TestIndustrialStressSceneCompactNullRhi() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    devDesc.appName          = "IxionIndustrialStressNullTests";
    auto device = CreateRhiDevice(devDesc);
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
    shaders.gpuCullMeshletsComp       = dummySpirv;
    shaders.forwardPlusGpuDrivenVert  = dummySpirv;
    shaders.depthPrepassGpuDrivenVert = dummySpirv;
    shaders.hiZDownsampleComp         = dummySpirv;

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = 320U;
    cfg.height                     = 180U;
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

    Scene                        scene{};
    IndustrialStressSceneDesc    desc{};
    desc.gridX                   = 4U;
    desc.gridZ                   = 4U;
    desc.levelsY                 = 1U;
    desc.occluderWallCount       = 4U;
    desc.dynamicPointLights      = 4U;
    desc.includeFloorAndBeacons  = true;

    IndustrialStressSceneSummary summary{};
    IX_TEST_CHECK(BuildIndustrialStressScene(scene, renderer, desc, &summary));
    IX_TEST_CHECK(summary.denseSphereEntities == 16U);
    IX_TEST_CHECK(summary.occluderWallEntities == 4U);
    IX_TEST_CHECK(summary.totalMeshEntities == 25U); // 16 spheres + 4 walls + 1 floor + 4 beacons
    IX_TEST_CHECK(summary.pointLightEntities == 4U);
    IX_TEST_CHECK(summary.sphereMeshAssetId > 0U && summary.cubeMeshAssetId > 0U);
    IX_TEST_CHECK(summary.sceneBounds.IsValid());

    Camera cam{};
    cam.SetPosition(summary.recommendedCameraPos);
    cam.LookAt(summary.recommendedCameraTarget);
    cam.SetPerspective(math::ToRadians(55.0f), 320.0f / 180.0f, 0.1f, 200.0f);

    const RhiTextureDesc targetDesc{
        320U, 180U, 1U, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "CompactStressNullTarget"
    };
    const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
    IX_TEST_CHECK(targetTex.IsValid());

    for (u32 f = 0U; f < 2U; ++f) {
        ForwardPlusFrameConfig fc{};
        fc.geometryPath           = GeometryPipelinePath::PrimaryVertexGpuDriven;
        fc.enableDepthPrepass     = true;
        fc.enableHiZCulling       = true;
        fc.enableTwoPhaseHiZ      = true;
        fc.postProcess.bloomEnabled = false;

        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, f, targetTex, targetDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, cam, fc));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));

        ForwardPlusFrameMetrics metrics{};
        IX_TEST_CHECK(renderer.CollectFrameMetrics(f, metrics));
        IX_TEST_CHECK(metrics.gpuDrivenPathActive);
        IX_TEST_CHECK(metrics.submittedMeshes == 25U);
    }

    device->DestroyTexture(targetTex);
    renderer.Shutdown();

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion ForwardPlusRenderer (CPU / NullRHI) test suite...");

    TestForwardPlusRendererNullRhi();
    TestMeshletLodAndCullingNullRhi();
    TestMeshShaderOpportunisticAndTierFallbackNullRhi();
    TestIndustrialStressSceneCompactNullRhi();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL FORWARD+ RENDERER NULLRHI TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "FORWARD+ RENDERER NULLRHI TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
