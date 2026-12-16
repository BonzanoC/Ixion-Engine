#include <ixion/render/ClusteredLightSystem.h>

#include <ixion/core/Log.h>

#include <algorithm>
#include <cmath>

namespace ixion {

void ComputeClusterSliceScaleBias(u32 gridDimZ,
                                  f32 zNear,
                                  f32 zFar,
                                  f32& outScale,
                                  f32& outBias) noexcept {
    if (gridDimZ == 0U || !std::isfinite(zNear) || !std::isfinite(zFar) ||
        zNear <= 0.0f || zFar <= zNear) {
        outScale = 0.0f;
        outBias  = 0.0f;
        return;
    }

    const f32 logRatio = std::log(zFar / zNear);
    if (!std::isfinite(logRatio) || logRatio <= 1e-6f) {
        outScale = 0.0f;
        outBias  = 0.0f;
        return;
    }

    const f32 dimZ = static_cast<f32>(gridDimZ);
    outScale = dimZ / logRatio;
    outBias  = -dimZ * std::log(zNear) / logRatio;
}

u32 ComputeClusterZSlice(f32 positiveViewDepth,
                         u32 gridDimZ,
                         f32 zNear,
                         f32 sliceScale,
                         f32 sliceBias) noexcept {
    if (gridDimZ == 0U || !std::isfinite(positiveViewDepth) ||
        !std::isfinite(zNear) || !std::isfinite(sliceScale) || !std::isfinite(sliceBias) ||
        zNear <= 0.0f) {
        return 0U;
    }

    const f32 clampedDepth = positiveViewDepth < zNear ? zNear : positiveViewDepth;
    const f32 rawSlice     = std::floor(std::log(clampedDepth) * sliceScale + sliceBias);
    if (!std::isfinite(rawSlice) || rawSlice <= 0.0f) {
        return 0U;
    }
    const u32 slice = static_cast<u32>(rawSlice);
    return slice >= gridDimZ ? (gridDimZ - 1U) : slice;
}

ClusteredLightSystem::~ClusteredLightSystem() {
    Shutdown();
}

bool ClusteredLightSystem::Initialize(IRhiDevice& device,
                                      const TierPolicy& policy,
                                      std::span<const u32> buildSpirv,
                                      std::span<const u32> cullSpirv) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    if (policy.clusterGridX == 0U || policy.clusterGridY == 0U || policy.clusterGridZ == 0U ||
        policy.maxLightsPerCluster == 0U || buildSpirv.empty() || cullSpirv.empty()) {
        IX_LOG_ERROR("ClusteredLightSystem", "Initialize rejected invalid grid policy or empty SPIR-V.");
        return false;
    }

    m_device              = &device;
    m_gridDimX            = policy.clusterGridX;
    m_gridDimY            = policy.clusterGridY;
    m_gridDimZ            = policy.clusterGridZ;
    m_totalClusters       = m_gridDimX * m_gridDimY * m_gridDimZ;
    m_maxLightsPerCluster = std::min(policy.maxLightsPerCluster, kShaderMaxLightsPerCluster);
    m_maxLightIndices     = m_totalClusters * m_maxLightsPerCluster;

    m_buildShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Compute, buildSpirv, "main", "ClusterBuildCS"
    });
    m_cullShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Compute, cullSpirv, "main", "ClusterCullCS"
    });
    if (!m_buildShader.IsValid() || !m_cullShader.IsValid()) {
        IX_LOG_ERROR("ClusteredLightSystem", "Failed to create cluster compute shaders.");
        Shutdown();
        return false;
    }

    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 6U;
    layoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[4]  = RhiDescriptorBinding{4U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[5]  = RhiDescriptorBinding{5U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    m_computeLayout = device.CreateDescriptorSetLayout(layoutDesc);
    if (!m_computeLayout.IsValid()) {
        IX_LOG_ERROR("ClusteredLightSystem", "Failed to create cluster compute descriptor set layout.");
        Shutdown();
        return false;
    }

    RhiComputePipelineDesc buildPipeDesc{};
    buildPipeDesc.computeShader        = m_buildShader;
    buildPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_computeLayout, 1U);
    buildPipeDesc.debugName            = "ClusterBuildPipeline";
    m_buildPipeline = device.CreateComputePipeline(buildPipeDesc);

    RhiComputePipelineDesc cullPipeDesc{};
    cullPipeDesc.computeShader        = m_cullShader;
    cullPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_computeLayout, 1U);
    cullPipeDesc.debugName            = "ClusterCullPipeline";
    m_cullPipeline = device.CreateComputePipeline(cullPipeDesc);

    if (!m_buildPipeline.IsValid() || !m_cullPipeline.IsValid()) {
        IX_LOG_ERROR("ClusteredLightSystem", "Failed to create cluster compute pipelines.");
        Shutdown();
        return false;
    }

    m_clusterAabbBuffer = device.CreateBuffer(RhiBufferDesc{
        static_cast<usize>(m_totalClusters) * sizeof(GpuClusterAabb),
        RhiBufferUsage::Storage,
        RhiMemoryUsage::GpuOnly,
        "ClusterAabbSSBO"
    });
    if (!m_clusterAabbBuffer.IsValid()) {
        Shutdown();
        return false;
    }

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_paramsUbo[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(GpuClusterParams),
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "ClusterParamsUBO"
        });
        m_lightBuffer[f] = device.CreateBuffer(RhiBufferDesc{
            static_cast<usize>(kMaxActiveLocalLights) * sizeof(GpuLightData),
            RhiBufferUsage::Storage,
            RhiMemoryUsage::CpuToGpu,
            "ClusterLightsSSBO"
        });
        m_lightGrid[f] = device.CreateBuffer(RhiBufferDesc{
            static_cast<usize>(m_totalClusters) * sizeof(GpuClusterLightCell),
            RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc,
            RhiMemoryUsage::GpuOnly,
            "ClusterLightGridSSBO"
        });
        m_lightIndexList[f] = device.CreateBuffer(RhiBufferDesc{
            static_cast<usize>(m_maxLightIndices) * sizeof(u32),
            RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc,
            RhiMemoryUsage::GpuOnly,
            "ClusterLightIndexSSBO"
        });
        m_atomicCounter[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(u32),
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst | RhiBufferUsage::TransferSrc,
            RhiMemoryUsage::GpuOnly,
            "ClusterAtomicCounterSSBO"
        });
        m_computeSets[f] = device.CreateDescriptorSet(m_computeLayout);

        if (!m_paramsUbo[f].IsValid() || !m_lightBuffer[f].IsValid() ||
            !m_lightGrid[f].IsValid() || !m_lightIndexList[f].IsValid() ||
            !m_atomicCounter[f].IsValid() || !m_computeSets[f].IsValid()) {
            IX_LOG_ERROR("ClusteredLightSystem", "Failed to allocate per-frame cluster buffers/descriptors.");
            Shutdown();
            return false;
        }

        auto writeBuf = [&](u32 binding, RhiDescriptorType type, RhiBufferHandle buf) noexcept {
            RhiDescriptorWrite w{};
            w.set     = m_computeSets[f];
            w.binding = binding;
            w.type    = type;
            w.buffer  = buf;
            return device.UpdateDescriptorSet(w);
        };

        if (!writeBuf(0U, RhiDescriptorType::UniformBuffer, m_paramsUbo[f]) ||
            !writeBuf(1U, RhiDescriptorType::StorageBuffer, m_clusterAabbBuffer) ||
            !writeBuf(2U, RhiDescriptorType::StorageBuffer, m_lightBuffer[f]) ||
            !writeBuf(3U, RhiDescriptorType::StorageBuffer, m_lightGrid[f]) ||
            !writeBuf(4U, RhiDescriptorType::StorageBuffer, m_lightIndexList[f]) ||
            !writeBuf(5U, RhiDescriptorType::StorageBuffer, m_atomicCounter[f])) {
            IX_LOG_ERROR("ClusteredLightSystem", "Failed to bind per-frame cluster descriptor set.");
            Shutdown();
            return false;
        }
    }

    m_frustumBuilt                      = false;
    m_wasClusterBuildDispatchedLastFrame = false;
    m_initialized                       = true;
    return true;
}

void ClusteredLightSystem::Shutdown() noexcept {
    if (m_device != nullptr) {
        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (m_computeSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_computeSets[f]);
                m_computeSets[f] = {};
            }
            if (m_atomicCounter[f].IsValid()) {
                m_device->DestroyBuffer(m_atomicCounter[f]);
                m_atomicCounter[f] = {};
            }
            if (m_lightIndexList[f].IsValid()) {
                m_device->DestroyBuffer(m_lightIndexList[f]);
                m_lightIndexList[f] = {};
            }
            if (m_lightGrid[f].IsValid()) {
                m_device->DestroyBuffer(m_lightGrid[f]);
                m_lightGrid[f] = {};
            }
            if (m_lightBuffer[f].IsValid()) {
                m_device->DestroyBuffer(m_lightBuffer[f]);
                m_lightBuffer[f] = {};
            }
            if (m_paramsUbo[f].IsValid()) {
                m_device->DestroyBuffer(m_paramsUbo[f]);
                m_paramsUbo[f] = {};
            }
        }

        if (m_clusterAabbBuffer.IsValid()) {
            m_device->DestroyBuffer(m_clusterAabbBuffer);
            m_clusterAabbBuffer = {};
        }
        if (m_cullPipeline.IsValid()) {
            m_device->DestroyPipeline(m_cullPipeline);
            m_cullPipeline = {};
        }
        if (m_buildPipeline.IsValid()) {
            m_device->DestroyPipeline(m_buildPipeline);
            m_buildPipeline = {};
        }
        if (m_computeLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_computeLayout);
            m_computeLayout = {};
        }
        if (m_cullShader.IsValid()) {
            m_device->DestroyShader(m_cullShader);
            m_cullShader = {};
        }
        if (m_buildShader.IsValid()) {
            m_device->DestroyShader(m_buildShader);
            m_buildShader = {};
        }
    }

    m_device                            = nullptr;
    m_initialized                       = false;
    m_gridDimX                          = 0U;
    m_gridDimY                          = 0U;
    m_gridDimZ                          = 0U;
    m_totalClusters                     = 0U;
    m_maxLightsPerCluster               = 0U;
    m_maxLightIndices                   = 0U;
    m_frustumBuilt                      = false;
    m_wasClusterBuildDispatchedLastFrame = false;
}

bool ClusteredLightSystem::AddToRenderGraph(RenderGraph& graph,
                                            u32 frameIndex,
                                            const Camera& camera,
                                            u32 screenWidth,
                                            u32 screenHeight,
                                            std::span<const GpuLightData> localLights,
                                            ForwardPlusDebugMode debugMode,
                                            ClusteredPassHandles& outHandles) noexcept {
    outHandles = {};
    if (!m_initialized || m_device == nullptr || screenWidth == 0U || screenHeight == 0U) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;

    const Mat4 proj    = camera.GetProjectionMatrix();
    const Mat4 view    = camera.GetViewMatrix();
    const Mat4 invProj = glm::inverse(proj);
    const f32  zNear   = camera.GetNearPlane();
    const f32  zFar    = camera.GetFarPlane();

    f32 sliceScale = 0.0f;
    f32 sliceBias  = 0.0f;
    ComputeClusterSliceScaleBias(m_gridDimZ, zNear, zFar, sliceScale, sliceBias);

    u32 activeLightCount = static_cast<u32>(localLights.size());
    if (activeLightCount > kMaxActiveLocalLights) {
        IX_LOG_WARN("ClusteredLightSystem",
                    "Clamping localLights (%u) to kMaxActiveLocalLights (%u).",
                    activeLightCount, kMaxActiveLocalLights);
        activeLightCount = kMaxActiveLocalLights;
    }

    GpuClusterParams params{};
    params.invProj             = invProj;
    params.view                = view;
    params.gridDimX            = m_gridDimX;
    params.gridDimY            = m_gridDimY;
    params.gridDimZ            = m_gridDimZ;
    params.totalClusters       = m_totalClusters;
    params.screenWidth         = screenWidth;
    params.screenHeight        = screenHeight;
    params.lightCount          = activeLightCount;
    params.maxLightsPerCluster = m_maxLightsPerCluster;
    params.zNear               = zNear;
    params.zFar                = zFar;
    params.sliceScale          = sliceScale;
    params.sliceBias           = sliceBias;
    params.debugMode           = static_cast<u32>(debugMode);
    params.maxLightIndices     = m_maxLightIndices;

    if (!m_device->UploadBufferData(m_paramsUbo[slot], &params, sizeof(GpuClusterParams), 0U)) {
        IX_LOG_ERROR("ClusteredLightSystem", "Failed to upload GpuClusterParams.");
        return false;
    }
    if (activeLightCount > 0U) {
        if (!m_device->UploadBufferData(m_lightBuffer[slot],
                                        localLights.data(),
                                        static_cast<usize>(activeLightCount) * sizeof(GpuLightData),
                                        0U)) {
            IX_LOG_ERROR("ClusteredLightSystem", "Failed to upload local lights buffer.");
            return false;
        }
    }

    const bool frustumDirty =
        !m_frustumBuilt ||
        screenWidth != m_cachedScreenWidth ||
        screenHeight != m_cachedScreenHeight ||
        std::fabs(zNear - m_cachedZNear) > 1e-6f ||
        std::fabs(zFar - m_cachedZFar) > 1e-6f ||
        std::fabs(proj[0][0] - m_cachedProj00) > 1e-6f ||
        std::fabs(proj[1][1] - m_cachedProj11) > 1e-6f;

    outHandles.clusterAabbs = graph.ImportBuffer(
        "ClusterAabbs",
        m_clusterAabbBuffer,
        RhiBufferDesc{static_cast<usize>(m_totalClusters) * sizeof(GpuClusterAabb), RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "ClusterAabbs"});

    outHandles.lights = graph.ImportBuffer(
        "ClusterLights",
        m_lightBuffer[slot],
        RhiBufferDesc{static_cast<usize>(kMaxActiveLocalLights) * sizeof(GpuLightData), RhiBufferUsage::Storage, RhiMemoryUsage::CpuToGpu, "ClusterLights"});

    outHandles.lightGrid = graph.ImportBuffer(
        "ClusterLightGrid",
        m_lightGrid[slot],
        RhiBufferDesc{static_cast<usize>(m_totalClusters) * sizeof(GpuClusterLightCell), RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc, RhiMemoryUsage::GpuOnly, "ClusterLightGrid"});

    outHandles.lightIndices = graph.ImportBuffer(
        "ClusterLightIndices",
        m_lightIndexList[slot],
        RhiBufferDesc{static_cast<usize>(m_maxLightIndices) * sizeof(u32), RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc, RhiMemoryUsage::GpuOnly, "ClusterLightIndices"});

    outHandles.atomicCounter = graph.ImportBuffer(
        "ClusterAtomicCounter",
        m_atomicCounter[slot],
        RhiBufferDesc{sizeof(u32), RhiBufferUsage::Storage | RhiBufferUsage::TransferDst | RhiBufferUsage::TransferSrc, RhiMemoryUsage::GpuOnly, "ClusterAtomicCounter"});

    if (!outHandles.clusterAabbs.IsValid() || !outHandles.lights.IsValid() ||
        !outHandles.lightGrid.IsValid() || !outHandles.lightIndices.IsValid() ||
        !outHandles.atomicCounter.IsValid()) {
        return false;
    }

    const RhiDescriptorSetHandle computeSet = m_computeSets[slot];

    if (frustumDirty) {
        struct BuildPassData {
            RhiPipelineHandle      pipeline;
            RhiDescriptorSetHandle set;
            u32                    groupsX;
            u32                    groupsY;
            u32                    groupsZ;
        };

        const bool addedBuild = graph.AddPass<BuildPassData>(
            "ClusterBuild",
            RgPassType::Compute,
            [&](RgPassBuilder& b, BuildPassData& d) {
                d.pipeline = m_buildPipeline;
                d.set      = computeSet;
                d.groupsX  = (m_gridDimX + 3U) / 4U;
                d.groupsY  = (m_gridDimY + 3U) / 4U;
                d.groupsZ  = (m_gridDimZ + 3U) / 4U;
                b.WriteBuffer(outHandles.clusterAabbs, RgBufferUsage::StorageWriteCompute);
            },
            [](const BuildPassData& d, const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                cmd.BindComputePipeline(d.pipeline);
                cmd.BindComputeDescriptorSet(0U, d.pipeline, d.set);
                cmd.Dispatch(d.groupsX, d.groupsY, d.groupsZ);
            });
        if (!addedBuild) {
            return false;
        }

        m_frustumBuilt                      = true;
        m_cachedScreenWidth                 = screenWidth;
        m_cachedScreenHeight                = screenHeight;
        m_cachedZNear                       = zNear;
        m_cachedZFar                        = zFar;
        m_cachedProj00                      = proj[0][0];
        m_cachedProj11                      = proj[1][1];
        m_wasClusterBuildDispatchedLastFrame = true;
    } else {
        m_wasClusterBuildDispatchedLastFrame = false;
    }

    // Pass: Reset atomic counter to 0 via Transfer FillBuffer.
    {
        struct ResetPassData {
            RgBufferHandle counterHandle;
        };
        const bool addedReset = graph.AddPass<ResetPassData>(
            "ClusterResetCounter",
            RgPassType::Transfer,
            [&](RgPassBuilder& b, ResetPassData& d) {
                d.counterHandle = outHandles.atomicCounter;
                b.WriteBuffer(outHandles.atomicCounter, RgBufferUsage::TransferDst);
            },
            [](const ResetPassData& d, const RgPassContext& ctx) {
                ctx.GetCommandList().FillBuffer(ctx.GetBuffer(d.counterHandle), 0U, sizeof(u32), 0U);
            });
        if (!addedReset) {
            return false;
        }
    }

    // Pass: Light Culling Compute pass.
    {
        struct CullPassData {
            RhiPipelineHandle      pipeline;
            RhiDescriptorSetHandle set;
            u32                    groupsX;
        };
        const bool addedCull = graph.AddPass<CullPassData>(
            "ClusterLightCull",
            RgPassType::Compute,
            [&](RgPassBuilder& b, CullPassData& d) {
                d.pipeline = m_cullPipeline;
                d.set      = computeSet;
                d.groupsX  = (m_totalClusters + 63U) / 64U;
                b.ReadBuffer(outHandles.clusterAabbs, RgBufferUsage::StorageReadCompute);
                b.ReadBuffer(outHandles.lights, RgBufferUsage::StorageReadCompute);
                b.WriteBuffer(outHandles.lightGrid, RgBufferUsage::StorageWriteCompute);
                b.WriteBuffer(outHandles.lightIndices, RgBufferUsage::StorageWriteCompute);
                b.WriteBuffer(outHandles.atomicCounter, RgBufferUsage::StorageReadWriteCompute);
            },
            [](const CullPassData& d, const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                cmd.BindComputePipeline(d.pipeline);
                cmd.BindComputeDescriptorSet(0U, d.pipeline, d.set);
                cmd.Dispatch(d.groupsX, 1U, 1U);
            });
        if (!addedCull) {
            return false;
        }
    }

    return true;
}

} // namespace ixion
