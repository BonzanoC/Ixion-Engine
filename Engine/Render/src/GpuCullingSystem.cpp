#include <ixion/render/GpuCullingSystem.h>

#include <ixion/core/Log.h>

#include <algorithm>

namespace ixion {

GpuCullingSystem::~GpuCullingSystem() {
    Shutdown();
}

bool GpuCullingSystem::Initialize(IRhiDevice& device,
                                  std::span<const u32> cullCompSpirv,
                                  const Config& config) noexcept {
    if (cullCompSpirv.empty() || config.maxInstances == 0U || config.maxDrawsPerBucket == 0U) {
        IX_LOG_ERROR("GpuCullingSystem", "Invalid Initialize parameters.");
        return false;
    }

    if (m_initialized) {
        Shutdown();
    }

    m_device = &device;
    m_config = config;

    m_cullShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Compute,
        cullCompSpirv,
        "main",
        "GpuCullMeshletsCS"
    });
    if (!m_cullShader.IsValid()) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to create gpu_cull_meshlets compute shader.");
        Shutdown();
        return false;
    }

    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 11U;
    layoutDesc.debugName    = "GpuCullSetLayout";
    layoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[4]  = RhiDescriptorBinding{4U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[5]  = RhiDescriptorBinding{5U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[6]  = RhiDescriptorBinding{6U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[7]  = RhiDescriptorBinding{7U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[8]  = RhiDescriptorBinding{8U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[9]  = RhiDescriptorBinding{9U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    layoutDesc.bindings[10] = RhiDescriptorBinding{10U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Compute};

    m_cullSetLayout = m_device->CreateDescriptorSetLayout(layoutDesc);
    if (!m_cullSetLayout.IsValid()) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to create GpuCull descriptor set layout.");
        Shutdown();
        return false;
    }

    RhiComputePipelineDesc pipeDesc{};
    pipeDesc.computeShader        = m_cullShader;
    pipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_cullSetLayout, 1U);
    pipeDesc.debugName            = "GpuCullMeshletsPipeline";
    m_cullPipeline                = m_device->CreateComputePipeline(pipeDesc);
    if (!m_cullPipeline.IsValid()) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to create GpuCullMeshlets compute pipeline.");
        Shutdown();
        return false;
    }

    // Internal 1x1 far-depth (1.0f) fallback texture & Nearest sampler so bindings 8..9 are always valid
    RhiSamplerDesc defaultSamplerDesc{};
    defaultSamplerDesc.minFilter     = RhiFilterMode::Nearest;
    defaultSamplerDesc.magFilter     = RhiFilterMode::Nearest;
    defaultSamplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    defaultSamplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    defaultSamplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    defaultSamplerDesc.maxAnisotropy = 1.0f;
    defaultSamplerDesc.compareEnable = false;
    defaultSamplerDesc.debugName     = "GpuCullDefaultHiZSampler";
    m_defaultNearestSampler          = m_device->CreateSampler(defaultSamplerDesc);

    RhiTextureDesc fallbackHiZDesc{};
    fallbackHiZDesc.width       = 1U;
    fallbackHiZDesc.height      = 1U;
    fallbackHiZDesc.mipLevels   = 1U;
    fallbackHiZDesc.format      = RhiFormat::R32_FLOAT;
    fallbackHiZDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
    fallbackHiZDesc.debugName   = "GpuCullFallbackHiZTex";
    fallbackHiZDesc.type        = RhiTextureType::Texture2D;
    fallbackHiZDesc.arrayLayers = 1U;
    m_defaultFallbackHiZTex     = m_device->CreateTexture(fallbackHiZDesc);

    const f32 farDepthValue = 1.0f;
    if (!m_defaultNearestSampler.IsValid() || !m_defaultFallbackHiZTex.IsValid() ||
        !m_device->UploadTextureData(m_defaultFallbackHiZTex,
                                     &farDepthValue,
                                     sizeof(f32),
                                     1U,
                                     1U,
                                     RhiFormat::R32_FLOAT)) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to create internal fallback Hi-Z texture/sampler.");
        Shutdown();
        return false;
    }

    const usize instanceBytes         = static_cast<usize>(m_config.maxInstances) * sizeof(GpuCullInstance);
    const usize totalDraws            = static_cast<usize>(m_config.maxDrawsPerBucket) * 2U;
    const usize indirectBytes         = totalDraws * sizeof(RhiDrawIndexedIndirectCommand);
    const usize visibleDrawBytes      = totalDraws * sizeof(GpuVisibleDrawData);
    const usize meshTaskIndirectBytes = 2U * sizeof(RhiDrawMeshTasksIndirectCommand);

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_paramsUbo[f] = m_device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullParams),
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "GpuCullParamsUBO"
        });
        m_instanceBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            instanceBytes,
            RhiBufferUsage::Storage,
            RhiMemoryUsage::CpuToGpu,
            "GpuCullInstanceBuffer"
        });
        m_indirectCommandBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            indirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullIndirectCommandBuffer"
        });
        m_visibleDrawBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            visibleDrawBytes,
            RhiBufferUsage::Storage,
            RhiMemoryUsage::GpuOnly,
            "GpuCullVisibleDrawBuffer"
        });
        m_countAndStatsBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullCountAndStatsBuffer"
        });
        m_meshTaskIndirectBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            meshTaskIndirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullMeshTaskIndirectBuffer"
        });
        m_statsReadbackBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuToCpu,
            "GpuCullStatsReadbackBuffer"
        });
        m_cullSets[f] = m_device->CreateDescriptorSet(m_cullSetLayout);

        // Phase 2 resources
        m_phase2ParamsUbo[f] = m_device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullParams),
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "GpuCullPhase2ParamsUBO"
        });
        m_phase2IndirectCommandBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            indirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2IndirectCommandBuffer"
        });
        m_phase2VisibleDrawBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            visibleDrawBytes,
            RhiBufferUsage::Storage,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2VisibleDrawBuffer"
        });
        m_phase2CountAndStatsBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2CountAndStatsBuffer"
        });
        m_phase2MeshTaskIndirectBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            meshTaskIndirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2MeshTaskIndirectBuffer"
        });
        m_phase2StatsReadbackBuffers[f] = m_device->CreateBuffer(RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuToCpu,
            "GpuCullPhase2StatsReadbackBuffer"
        });
        m_phase2CullSets[f] = m_device->CreateDescriptorSet(m_cullSetLayout);

        if (!m_paramsUbo[f].IsValid() || !m_instanceBuffers[f].IsValid() ||
            !m_indirectCommandBuffers[f].IsValid() || !m_visibleDrawBuffers[f].IsValid() ||
            !m_countAndStatsBuffers[f].IsValid() || !m_meshTaskIndirectBuffers[f].IsValid() ||
            !m_statsReadbackBuffers[f].IsValid() || !m_cullSets[f].IsValid() ||
            !m_phase2ParamsUbo[f].IsValid() || !m_phase2IndirectCommandBuffers[f].IsValid() ||
            !m_phase2VisibleDrawBuffers[f].IsValid() || !m_phase2CountAndStatsBuffers[f].IsValid() ||
            !m_phase2MeshTaskIndirectBuffers[f].IsValid() || !m_phase2StatsReadbackBuffers[f].IsValid() ||
            !m_phase2CullSets[f].IsValid()) {
            IX_LOG_ERROR("GpuCullingSystem", "Failed to allocate per-frame GPU culling resources (slot %u).", f);
            Shutdown();
            return false;
        }

        auto writeBuf = [&](RhiDescriptorSetHandle set, u32 binding, RhiDescriptorType type, RhiBufferHandle buf) noexcept {
            RhiDescriptorWrite w{};
            w.set     = set;
            w.binding = binding;
            w.type    = type;
            w.buffer  = buf;
            return m_device->UpdateDescriptorSet(w);
        };

        auto writeHiZTex = [&](RhiDescriptorSetHandle set, u32 binding, RhiTextureHandle tex, RhiSamplerHandle smp) noexcept {
            RhiDescriptorWrite w{};
            w.set             = set;
            w.binding         = binding;
            w.type            = RhiDescriptorType::CombinedImageSampler;
            w.texture         = tex;
            w.sampler         = smp;
            w.mipLevel        = 0U;
            w.mipLevelCount   = kAllSubresources;
            w.baseArrayLayer  = 0U;
            w.arrayLayerCount = 1U;
            return m_device->UpdateDescriptorSet(w);
        };

        if (!writeBuf(m_cullSets[f], 0U, RhiDescriptorType::UniformBuffer, m_paramsUbo[f]) ||
            !writeBuf(m_cullSets[f], 1U, RhiDescriptorType::StorageBuffer, m_instanceBuffers[f]) ||
            !writeBuf(m_cullSets[f], 5U, RhiDescriptorType::StorageBuffer, m_indirectCommandBuffers[f]) ||
            !writeBuf(m_cullSets[f], 6U, RhiDescriptorType::StorageBuffer, m_visibleDrawBuffers[f]) ||
            !writeBuf(m_cullSets[f], 7U, RhiDescriptorType::StorageBuffer, m_countAndStatsBuffers[f]) ||
            !writeHiZTex(m_cullSets[f], 8U, m_defaultFallbackHiZTex, m_defaultNearestSampler) ||
            !writeHiZTex(m_cullSets[f], 9U, m_defaultFallbackHiZTex, m_defaultNearestSampler) ||
            !writeBuf(m_cullSets[f], 10U, RhiDescriptorType::StorageBuffer, m_meshTaskIndirectBuffers[f]) ||
            !writeBuf(m_phase2CullSets[f], 0U, RhiDescriptorType::UniformBuffer, m_phase2ParamsUbo[f]) ||
            !writeBuf(m_phase2CullSets[f], 1U, RhiDescriptorType::StorageBuffer, m_instanceBuffers[f]) ||
            !writeBuf(m_phase2CullSets[f], 5U, RhiDescriptorType::StorageBuffer, m_phase2IndirectCommandBuffers[f]) ||
            !writeBuf(m_phase2CullSets[f], 6U, RhiDescriptorType::StorageBuffer, m_phase2VisibleDrawBuffers[f]) ||
            !writeBuf(m_phase2CullSets[f], 7U, RhiDescriptorType::StorageBuffer, m_phase2CountAndStatsBuffers[f]) ||
            !writeHiZTex(m_phase2CullSets[f], 8U, m_defaultFallbackHiZTex, m_defaultNearestSampler) ||
            !writeHiZTex(m_phase2CullSets[f], 9U, m_defaultFallbackHiZTex, m_defaultNearestSampler) ||
            !writeBuf(m_phase2CullSets[f], 10U, RhiDescriptorType::StorageBuffer, m_phase2MeshTaskIndirectBuffers[f])) {
            IX_LOG_ERROR("GpuCullingSystem", "Failed to write per-frame GPU culling descriptors (slot %u).", f);
            Shutdown();
            return false;
        }

        m_cachedPrevHiZ[f]    = m_defaultFallbackHiZTex;
        m_cachedCurrHiZ[f]    = m_defaultFallbackHiZTex;
        m_cachedHiZSampler[f] = m_defaultNearestSampler;
    }

    m_initialized   = true;
    m_geometryBound = false;
    return true;
}

void GpuCullingSystem::Shutdown() noexcept {
    if (m_device != nullptr) {
        auto destroyBuf = [&](RhiBufferHandle& h) noexcept {
            if (h.IsValid()) {
                m_device->DestroyBuffer(h);
                h = {};
            }
        };

        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (m_phase2CullSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_phase2CullSets[f]);
                m_phase2CullSets[f] = {};
            }
            destroyBuf(m_phase2StatsReadbackBuffers[f]);
            destroyBuf(m_phase2MeshTaskIndirectBuffers[f]);
            destroyBuf(m_phase2CountAndStatsBuffers[f]);
            destroyBuf(m_phase2VisibleDrawBuffers[f]);
            destroyBuf(m_phase2IndirectCommandBuffers[f]);
            destroyBuf(m_phase2ParamsUbo[f]);

            if (m_cullSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_cullSets[f]);
                m_cullSets[f] = {};
            }
            destroyBuf(m_statsReadbackBuffers[f]);
            destroyBuf(m_meshTaskIndirectBuffers[f]);
            destroyBuf(m_countAndStatsBuffers[f]);
            destroyBuf(m_visibleDrawBuffers[f]);
            destroyBuf(m_indirectCommandBuffers[f]);
            destroyBuf(m_instanceBuffers[f]);
            destroyBuf(m_paramsUbo[f]);
        }

        if (m_defaultFallbackHiZTex.IsValid()) {
            m_device->DestroyTexture(m_defaultFallbackHiZTex);
            m_defaultFallbackHiZTex = {};
        }
        if (m_defaultNearestSampler.IsValid()) {
            m_device->DestroySampler(m_defaultNearestSampler);
            m_defaultNearestSampler = {};
        }
        if (m_cullPipeline.IsValid()) {
            m_device->DestroyPipeline(m_cullPipeline);
            m_cullPipeline = {};
        }
        if (m_cullSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_cullSetLayout);
            m_cullSetLayout = {};
        }
        if (m_cullShader.IsValid()) {
            m_device->DestroyShader(m_cullShader);
            m_cullShader = {};
        }
    }

    m_cachedPrevHiZ.fill({});
    m_cachedCurrHiZ.fill({});
    m_cachedHiZSampler.fill({});
    m_boundMeshInfoBuffer = {};
    m_device              = nullptr;
    m_config              = {};
    m_initialized         = false;
    m_geometryBound       = false;
}

bool GpuCullingSystem::UpdateGeometryBindings(RhiBufferHandle meshInfoBuffer,
                                              RhiBufferHandle meshletBuffer,
                                              RhiBufferHandle meshletFirstIndexBuffer) noexcept {
    if (!m_initialized || m_device == nullptr ||
        !meshInfoBuffer.IsValid() || !meshletBuffer.IsValid() || !meshletFirstIndexBuffer.IsValid()) {
        return false;
    }

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        auto writeStorage = [&](RhiDescriptorSetHandle set, u32 binding, RhiBufferHandle buf) noexcept {
            RhiDescriptorWrite w{};
            w.set     = set;
            w.binding = binding;
            w.type    = RhiDescriptorType::StorageBuffer;
            w.buffer  = buf;
            return m_device->UpdateDescriptorSet(w);
        };

        if (!writeStorage(m_cullSets[f], 2U, meshInfoBuffer) ||
            !writeStorage(m_cullSets[f], 3U, meshletBuffer) ||
            !writeStorage(m_cullSets[f], 4U, meshletFirstIndexBuffer) ||
            !writeStorage(m_phase2CullSets[f], 2U, meshInfoBuffer) ||
            !writeStorage(m_phase2CullSets[f], 3U, meshletBuffer) ||
            !writeStorage(m_phase2CullSets[f], 4U, meshletFirstIndexBuffer)) {
            IX_LOG_ERROR("GpuCullingSystem", "Failed to update global geometry descriptors (slot %u).", f);
            m_boundMeshInfoBuffer = {};
            m_geometryBound       = false;
            return false;
        }
    }

    m_boundMeshInfoBuffer = meshInfoBuffer;
    m_geometryBound       = true;
    return true;
}

bool GpuCullingSystem::UpdateHiZBindings(u32 frameIndex,
                                         RhiTextureHandle prevHiZTexture,
                                         RhiTextureHandle currHiZTexture,
                                         RhiSamplerHandle nearestSampler) noexcept {
    if (!m_initialized || m_device == nullptr) {
        return false;
    }

    const u32              slot        = frameIndex % kRgMaxFramesInFlight;
    const RhiTextureHandle resolvedPrev = prevHiZTexture.IsValid() ? prevHiZTexture : m_defaultFallbackHiZTex;
    const RhiTextureHandle resolvedCurr = currHiZTexture.IsValid() ? currHiZTexture : m_defaultFallbackHiZTex;
    const RhiSamplerHandle resolvedSmp  = nearestSampler.IsValid() ? nearestSampler : m_defaultNearestSampler;

    if (resolvedPrev == m_cachedPrevHiZ[slot] &&
        resolvedCurr == m_cachedCurrHiZ[slot] &&
        resolvedSmp == m_cachedHiZSampler[slot]) {
        return true;
    }

    auto writeHiZTex = [&](RhiDescriptorSetHandle set, u32 binding, RhiTextureHandle tex) noexcept {
        RhiDescriptorWrite w{};
        w.set             = set;
        w.binding         = binding;
        w.type            = RhiDescriptorType::CombinedImageSampler;
        w.texture         = tex;
        w.sampler         = resolvedSmp;
        w.mipLevel        = 0U;
        w.mipLevelCount   = kAllSubresources;
        w.baseArrayLayer  = 0U;
        w.arrayLayerCount = 1U;
        return m_device->UpdateDescriptorSet(w);
    };

    // Phase 1 set never samples uCurrHiZPyramid (binding 9), so keep binding 9 on the always-ShaderReadOnly fallback
    // to prevent any Vulkan Validation Layer layout mismatch while currHiZ is Undefined/General before HiZBuild.
    if (!writeHiZTex(m_cullSets[slot], 8U, resolvedPrev) ||
        !writeHiZTex(m_cullSets[slot], 9U, m_defaultFallbackHiZTex) ||
        !writeHiZTex(m_phase2CullSets[slot], 8U, resolvedPrev) ||
        !writeHiZTex(m_phase2CullSets[slot], 9U, resolvedCurr)) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to update Hi-Z descriptors (slot %u).", slot);
        return false;
    }

    m_cachedPrevHiZ[slot]    = resolvedPrev;
    m_cachedCurrHiZ[slot]    = resolvedCurr;
    m_cachedHiZSampler[slot] = resolvedSmp;
    return true;
}

bool GpuCullingSystem::AddToRenderGraph(RenderGraph& graph,
                                        u32 frameIndex,
                                        const GpuCullParams& params,
                                        std::span<const GpuCullInstance> instances,
                                        bool clearIndirectCommandsForFallback,
                                        GpuCullPassHandles& outHandles,
                                        RgTextureHandle prevHiZRg) noexcept {
    outHandles = {};
    if (!m_initialized || m_device == nullptr) {
        return false;
    }
    if (!instances.empty() && !m_geometryBound) {
        IX_LOG_ERROR("GpuCullingSystem", "AddToRenderGraph called with instances before UpdateGeometryBindings.");
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;

    u32 uploadedCount = static_cast<u32>(instances.size());
    if (uploadedCount > m_config.maxInstances) {
        IX_LOG_WARN("GpuCullingSystem",
                    "Instance count (%u) exceeds configured maxInstances (%u); clamping.",
                    uploadedCount,
                    m_config.maxInstances);
        uploadedCount = m_config.maxInstances;
    }

    GpuCullParams uploadParams     = params;
    uploadParams.instanceCount     = uploadedCount;
    uploadParams.maxDrawsPerBucket = m_config.maxDrawsPerBucket;

    if (!m_device->UploadBufferData(m_paramsUbo[slot], &uploadParams, sizeof(GpuCullParams), 0U)) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to upload GpuCullParams.");
        return false;
    }

    if (uploadedCount > 0U) {
        const usize copyBytes = static_cast<usize>(uploadedCount) * sizeof(GpuCullInstance);
        if (!m_device->UploadBufferData(m_instanceBuffers[slot], instances.data(), copyBytes, 0U)) {
            IX_LOG_ERROR("GpuCullingSystem", "Failed to upload %u GpuCullInstance entries.", uploadedCount);
            return false;
        }
    }

    const usize instanceBytes         = static_cast<usize>(m_config.maxInstances) * sizeof(GpuCullInstance);
    const usize totalDraws            = static_cast<usize>(m_config.maxDrawsPerBucket) * 2U;
    const usize indirectBytes         = totalDraws * sizeof(RhiDrawIndexedIndirectCommand);
    const usize visibleDrawBytes      = totalDraws * sizeof(GpuVisibleDrawData);
    const usize meshTaskIndirectBytes = 2U * sizeof(RhiDrawMeshTasksIndirectCommand);

    const RgBufferHandle instanceRg = graph.ImportBuffer(
        "GpuCullInstances",
        m_instanceBuffers[slot],
        RhiBufferDesc{instanceBytes, RhiBufferUsage::Storage, RhiMemoryUsage::CpuToGpu, "GpuCullInstances"},
        RhiPipelineStageFlags::Host,
        RhiAccessFlags::HostWrite);

    const RgBufferHandle indirectCmdRg = graph.ImportBuffer(
        "GpuCullIndirectCommands",
        m_indirectCommandBuffers[slot],
        RhiBufferDesc{
            indirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullIndirectCommands"
        });

    const RgBufferHandle visibleDrawRg = graph.ImportBuffer(
        "GpuCullVisibleDraws",
        m_visibleDrawBuffers[slot],
        RhiBufferDesc{visibleDrawBytes, RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "GpuCullVisibleDraws"});

    const RgBufferHandle countAndStatsRg = graph.ImportBuffer(
        "GpuCullCountAndStats",
        m_countAndStatsBuffers[slot],
        RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullCountAndStats"
        });

    const RgBufferHandle meshTaskIndirectRg = graph.ImportBuffer(
        "GpuCullMeshTaskIndirect",
        m_meshTaskIndirectBuffers[slot],
        RhiBufferDesc{
            meshTaskIndirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullMeshTaskIndirect"
        });

    const RgBufferHandle statsReadbackRg = graph.ImportBuffer(
        "GpuCullStatsReadback",
        m_statsReadbackBuffers[slot],
        RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuToCpu,
            "GpuCullStatsReadback"
        });

    if (!instanceRg.IsValid() || !indirectCmdRg.IsValid() || !visibleDrawRg.IsValid() ||
        !countAndStatsRg.IsValid() || !meshTaskIndirectRg.IsValid() || !statsReadbackRg.IsValid()) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to import GPU culling buffers into RenderGraph.");
        return false;
    }

    // Pass 1: GpuCullReset (Transfer)
    struct CullResetData {
        RgBufferHandle countAndStats;
        RgBufferHandle meshTaskIndirect;
        RgBufferHandle indirectCommands;
        usize          indirectTotalBytes;
        bool           clearIndirect;
    };

    const bool addedReset = graph.AddPass<CullResetData>(
        "GpuCullReset",
        RgPassType::Transfer,
        [&](RgPassBuilder& b, CullResetData& d) {
            d.countAndStats      = countAndStatsRg;
            d.meshTaskIndirect   = meshTaskIndirectRg;
            d.indirectCommands   = indirectCmdRg;
            d.indirectTotalBytes = indirectBytes;
            d.clearIndirect      = clearIndirectCommandsForFallback;
            b.WriteBuffer(countAndStatsRg, RgBufferUsage::TransferWrite);
            b.WriteBuffer(meshTaskIndirectRg, RgBufferUsage::TransferWrite);
            if (clearIndirectCommandsForFallback) {
                b.WriteBuffer(indirectCmdRg, RgBufferUsage::TransferWrite);
            }
        },
        [](const CullResetData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd          = ctx.GetCommandList();
            const RhiBufferHandle cnt     = ctx.GetBuffer(d.countAndStats);
            const RhiBufferHandle meshInd = ctx.GetBuffer(d.meshTaskIndirect);
            cmd.FillBuffer(cnt, 0U, sizeof(GpuCullStats), 0U);
            cmd.FillBuffer(meshInd, 0U, 2U * sizeof(RhiDrawMeshTasksIndirectCommand), 0U);
            if (d.clearIndirect) {
                const RhiBufferHandle ind = ctx.GetBuffer(d.indirectCommands);
                cmd.FillBuffer(ind, 0U, d.indirectTotalBytes, 0U);
            }
        });
    if (!addedReset) {
        return false;
    }

    // Pass 2: GpuCullMeshlets (Compute)
    struct CullMeshletsData {
        RhiPipelineHandle      pipeline;
        RhiDescriptorSetHandle descriptorSet;
        RgBufferHandle         countAndStats;
        u32                    instanceCount;
    };

    const bool addedCull = graph.AddPass<CullMeshletsData>(
        "GpuCullMeshlets",
        RgPassType::Compute,
        [&](RgPassBuilder& b, CullMeshletsData& d) {
            d.pipeline      = m_cullPipeline;
            d.descriptorSet = m_cullSets[slot];
            d.countAndStats = countAndStatsRg;
            d.instanceCount = uploadedCount;

            b.ReadBuffer(instanceRg, RgBufferUsage::StorageReadCompute);
            if (prevHiZRg.IsValid()) {
                b.ReadTexture(prevHiZRg,
                              RgTextureUsage::SampledCompute,
                              RhiTextureSubresourceRange{0U, kAllSubresources, 0U, 1U});
            }
            b.WriteBuffer(indirectCmdRg, RgBufferUsage::StorageWriteCompute);
            b.WriteBuffer(visibleDrawRg, RgBufferUsage::StorageWriteCompute);
            b.WriteBuffer(countAndStatsRg, RgBufferUsage::StorageReadWriteCompute);
            b.WriteBuffer(meshTaskIndirectRg, RgBufferUsage::StorageReadWriteCompute);
        },
        [](const CullMeshletsData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            if (d.instanceCount > 0U) {
                cmd.BindComputePipeline(d.pipeline);
                cmd.BindComputeDescriptorSet(0U, d.pipeline, d.descriptorSet);
                cmd.Dispatch(d.instanceCount, 1U, 1U);
            }

            // Ensure countAndStatsBuffer writes are visible to Transfer (GpuCullStatsCopy),
            // DrawIndirect (PrimaryVertexGpuDriven), and AllGraphics/Task (OpportunisticMeshShaderIndirect).
            RhiBufferBarrier countBarrier{};
            countBarrier.buffer    = ctx.GetBuffer(d.countAndStats);
            countBarrier.offset    = 0U;
            countBarrier.size      = sizeof(GpuCullStats);
            countBarrier.srcStage  = RhiPipelineStageFlags::Transfer | RhiPipelineStageFlags::ComputeShader;
            countBarrier.srcAccess = RhiAccessFlags::TransferWrite | RhiAccessFlags::ShaderWrite;
            countBarrier.dstStage  = RhiPipelineStageFlags::DrawIndirect |
                                     RhiPipelineStageFlags::AllGraphics |
                                     RhiPipelineStageFlags::Transfer;
            countBarrier.dstAccess = RhiAccessFlags::IndirectCommandRead |
                                     RhiAccessFlags::ShaderRead |
                                     RhiAccessFlags::TransferRead;
            cmd.BufferBarrier(std::span<const RhiBufferBarrier>(&countBarrier, 1U));
        });
    if (!addedCull) {
        return false;
    }

    // Pass 3: GpuCullStatsCopy (Transfer, side-effect so telemetry always runs)
    struct CullStatsCopyData {
        RgBufferHandle countAndStats;
        RgBufferHandle statsReadback;
    };

    const bool addedStatsCopy = graph.AddPass<CullStatsCopyData>(
        "GpuCullStatsCopy",
        RgPassType::Transfer,
        [&](RgPassBuilder& b, CullStatsCopyData& d) {
            d.countAndStats = countAndStatsRg;
            d.statsReadback = statsReadbackRg;
            b.ReadBuffer(countAndStatsRg, RgBufferUsage::TransferRead);
            b.WriteBuffer(statsReadbackRg, RgBufferUsage::TransferWrite);
            b.SetSideEffect(true);
        },
        [](const CullStatsCopyData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            cmd.CopyBuffer(ctx.GetBuffer(d.countAndStats),
                           0U,
                           ctx.GetBuffer(d.statsReadback),
                           0U,
                           sizeof(GpuCullStats));
        });
    if (!addedStatsCopy) {
        return false;
    }

    outHandles.instanceBuffer            = instanceRg;
    outHandles.indirectCommandBuffer     = indirectCmdRg;
    outHandles.visibleDrawBuffer         = visibleDrawRg;
    outHandles.countAndStatsBuffer       = countAndStatsRg;
    outHandles.meshTaskIndirectBuffer    = meshTaskIndirectRg;
    outHandles.maxDrawsPerBucket         = m_config.maxDrawsPerBucket;
    outHandles.singleSidedIndirectOffset = 0U;
    outHandles.doubleSidedIndirectOffset = static_cast<usize>(m_config.maxDrawsPerBucket) *
                                           sizeof(RhiDrawIndexedIndirectCommand);
    outHandles.singleSidedCountOffset    = 0U;
    outHandles.doubleSidedCountOffset    = sizeof(u32);
    outHandles.useIndirectCount          = !clearIndirectCommandsForFallback;
    return true;
}

bool GpuCullingSystem::AddPhase2ToRenderGraph(RenderGraph& graph,
                                              u32 frameIndex,
                                              const GpuCullParams& phase2Params,
                                              u32 instanceCount,
                                              RgTextureHandle prevHiZRg,
                                              RgTextureHandle currHiZRg,
                                              bool clearIndirectCommandsForFallback,
                                              GpuCullPassHandles& outPhase2Handles) noexcept {
    outPhase2Handles = {};
    if (!m_initialized || m_device == nullptr) {
        return false;
    }
    if (instanceCount > 0U && !m_geometryBound) {
        IX_LOG_ERROR("GpuCullingSystem", "AddPhase2ToRenderGraph called with instances before UpdateGeometryBindings.");
        return false;
    }

    const u32 slot         = frameIndex % kRgMaxFramesInFlight;
    const u32 clampedCount = std::min(instanceCount, m_config.maxInstances);

    GpuCullParams uploadParams     = phase2Params;
    uploadParams.instanceCount     = clampedCount;
    uploadParams.maxDrawsPerBucket = m_config.maxDrawsPerBucket;
    uploadParams.flags            |= GpuCullFlags::HiZPhase2Disocclusion;

    if (!m_device->UploadBufferData(m_phase2ParamsUbo[slot], &uploadParams, sizeof(GpuCullParams), 0U)) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to upload Phase 2 GpuCullParams.");
        return false;
    }

    const usize instanceBytes         = static_cast<usize>(m_config.maxInstances) * sizeof(GpuCullInstance);
    const usize totalDraws            = static_cast<usize>(m_config.maxDrawsPerBucket) * 2U;
    const usize indirectBytes         = totalDraws * sizeof(RhiDrawIndexedIndirectCommand);
    const usize visibleDrawBytes      = totalDraws * sizeof(GpuVisibleDrawData);
    const usize meshTaskIndirectBytes = 2U * sizeof(RhiDrawMeshTasksIndirectCommand);

    const RgBufferHandle instanceRg = graph.ImportBuffer(
        "GpuCullPhase2Instances",
        m_instanceBuffers[slot],
        RhiBufferDesc{instanceBytes, RhiBufferUsage::Storage, RhiMemoryUsage::CpuToGpu, "GpuCullPhase2Instances"},
        RhiPipelineStageFlags::Host,
        RhiAccessFlags::HostWrite);

    const RgBufferHandle indirectCmdRg = graph.ImportBuffer(
        "GpuCullPhase2IndirectCommands",
        m_phase2IndirectCommandBuffers[slot],
        RhiBufferDesc{
            indirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2IndirectCommands"
        });

    const RgBufferHandle visibleDrawRg = graph.ImportBuffer(
        "GpuCullPhase2VisibleDraws",
        m_phase2VisibleDrawBuffers[slot],
        RhiBufferDesc{visibleDrawBytes, RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "GpuCullPhase2VisibleDraws"});

    const RgBufferHandle countAndStatsRg = graph.ImportBuffer(
        "GpuCullPhase2CountAndStats",
        m_phase2CountAndStatsBuffers[slot],
        RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect |
                RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2CountAndStats"
        });

    const RgBufferHandle meshTaskIndirectRg = graph.ImportBuffer(
        "GpuCullPhase2MeshTaskIndirect",
        m_phase2MeshTaskIndirectBuffers[slot],
        RhiBufferDesc{
            meshTaskIndirectBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GpuCullPhase2MeshTaskIndirect"
        });

    const RgBufferHandle statsReadbackRg = graph.ImportBuffer(
        "GpuCullPhase2StatsReadback",
        m_phase2StatsReadbackBuffers[slot],
        RhiBufferDesc{
            sizeof(GpuCullStats),
            RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuToCpu,
            "GpuCullPhase2StatsReadback"
        });

    if (!instanceRg.IsValid() || !indirectCmdRg.IsValid() || !visibleDrawRg.IsValid() ||
        !countAndStatsRg.IsValid() || !meshTaskIndirectRg.IsValid() || !statsReadbackRg.IsValid()) {
        IX_LOG_ERROR("GpuCullingSystem", "Failed to import Phase 2 GPU culling buffers into RenderGraph.");
        return false;
    }

    // Pass 1: GpuCullPhase2Reset (Transfer)
    struct Phase2ResetData {
        RgBufferHandle countAndStats;
        RgBufferHandle meshTaskIndirect;
        RgBufferHandle indirectCommands;
        usize          indirectTotalBytes;
        bool           clearIndirect;
    };

    const bool addedReset = graph.AddPass<Phase2ResetData>(
        "GpuCullPhase2Reset",
        RgPassType::Transfer,
        [&](RgPassBuilder& b, Phase2ResetData& d) {
            d.countAndStats      = countAndStatsRg;
            d.meshTaskIndirect   = meshTaskIndirectRg;
            d.indirectCommands   = indirectCmdRg;
            d.indirectTotalBytes = indirectBytes;
            d.clearIndirect      = clearIndirectCommandsForFallback;
            b.WriteBuffer(countAndStatsRg, RgBufferUsage::TransferWrite);
            b.WriteBuffer(meshTaskIndirectRg, RgBufferUsage::TransferWrite);
            if (clearIndirectCommandsForFallback) {
                b.WriteBuffer(indirectCmdRg, RgBufferUsage::TransferWrite);
            }
        },
        [](const Phase2ResetData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd          = ctx.GetCommandList();
            const RhiBufferHandle cnt     = ctx.GetBuffer(d.countAndStats);
            const RhiBufferHandle meshInd = ctx.GetBuffer(d.meshTaskIndirect);
            cmd.FillBuffer(cnt, 0U, sizeof(GpuCullStats), 0U);
            cmd.FillBuffer(meshInd, 0U, 2U * sizeof(RhiDrawMeshTasksIndirectCommand), 0U);
            if (d.clearIndirect) {
                const RhiBufferHandle ind = ctx.GetBuffer(d.indirectCommands);
                cmd.FillBuffer(ind, 0U, d.indirectTotalBytes, 0U);
            }
        });
    if (!addedReset) {
        return false;
    }

    // Pass 2: GpuCullPhase2Meshlets (Compute)
    struct Phase2CullData {
        RhiPipelineHandle      pipeline;
        RhiDescriptorSetHandle descriptorSet;
        RgBufferHandle         countAndStats;
        u32                    instanceCount;
    };

    const bool addedCull = graph.AddPass<Phase2CullData>(
        "GpuCullPhase2Meshlets",
        RgPassType::Compute,
        [&](RgPassBuilder& b, Phase2CullData& d) {
            d.pipeline      = m_cullPipeline;
            d.descriptorSet = m_phase2CullSets[slot];
            d.countAndStats = countAndStatsRg;
            d.instanceCount = clampedCount;

            b.ReadBuffer(instanceRg, RgBufferUsage::StorageReadCompute);
            if (prevHiZRg.IsValid()) {
                b.ReadTexture(prevHiZRg,
                              RgTextureUsage::SampledCompute,
                              RhiTextureSubresourceRange{0U, kAllSubresources, 0U, 1U});
            }
            if (currHiZRg.IsValid()) {
                b.ReadTexture(currHiZRg,
                              RgTextureUsage::SampledCompute,
                              RhiTextureSubresourceRange{0U, kAllSubresources, 0U, 1U});
            }
            b.WriteBuffer(indirectCmdRg, RgBufferUsage::StorageWriteCompute);
            b.WriteBuffer(visibleDrawRg, RgBufferUsage::StorageWriteCompute);
            b.WriteBuffer(countAndStatsRg, RgBufferUsage::StorageReadWriteCompute);
            b.WriteBuffer(meshTaskIndirectRg, RgBufferUsage::StorageReadWriteCompute);
        },
        [](const Phase2CullData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            if (d.instanceCount > 0U) {
                cmd.BindComputePipeline(d.pipeline);
                cmd.BindComputeDescriptorSet(0U, d.pipeline, d.descriptorSet);
                cmd.Dispatch(d.instanceCount, 1U, 1U);
            }

            RhiBufferBarrier countBarrier{};
            countBarrier.buffer    = ctx.GetBuffer(d.countAndStats);
            countBarrier.offset    = 0U;
            countBarrier.size      = sizeof(GpuCullStats);
            countBarrier.srcStage  = RhiPipelineStageFlags::Transfer | RhiPipelineStageFlags::ComputeShader;
            countBarrier.srcAccess = RhiAccessFlags::TransferWrite | RhiAccessFlags::ShaderWrite;
            countBarrier.dstStage  = RhiPipelineStageFlags::DrawIndirect |
                                     RhiPipelineStageFlags::AllGraphics |
                                     RhiPipelineStageFlags::Transfer;
            countBarrier.dstAccess = RhiAccessFlags::IndirectCommandRead |
                                     RhiAccessFlags::ShaderRead |
                                     RhiAccessFlags::TransferRead;
            cmd.BufferBarrier(std::span<const RhiBufferBarrier>(&countBarrier, 1U));
        });
    if (!addedCull) {
        return false;
    }

    // Pass 3: GpuCullPhase2StatsCopy (Transfer, side-effect)
    struct Phase2StatsCopyData {
        RgBufferHandle countAndStats;
        RgBufferHandle statsReadback;
    };

    const bool addedStatsCopy = graph.AddPass<Phase2StatsCopyData>(
        "GpuCullPhase2StatsCopy",
        RgPassType::Transfer,
        [&](RgPassBuilder& b, Phase2StatsCopyData& d) {
            d.countAndStats = countAndStatsRg;
            d.statsReadback = statsReadbackRg;
            b.ReadBuffer(countAndStatsRg, RgBufferUsage::TransferRead);
            b.WriteBuffer(statsReadbackRg, RgBufferUsage::TransferWrite);
            b.SetSideEffect(true);
        },
        [](const Phase2StatsCopyData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            cmd.CopyBuffer(ctx.GetBuffer(d.countAndStats),
                           0U,
                           ctx.GetBuffer(d.statsReadback),
                           0U,
                           sizeof(GpuCullStats));
        });
    if (!addedStatsCopy) {
        return false;
    }

    outPhase2Handles.instanceBuffer            = instanceRg;
    outPhase2Handles.indirectCommandBuffer     = indirectCmdRg;
    outPhase2Handles.visibleDrawBuffer         = visibleDrawRg;
    outPhase2Handles.countAndStatsBuffer       = countAndStatsRg;
    outPhase2Handles.meshTaskIndirectBuffer    = meshTaskIndirectRg;
    outPhase2Handles.maxDrawsPerBucket         = m_config.maxDrawsPerBucket;
    outPhase2Handles.singleSidedIndirectOffset = 0U;
    outPhase2Handles.doubleSidedIndirectOffset = static_cast<usize>(m_config.maxDrawsPerBucket) *
                                                 sizeof(RhiDrawIndexedIndirectCommand);
    outPhase2Handles.singleSidedCountOffset    = 0U;
    outPhase2Handles.doubleSidedCountOffset    = sizeof(u32);
    outPhase2Handles.useIndirectCount          = !clearIndirectCommandsForFallback;
    return true;
}

bool GpuCullingSystem::ReadbackStats(u32 frameIndex, GpuCullStats& outStats) const noexcept {
    if (!m_initialized || m_device == nullptr) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    if (!m_statsReadbackBuffers[slot].IsValid()) {
        return false;
    }

    return m_device->ReadbackBufferData(m_statsReadbackBuffers[slot], &outStats, sizeof(GpuCullStats), 0U);
}

bool GpuCullingSystem::ReadbackPhase2Stats(u32 frameIndex, GpuCullStats& outStats) const noexcept {
    if (!m_initialized || m_device == nullptr) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    if (!m_phase2StatsReadbackBuffers[slot].IsValid()) {
        return false;
    }

    return m_device->ReadbackBufferData(m_phase2StatsReadbackBuffers[slot], &outStats, sizeof(GpuCullStats), 0U);
}

} // namespace ixion
