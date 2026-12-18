#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/AssetLoader.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/MeshOptimizer.h"
#include "ixion/engine/MeshletData.h"
#include "ixion/engine/Scene.h"
#include "ixion/render/BindlessMaterialRegistry.h"
#include "ixion/render/ClusteredLightSystem.h"
#include "ixion/render/ForwardPlusPass.h"
#include "ixion/render/ForwardPlusRenderer.h"
#include "ixion/render/IblBuilder.h"
#include "ixion/render/PostProcessPass.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/render/ShadowMapPass.h"
#include "ixion/rhi/IRhiDevice.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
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

bool LoadSpirvFile(const std::string& path, std::vector<u32>& outWords) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }
    const std::streamsize byteSize = file.tellg();
    if (byteSize <= 0 || (byteSize % 4) != 0) {
        return false;
    }
    outWords.resize(static_cast<usize>(byteSize / 4));
    file.seekg(0, std::ios::beg);
    return static_cast<bool>(file.read(reinterpret_cast<char*>(outWords.data()), byteSize));
}

bool HasExecutedPass(const RenderGraph& graph, const char* name) noexcept {
    for (const RgCompiledPassInfo& info : graph.GetCompiledPasses()) {
        if (!info.culled && info.name != nullptr && std::strcmp(info.name, name) == 0) {
            return true;
        }
    }
    return false;
}

void TestFullCsmForwardPlusBloomTonemapPipeline(IRhiDevice& device) {
    const std::string shaderDir = IXION_RENDER_SHADER_DIR;

    std::vector<u32> clusterBuildSpv;
    std::vector<u32> clusterCullSpv;
    std::vector<u32> depthPrepassSpv;
    std::vector<u32> fwdClassicVertSpv;
    std::vector<u32> fwdClassicFragSpv;
    std::vector<u32> iblBrdfSpv;
    std::vector<u32> iblEquirectSpv;
    std::vector<u32> iblIrradianceSpv;
    std::vector<u32> iblPrefilterSpv;
    std::vector<u32> bindlessVertSpv;
    std::vector<u32> bindlessFragSpv;
    std::vector<u32> shadowVertSpv;
    std::vector<u32> bloomDownSpv;
    std::vector<u32> bloomUpSpv;
    std::vector<u32> tonemapVertSpv;
    std::vector<u32> tonemapFragSpv;

    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/cluster_build.comp.spv", clusterBuildSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/cluster_cull.comp.spv", clusterCullSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/depth_prepass.vert.spv", depthPrepassSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/forward_plus.vert.spv", fwdClassicVertSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/forward_plus.frag.spv", fwdClassicFragSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/ibl_brdf_lut.comp.spv", iblBrdfSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/ibl_equirect_to_cube.comp.spv", iblEquirectSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/ibl_irradiance.comp.spv", iblIrradianceSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/ibl_prefilter.comp.spv", iblPrefilterSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/forward_plus_pbr_bindless.vert.spv", bindlessVertSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/forward_plus_pbr_bindless.frag.spv", bindlessFragSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/shadow_depth.vert.spv", shadowVertSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/bloom_downsample.comp.spv", bloomDownSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/bloom_upsample.comp.spv", bloomUpSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/tonemap_composite.vert.spv", tonemapVertSpv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/tonemap_composite.frag.spv", tonemapFragSpv));
    if (g_failedChecks != 0) {
        return;
    }

    // 1. Precompute IBL from procedural HDR sky
    const Vec3 sunDir = glm::normalize(Vec3{0.45f, 0.80f, 0.40f});
    const HdrImageData sky = CreateProceduralSkyHdrImage(128U, 64U, sunDir);
    IX_TEST_CHECK(sky.IsValid());

    IblBuildDesc iblDesc{};
    iblDesc.envCubemapSize     = 64U;
    iblDesc.irradianceSize     = 16U;
    iblDesc.prefilterSize      = 32U;
    iblDesc.prefilterMipLevels = 4U;
    iblDesc.brdfLutSize        = 64U;

    IblResources ibl{};
    IX_TEST_CHECK(IblBuilder::BuildFromHdrImage(
        device, sky, iblDesc, IblShaderBytecode{iblBrdfSpv, iblEquirectSpv, iblIrradianceSpv, iblPrefilterSpv}, ibl));
    IX_TEST_CHECK(ibl.IsValid());

    // 2. Bindless Material Registry: ground dielectric, shadow-caster metal, HDR emissive cube
    BindlessMaterialRegistry materials;
    IX_TEST_CHECK(materials.Initialize(device, 32U));
    const ImageData checkerImg = CreateCheckerboardImage(64U, 64U, 8U);
    const u32 checkerSlot = materials.CreateAndRegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "ShadowPostChecker");
    IX_TEST_CHECK(checkerSlot != kInvalidBindlessSlot);

    MaterialData groundMat{};
    groundMat.baseColorFactor = Vec4{0.85f, 0.85f, 0.85f, 1.0f};
    groundMat.metallicFactor  = 0.0f;
    groundMat.roughnessFactor = 0.75f;
    const u32 groundMatId = materials.RegisterMaterial(
        groundMat, checkerSlot,
        BindlessMaterialRegistry::kDefaultFlatNormalSlot,
        BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
        BindlessMaterialRegistry::kDefaultWhiteSlot,
        BindlessMaterialRegistry::kDefaultWhiteSlot);

    MaterialData casterMat{};
    casterMat.baseColorFactor = Vec4{0.92f, 0.70f, 0.25f, 1.0f};
    casterMat.metallicFactor  = 0.90f;
    casterMat.roughnessFactor = 0.20f;
    const u32 casterMatId = materials.RegisterMaterial(casterMat);

    MaterialData emissiveMat{};
    emissiveMat.baseColorFactor = Vec4{1.0f, 0.9f, 0.8f, 1.0f};
    emissiveMat.emissiveFactor  = Vec3{6.0f, 4.0f, 2.0f}; // HDR > 1.0 to drive Bloom
    emissiveMat.metallicFactor  = 0.0f;
    emissiveMat.roughnessFactor = 0.4f;
    const u32 emissiveMatId = materials.RegisterMaterial(emissiveMat);
    IX_TEST_CHECK(groundMatId == 0U && casterMatId == 1U && emissiveMatId == 2U);

    // 3. Initialize Tier 2 policy + Cluster + ShadowMapPass (4x512 for fast unit execution) + ForwardPlusPass + PostProcessPass
    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;
    const TierPolicy policy = BuildTierPolicy(TierLevel::Tier2, hw);

    ClusteredLightSystem clusterSys;
    IX_TEST_CHECK(clusterSys.Initialize(device, policy, clusterBuildSpv, clusterCullSpv));

    ShadowMapPass shadowPass;
    IX_TEST_CHECK(shadowPass.Initialize(device, 512U, 4U, shadowVertSpv));
    IX_TEST_CHECK(shadowPass.IsActive() && shadowPass.GetCascadeCount() == 4U);

    ForwardPlusPass forwardPass;
    IX_TEST_CHECK(forwardPass.Initialize(
        device, clusterSys, depthPrepassSpv, fwdClassicVertSpv, fwdClassicFragSpv,
        RhiFormat::RGBA16_FLOAT, RhiFormat::D32_FLOAT));
    IX_TEST_CHECK(forwardPass.InitializeBindlessIbl(
        materials.GetLayout(), bindlessVertSpv, bindlessFragSpv, shadowPass.GetSetLayout()));
    IX_TEST_CHECK(forwardPass.BindIblResources(ibl, 1.0f, true));

    u32 curWidth  = 640U;
    u32 curHeight = 360U;

    PostProcessPass postPass;
    IX_TEST_CHECK(postPass.Initialize(
        device, RhiFormat::BGRA8_SRGB,
        PostProcessShaderBytecode{bloomDownSpv, bloomUpSpv, tonemapVertSpv, tonemapFragSpv},
        curWidth, curHeight, 5U));

    // 4. Upload cube mesh and build 3 scene objects (ground + elevated shadow caster + HDR emissive)
    const MeshData cube = CreateUnitCubeMesh();
    const usize vbBytes = cube.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = cube.indices.size() * sizeof(u32);
    const RhiBufferHandle vb = device.CreateBuffer(RhiBufferDesc{
        vbBytes, RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "ShadowPostCubeVB"
    });
    const RhiBufferHandle ib = device.CreateBuffer(RhiBufferDesc{
        ibBytes, RhiBufferUsage::Index | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "ShadowPostCubeIB"
    });
    IX_TEST_CHECK(device.UploadBufferData(vb, cube.vertices.data(), vbBytes, 0U));
    IX_TEST_CHECK(device.UploadBufferData(ib, cube.indices.data(), ibBytes, 0U));

    const Mat4 groundModel   = glm::scale(glm::translate(Mat4(1.0f), Vec3{0.0f, -0.5f, 0.0f}), Vec3{18.0f, 0.25f, 18.0f});
    const Mat4 casterModel   = glm::translate(Mat4(1.0f), Vec3{0.0f, 1.2f, 0.0f});
    const Mat4 emissiveModel = glm::scale(glm::translate(Mat4(1.0f), Vec3{2.5f, 1.0f, -1.0f}), Vec3{0.7f, 0.7f, 0.7f});

    std::array<ShadowDrawItem, 3> shadowItems{};
    std::array<ForwardPlusBindlessDrawItem, 3> forwardItems{};
    const std::array<Mat4, 3> models{groundModel, casterModel, emissiveModel};
    const std::array<u32, 3>  matIds{groundMatId, casterMatId, emissiveMatId};
    for (u32 i = 0U; i < 3U; ++i) {
        shadowItems[i].vertexBuffer  = vb;
        shadowItems[i].indexBuffer   = ib;
        shadowItems[i].indexCount    = static_cast<u32>(cube.indices.size());
        shadowItems[i].useU16Indices = false;
        shadowItems[i].model         = models[i];
        shadowItems[i].doubleSided   = false;

        forwardItems[i].pushConstants = BuildObjectPushConstants(models[i]);
        forwardItems[i].vertexBuffer  = vb;
        forwardItems[i].indexBuffer   = ib;
        forwardItems[i].indexCount    = static_cast<u32>(cube.indices.size());
        forwardItems[i].materialId    = matIds[i];
        forwardItems[i].useU16Indices = false;
        forwardItems[i].doubleSided   = false;
    }

    // 8 local point lights surrounding the scene
    std::array<GpuLightData, 8> localLights{};
    for (u32 i = 0U; i < 8U; ++i) {
        const f32 angle = static_cast<f32>(i) * math::ToRadians(45.0f);
        localLights[i].positionAndRange  = Vec4{std::cos(angle) * 4.5f, 1.8f, std::sin(angle) * 4.5f, 8.0f};
        localLights[i].colorAndIntensity = Vec4{
            0.3f + 0.7f * static_cast<f32>(i % 2U),
            0.4f + 0.6f * static_cast<f32>((i / 2U) % 2U),
            0.3f + 0.7f * static_cast<f32>((i / 4U) % 2U),
            4.0f
        };
        localLights[i].type = static_cast<u32>(LightType::Point);
    }

    Camera cam;
    cam.SetPosition(Vec3{0.0f, 4.0f, 8.5f});
    cam.LookAt(Vec3{0.0f, 0.5f, 0.0f});

    RenderGraph graph(device);
    graph.EnableGpuTimestamps(true);

    auto executeFrame = [&](u32 frameIdx,
                            u32 width,
                            u32 height,
                            bool enableDepthPrepass,
                            bool bloomEnabled,
                            bool debugCascades,
                            const char* label) {
        if (width != curWidth || height != curHeight) {
            curWidth  = width;
            curHeight = height;
            IX_TEST_CHECK(postPass.Resize(curWidth, curHeight));
        }

        cam.SetPerspective(math::ToRadians(55.0f),
                           static_cast<f32>(curWidth) / static_cast<f32>(curHeight),
                           0.1f, 150.0f);
        const SceneUniformData sceneUbo = BuildSceneUniform(
            cam, sunDir, Vec3{1.0f, 0.96f, 0.90f}, 3.0f, 0.12f);

        const RhiTextureDesc hdrDesc{
            curWidth, curHeight, 1U, RhiFormat::RGBA16_FLOAT,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "FullPipeHdrTarget"
        };
        const RhiTextureDesc outDesc{
            curWidth, curHeight, 1U, RhiFormat::BGRA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "FullPipeOutTarget"
        };
        const RhiTextureHandle hdrTarget = device.CreateTexture(hdrDesc);
        const RhiTextureHandle outTarget = device.CreateTexture(outDesc);
        IX_TEST_CHECK(hdrTarget.IsValid() && outTarget.IsValid());

        graph.Reset();

        ShadowSettings shadowSettings{};
        shadowSettings.maxShadowDistance = 80.0f;
        shadowSettings.enabled           = true;
        shadowSettings.debugCascades     = debugCascades;
        RgTextureHandle rgShadow{};
        IX_TEST_CHECK(shadowPass.AddToRenderGraph(
            graph, frameIdx, cam, sunDir, shadowSettings, shadowItems, rgShadow));

        ClusteredPassHandles clusterHandles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, frameIdx, cam, curWidth, curHeight, localLights,
            ForwardPlusDebugMode::Pbr, clusterHandles));

        const RgTextureHandle rgHdr = graph.ImportTexture(
            "HdrScene", hdrTarget, hdrDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);
        const RgTextureHandle rgDepth = graph.CreateTexture(
            "SceneDepth", RhiTextureDesc{curWidth, curHeight, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});
        const RgTextureHandle rgOut = graph.ImportTexture(
            "FinalSrgb", outTarget, outDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);

        IX_TEST_CHECK(forwardPass.AddBindlessToRenderGraph(
            graph, frameIdx, sceneUbo, clusterHandles, materials,
            rgHdr, rgDepth, forwardItems, enableDepthPrepass, {}, &shadowPass, rgShadow));

        PostProcessSettings postSettings{};
        postSettings.exposure       = 1.0f;
        postSettings.bloomEnabled   = bloomEnabled;
        postSettings.bloomThreshold = 1.0f;
        postSettings.bloomIntensity = 0.12f;
        postSettings.tonemapOperator = TonemapOperator::AcesFilmic;
        IX_TEST_CHECK(postPass.AddToRenderGraph(graph, frameIdx, rgHdr, rgOut, postSettings));

        IX_TEST_CHECK(graph.Compile());

        IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade0"));
        IX_TEST_CHECK(HasExecutedPass(graph, "ShadowCascade3"));
        IX_TEST_CHECK(HasExecutedPass(graph, "ZPrepass") == enableDepthPrepass);
        IX_TEST_CHECK(HasExecutedPass(graph, "ForwardPlusOpaque"));
        IX_TEST_CHECK(HasExecutedPass(graph, "BloomDownsample0") == bloomEnabled);
        IX_TEST_CHECK(HasExecutedPass(graph, "TonemapComposite"));

        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, frameIdx));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        std::vector<RgPassTiming> timings;
        IX_TEST_CHECK(graph.CollectGpuTimings(frameIdx, timings));
        IX_TEST_CHECK(!timings.empty());
        for (const RgPassTiming& t : timings) {
            IX_TEST_CHECK(t.valid);
            IX_TEST_CHECK(t.gpuTimeMs >= 0.0);
            IX_LOG_INFO("Tests", "[%s %ux%u] GPU timing [%s]: %.4f ms",
                        label, curWidth, curHeight,
                        t.passName ? t.passName : "<unnamed>",
                        t.gpuTimeMs);
        }

        device.DestroyTexture(outTarget);
        device.DestroyTexture(hdrTarget);
    };

    // Frame 0: IMR (ZPrepass ON) + 4 CSM cascades + Bloom ON + ACES Tonemap
    executeFrame(0U, 640U, 360U, true, true, false, "IMR+CSM+Bloom");

    // Frame 1: TBDR (ZPrepass OFF) + 4 CSM cascades (DebugCascades ON) + Bloom OFF
    executeFrame(1U, 640U, 360U, false, false, true, "TBDR+CSMDebug+NoBloom");

    // Frame 2 & 3: Dynamic resize 640x360 -> 320x180 -> 800x450 with full Bloom ON
    executeFrame(0U, 320U, 180U, true, true, false, "Resize320x180");
    executeFrame(1U, 800U, 450U, true, true, false, "Resize800x450");

    // Strict teardown & zero-leak check across all 8 resource counters
    graph.Shutdown();
    device.DestroyBuffer(ib);
    device.DestroyBuffer(vb);
    postPass.Shutdown();
    forwardPass.Shutdown();
    shadowPass.Shutdown();
    clusterSys.Shutdown();
    materials.Shutdown();
    ibl.Destroy(device);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.liveBuffers == 0U);
    IX_TEST_CHECK(finalStats.liveTextures == 0U);
    IX_TEST_CHECK(finalStats.liveShaders == 0U);
    IX_TEST_CHECK(finalStats.livePipelines == 0U);
    IX_TEST_CHECK(finalStats.liveSamplers == 0U);
    IX_TEST_CHECK(finalStats.liveDescriptorLayouts == 0U);
    IX_TEST_CHECK(finalStats.liveDescriptorSets == 0U);
    IX_TEST_CHECK(finalStats.liveQueryPools == 0U);
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0U);
}

void TestForwardPlusRendererEndToEndVulkan(IRhiDevice& device) {
    ForwardPlusShaderStorage shaderStorage{};
    std::string              shaderErr{};
    IX_TEST_CHECK(LoadForwardPlusShadersFromDirectory(IXION_RENDER_SHADER_DIR, shaderStorage, &shaderErr));
    if (g_failedChecks != 0) {
        return;
    }

    HardwareCapabilities hw{};
    hw.gpu = device.GetGpuCapabilities();

    ForwardPlusRendererConfig cfg{};
    cfg.width                      = 640U;
    cfg.height                     = 360U;
    cfg.outputFormat               = RhiFormat::BGRA8_SRGB;
    cfg.tierPolicy                 = BuildTierPolicy(TierLevel::Tier2, hw);
    cfg.tierPolicy.shadowMapResolution = 512U;
    cfg.bloomMipCount              = 5U;
    cfg.iblDesc.envCubemapSize     = 64U;
    cfg.iblDesc.irradianceSize     = 16U;
    cfg.iblDesc.prefilterSize      = 32U;
    cfg.iblDesc.prefilterMipLevels = 4U;
    cfg.iblDesc.brdfLutSize        = 64U;
    cfg.enableGpuTimestamps        = true;

    ForwardPlusRenderer renderer;
    IX_TEST_CHECK(renderer.Initialize(device, cfg, shaderStorage.View()));

    // Embedded multi-primitive glTF scene + procedural spheres + 1 directional + 16 point lights
    constexpr const char* kMultiPrimGltf = R"json({
      "asset": { "version": "2.0" },
      "scene": 0,
      "scenes": [ { "nodes": [0] } ],
      "nodes": [ { "name": "GltfRoot", "translation": [-1.5, 0.5, 0.0], "mesh": 0 } ],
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
          "name": "GltfMat0",
          "doubleSided": true,
          "pbrMetallicRoughness": { "baseColorFactor": [0.9, 0.7, 0.3, 1.0], "metallicFactor": 0.8, "roughnessFactor": 0.25 }
        }
      ],
      "meshes": [
        {
          "name": "DualPrim",
          "primitives": [
            { "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 }, "indices": 3, "material": 0 },
            { "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 }, "indices": 3, "material": 0 }
          ]
        }
      ]
    })json";

    GltfSceneData gltfScene{};
    std::string   gltfErr{};
    IX_TEST_CHECK(LoadGltfSceneFromMemory(
        std::span<const u8>(reinterpret_cast<const u8*>(kMultiPrimGltf), std::strlen(kMultiPrimGltf)),
        {}, gltfScene, &gltfErr));
    const GltfUploadResult upload = renderer.UploadGltfSceneAssets(gltfScene);
    IX_TEST_CHECK(upload.success && upload.uploadedMeshes == 2U && upload.uploadedMaterials == 1U);

    Scene scene{};
    IX_TEST_CHECK(PopulateSceneFromGltf(gltfScene, scene));

    auto& reg = scene.GetRegistry();
    const MeshData sphereMesh = CreateUvSphereMesh(16U, 24U, 0.5f);
    const MeshData planeMesh  = CreatePlaneMesh(16.0f, 16.0f, 4.0f);
    const u32 sphereId = renderer.RegisterMesh(sphereMesh);
    const u32 planeId  = renderer.RegisterMesh(planeMesh);
    IX_TEST_CHECK(sphereId > 0U && planeId > 0U);

    // Register a dense UV sphere explicitly via RegisterOptimizedMesh for M7-2 primary meshlet validation
    const MeshData    denseSphereMesh = CreateUvSphereMesh(24U, 48U, 0.5f);
    OptimizedMeshData denseOptSphere{};
    std::string       optErr{};
    IX_TEST_CHECK(BuildOptimizedMesh(denseSphereMesh, denseOptSphere, {}, &optErr));
    const u32 denseSphereId = renderer.RegisterOptimizedMesh(denseOptSphere);
    IX_TEST_CHECK(denseSphereId > 0U);
    IX_TEST_CHECK(renderer.GetMeshLodCount(denseSphereId) >= 3U);
    IX_TEST_CHECK(renderer.GetMeshTotalMeshletCount(denseSphereId) > 10U);

    const Entity floorEnt = scene.CreateEntity("Floor");
    reg.emplace<MeshComponent>(floorEnt, MeshComponent{planeId, 0U, planeMesh.localBounds, true});

    const Entity denseEnt = scene.CreateEntity("DenseMeshletSphere");
    reg.get<TransformComponent>(denseEnt).local.position = Vec3{0.0f, 1.0f, 2.0f};
    reg.emplace<MeshComponent>(denseEnt, MeshComponent{denseSphereId, 0U, denseOptSphere.localBounds, true});

    for (u32 i = 0U; i < 4U; ++i) {
        MaterialData m{};
        m.metallicFactor  = static_cast<f32>(i) / 3.0f;
        m.roughnessFactor = 0.2f + 0.2f * static_cast<f32>(i);
        const u32 matId   = renderer.RegisterMaterial(m);
        const Entity sEnt = scene.CreateEntity("Sphere");
        reg.get<TransformComponent>(sEnt).local.position = Vec3{static_cast<f32>(i) * 1.2f - 1.0f, 0.6f, 0.0f};
        reg.emplace<MeshComponent>(sEnt, MeshComponent{sphereId, matId, sphereMesh.localBounds, true});
    }

    // 1 directional sun + 16 point lights
    {
        const Entity sun = scene.CreateEntity("Sun");
        LightComponent lc{};
        lc.type        = LightType::Directional;
        lc.intensity   = 3.0f;
        lc.castShadows = true;
        reg.emplace<LightComponent>(sun, lc);
    }
    for (u32 i = 0U; i < 16U; ++i) {
        const f32 ang = static_cast<f32>(i) * math::ToRadians(22.5f);
        const Entity pl = scene.CreateEntity("PointLight");
        reg.get<TransformComponent>(pl).local.position = Vec3{std::cos(ang) * 4.0f, 1.5f, std::sin(ang) * 4.0f};
        LightComponent lc{};
        lc.type      = LightType::Point;
        lc.color     = Vec3{0.8f, 0.5f, 0.3f};
        lc.intensity = 4.0f;
        lc.range     = 8.0f;
        reg.emplace<LightComponent>(pl, lc);
    }
    scene.UpdateWorldTransforms();

    Camera cam;
    cam.SetPosition(Vec3{0.0f, 3.0f, 7.0f});
    cam.LookAt(Vec3{0.0f, 0.5f, 0.0f});
    cam.SetPerspective(math::ToRadians(55.0f), 640.0f / 360.0f, 0.1f, 120.0f);

    auto renderOnce = [&](u32 frameIdx, u32 w, u32 h, bool imrMode, bool wireframeMode, const char* tag) {
        if (w != renderer.GetWidth() || h != renderer.GetHeight()) {
            IX_TEST_CHECK(renderer.OnResize(w, h));
            cam.SetAspectRatio(static_cast<f32>(w) / static_cast<f32>(h));
        }

        const RhiTextureDesc targetDesc{
            w, h, 1U, RhiFormat::BGRA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "FprOffscreenTarget"
        };
        const RhiTextureHandle target = device.CreateTexture(targetDesc);
        IX_TEST_CHECK(target.IsValid());

        ForwardPlusFrameConfig fc{};
        fc.enableDepthPrepass       = imrMode;
        fc.shadows.enabled          = true;
        fc.postProcess.bloomEnabled = true;
        fc.wireframe                = wireframeMode;

        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, frameIdx, target, targetDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, cam, fc));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        ForwardPlusFrameMetrics metrics{};
        IX_TEST_CHECK(renderer.CollectFrameMetrics(frameIdx, metrics));
        IX_TEST_CHECK(metrics.executedGraphPasses >= 9U);
        IX_TEST_CHECK(metrics.activeLocalLights == 16U);
        IX_TEST_CHECK(metrics.totalGpuTimeMs >= 0.0);
        IX_LOG_INFO("Tests", "[ForwardPlusRenderer %s %ux%u] passes=%u gpu=%.4f ms draws=%u lights=%u",
                    tag, w, h, metrics.executedGraphPasses, metrics.totalGpuTimeMs,
                    metrics.submittedMeshes, metrics.activeLocalLights);

        device.DestroyTexture(target);
    };

    // IMR, TBDR, OnResize(640x360 -> 480x270), runtime SetEnvironmentHdr, live UpdateMaterial & Wireframe
    renderOnce(0U, 640U, 360U, true, false, "IMR");
    renderOnce(1U, 640U, 360U, false, false, "TBDR");
    renderOnce(0U, 480U, 270U, true, false, "Resize480x270");
    IX_TEST_CHECK(renderer.SetEnvironmentHdr(CreateProceduralSkyHdrImage(128U, 64U, Vec3{-0.3f, 0.9f, 0.2f})));
    renderOnce(1U, 480U, 270U, true, false, "AfterSetEnvHdr");

    if (const MaterialData* mat = renderer.GetMaterialData(1U)) {
        MaterialData edited    = *mat;
        edited.baseColorFactor = Vec4{0.2f, 0.9f, 0.4f, 1.0f};
        edited.emissiveFactor  = Vec3{2.0f, 1.0f, 0.2f};
        IX_TEST_CHECK(renderer.UpdateMaterial(1U, edited));
    }
    if (renderer.SupportsWireframe()) {
        renderOnce(0U, 480U, 270U, true, true, "WireframeLiveMat");
    }

    // M7-2 Vulkan GPU validation: primary meshlet path in PBR+ZPrepass, MeshletId (TBDR), and LodLevel (forcedLod=2)
    auto renderMeshletMode = [&](u32 frameIdx,
                                 ForwardPlusDebugMode dbgMode,
                                 bool zPrepass,
                                 i32 forcedLod,
                                 const char* tag,
                                 ForwardPlusFrameMetrics& outM) {
        const RhiTextureDesc targetDesc{
            renderer.GetWidth(), renderer.GetHeight(), 1U, RhiFormat::BGRA8_SRGB,
            RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "FprMeshletTarget"
        };
        const RhiTextureHandle target = device.CreateTexture(targetDesc);
        IX_TEST_CHECK(target.IsValid());

        ForwardPlusFrameConfig fc{};
        fc.debugMode                = dbgMode;
        fc.geometryPath             = GeometryPipelinePath::PrimaryVertex;
        fc.enableDepthPrepass       = zPrepass;
        fc.enableMeshletCulling     = true;
        fc.enableLodSelection       = true;
        fc.forcedLod                = forcedLod;
        fc.shadows.enabled          = true;
        fc.postProcess.bloomEnabled = true;

        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(renderer.RenderToTexture(
            *cmd, frameIdx, target, targetDesc,
            RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
            scene, cam, fc));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        IX_TEST_CHECK(renderer.CollectFrameMetrics(frameIdx, outM));
        IX_TEST_CHECK(outM.totalMeshlets > 0U);
        IX_TEST_CHECK(outM.visibleMeshlets > 0U);
        IX_TEST_CHECK(outM.visibleMeshlets + outM.culledMeshlets == outM.totalMeshlets);
        IX_LOG_INFO("Tests",
                    "[ForwardPlusRenderer %s] meshlets=%u/%u (culled=%u draws=%u) lods=[%u/%u/%u/%u] gpu=%.4f ms",
                    tag,
                    outM.visibleMeshlets,
                    outM.totalMeshlets,
                    outM.culledMeshlets,
                    outM.submittedMeshletDraws,
                    outM.lodEntityCounts[0],
                    outM.lodEntityCounts[1],
                    outM.lodEntityCounts[2],
                    outM.lodEntityCounts[3],
                    outM.totalGpuTimeMs);

        device.DestroyTexture(target);
    };

    ForwardPlusFrameMetrics mVkPbr{};
    renderMeshletMode(1U, ForwardPlusDebugMode::Pbr, true, -1, "M7-2-PbrZPrepass", mVkPbr);
    IX_TEST_CHECK(mVkPbr.culledMeshlets > 0U);

    ForwardPlusFrameMetrics mVkMeshletId{};
    renderMeshletMode(0U, ForwardPlusDebugMode::MeshletId, false, -1, "M7-2-MeshletIdTBDR", mVkMeshletId);
    IX_TEST_CHECK(mVkMeshletId.submittedMeshletDraws == mVkMeshletId.visibleMeshlets);

    ForwardPlusFrameMetrics mVkLodLevel{};
    renderMeshletMode(1U, ForwardPlusDebugMode::LodLevel, true, 2, "M7-2-LodLevelForced2", mVkLodLevel);
    IX_TEST_CHECK(mVkLodLevel.lodEntityCounts[2] >= 1U);

    // M7-3 Vulkan GPU validation: opportunistic VK_EXT_mesh_shader path
    if (device.GetGpuCapabilities().supportsMeshShaders) {
        IX_TEST_CHECK(renderer.SupportsMeshShaderPath());

        auto renderOpportunisticMesh = [&](u32 frameIdx,
                                           ForwardPlusDebugMode dbgMode,
                                           bool zPrepass,
                                           i32 forcedLod,
                                           bool wireframeMode,
                                           const char* tag,
                                           ForwardPlusFrameMetrics& outM) {
            const RhiTextureDesc targetDesc{
                renderer.GetWidth(), renderer.GetHeight(), 1U, RhiFormat::BGRA8_SRGB,
                RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "FprMeshShaderTarget"
            };
            const RhiTextureHandle target = device.CreateTexture(targetDesc);
            IX_TEST_CHECK(target.IsValid());

            ForwardPlusFrameConfig fc{};
            fc.debugMode                = dbgMode;
            fc.geometryPath             = GeometryPipelinePath::OpportunisticMeshShader;
            fc.enableDepthPrepass       = zPrepass;
            fc.enableMeshletCulling     = true;
            fc.enableLodSelection       = true;
            fc.forcedLod                = forcedLod;
            fc.wireframe                = wireframeMode;
            fc.shadows.enabled          = true;
            fc.postProcess.bloomEnabled = true;

            IRhiCommandList* cmd = device.BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            IX_TEST_CHECK(renderer.RenderToTexture(
                *cmd, frameIdx, target, targetDesc,
                RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly,
                scene, cam, fc));
            IX_TEST_CHECK(cmd->End());
            IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
            device.WaitIdle();

            IX_TEST_CHECK(renderer.CollectFrameMetrics(frameIdx, outM));
            IX_TEST_CHECK(outM.meshShaderPathActive);
            IX_TEST_CHECK(outM.submittedMeshTaskDispatches > 0U);
            IX_TEST_CHECK(outM.totalMeshlets > 0U);
            IX_LOG_INFO("Tests",
                        "[ForwardPlusRenderer %s] meshShader=ON taskDispatches=%u meshlets=%u lods=[%u/%u/%u/%u] gpu=%.4f ms",
                        tag,
                        outM.submittedMeshTaskDispatches,
                        outM.totalMeshlets,
                        outM.lodEntityCounts[0],
                        outM.lodEntityCounts[1],
                        outM.lodEntityCounts[2],
                        outM.lodEntityCounts[3],
                        outM.totalGpuTimeMs);

            device.DestroyTexture(target);
        };

        ForwardPlusFrameMetrics mMsPbrZPre{};
        renderOpportunisticMesh(0U, ForwardPlusDebugMode::Pbr, true, -1, false, "M7-3-MeshShader-PbrZPrepass", mMsPbrZPre);

        ForwardPlusFrameMetrics mMsPbrTbdr{};
        renderOpportunisticMesh(1U, ForwardPlusDebugMode::Pbr, false, -1, false, "M7-3-MeshShader-PbrTBDR", mMsPbrTbdr);

        ForwardPlusFrameMetrics mMsMeshletId{};
        renderOpportunisticMesh(0U, ForwardPlusDebugMode::MeshletId, true, 2, false, "M7-3-MeshShader-MeshletIdLod2", mMsMeshletId);
        IX_TEST_CHECK(mMsMeshletId.lodEntityCounts[2] >= 1U);

        ForwardPlusFrameMetrics mMsLodLevel{};
        renderOpportunisticMesh(1U, ForwardPlusDebugMode::LodLevel, true, 2, false, "M7-3-MeshShader-LodLevelLod2", mMsLodLevel);
        IX_TEST_CHECK(mMsLodLevel.lodEntityCounts[2] >= 1U);

        if (renderer.SupportsWireframe()) {
            ForwardPlusFrameMetrics mMsWire{};
            renderOpportunisticMesh(0U, ForwardPlusDebugMode::Pbr, true, -1, true, "M7-3-MeshShader-Wireframe", mMsWire);
        }
    }

    renderer.Shutdown();

    const RhiResourceStats stats = device.GetResourceStats();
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

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion CSM + Clustered Forward+ + Bloom + Tonemap (Vulkan GPU) test suite...");

    RhiDeviceDesc desc{};
    desc.preferredBackend  = RhiBackend::Vulkan;
    desc.appName           = "IxionShadowPostVulkanTests";
    desc.enableValidation  = true;
    desc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        IX_TEST_CHECK(device->GetBackend() == RhiBackend::Vulkan);
        TestFullCsmForwardPlusBloomTonemapPipeline(*device);
        TestForwardPlusRendererEndToEndVulkan(*device);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL SHADOW & POST-PROCESS VULKAN TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "SHADOW & POST-PROCESS VULKAN TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
