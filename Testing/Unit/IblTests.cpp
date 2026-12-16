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
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstdio>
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

void TestIblPrecomputationAndBindlessForwardPlus(IRhiDevice& device) {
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
    if (g_failedChecks != 0) {
        return;
    }

    // 1. Precompute IBL on real Vulkan GPU from procedural HDR sky
    const HdrImageData sky = CreateProceduralSkyHdrImage(128U, 64U, Vec3{0.4f, 0.8f, 0.4f});
    IX_TEST_CHECK(sky.IsValid());

    IblBuildDesc iblDesc{};
    iblDesc.envCubemapSize     = 64U;
    iblDesc.irradianceSize     = 16U;
    iblDesc.prefilterSize      = 32U;
    iblDesc.prefilterMipLevels = 4U;
    iblDesc.brdfLutSize        = 64U;

    const IblShaderBytecode iblShaders{iblBrdfSpv, iblEquirectSpv, iblIrradianceSpv, iblPrefilterSpv};
    IblResources ibl{};
    IX_TEST_CHECK(IblBuilder::BuildFromHdrImage(device, sky, iblDesc, iblShaders, ibl));
    IX_TEST_CHECK(ibl.IsValid());

    const RhiResourceStats afterIbl = device.GetResourceStats();
    IX_TEST_CHECK(afterIbl.liveTextures == 4U);  // brdfLut, envCubemap, irradianceMap, prefilteredEnvMap
    IX_TEST_CHECK(afterIbl.liveSamplers == 2U);  // cubeSampler, lutSampler
    IX_TEST_CHECK(afterIbl.livePipelines == 0U); // all temp pipelines cleaned up
    IX_TEST_CHECK(afterIbl.liveShaders == 0U);
    IX_TEST_CHECK(afterIbl.liveDescriptorSets == 0U);
    IX_TEST_CHECK(afterIbl.liveDescriptorLayouts == 0U);

    // 2. Initialize BindlessMaterialRegistry + 2 custom textures + 5 varied materials
    BindlessMaterialRegistry materials;
    IX_TEST_CHECK(materials.Initialize(device, 32U));
    IX_TEST_CHECK(materials.GetRegisteredTextureCount() == 4U);

    const ImageData checkerImg = CreateCheckerboardImage(64U, 64U, 8U);
    const ImageData aoImg      = CreateSolidColorImage(180U, 180U, 180U, 255U);
    const u32 checkerSlot = materials.CreateAndRegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "IblTestChecker");
    const u32 aoSlot      = materials.CreateAndRegisterTexture(aoImg, RhiFormat::RGBA8_UNORM, "IblTestAO");
    IX_TEST_CHECK(checkerSlot == 4U && aoSlot == 5U);

    std::array<u32, 5> matIds{};
    for (u32 i = 0U; i < 5U; ++i) {
        const f32 t = static_cast<f32>(i) / 4.0f;
        MaterialData m{};
        m.baseColorFactor   = Vec4{0.9f - 0.3f * t, 0.7f, 0.3f + 0.5f * t, 1.0f};
        m.metallicFactor    = t;                       // 0.0 -> 1.0
        m.roughnessFactor   = 0.1f + 0.8f * t;         // 0.1 -> 0.9
        m.occlusionStrength = 0.85f;
        if (i == 4U) {
            m.emissiveFactor = Vec3{0.4f, 0.2f, 0.05f};
        }
        const u32 baseSlot = (i % 2U == 0U) ? checkerSlot : BindlessMaterialRegistry::kDefaultWhiteSlot;
        matIds[i] = materials.RegisterMaterial(m,
                                               baseSlot,
                                               BindlessMaterialRegistry::kDefaultFlatNormalSlot,
                                               BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
                                               BindlessMaterialRegistry::kDefaultWhiteSlot,
                                               aoSlot);
        IX_TEST_CHECK(matIds[i] == i);
    }

    // 3. Initialize ClusteredLightSystem + ForwardPlusPass (classic + bindless IBL)
    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;
    const TierPolicy policy = BuildTierPolicy(TierLevel::Tier1, hw);

    ClusteredLightSystem clusterSys;
    IX_TEST_CHECK(clusterSys.Initialize(device, policy, clusterBuildSpv, clusterCullSpv));

    ForwardPlusPass forwardPass;
    IX_TEST_CHECK(forwardPass.Initialize(
        device, clusterSys, depthPrepassSpv, fwdClassicVertSpv, fwdClassicFragSpv,
        RhiFormat::RGBA16_FLOAT, RhiFormat::D32_FLOAT));
    IX_TEST_CHECK(forwardPass.InitializeBindlessIbl(
        materials.GetLayout(), bindlessVertSpv, bindlessFragSpv));
    IX_TEST_CHECK(forwardPass.BindIblResources(ibl, 1.0f, true));

    // Upload cube mesh
    const MeshData cube = CreateUnitCubeMesh();
    const usize vbBytes = cube.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = cube.indices.size() * sizeof(u32);
    const RhiBufferHandle vb = device.CreateBuffer(RhiBufferDesc{
        vbBytes, RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "IblCubeVB"
    });
    const RhiBufferHandle ib = device.CreateBuffer(RhiBufferDesc{
        ibBytes, RhiBufferUsage::Index | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "IblCubeIB"
    });
    IX_TEST_CHECK(device.UploadBufferData(vb, cube.vertices.data(), vbBytes, 0U));
    IX_TEST_CHECK(device.UploadBufferData(ib, cube.indices.data(), ibBytes, 0U));

    constexpr u32 kWidth  = 256U;
    constexpr u32 kHeight = 256U;
    const RhiTextureDesc hdrDesc{
        kWidth, kHeight, 1U, RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "IblHdrTarget"
    };
    const RhiTextureHandle hdrTarget = device.CreateTexture(hdrDesc);
    IX_TEST_CHECK(hdrTarget.IsValid());

    // Build row of 5 cubes (materialId = 0..4)
    std::array<ForwardPlusBindlessDrawItem, 5> drawItems{};
    for (u32 i = 0U; i < 5U; ++i) {
        const f32 x = (static_cast<f32>(i) - 2.0f) * 1.4f;
        const Mat4 model = glm::translate(Mat4(1.0f), Vec3{x, 0.0f, 0.0f});
        drawItems[i].vertexBuffer  = vb;
        drawItems[i].indexBuffer   = ib;
        drawItems[i].indexCount    = static_cast<u32>(cube.indices.size());
        drawItems[i].useU16Indices = false;
        drawItems[i].materialId    = matIds[i];
        drawItems[i].pushConstants = BuildObjectPushConstants(model);
        drawItems[i].doubleSided   = (i == 3U);
    }

    Camera cam;
    cam.SetPosition(Vec3{0.0f, 1.5f, 6.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetPerspective(math::ToRadians(55.0f), 1.0f, 0.1f, 100.0f);

    const SceneUniformData sceneUbo = BuildSceneUniform(
        cam, Vec3{0.4f, 0.8f, 0.4f}, Vec3{1.0f, 0.98f, 0.95f}, 2.5f, 0.15f);

    std::array<GpuLightData, 2> localLights{};
    localLights[0].positionAndRange     = Vec4{-2.0f, 1.5f, 2.0f, 10.0f};
    localLights[0].colorAndIntensity    = Vec4{1.0f, 0.4f, 0.2f, 5.0f};
    localLights[0].type                 = static_cast<u32>(LightType::Point);
    localLights[1].positionAndRange     = Vec4{2.0f, 1.5f, 2.0f, 10.0f};
    localLights[1].colorAndIntensity    = Vec4{0.2f, 0.6f, 1.0f, 6.0f};
    localLights[1].directionAndOuterCos = Vec4{-0.577f, -0.577f, -0.577f, std::cos(math::ToRadians(35.0f))};
    localLights[1].innerConeCos         = std::cos(math::ToRadians(20.0f));
    localLights[1].type                 = static_cast<u32>(LightType::Spot);

    RenderGraph graph(device);
    graph.EnableGpuTimestamps(true);

    // Frame 0: IMR mode (enableDepthPrepass = true)
    // Frame 1: dynamic UpdateMaterial (UpdateAfterBind) + TBDR mode (enableDepthPrepass = false)
    const std::array<bool, 2> modes{true, false};
    for (u32 frame = 0U; frame < 2U; ++frame) {
        const bool imrMode = modes[frame];

        if (frame == 1U) {
            MaterialData updated{};
            updated.baseColorFactor   = Vec4{0.2f, 0.95f, 0.4f, 1.0f};
            updated.metallicFactor    = 0.95f;
            updated.roughnessFactor   = 0.15f;
            updated.occlusionStrength = 1.0f;
            IX_TEST_CHECK(materials.UpdateMaterial(matIds[0], updated, checkerSlot,
                                                   BindlessMaterialRegistry::kDefaultFlatNormalSlot,
                                                   BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
                                                   BindlessMaterialRegistry::kDefaultWhiteSlot,
                                                   aoSlot));
        }

        graph.Reset();

        ClusteredPassHandles clusterHandles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, frame, cam, kWidth, kHeight, localLights,
            ForwardPlusDebugMode::Pbr, clusterHandles));

        const RgTextureHandle rgHdr = graph.ImportTexture(
            "HdrTarget", hdrTarget, hdrDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);
        const RgTextureHandle rgDepth = graph.CreateTexture(
            "SceneDepth", RhiTextureDesc{kWidth, kHeight, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});

        IX_TEST_CHECK(forwardPass.AddBindlessToRenderGraph(
            graph, frame, sceneUbo, clusterHandles, materials,
            rgHdr, rgDepth, drawItems, imrMode));

        IX_TEST_CHECK(graph.Compile());
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, frame));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        std::vector<RgPassTiming> timings;
        IX_TEST_CHECK(graph.CollectGpuTimings(frame, timings));
        IX_TEST_CHECK(!timings.empty());
        for (const RgPassTiming& t : timings) {
            IX_TEST_CHECK(t.valid);
            IX_TEST_CHECK(t.gpuTimeMs >= 0.0);
            IX_LOG_INFO("Tests", "[Bindless+IBL %s] GPU timing [%s]: %.4f ms",
                        imrMode ? "IMR" : "TBDR",
                        t.passName ? t.passName : "<unnamed>",
                        t.gpuTimeMs);
        }
    }

    // Strict teardown & zero-leak verification
    graph.Shutdown();
    device.DestroyTexture(hdrTarget);
    device.DestroyBuffer(ib);
    device.DestroyBuffer(vb);
    forwardPass.Shutdown();
    clusterSys.Shutdown();
    materials.Shutdown();
    ibl.Destroy(device);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion PBR + IBL Compute + Bindless Material Registry (Vulkan GPU) test suite...");

    RhiDeviceDesc desc{};
    desc.preferredBackend  = RhiBackend::Vulkan;
    desc.appName           = "IxionIblTests";
    desc.enableValidation  = true;
    desc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        IX_TEST_CHECK(device->GetBackend() == RhiBackend::Vulkan);
        TestIblPrecomputationAndBindlessForwardPlus(*device);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL IBL & BINDLESS TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "IBL & BINDLESS TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
