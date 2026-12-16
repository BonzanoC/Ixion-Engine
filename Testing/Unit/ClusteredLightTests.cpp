#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshData.h"
#include "ixion/render/ClusteredLightSystem.h"
#include "ixion/render/ForwardPlusPass.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <algorithm>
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

bool ContainsIndex(const std::vector<u32>& list, u32 offset, u32 count, u32 target) noexcept {
    for (u32 i = 0U; i < count; ++i) {
        const usize slot = static_cast<usize>(offset) + static_cast<usize>(i);
        if (slot < list.size() && list[slot] == target) {
            return true;
        }
    }
    return false;
}

void TestDeterministicGpuClusterCulling(IRhiDevice& device,
                                        std::span<const u32> buildSpirv,
                                        std::span<const u32> cullSpirv) {
    constexpr u32 kWidth  = 1280U;
    constexpr u32 kHeight = 720U;
    constexpr f32 kNear   = 0.5f;
    constexpr f32 kFar    = 100.0f;

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;
    const TierPolicy policy = BuildTierPolicy(TierLevel::Tier2, hw); // 16x9x24 = 3456 clusters

    ClusteredLightSystem clusterSys;
    IX_TEST_CHECK(clusterSys.Initialize(device, policy, buildSpirv, cullSpirv));
    IX_TEST_CHECK(clusterSys.GetTotalClusters() == 16U * 9U * 24U);

    Camera cam;
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetYawPitchRadians(0.0f, 0.0f); // Looking strictly down -Z
    cam.SetPerspective(math::ToRadians(60.0f),
                       static_cast<f32>(kWidth) / static_cast<f32>(kHeight),
                       kNear,
                       kFar);

    // Construct 40 deterministic lights across Groups A, B, C, D:
    // Group A [0..11]:  12 point lights inside near-center cluster (8, 4, 6)
    // Group B [12..27]: 12 point + 4 spot lights inside far-right cluster (14, 4, 20)
    // Group C [28..33]: 6 point lights behind camera (+Z)
    // Group D [34..39]: 6 point lights beyond zFar (-Z > 100)
    std::vector<GpuLightData> lights;
    lights.reserve(40U);

    auto makeLight = [](Vec3 pos, f32 range, LightType type) noexcept {
        GpuLightData l{};
        l.positionAndRange     = Vec4{pos.x, pos.y, pos.z, range};
        l.colorAndIntensity    = Vec4{1.0f, 1.0f, 1.0f, 2.0f};
        l.directionAndOuterCos = Vec4{0.0f, 0.0f, -1.0f, std::cos(math::ToRadians(30.0f))};
        l.innerConeCos         = std::cos(math::ToRadians(15.0f));
        l.type                 = static_cast<u32>(type);
        return l;
    };

    // Group A: center of cluster (8, 4, 6) is approx (+0.128, 0.0, -2.10)
    for (u32 i = 0U; i < 12U; ++i) {
        const f32 j = (static_cast<f32>(i) - 5.5f) * 0.004f;
        lights.push_back(makeLight(Vec3{0.128f + j, j * 0.5f, -2.10f}, 0.40f, LightType::Point));
    }

    // Group B: center of cluster (14, 4, 20) is approx (+38.36, 0.0, -46.0)
    for (u32 i = 0U; i < 16U; ++i) {
        const f32 j = (static_cast<f32>(i) - 7.5f) * 0.05f;
        const LightType type = (i < 12U) ? LightType::Point : LightType::Spot;
        lights.push_back(makeLight(Vec3{38.36f + j, j * 0.5f, -46.0f}, 2.0f, type));
    }

    // Group C: behind camera
    for (u32 i = 0U; i < 6U; ++i) {
        lights.push_back(makeLight(Vec3{0.0f, 0.0f, 12.0f + static_cast<f32>(i) * 2.0f}, 2.0f, LightType::Point));
    }

    // Group D: beyond zFar (100.0)
    for (u32 i = 0U; i < 6U; ++i) {
        lights.push_back(makeLight(Vec3{0.0f, 0.0f, -(120.0f + static_cast<f32>(i) * 5.0f)}, 2.0f, LightType::Point));
    }
    IX_TEST_CHECK(lights.size() == 40U);

    const usize gridBytes    = static_cast<usize>(clusterSys.GetTotalClusters()) * sizeof(GpuClusterLightCell);
    const usize indicesBytes = static_cast<usize>(clusterSys.GetMaxLightIndices()) * sizeof(u32);

    const RhiBufferDesc rbGridDesc{gridBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "RbLightGrid"};
    const RhiBufferDesc rbIdxDesc{indicesBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "RbLightIndices"};
    const RhiBufferDesc rbCntDesc{sizeof(u32), RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "RbCounter"};

    const RhiBufferHandle rbGrid = device.CreateBuffer(rbGridDesc);
    const RhiBufferHandle rbIdx  = device.CreateBuffer(rbIdxDesc);
    const RhiBufferHandle rbCnt  = device.CreateBuffer(rbCntDesc);
    IX_TEST_CHECK(rbGrid.IsValid() && rbIdx.IsValid() && rbCnt.IsValid());

    RenderGraph graph(device);

    // Frame 0: ClusterBuild + ClusterResetCounter + ClusterLightCull + ReadbackCopy
    {
        ClusteredPassHandles handles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, 0U, cam, kWidth, kHeight, lights, ForwardPlusDebugMode::Pbr, handles));
        IX_TEST_CHECK(clusterSys.WasClusterBuildDispatchedLastFrame());

        const RgBufferHandle rgRbGrid = graph.ImportBuffer("RbGrid", rbGrid, rbGridDesc);
        const RgBufferHandle rgRbIdx  = graph.ImportBuffer("RbIdx", rbIdx, rbIdxDesc);
        const RgBufferHandle rgRbCnt  = graph.ImportBuffer("RbCnt", rbCnt, rbCntDesc);

        IX_TEST_CHECK(graph.AddPass(
            "ClusterReadbackCopy", RgPassType::Transfer,
            [&](RgPassBuilder& b) {
                b.ReadBuffer(handles.lightGrid, RgBufferUsage::TransferSrc);
                b.ReadBuffer(handles.lightIndices, RgBufferUsage::TransferSrc);
                b.ReadBuffer(handles.atomicCounter, RgBufferUsage::TransferSrc);
                b.WriteBuffer(rgRbGrid, RgBufferUsage::TransferDst);
                b.WriteBuffer(rgRbIdx, RgBufferUsage::TransferDst);
                b.WriteBuffer(rgRbCnt, RgBufferUsage::TransferDst);
            },
            [handles, rgRbGrid, rgRbIdx, rgRbCnt, gridBytes, indicesBytes](const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                IX_TEST_CHECK(cmd.CopyBuffer(ctx.GetBuffer(handles.lightGrid), 0U,
                                             ctx.GetBuffer(rgRbGrid), 0U, gridBytes));
                IX_TEST_CHECK(cmd.CopyBuffer(ctx.GetBuffer(handles.lightIndices), 0U,
                                             ctx.GetBuffer(rgRbIdx), 0U, indicesBytes));
                IX_TEST_CHECK(cmd.CopyBuffer(ctx.GetBuffer(handles.atomicCounter), 0U,
                                             ctx.GetBuffer(rgRbCnt), 0U, sizeof(u32)));
            }));

        IX_TEST_CHECK(graph.Compile());
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();
    }

    // Readback and verify culling exactness
    std::vector<GpuClusterLightCell> cells(clusterSys.GetTotalClusters());
    std::vector<u32>                 indices(clusterSys.GetMaxLightIndices(), 0U);
    u32                              atomicTotal = 0U;

    IX_TEST_CHECK(device.ReadbackBufferData(rbGrid, cells.data(), gridBytes, 0U));
    IX_TEST_CHECK(device.ReadbackBufferData(rbIdx, indices.data(), indicesBytes, 0U));
    IX_TEST_CHECK(device.ReadbackBufferData(rbCnt, &atomicTotal, sizeof(u32), 0U));

    u32 sumCounts = 0U;
    for (const GpuClusterLightCell& c : cells) {
        IX_TEST_CHECK(c.count <= clusterSys.GetMaxLightsPerCluster());
        sumCounts += c.count;
    }
    IX_TEST_CHECK(atomicTotal == sumCounts);
    IX_TEST_CHECK(atomicTotal >= 28U); // At least Group A (12) + Group B (16)

    auto clusterIndex = [&](u32 x, u32 y, u32 z) noexcept -> u32 {
        return x + y * policy.clusterGridX + z * policy.clusterGridX * policy.clusterGridY;
    };

    const GpuClusterLightCell& cellA = cells[clusterIndex(8U, 4U, 6U)];
    const GpuClusterLightCell& cellB = cells[clusterIndex(14U, 4U, 20U)];

    // Cluster A must contain all 12 lights of Group A [0..11] and none from B/C/D [12..39]
    for (u32 i = 0U; i < 12U; ++i) {
        IX_TEST_CHECK(ContainsIndex(indices, cellA.offset, cellA.count, i));
    }
    for (u32 i = 12U; i < 40U; ++i) {
        IX_TEST_CHECK(!ContainsIndex(indices, cellA.offset, cellA.count, i));
    }

    // Cluster B must contain all 16 lights of Group B [12..27] and none from A/C/D
    for (u32 i = 12U; i < 28U; ++i) {
        IX_TEST_CHECK(ContainsIndex(indices, cellB.offset, cellB.count, i));
    }
    for (u32 i = 0U; i < 12U; ++i) {
        IX_TEST_CHECK(!ContainsIndex(indices, cellB.offset, cellB.count, i));
    }
    for (u32 i = 28U; i < 40U; ++i) {
        IX_TEST_CHECK(!ContainsIndex(indices, cellB.offset, cellB.count, i));
    }

    // Groups C [28..33] and D [34..39] must not appear in ANY cluster in the entire index list
    for (u32 i = 0U; i < atomicTotal && i < indices.size(); ++i) {
        if (indices[i] >= 28U) {
            IX_TEST_CHECK(indices[i] < 28U);
            break;
        }
    }

    IX_LOG_INFO("Tests",
                "GPU Cluster Culling Readback PASS: totalIndices=%u | cellA(8,4,6).count=%u | cellB(14,4,20).count=%u",
                atomicTotal, cellA.count, cellB.count);

    // Frame 1: unchanged projection & viewport -> ClusterBuild cache must skip ClusterBuild
    {
        graph.Reset();
        ClusteredPassHandles handles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, 1U, cam, kWidth, kHeight, lights, ForwardPlusDebugMode::Pbr, handles));
        IX_TEST_CHECK(!clusterSys.WasClusterBuildDispatchedLastFrame());

        IX_TEST_CHECK(graph.Compile());
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 1U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();
    }

    graph.Shutdown();
    device.DestroyBuffer(rbCnt);
    device.DestroyBuffer(rbIdx);
    device.DestroyBuffer(rbGrid);
    clusterSys.Shutdown();

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestForwardPlusImrAndTbdrEndToEnd(IRhiDevice& device,
                                       std::span<const u32> buildSpirv,
                                       std::span<const u32> cullSpirv,
                                       std::span<const u32> depthVertSpirv,
                                       std::span<const u32> fwdVertSpirv,
                                       std::span<const u32> fwdFragSpirv) {
    constexpr u32 kWidth  = 256U;
    constexpr u32 kHeight = 256U;

    HardwareCapabilities hw{};
    hw.gpu.probed         = true;
    hw.gpu.supportsVulkan = true;
    hw.gpu.isTbdr         = false;
    const TierPolicy policy = BuildTierPolicy(TierLevel::Tier1, hw);

    ClusteredLightSystem clusterSys;
    IX_TEST_CHECK(clusterSys.Initialize(device, policy, buildSpirv, cullSpirv));

    ForwardPlusPass forwardPass;
    IX_TEST_CHECK(forwardPass.Initialize(
        device, clusterSys, depthVertSpirv, fwdVertSpirv, fwdFragSpirv,
        RhiFormat::RGBA16_FLOAT, RhiFormat::D32_FLOAT));

    // Geometry: procedural unit cube
    const MeshData cube = CreateUnitCubeMesh();
    const usize vbBytes = cube.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = cube.indices.size() * sizeof(u32);
    const RhiBufferHandle vb = device.CreateBuffer(RhiBufferDesc{
        vbBytes, RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "FwdCubeVB"
    });
    const RhiBufferHandle ib = device.CreateBuffer(RhiBufferDesc{
        ibBytes, RhiBufferUsage::Index | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "FwdCubeIB"
    });
    IX_TEST_CHECK(device.UploadBufferData(vb, cube.vertices.data(), vbBytes, 0U));
    IX_TEST_CHECK(device.UploadBufferData(ib, cube.indices.data(), ibBytes, 0U));

    // Material Set 1 resources (fallback 1x1 textures + MaterialUBO)
    const ImageData whiteImg  = CreateDefaultWhiteImage();
    const ImageData normalImg = CreateDefaultFlatNormalImage();
    const ImageData mrImg     = CreateDefaultMetallicRoughnessImage();

    const RhiTextureHandle whiteTex = device.CreateTexture(RhiTextureDesc{
        1U, 1U, 1U, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "White1x1"
    });
    const RhiTextureHandle normalTex = device.CreateTexture(RhiTextureDesc{
        1U, 1U, 1U, RhiFormat::RGBA8_UNORM, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "Normal1x1"
    });
    const RhiTextureHandle mrTex = device.CreateTexture(RhiTextureDesc{
        1U, 1U, 1U, RhiFormat::RGBA8_UNORM, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "MR1x1"
    });
    IX_TEST_CHECK(device.UploadTextureData(whiteTex, whiteImg.pixels.data(), whiteImg.pixels.size(), 1U, 1U, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(device.UploadTextureData(normalTex, normalImg.pixels.data(), normalImg.pixels.size(), 1U, 1U, RhiFormat::RGBA8_UNORM));
    IX_TEST_CHECK(device.UploadTextureData(mrTex, mrImg.pixels.data(), mrImg.pixels.size(), 1U, 1U, RhiFormat::RGBA8_UNORM));

    const RhiSamplerHandle sampler = device.CreateSampler(RhiSamplerDesc{});
    const RhiBufferHandle  matUbo  = device.CreateBuffer(RhiBufferDesc{
        sizeof(MaterialUniformData), RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "FwdMatUBO"
    });
    MaterialData matData{};
    matData.baseColorFactor = Vec4{0.85f, 0.45f, 0.25f, 1.0f};
    matData.metallicFactor  = 0.2f;
    matData.roughnessFactor = 0.4f;
    const MaterialUniformData packedMat = PackMaterialUniform(matData);
    IX_TEST_CHECK(device.UploadBufferData(matUbo, &packedMat, sizeof(packedMat), 0U));

    const RhiDescriptorSetHandle matSet = device.CreateDescriptorSet(forwardPass.GetMaterialSetLayout());
    IX_TEST_CHECK(matSet.IsValid());
    {
        RhiDescriptorWrite w0{}; w0.set = matSet; w0.binding = 0U; w0.type = RhiDescriptorType::UniformBuffer; w0.buffer = matUbo;
        RhiDescriptorWrite w1{}; w1.set = matSet; w1.binding = 1U; w1.type = RhiDescriptorType::CombinedImageSampler; w1.texture = whiteTex; w1.sampler = sampler;
        RhiDescriptorWrite w2{}; w2.set = matSet; w2.binding = 2U; w2.type = RhiDescriptorType::CombinedImageSampler; w2.texture = normalTex; w2.sampler = sampler;
        RhiDescriptorWrite w3{}; w3.set = matSet; w3.binding = 3U; w3.type = RhiDescriptorType::CombinedImageSampler; w3.texture = mrTex; w3.sampler = sampler;
        RhiDescriptorWrite w4{}; w4.set = matSet; w4.binding = 4U; w4.type = RhiDescriptorType::CombinedImageSampler; w4.texture = whiteTex; w4.sampler = sampler;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w0) && device.UpdateDescriptorSet(w1) &&
                      device.UpdateDescriptorSet(w2) && device.UpdateDescriptorSet(w3) &&
                      device.UpdateDescriptorSet(w4));
    }

    const RhiTextureDesc hdrDesc{
        kWidth, kHeight, 1U, RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "FwdHdrTarget"
    };
    const RhiTextureHandle hdrTarget = device.CreateTexture(hdrDesc);
    IX_TEST_CHECK(hdrTarget.IsValid());

    Camera cam;
    cam.SetPosition(Vec3{0.0f, 1.2f, 3.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetPerspective(math::ToRadians(60.0f), 1.0f, 0.1f, 100.0f);

    const SceneUniformData sceneUbo = BuildSceneUniform(
        cam, Vec3{0.4f, 0.8f, 0.4f}, Vec3{1.0f, 0.98f, 0.95f}, 2.5f, 0.15f);

    std::array<GpuLightData, 2> localLights{};
    localLights[0].positionAndRange     = Vec4{1.5f, 1.0f, 1.5f, 8.0f};
    localLights[0].colorAndIntensity    = Vec4{1.0f, 0.3f, 0.2f, 5.0f};
    localLights[0].type                 = static_cast<u32>(LightType::Point);
    localLights[1].positionAndRange     = Vec4{-1.5f, 1.5f, 1.5f, 10.0f};
    localLights[1].colorAndIntensity    = Vec4{0.2f, 0.6f, 1.0f, 6.0f};
    localLights[1].directionAndOuterCos = Vec4{0.577f, -0.577f, -0.577f, std::cos(math::ToRadians(35.0f))};
    localLights[1].innerConeCos         = std::cos(math::ToRadians(20.0f));
    localLights[1].type                 = static_cast<u32>(LightType::Spot);

    ForwardPlusDrawItem drawItem{};
    drawItem.vertexBuffer  = vb;
    drawItem.indexBuffer   = ib;
    drawItem.indexCount    = static_cast<u32>(cube.indices.size());
    drawItem.useU16Indices = false;
    drawItem.materialSet   = matSet;
    drawItem.pushConstants = BuildObjectPushConstants(Mat4(1.0f));
    drawItem.doubleSided   = false;

    RenderGraph graph(device);
    graph.EnableGpuTimestamps(true);

    // Run both modes: Frame 0 = IMR (enableDepthPrepass = true), Frame 1 = TBDR (enableDepthPrepass = false)
    const std::array<bool, 2> modes{true, false};
    for (u32 frame = 0U; frame < 2U; ++frame) {
        const bool imrMode = modes[frame];
        graph.Reset();

        ClusteredPassHandles clusterHandles{};
        IX_TEST_CHECK(clusterSys.AddToRenderGraph(
            graph, frame, cam, kWidth, kHeight, localLights,
            imrMode ? ForwardPlusDebugMode::Pbr : ForwardPlusDebugMode::ClusterHeatmap,
            clusterHandles));

        const RgTextureHandle rgHdr = graph.ImportTexture(
            "HdrTarget", hdrTarget, hdrDesc, RhiTextureLayout::Undefined, RhiTextureLayout::ShaderReadOnly);
        const RgTextureHandle rgDepth = graph.CreateTexture(
            "SceneDepth", RhiTextureDesc{kWidth, kHeight, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});

        IX_TEST_CHECK(forwardPass.AddToRenderGraph(
            graph, frame, sceneUbo, clusterHandles, rgHdr, rgDepth,
            std::span<const ForwardPlusDrawItem>(&drawItem, 1U),
            imrMode));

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
            IX_LOG_INFO("Tests", "[%s] GPU timing [%s]: %.4f ms",
                        imrMode ? "IMR" : "TBDR",
                        t.passName ? t.passName : "<unnamed>",
                        t.gpuTimeMs);
        }
    }

    graph.Shutdown();
    device.DestroyTexture(hdrTarget);
    device.DestroyDescriptorSet(matSet);
    device.DestroyBuffer(matUbo);
    device.DestroySampler(sampler);
    device.DestroyTexture(mrTex);
    device.DestroyTexture(normalTex);
    device.DestroyTexture(whiteTex);
    device.DestroyBuffer(ib);
    device.DestroyBuffer(vb);
    forwardPass.Shutdown();
    clusterSys.Shutdown();

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Clustered Forward+ (Vulkan GPU + Readback + IMR/TBDR) test suite...");

    const std::string shaderDir = IXION_RENDER_SHADER_DIR;
    std::vector<u32> buildSpirv;
    std::vector<u32> cullSpirv;
    std::vector<u32> depthVertSpirv;
    std::vector<u32> fwdVertSpirv;
    std::vector<u32> fwdFragSpirv;

    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/cluster_build.comp.spv", buildSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/cluster_cull.comp.spv", cullSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/depth_prepass.vert.spv", depthVertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/forward_plus.vert.spv", fwdVertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/forward_plus.frag.spv", fwdFragSpirv));

    RhiDeviceDesc desc{};
    desc.preferredBackend  = RhiBackend::Vulkan;
    desc.appName           = "IxionClusteredLightTests";
    desc.enableValidation  = true;
    desc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr && g_failedChecks == 0) {
        IX_TEST_CHECK(device->GetBackend() == RhiBackend::Vulkan);
        TestDeterministicGpuClusterCulling(*device, buildSpirv, cullSpirv);
        TestForwardPlusImrAndTbdrEndToEnd(*device, buildSpirv, cullSpirv, depthVertSpirv, fwdVertSpirv, fwdFragSpirv);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL CLUSTERED LIGHT TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "CLUSTERED LIGHT TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
