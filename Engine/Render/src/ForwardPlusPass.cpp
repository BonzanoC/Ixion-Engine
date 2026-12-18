#include <ixion/render/ForwardPlusPass.h>

#include <ixion/core/Log.h>
#include <ixion/rhi/IRhiCommandList.h>

#include <cstddef>

namespace ixion {

namespace {

bool TransitionFallbackShadowToReadOnly(IRhiDevice& device, RhiTextureHandle texture) noexcept {
    IRhiCommandList* cmd = device.BeginCommandList();
    if (cmd == nullptr) {
        return false;
    }
    RhiTextureBarrier barrier{};
    barrier.texture         = texture;
    barrier.oldLayout       = RhiTextureLayout::Undefined;
    barrier.newLayout       = RhiTextureLayout::DepthStencilReadOnly;
    barrier.srcStage        = RhiPipelineStageFlags::TopOfPipe;
    barrier.dstStage        = RhiPipelineStageFlags::FragmentShader;
    barrier.srcAccess       = RhiAccessFlags::None;
    barrier.dstAccess       = RhiAccessFlags::ShaderRead;
    barrier.subresource     = RhiTextureSubresourceRange{0U, 1U, 0U, kAllSubresources};
    cmd->TextureBarrier(std::span<const RhiTextureBarrier>(&barrier, 1U));
    cmd->End();
    if (!device.SubmitCommandList(cmd, nullptr, 0U)) {
        return false;
    }
    device.WaitIdle();
    return true;
}

} // namespace

ObjectPushConstants PackObjectPushConstants(const Mat4& model,
                                            const Mat4& normalMatrix,
                                            u32 materialId,
                                            u32 lodLevel,
                                            u32 meshletId) noexcept {
    ObjectPushConstants pc{};
    pc.model              = model;
    pc.normalMatrix       = normalMatrix;
    pc.normalMatrix[3][0] = static_cast<f32>(materialId);
    pc.normalMatrix[3][1] = static_cast<f32>(lodLevel);
    pc.normalMatrix[3][2] = static_cast<f32>(meshletId);
    return pc;
}

ForwardPlusPass::~ForwardPlusPass() {
    Shutdown();
}

bool ForwardPlusPass::Initialize(IRhiDevice& device,
                                 const ClusteredLightSystem& clusterSystem,
                                 std::span<const u32> depthPrepassVertSpirv,
                                 std::span<const u32> forwardVertSpirv,
                                 std::span<const u32> forwardFragSpirv,
                                 RhiFormat colorFormat,
                                 RhiFormat depthFormat) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    if (!clusterSystem.IsInitialized() || depthPrepassVertSpirv.empty() ||
        forwardVertSpirv.empty() || forwardFragSpirv.empty()) {
        IX_LOG_ERROR("ForwardPlusPass", "Initialize rejected uninitialized cluster system or empty SPIR-V.");
        return false;
    }

    m_device      = &device;
    m_colorFormat = colorFormat;
    m_depthFormat = depthFormat;

    m_depthPrepassVertShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, depthPrepassVertSpirv, "main", "DepthPrepassVS"
    });
    m_forwardVertShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, forwardVertSpirv, "main", "ForwardPlusVS"
    });
    m_forwardFragShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Fragment, forwardFragSpirv, "main", "ForwardPlusFS"
    });
    if (!m_depthPrepassVertShader.IsValid() || !m_forwardVertShader.IsValid() || !m_forwardFragShader.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ shaders.");
        Shutdown();
        return false;
    }

    // Set 0: SceneUBO + ClusterParamsUBO + Lights + LightGrid + LightIndices
    RhiDescriptorSetLayoutDesc sceneLayoutDesc{};
    sceneLayoutDesc.bindingCount = 5U;
    sceneLayoutDesc.bindings[0]  = RhiDescriptorBinding{
        0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment
    };
    sceneLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    sceneLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    sceneLayoutDesc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    sceneLayoutDesc.bindings[4]  = RhiDescriptorBinding{4U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    m_sceneSetLayout = device.CreateDescriptorSetLayout(sceneLayoutDesc);

    // Set 1: MaterialUBO + 4 texture maps (M4-5 contract)
    RhiDescriptorSetLayoutDesc matLayoutDesc{};
    matLayoutDesc.bindingCount = 5U;
    matLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    matLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    matLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    matLayoutDesc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    matLayoutDesc.bindings[4]  = RhiDescriptorBinding{4U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    m_materialSetLayout = device.CreateDescriptorSetLayout(matLayoutDesc);

    if (!m_sceneSetLayout.IsValid() || !m_materialSetLayout.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ descriptor set layouts.");
        Shutdown();
        return false;
    }

    // Vertex input definitions matching Vertex3D (48 B)
    const RhiVertexBinding vertexBinding{0U, static_cast<u32>(sizeof(Vertex3D)), false};
    const std::array<RhiVertexAttribute, 1> depthAttributes{{
        RhiVertexAttribute{0U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))}
    }};
    const std::array<RhiVertexAttribute, 4> forwardAttributes{{
        RhiVertexAttribute{0U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))},
        RhiVertexAttribute{1U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, normal))},
        RhiVertexAttribute{2U, 0U, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(Vertex3D, uv))},
        RhiVertexAttribute{3U, 0U, RhiFormat::R32G32B32A32_FLOAT, static_cast<u32>(offsetof(Vertex3D, tangent))}
    }};

    const RhiPushConstantRange pushRange{
        RhiShaderStageFlags::Vertex, 0U, static_cast<u32>(sizeof(ObjectPushConstants))
    };
    const std::array<RhiDescriptorSetLayoutHandle, 2> forwardLayouts{m_sceneSetLayout, m_materialSetLayout};

    // 1. Depth Prepass pipelines (depth-only: colorFormat = Unknown, depthWrite = true, Less)
    RhiGraphicsPipelineDesc depthPipeDesc{};
    depthPipeDesc.vertexShader         = m_depthPrepassVertShader;
    depthPipeDesc.vertexBindings       = std::span<const RhiVertexBinding>(&vertexBinding, 1U);
    depthPipeDesc.vertexAttributes     = depthAttributes;
    depthPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_sceneSetLayout, 1U);
    depthPipeDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&pushRange, 1U);
    depthPipeDesc.cullMode             = RhiCullMode::Back;
    depthPipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    depthPipeDesc.colorFormat          = RhiFormat::Unknown;
    depthPipeDesc.depthFormat          = depthFormat;
    depthPipeDesc.depthTestEnable      = true;
    depthPipeDesc.depthWriteEnable     = true;
    depthPipeDesc.depthCompareOp       = RhiCompareOp::Less;
    depthPipeDesc.debugName            = "ZPrepassPipeline";
    m_depthPrepassPipeline = device.CreateGraphicsPipeline(depthPipeDesc);

    depthPipeDesc.cullMode  = RhiCullMode::None;
    depthPipeDesc.debugName = "ZPrepassDoubleSidedPipeline";
    m_depthPrepassDoubleSidedPipeline = device.CreateGraphicsPipeline(depthPipeDesc);

    // 2. Opaque Prepass pipelines (IMR: depthWrite = false, Equal)
    RhiGraphicsPipelineDesc opaqueDesc{};
    opaqueDesc.vertexShader         = m_forwardVertShader;
    opaqueDesc.fragmentShader       = m_forwardFragShader;
    opaqueDesc.vertexBindings       = std::span<const RhiVertexBinding>(&vertexBinding, 1U);
    opaqueDesc.vertexAttributes     = forwardAttributes;
    opaqueDesc.descriptorSetLayouts = forwardLayouts;
    opaqueDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&pushRange, 1U);
    opaqueDesc.cullMode             = RhiCullMode::Back;
    opaqueDesc.frontFace            = RhiFrontFace::CounterClockwise;
    opaqueDesc.colorFormat          = colorFormat;
    opaqueDesc.depthFormat          = depthFormat;
    opaqueDesc.depthTestEnable      = true;
    opaqueDesc.depthWriteEnable     = false;
    opaqueDesc.depthCompareOp       = RhiCompareOp::Equal;
    opaqueDesc.debugName            = "ForwardPlusOpaquePrepassPipeline";
    m_opaquePrepassPipeline = device.CreateGraphicsPipeline(opaqueDesc);

    opaqueDesc.cullMode  = RhiCullMode::None;
    opaqueDesc.debugName = "ForwardPlusOpaquePrepassDoubleSidedPipeline";
    m_opaquePrepassDoubleSidedPipeline = device.CreateGraphicsPipeline(opaqueDesc);

    // 3. Opaque Direct pipelines (TBDR: depthWrite = true, Less)
    opaqueDesc.cullMode         = RhiCullMode::Back;
    opaqueDesc.depthWriteEnable = true;
    opaqueDesc.depthCompareOp   = RhiCompareOp::Less;
    opaqueDesc.debugName        = "ForwardPlusOpaqueDirectPipeline";
    m_opaqueDirectPipeline = device.CreateGraphicsPipeline(opaqueDesc);

    opaqueDesc.cullMode  = RhiCullMode::None;
    opaqueDesc.debugName = "ForwardPlusOpaqueDirectDoubleSidedPipeline";
    m_opaqueDirectDoubleSidedPipeline = device.CreateGraphicsPipeline(opaqueDesc);

    if (!m_depthPrepassPipeline.IsValid() || !m_depthPrepassDoubleSidedPipeline.IsValid() ||
        !m_opaquePrepassPipeline.IsValid() || !m_opaquePrepassDoubleSidedPipeline.IsValid() ||
        !m_opaqueDirectPipeline.IsValid() || !m_opaqueDirectDoubleSidedPipeline.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ graphics pipelines.");
        Shutdown();
        return false;
    }

    // Per-frame Scene UBOs and Scene Descriptor Sets (bound once -> 0 updates per frame)
    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_sceneUbo[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(SceneUniformData),
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "ForwardPlusSceneUBO"
        });
        m_sceneSets[f] = device.CreateDescriptorSet(m_sceneSetLayout);
        m_frameDrawItems[f].reserve(256U);

        if (!m_sceneUbo[f].IsValid() || !m_sceneSets[f].IsValid()) {
            IX_LOG_ERROR("ForwardPlusPass", "Failed to allocate per-frame SceneUBO/DescriptorSet.");
            Shutdown();
            return false;
        }

        auto writeBuf = [&](u32 binding, RhiDescriptorType type, RhiBufferHandle buf) noexcept {
            RhiDescriptorWrite w{};
            w.set     = m_sceneSets[f];
            w.binding = binding;
            w.type    = type;
            w.buffer  = buf;
            return device.UpdateDescriptorSet(w);
        };

        if (!writeBuf(0U, RhiDescriptorType::UniformBuffer, m_sceneUbo[f]) ||
            !writeBuf(1U, RhiDescriptorType::UniformBuffer, clusterSystem.GetParamsBuffer(f)) ||
            !writeBuf(2U, RhiDescriptorType::StorageBuffer, clusterSystem.GetLightsBuffer(f)) ||
            !writeBuf(3U, RhiDescriptorType::StorageBuffer, clusterSystem.GetLightGridBuffer(f)) ||
            !writeBuf(4U, RhiDescriptorType::StorageBuffer, clusterSystem.GetLightIndicesBuffer(f))) {
            IX_LOG_ERROR("ForwardPlusPass", "Failed to update Forward+ per-frame Scene DescriptorSet.");
            Shutdown();
            return false;
        }
    }

    m_initialized = true;
    return true;
}

bool ForwardPlusPass::InitializeBindlessIbl(RhiDescriptorSetLayoutHandle bindlessMaterialLayout,
                                            std::span<const u32> bindlessVertSpirv,
                                            std::span<const u32> bindlessFragSpirv,
                                            RhiDescriptorSetLayoutHandle shadowSetLayout) noexcept {
    if (!m_initialized || m_device == nullptr || !bindlessMaterialLayout.IsValid() ||
        bindlessVertSpirv.empty() || bindlessFragSpirv.empty()) {
        IX_LOG_ERROR("ForwardPlusPass", "InitializeBindlessIbl rejected uninitialized pass or invalid inputs.");
        return false;
    }

    auto destroyBindless = [&]() noexcept {
        if (m_device == nullptr) {
            return;
        }
        auto destroyPipe = [&](RhiPipelineHandle& p) noexcept {
            if (p.IsValid()) {
                m_device->DestroyPipeline(p);
                p = {};
            }
        };
        destroyPipe(m_bindlessWireframePipeline);
        destroyPipe(m_bindlessDirectDoubleSidedPipeline);
        destroyPipe(m_bindlessDirectPipeline);
        destroyPipe(m_bindlessPrepassDoubleSidedPipeline);
        destroyPipe(m_bindlessPrepassPipeline);
        if (m_fallbackShadowSet.IsValid()) {
            m_device->DestroyDescriptorSet(m_fallbackShadowSet);
            m_fallbackShadowSet = {};
        }
        if (m_fallbackShadowUbo.IsValid()) {
            m_device->DestroyBuffer(m_fallbackShadowUbo);
            m_fallbackShadowUbo = {};
        }
        if (m_fallbackShadowSampler.IsValid()) {
            m_device->DestroySampler(m_fallbackShadowSampler);
            m_fallbackShadowSampler = {};
        }
        if (m_fallbackShadowMap.IsValid()) {
            m_device->DestroyTexture(m_fallbackShadowMap);
            m_fallbackShadowMap = {};
        }
        if (m_ownedFallbackShadowLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_ownedFallbackShadowLayout);
            m_ownedFallbackShadowLayout = {};
        }
        if (m_iblDescriptorSet.IsValid()) {
            m_device->DestroyDescriptorSet(m_iblDescriptorSet);
            m_iblDescriptorSet = {};
        }
        if (m_iblParamsUbo.IsValid()) {
            m_device->DestroyBuffer(m_iblParamsUbo);
            m_iblParamsUbo = {};
        }
        if (m_iblSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_iblSetLayout);
            m_iblSetLayout = {};
        }
        if (m_bindlessFragShader.IsValid()) {
            m_device->DestroyShader(m_bindlessFragShader);
            m_bindlessFragShader = {};
        }
        if (m_bindlessVertShader.IsValid()) {
            m_device->DestroyShader(m_bindlessVertShader);
            m_bindlessVertShader = {};
        }
        m_bindlessInitialized = false;
        m_iblBound            = false;
    };

    if (m_bindlessInitialized) {
        destroyBindless();
    }

    m_bindlessVertShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, bindlessVertSpirv, "main", "ForwardPlusBindlessVS"
    });
    m_bindlessFragShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Fragment, bindlessFragSpirv, "main", "ForwardPlusBindlessFS"
    });
    if (!m_bindlessVertShader.IsValid() || !m_bindlessFragShader.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ Bindless IBL shaders.");
        destroyBindless();
        return false;
    }

    // Set 2: IBL Environment (irradiance, prefilteredEnv, brdfLut, IblParamsUBO)
    RhiDescriptorSetLayoutDesc iblLayoutDesc{};
    iblLayoutDesc.bindingCount = 4U;
    iblLayoutDesc.debugName    = "ForwardPlusIblSetLayout";
    iblLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    iblLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    iblLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    iblLayoutDesc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    m_iblSetLayout = m_device->CreateDescriptorSetLayout(iblLayoutDesc);

    m_iblParamsUbo = m_device->CreateBuffer(RhiBufferDesc{
        sizeof(GpuIblParams),
        RhiBufferUsage::Uniform,
        RhiMemoryUsage::CpuToGpu,
        "ForwardPlusIblParamsUBO"
    });
    m_iblDescriptorSet = m_device->CreateDescriptorSet(m_iblSetLayout);
    if (!m_iblSetLayout.IsValid() || !m_iblParamsUbo.IsValid() || !m_iblDescriptorSet.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ IBL set/UBO.");
        destroyBindless();
        return false;
    }

    const GpuIblParams defaultParams{1.0f, 0.0f, 0U, 0U};
    if (!m_device->UploadBufferData(m_iblParamsUbo, &defaultParams, sizeof(defaultParams), 0U)) {
        destroyBindless();
        return false;
    }

    // Set 3: Fallback disabled CSM shadow set (ensures M5-5 callers & no-shadow frames stay valid)
    RhiDescriptorSetLayoutHandle resolvedShadowLayout = shadowSetLayout;
    if (!resolvedShadowLayout.IsValid()) {
        RhiDescriptorSetLayoutDesc fallbackShadowLayoutDesc{};
        fallbackShadowLayoutDesc.bindingCount = 2U;
        fallbackShadowLayoutDesc.debugName    = "ForwardPlusFallbackShadowSetLayout";
        fallbackShadowLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
        fallbackShadowLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
        m_ownedFallbackShadowLayout           = m_device->CreateDescriptorSetLayout(fallbackShadowLayoutDesc);
        resolvedShadowLayout                  = m_ownedFallbackShadowLayout;
    }

    RhiTextureDesc fallbackTexDesc{};
    fallbackTexDesc.width       = 1U;
    fallbackTexDesc.height      = 1U;
    fallbackTexDesc.mipLevels   = 1U;
    fallbackTexDesc.format      = RhiFormat::D32_FLOAT;
    fallbackTexDesc.usage       = RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled;
    fallbackTexDesc.debugName   = "ForwardPlusFallbackShadowMap";
    fallbackTexDesc.type        = RhiTextureType::Texture2DArray;
    fallbackTexDesc.arrayLayers = 1U;
    m_fallbackShadowMap         = m_device->CreateTexture(fallbackTexDesc);

    RhiSamplerDesc fallbackSamplerDesc{};
    fallbackSamplerDesc.minFilter     = RhiFilterMode::Linear;
    fallbackSamplerDesc.magFilter     = RhiFilterMode::Linear;
    fallbackSamplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    fallbackSamplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    fallbackSamplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    fallbackSamplerDesc.maxAnisotropy = 0.0f;
    fallbackSamplerDesc.compareEnable = true;
    fallbackSamplerDesc.compareOp     = RhiCompareOp::LessOrEqual;
    fallbackSamplerDesc.debugName     = "ForwardPlusFallbackShadowSampler";
    m_fallbackShadowSampler           = m_device->CreateSampler(fallbackSamplerDesc);

    m_fallbackShadowUbo = m_device->CreateBuffer(RhiBufferDesc{
        sizeof(GpuShadowData),
        RhiBufferUsage::Uniform,
        RhiMemoryUsage::CpuToGpu,
        "ForwardPlusFallbackShadowUBO"
    });
    m_fallbackShadowSet = m_device->CreateDescriptorSet(resolvedShadowLayout);

    if (!resolvedShadowLayout.IsValid() || !m_fallbackShadowMap.IsValid() ||
        !m_fallbackShadowSampler.IsValid() || !m_fallbackShadowUbo.IsValid() ||
        !m_fallbackShadowSet.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create fallback CSM Set 3 resources.");
        destroyBindless();
        return false;
    }

    const GpuShadowData disabledShadow{};
    if (!m_device->UploadBufferData(m_fallbackShadowUbo, &disabledShadow, sizeof(disabledShadow), 0U) ||
        !TransitionFallbackShadowToReadOnly(*m_device, m_fallbackShadowMap)) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to initialize fallback CSM Set 3 resources.");
        destroyBindless();
        return false;
    }

    RhiDescriptorWrite wShadowUbo{};
    wShadowUbo.set     = m_fallbackShadowSet;
    wShadowUbo.binding = 0U;
    wShadowUbo.type    = RhiDescriptorType::UniformBuffer;
    wShadowUbo.buffer  = m_fallbackShadowUbo;

    RhiDescriptorWrite wShadowMap{};
    wShadowMap.set             = m_fallbackShadowSet;
    wShadowMap.binding         = 1U;
    wShadowMap.type            = RhiDescriptorType::CombinedImageSampler;
    wShadowMap.texture         = m_fallbackShadowMap;
    wShadowMap.sampler         = m_fallbackShadowSampler;
    wShadowMap.mipLevel        = 0U;
    wShadowMap.baseArrayLayer  = 0U;
    wShadowMap.arrayLayerCount = kAllSubresources;

    if (!m_device->UpdateDescriptorSet(wShadowUbo) || !m_device->UpdateDescriptorSet(wShadowMap)) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to update fallback CSM Set 3 descriptor set.");
        destroyBindless();
        return false;
    }

    const RhiVertexBinding vertexBinding{0U, static_cast<u32>(sizeof(Vertex3D)), false};
    const std::array<RhiVertexAttribute, 4> forwardAttributes{{
        RhiVertexAttribute{0U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))},
        RhiVertexAttribute{1U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, normal))},
        RhiVertexAttribute{2U, 0U, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(Vertex3D, uv))},
        RhiVertexAttribute{3U, 0U, RhiFormat::R32G32B32A32_FLOAT, static_cast<u32>(offsetof(Vertex3D, tangent))}
    }};
    const RhiPushConstantRange pushRange{
        RhiShaderStageFlags::Vertex, 0U, static_cast<u32>(sizeof(ObjectPushConstants))
    };
    const std::array<RhiDescriptorSetLayoutHandle, 4> bindlessLayouts{
        m_sceneSetLayout, bindlessMaterialLayout, m_iblSetLayout, resolvedShadowLayout
    };

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader         = m_bindlessVertShader;
    pipeDesc.fragmentShader       = m_bindlessFragShader;
    pipeDesc.vertexBindings       = std::span<const RhiVertexBinding>(&vertexBinding, 1U);
    pipeDesc.vertexAttributes     = forwardAttributes;
    pipeDesc.descriptorSetLayouts = bindlessLayouts;
    pipeDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&pushRange, 1U);
    pipeDesc.cullMode             = RhiCullMode::Back;
    pipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat          = m_colorFormat;
    pipeDesc.depthFormat          = m_depthFormat;
    pipeDesc.depthTestEnable      = true;
    pipeDesc.depthWriteEnable     = false;
    pipeDesc.depthCompareOp       = RhiCompareOp::Equal;
    pipeDesc.debugName            = "ForwardPlusBindlessPrepassPipeline";
    m_bindlessPrepassPipeline = m_device->CreateGraphicsPipeline(pipeDesc);

    pipeDesc.cullMode  = RhiCullMode::None;
    pipeDesc.debugName = "ForwardPlusBindlessPrepassDoubleSidedPipeline";
    m_bindlessPrepassDoubleSidedPipeline = m_device->CreateGraphicsPipeline(pipeDesc);

    pipeDesc.cullMode         = RhiCullMode::Back;
    pipeDesc.depthWriteEnable = true;
    pipeDesc.depthCompareOp   = RhiCompareOp::Less;
    pipeDesc.debugName        = "ForwardPlusBindlessDirectPipeline";
    m_bindlessDirectPipeline = m_device->CreateGraphicsPipeline(pipeDesc);

    pipeDesc.cullMode  = RhiCullMode::None;
    pipeDesc.debugName = "ForwardPlusBindlessDirectDoubleSidedPipeline";
    m_bindlessDirectDoubleSidedPipeline = m_device->CreateGraphicsPipeline(pipeDesc);

    if (!m_bindlessPrepassPipeline.IsValid() || !m_bindlessPrepassDoubleSidedPipeline.IsValid() ||
        !m_bindlessDirectPipeline.IsValid() || !m_bindlessDirectDoubleSidedPipeline.IsValid()) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ Bindless IBL pipelines.");
        destroyBindless();
        return false;
    }

    if (m_device->GetGpuCapabilities().supportsWireframe) {
        pipeDesc.cullMode         = RhiCullMode::None;
        pipeDesc.depthTestEnable  = true;
        pipeDesc.depthWriteEnable = true;
        pipeDesc.depthCompareOp   = RhiCompareOp::Less;
        pipeDesc.polygonMode      = RhiPolygonMode::Line;
        pipeDesc.debugName        = "ForwardPlusBindlessWireframePipeline";
        m_bindlessWireframePipeline = m_device->CreateGraphicsPipeline(pipeDesc);
        if (!m_bindlessWireframePipeline.IsValid()) {
            IX_LOG_ERROR("ForwardPlusPass", "Failed to create Forward+ Bindless Wireframe pipeline.");
            destroyBindless();
            return false;
        }
    }

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_frameBindlessDrawItems[f].reserve(256U);
    }

    m_bindlessInitialized = true;
    return true;
}

bool ForwardPlusPass::InitializeMeshShaders(const ClusteredLightSystem& clusterSystem,
                                            RhiDescriptorSetLayoutHandle bindlessMaterialLayout,
                                            RhiDescriptorSetLayoutHandle shadowSetLayout,
                                            std::span<const u32> meshletTaskSpirv,
                                            std::span<const u32> meshletMeshSpirv,
                                            std::span<const u32> meshletDepthMeshSpirv) noexcept {
    if (!m_initialized || !m_bindlessInitialized || m_device == nullptr ||
        !clusterSystem.IsInitialized() || !bindlessMaterialLayout.IsValid() ||
        !m_device->GetGpuCapabilities().supportsMeshShaders ||
        meshletTaskSpirv.empty() || meshletMeshSpirv.empty() || meshletDepthMeshSpirv.empty()) {
        return false;
    }

    auto destroyMeshShaders = [&]() noexcept {
        if (m_device == nullptr) {
            return;
        }
        auto destroyPipe = [&](RhiPipelineHandle& p) noexcept {
            if (p.IsValid()) {
                m_device->DestroyPipeline(p);
                p = {};
            }
        };
        destroyPipe(m_meshWireframePipeline);
        destroyPipe(m_meshOpaqueDirectDoubleSidedPipeline);
        destroyPipe(m_meshOpaqueDirectPipeline);
        destroyPipe(m_meshOpaquePrepassDoubleSidedPipeline);
        destroyPipe(m_meshOpaquePrepassPipeline);
        destroyPipe(m_meshDepthPrepassDoubleSidedPipeline);
        destroyPipe(m_meshDepthPrepassPipeline);

        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (m_meshSceneSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_meshSceneSets[f]);
                m_meshSceneSets[f] = {};
            }
            m_frameMeshDispatchItems[f].clear();
        }
        if (m_meshSceneSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_meshSceneSetLayout);
            m_meshSceneSetLayout = {};
        }
        if (m_meshletDepthMeshShader.IsValid()) {
            m_device->DestroyShader(m_meshletDepthMeshShader);
            m_meshletDepthMeshShader = {};
        }
        if (m_meshletMeshShader.IsValid()) {
            m_device->DestroyShader(m_meshletMeshShader);
            m_meshletMeshShader = {};
        }
        if (m_meshletTaskShader.IsValid()) {
            m_device->DestroyShader(m_meshletTaskShader);
            m_meshletTaskShader = {};
        }
        m_meshShadersInitialized = false;
    };

    if (m_meshShadersInitialized) {
        destroyMeshShaders();
    }

    const RhiDescriptorSetLayoutHandle resolvedShadowLayout =
        shadowSetLayout.IsValid() ? shadowSetLayout : m_ownedFallbackShadowLayout;
    if (!resolvedShadowLayout.IsValid() || !m_iblSetLayout.IsValid() || !m_bindlessFragShader.IsValid()) {
        return false;
    }

    m_meshletTaskShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Task, meshletTaskSpirv, "main", "MeshletOpportunisticTS"
    });
    m_meshletMeshShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Mesh, meshletMeshSpirv, "main", "MeshletOpportunisticMS"
    });
    m_meshletDepthMeshShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Mesh, meshletDepthMeshSpirv, "main", "MeshletDepthMS"
    });
    if (!m_meshletTaskShader.IsValid() || !m_meshletMeshShader.IsValid() || !m_meshletDepthMeshShader.IsValid()) {
        IX_LOG_WARN("ForwardPlusPass", "InitializeMeshShaders: failed to create Task/Mesh shader modules.");
        destroyMeshShaders();
        return false;
    }

    // Set 0 (bindings 0..4 identical to ForwardPlusPass + bindings 5..9 for Mesh Shader geometry/frame pool)
    RhiDescriptorSetLayoutDesc meshSceneLayoutDesc{};
    meshSceneLayoutDesc.bindingCount = 10U;
    meshSceneLayoutDesc.debugName    = "ForwardPlusMeshSceneSetLayout";
    meshSceneLayoutDesc.bindings[0]  = RhiDescriptorBinding{
        0U, RhiDescriptorType::UniformBuffer, 1U,
        RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh | RhiShaderStageFlags::Fragment
    };
    meshSceneLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    meshSceneLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    meshSceneLayoutDesc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    meshSceneLayoutDesc.bindings[4]  = RhiDescriptorBinding{4U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    meshSceneLayoutDesc.bindings[5]  = RhiDescriptorBinding{
        5U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh
    };
    meshSceneLayoutDesc.bindings[6]  = RhiDescriptorBinding{6U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Mesh};
    meshSceneLayoutDesc.bindings[7]  = RhiDescriptorBinding{
        7U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh
    };
    meshSceneLayoutDesc.bindings[8]  = RhiDescriptorBinding{8U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Mesh};
    meshSceneLayoutDesc.bindings[9]  = RhiDescriptorBinding{9U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Mesh};

    m_meshSceneSetLayout = m_device->CreateDescriptorSetLayout(meshSceneLayoutDesc);
    if (!m_meshSceneSetLayout.IsValid()) {
        IX_LOG_WARN("ForwardPlusPass", "InitializeMeshShaders: failed to create Set 0 mesh descriptor layout.");
        destroyMeshShaders();
        return false;
    }

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_meshSceneSets[f] = m_device->CreateDescriptorSet(m_meshSceneSetLayout);
        m_frameMeshDispatchItems[f].reserve(256U);
        if (!m_meshSceneSets[f].IsValid()) {
            destroyMeshShaders();
            return false;
        }

        auto writeBuf = [&](u32 binding, RhiDescriptorType type, RhiBufferHandle buf) noexcept {
            RhiDescriptorWrite w{};
            w.set     = m_meshSceneSets[f];
            w.binding = binding;
            w.type    = type;
            w.buffer  = buf;
            return m_device->UpdateDescriptorSet(w);
        };

        if (!writeBuf(0U, RhiDescriptorType::UniformBuffer, m_sceneUbo[f]) ||
            !writeBuf(1U, RhiDescriptorType::UniformBuffer, clusterSystem.GetParamsBuffer(f)) ||
            !writeBuf(2U, RhiDescriptorType::StorageBuffer, clusterSystem.GetLightsBuffer(f)) ||
            !writeBuf(3U, RhiDescriptorType::StorageBuffer, clusterSystem.GetLightGridBuffer(f)) ||
            !writeBuf(4U, RhiDescriptorType::StorageBuffer, clusterSystem.GetLightIndicesBuffer(f))) {
            destroyMeshShaders();
            return false;
        }
    }

    const RhiPushConstantRange meshPushRange{
        RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh,
        0U,
        static_cast<u32>(sizeof(MeshShaderPushConstants))
    };
    const std::array<RhiDescriptorSetLayoutHandle, 4> meshOpaqueLayouts{
        m_meshSceneSetLayout, bindlessMaterialLayout, m_iblSetLayout, resolvedShadowLayout
    };

    // 1. ZPrepass mesh pipelines (depth-only: task + meshlet_depth.mesh)
    RhiMeshPipelineDesc depthDesc{};
    depthDesc.taskShader           = m_meshletTaskShader;
    depthDesc.meshShader           = m_meshletDepthMeshShader;
    depthDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_meshSceneSetLayout, 1U);
    depthDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&meshPushRange, 1U);
    depthDesc.cullMode             = RhiCullMode::Back;
    depthDesc.frontFace            = RhiFrontFace::CounterClockwise;
    depthDesc.polygonMode          = RhiPolygonMode::Fill;
    depthDesc.blendMode            = RhiBlendMode::None;
    depthDesc.colorFormat          = RhiFormat::Unknown;
    depthDesc.depthFormat          = m_depthFormat;
    depthDesc.depthTestEnable      = true;
    depthDesc.depthWriteEnable     = true;
    depthDesc.depthCompareOp       = RhiCompareOp::Less;
    depthDesc.debugName            = "MeshZPrepassPipeline";
    m_meshDepthPrepassPipeline     = m_device->CreateMeshPipeline(depthDesc);

    depthDesc.cullMode                    = RhiCullMode::None;
    depthDesc.debugName                   = "MeshZPrepassDoubleSidedPipeline";
    m_meshDepthPrepassDoubleSidedPipeline = m_device->CreateMeshPipeline(depthDesc);

    // 2. Opaque Prepass mesh pipelines (IMR: depthWrite = false, Equal)
    RhiMeshPipelineDesc opaqueDesc{};
    opaqueDesc.taskShader           = m_meshletTaskShader;
    opaqueDesc.meshShader           = m_meshletMeshShader;
    opaqueDesc.fragmentShader       = m_bindlessFragShader;
    opaqueDesc.descriptorSetLayouts = meshOpaqueLayouts;
    opaqueDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&meshPushRange, 1U);
    opaqueDesc.cullMode             = RhiCullMode::Back;
    opaqueDesc.frontFace            = RhiFrontFace::CounterClockwise;
    opaqueDesc.polygonMode          = RhiPolygonMode::Fill;
    opaqueDesc.blendMode            = RhiBlendMode::None;
    opaqueDesc.colorFormat          = m_colorFormat;
    opaqueDesc.depthFormat          = m_depthFormat;
    opaqueDesc.depthTestEnable      = true;
    opaqueDesc.depthWriteEnable     = false;
    opaqueDesc.depthCompareOp       = RhiCompareOp::Equal;
    opaqueDesc.debugName            = "MeshOpaquePrepassPipeline";
    m_meshOpaquePrepassPipeline     = m_device->CreateMeshPipeline(opaqueDesc);

    opaqueDesc.cullMode                    = RhiCullMode::None;
    opaqueDesc.debugName                   = "MeshOpaquePrepassDoubleSidedPipeline";
    m_meshOpaquePrepassDoubleSidedPipeline = m_device->CreateMeshPipeline(opaqueDesc);

    // 3. Opaque Direct mesh pipelines (TBDR: depthWrite = true, Less)
    opaqueDesc.cullMode         = RhiCullMode::Back;
    opaqueDesc.depthWriteEnable = true;
    opaqueDesc.depthCompareOp   = RhiCompareOp::Less;
    opaqueDesc.debugName        = "MeshOpaqueDirectPipeline";
    m_meshOpaqueDirectPipeline  = m_device->CreateMeshPipeline(opaqueDesc);

    opaqueDesc.cullMode                   = RhiCullMode::None;
    opaqueDesc.debugName                  = "MeshOpaqueDirectDoubleSidedPipeline";
    m_meshOpaqueDirectDoubleSidedPipeline = m_device->CreateMeshPipeline(opaqueDesc);

    if (!m_meshDepthPrepassPipeline.IsValid() || !m_meshDepthPrepassDoubleSidedPipeline.IsValid() ||
        !m_meshOpaquePrepassPipeline.IsValid() || !m_meshOpaquePrepassDoubleSidedPipeline.IsValid() ||
        !m_meshOpaqueDirectPipeline.IsValid() || !m_meshOpaqueDirectDoubleSidedPipeline.IsValid()) {
        IX_LOG_WARN("ForwardPlusPass", "InitializeMeshShaders: failed to create opportunistic mesh pipelines.");
        destroyMeshShaders();
        return false;
    }

    // 4. Optional Wireframe mesh pipeline
    if (m_device->GetGpuCapabilities().supportsWireframe) {
        opaqueDesc.cullMode         = RhiCullMode::None;
        opaqueDesc.polygonMode      = RhiPolygonMode::Line;
        opaqueDesc.depthTestEnable  = true;
        opaqueDesc.depthWriteEnable = true;
        opaqueDesc.depthCompareOp   = RhiCompareOp::Less;
        opaqueDesc.debugName        = "MeshWireframePipeline";
        m_meshWireframePipeline     = m_device->CreateMeshPipeline(opaqueDesc);
        if (!m_meshWireframePipeline.IsValid()) {
            IX_LOG_WARN("ForwardPlusPass", "InitializeMeshShaders: failed to create MeshWireframePipeline.");
            destroyMeshShaders();
            return false;
        }
    }

    m_meshShadersInitialized = true;
    return true;
}

bool ForwardPlusPass::UpdateMeshShaderGeometryBindings(u32 frameIndex,
                                                       RhiBufferHandle frameObjectsBuffer,
                                                       RhiBufferHandle globalVertexBuffer,
                                                       RhiBufferHandle globalMeshletBuffer,
                                                       RhiBufferHandle globalMeshletVertexBuffer,
                                                       RhiBufferHandle globalMeshletTriangleBuffer) noexcept {
    if (!m_meshShadersInitialized || m_device == nullptr ||
        !frameObjectsBuffer.IsValid() || !globalVertexBuffer.IsValid() ||
        !globalMeshletBuffer.IsValid() || !globalMeshletVertexBuffer.IsValid() ||
        !globalMeshletTriangleBuffer.IsValid()) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    auto writeStorage = [&](u32 binding, RhiBufferHandle buf) noexcept {
        RhiDescriptorWrite w{};
        w.set     = m_meshSceneSets[slot];
        w.binding = binding;
        w.type    = RhiDescriptorType::StorageBuffer;
        w.buffer  = buf;
        return m_device->UpdateDescriptorSet(w);
    };

    return writeStorage(5U, frameObjectsBuffer) &&
           writeStorage(6U, globalVertexBuffer) &&
           writeStorage(7U, globalMeshletBuffer) &&
           writeStorage(8U, globalMeshletVertexBuffer) &&
           writeStorage(9U, globalMeshletTriangleBuffer);
}

bool ForwardPlusPass::BindIblResources(const IblResources& ibl, f32 intensity, bool enabled) noexcept {
    if (!m_bindlessInitialized || m_device == nullptr || !ibl.IsValid()) {
        return false;
    }

    GpuIblParams params{};
    params.intensity        = (intensity >= 0.0f) ? intensity : 0.0f;
    params.maxReflectionLod = (ibl.prefilterMipLevels > 1U)
                                  ? static_cast<f32>(ibl.prefilterMipLevels - 1U)
                                  : 0.0f;
    params.enabled          = enabled ? 1U : 0U;
    params.padding          = 0U;

    if (!m_device->UploadBufferData(m_iblParamsUbo, &params, sizeof(params), 0U)) {
        return false;
    }

    RhiDescriptorWrite wIrr{};
    wIrr.set     = m_iblDescriptorSet;
    wIrr.binding = 0U;
    wIrr.type    = RhiDescriptorType::CombinedImageSampler;
    wIrr.texture = ibl.irradianceMap;
    wIrr.sampler = ibl.cubeSampler;

    RhiDescriptorWrite wPref{};
    wPref.set     = m_iblDescriptorSet;
    wPref.binding = 1U;
    wPref.type    = RhiDescriptorType::CombinedImageSampler;
    wPref.texture = ibl.prefilteredEnvMap;
    wPref.sampler = ibl.cubeSampler;

    RhiDescriptorWrite wBrdf{};
    wBrdf.set     = m_iblDescriptorSet;
    wBrdf.binding = 2U;
    wBrdf.type    = RhiDescriptorType::CombinedImageSampler;
    wBrdf.texture = ibl.brdfLut;
    wBrdf.sampler = ibl.lutSampler;

    RhiDescriptorWrite wUbo{};
    wUbo.set     = m_iblDescriptorSet;
    wUbo.binding = 3U;
    wUbo.type    = RhiDescriptorType::UniformBuffer;
    wUbo.buffer  = m_iblParamsUbo;

    if (!m_device->UpdateDescriptorSet(wIrr) ||
        !m_device->UpdateDescriptorSet(wPref) ||
        !m_device->UpdateDescriptorSet(wBrdf) ||
        !m_device->UpdateDescriptorSet(wUbo)) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to bind IBL resources into Set 2 descriptor set.");
        return false;
    }

    m_iblBound = true;
    return true;
}

void ForwardPlusPass::Shutdown() noexcept {
    if (m_device != nullptr) {
        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (m_meshSceneSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_meshSceneSets[f]);
                m_meshSceneSets[f] = {};
            }
            if (m_sceneSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_sceneSets[f]);
                m_sceneSets[f] = {};
            }
            if (m_sceneUbo[f].IsValid()) {
                m_device->DestroyBuffer(m_sceneUbo[f]);
                m_sceneUbo[f] = {};
            }
            m_frameDrawItems[f].clear();
            m_frameBindlessDrawItems[f].clear();
            m_frameMeshDispatchItems[f].clear();
        }

        auto destroyPipe = [&](RhiPipelineHandle& p) noexcept {
            if (p.IsValid()) {
                m_device->DestroyPipeline(p);
                p = {};
            }
        };
        destroyPipe(m_meshWireframePipeline);
        destroyPipe(m_meshOpaqueDirectDoubleSidedPipeline);
        destroyPipe(m_meshOpaqueDirectPipeline);
        destroyPipe(m_meshOpaquePrepassDoubleSidedPipeline);
        destroyPipe(m_meshOpaquePrepassPipeline);
        destroyPipe(m_meshDepthPrepassDoubleSidedPipeline);
        destroyPipe(m_meshDepthPrepassPipeline);
        destroyPipe(m_bindlessWireframePipeline);
        destroyPipe(m_bindlessDirectDoubleSidedPipeline);
        destroyPipe(m_bindlessDirectPipeline);
        destroyPipe(m_bindlessPrepassDoubleSidedPipeline);
        destroyPipe(m_bindlessPrepassPipeline);
        destroyPipe(m_opaqueDirectDoubleSidedPipeline);
        destroyPipe(m_opaqueDirectPipeline);
        destroyPipe(m_opaquePrepassDoubleSidedPipeline);
        destroyPipe(m_opaquePrepassPipeline);
        destroyPipe(m_depthPrepassDoubleSidedPipeline);
        destroyPipe(m_depthPrepassPipeline);

        if (m_fallbackShadowSet.IsValid()) {
            m_device->DestroyDescriptorSet(m_fallbackShadowSet);
            m_fallbackShadowSet = {};
        }
        if (m_fallbackShadowUbo.IsValid()) {
            m_device->DestroyBuffer(m_fallbackShadowUbo);
            m_fallbackShadowUbo = {};
        }
        if (m_fallbackShadowSampler.IsValid()) {
            m_device->DestroySampler(m_fallbackShadowSampler);
            m_fallbackShadowSampler = {};
        }
        if (m_fallbackShadowMap.IsValid()) {
            m_device->DestroyTexture(m_fallbackShadowMap);
            m_fallbackShadowMap = {};
        }
        if (m_ownedFallbackShadowLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_ownedFallbackShadowLayout);
            m_ownedFallbackShadowLayout = {};
        }

        if (m_iblDescriptorSet.IsValid()) {
            m_device->DestroyDescriptorSet(m_iblDescriptorSet);
            m_iblDescriptorSet = {};
        }
        if (m_iblParamsUbo.IsValid()) {
            m_device->DestroyBuffer(m_iblParamsUbo);
            m_iblParamsUbo = {};
        }
        if (m_iblSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_iblSetLayout);
            m_iblSetLayout = {};
        }
        if (m_materialSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_materialSetLayout);
            m_materialSetLayout = {};
        }
        if (m_meshSceneSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_meshSceneSetLayout);
            m_meshSceneSetLayout = {};
        }
        if (m_sceneSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_sceneSetLayout);
            m_sceneSetLayout = {};
        }
        if (m_meshletDepthMeshShader.IsValid()) {
            m_device->DestroyShader(m_meshletDepthMeshShader);
            m_meshletDepthMeshShader = {};
        }
        if (m_meshletMeshShader.IsValid()) {
            m_device->DestroyShader(m_meshletMeshShader);
            m_meshletMeshShader = {};
        }
        if (m_meshletTaskShader.IsValid()) {
            m_device->DestroyShader(m_meshletTaskShader);
            m_meshletTaskShader = {};
        }
        if (m_bindlessFragShader.IsValid()) {
            m_device->DestroyShader(m_bindlessFragShader);
            m_bindlessFragShader = {};
        }
        if (m_bindlessVertShader.IsValid()) {
            m_device->DestroyShader(m_bindlessVertShader);
            m_bindlessVertShader = {};
        }
        if (m_forwardFragShader.IsValid()) {
            m_device->DestroyShader(m_forwardFragShader);
            m_forwardFragShader = {};
        }
        if (m_forwardVertShader.IsValid()) {
            m_device->DestroyShader(m_forwardVertShader);
            m_forwardVertShader = {};
        }
        if (m_depthPrepassVertShader.IsValid()) {
            m_device->DestroyShader(m_depthPrepassVertShader);
            m_depthPrepassVertShader = {};
        }
    }

    m_device                 = nullptr;
    m_initialized            = false;
    m_bindlessInitialized    = false;
    m_meshShadersInitialized = false;
    m_iblBound               = false;
}

bool ForwardPlusPass::AddToRenderGraph(RenderGraph& graph,
                                       u32 frameIndex,
                                       const SceneUniformData& sceneUbo,
                                       const ClusteredPassHandles& clusterHandles,
                                       RgTextureHandle hdrColorTarget,
                                       RgTextureHandle depthTarget,
                                       std::span<const ForwardPlusDrawItem> drawItems,
                                       bool enableDepthPrepass,
                                       RhiClearColor clearColor) noexcept {
    if (!m_initialized || m_device == nullptr ||
        !hdrColorTarget.IsValid() || !depthTarget.IsValid() ||
        !clusterHandles.lights.IsValid() || !clusterHandles.lightGrid.IsValid() ||
        !clusterHandles.lightIndices.IsValid()) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    if (!m_device->UploadBufferData(m_sceneUbo[slot], &sceneUbo, sizeof(SceneUniformData), 0U)) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to upload SceneUniformData.");
        return false;
    }

    std::vector<ForwardPlusDrawItem>& cachedItems = m_frameDrawItems[slot];
    cachedItems.assign(drawItems.begin(), drawItems.end());

    const ForwardPlusDrawItem* itemsPtr   = cachedItems.empty() ? nullptr : cachedItems.data();
    const usize                itemsCount = cachedItems.size();
    const RhiDescriptorSetHandle sceneSet = m_sceneSets[slot];

    if (enableDepthPrepass) {
        struct ZPrepassData {
            RhiPipelineHandle          pipeBack;
            RhiPipelineHandle          pipeDoubleSided;
            RhiDescriptorSetHandle     sceneSet;
            const ForwardPlusDrawItem* items;
            usize                      itemCount;
        };

        const bool addedZPrepass = graph.AddPass<ZPrepassData>(
            "ZPrepass",
            RgPassType::Graphics,
            [&](RgPassBuilder& b, ZPrepassData& d) {
                d.pipeBack        = m_depthPrepassPipeline;
                d.pipeDoubleSided = m_depthPrepassDoubleSidedPipeline;
                d.sceneSet        = sceneSet;
                d.items           = itemsPtr;
                d.itemCount       = itemsCount;
                b.WriteTexture(depthTarget, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            },
            [](const ZPrepassData& d, const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                RhiPipelineHandle boundPipe{};
                for (usize i = 0U; i < d.itemCount; ++i) {
                    const ForwardPlusDrawItem& item = d.items[i];
                    if (!item.vertexBuffer.IsValid() || !item.indexBuffer.IsValid() || item.indexCount == 0U) {
                        continue;
                    }
                    const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                    if (!(boundPipe == targetPipe)) {
                        cmd.BindPipeline(targetPipe);
                        cmd.BindDescriptorSet(0U, targetPipe, d.sceneSet);
                        boundPipe = targetPipe;
                    }
                    cmd.PushConstants(targetPipe,
                                      RhiShaderStageFlags::Vertex,
                                      0U,
                                      static_cast<u32>(sizeof(ObjectPushConstants)),
                                      &item.pushConstants);
                    cmd.BindVertexBuffer(0U, item.vertexBuffer, 0U);
                    cmd.BindIndexBuffer(item.indexBuffer, 0U, item.useU16Indices);
                    cmd.DrawIndexed(item.indexCount, 1U, 0U, 0, 0U);
                }
            });
        if (!addedZPrepass) {
            return false;
        }
    }

    struct OpaquePassData {
        RhiPipelineHandle          pipeBack;
        RhiPipelineHandle          pipeDoubleSided;
        RhiDescriptorSetHandle     sceneSet;
        const ForwardPlusDrawItem* items;
        usize                      itemCount;
    };

    const bool addedOpaque = graph.AddPass<OpaquePassData>(
        "ForwardPlusOpaque",
        RgPassType::Graphics,
        [&](RgPassBuilder& b, OpaquePassData& d) {
            d.pipeBack        = enableDepthPrepass ? m_opaquePrepassPipeline : m_opaqueDirectPipeline;
            d.pipeDoubleSided = enableDepthPrepass ? m_opaquePrepassDoubleSidedPipeline : m_opaqueDirectDoubleSidedPipeline;
            d.sceneSet        = sceneSet;
            d.items           = itemsPtr;
            d.itemCount       = itemsCount;

            if (enableDepthPrepass) {
                b.ReadTexture(depthTarget, RgTextureUsage::DepthReadOnly);
            } else {
                b.WriteTexture(depthTarget, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            }
            b.ReadBuffer(clusterHandles.lights, RgBufferUsage::StorageReadFragment);
            b.ReadBuffer(clusterHandles.lightGrid, RgBufferUsage::StorageReadFragment);
            b.ReadBuffer(clusterHandles.lightIndices, RgBufferUsage::StorageReadFragment);
            b.WriteTexture(hdrColorTarget, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::Clear, clearColor);
        },
        [](const OpaquePassData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            RhiPipelineHandle boundPipe{};
            for (usize i = 0U; i < d.itemCount; ++i) {
                const ForwardPlusDrawItem& item = d.items[i];
                if (!item.vertexBuffer.IsValid() || !item.indexBuffer.IsValid() ||
                    !item.materialSet.IsValid() || item.indexCount == 0U) {
                    continue;
                }
                const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                if (!(boundPipe == targetPipe)) {
                    cmd.BindPipeline(targetPipe);
                    cmd.BindDescriptorSet(0U, targetPipe, d.sceneSet);
                    boundPipe = targetPipe;
                }
                cmd.BindDescriptorSet(1U, targetPipe, item.materialSet);
                cmd.PushConstants(targetPipe,
                                  RhiShaderStageFlags::Vertex,
                                  0U,
                                  static_cast<u32>(sizeof(ObjectPushConstants)),
                                  &item.pushConstants);
                cmd.BindVertexBuffer(0U, item.vertexBuffer, 0U);
                cmd.BindIndexBuffer(item.indexBuffer, 0U, item.useU16Indices);
                cmd.DrawIndexed(item.indexCount, 1U, 0U, 0, 0U);
            }
        });

    return addedOpaque;
}

bool ForwardPlusPass::AddBindlessToRenderGraph(RenderGraph& graph,
                                               u32 frameIndex,
                                               const SceneUniformData& sceneUbo,
                                               const ClusteredPassHandles& clusterHandles,
                                               const BindlessMaterialRegistry& materials,
                                               RgTextureHandle hdrColorTarget,
                                               RgTextureHandle depthTarget,
                                               std::span<const ForwardPlusBindlessDrawItem> drawItems,
                                               bool enableDepthPrepass,
                                               RhiClearColor clearColor,
                                               const ShadowMapPass* shadowPass,
                                               RgTextureHandle shadowMapHandle,
                                               bool wireframe) noexcept {
    if (!m_initialized || !m_bindlessInitialized || !m_iblBound || m_device == nullptr ||
        !materials.IsInitialized() || !hdrColorTarget.IsValid() || !depthTarget.IsValid() ||
        !clusterHandles.lights.IsValid() || !clusterHandles.lightGrid.IsValid() ||
        !clusterHandles.lightIndices.IsValid()) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    if (!m_device->UploadBufferData(m_sceneUbo[slot], &sceneUbo, sizeof(SceneUniformData), 0U)) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to upload SceneUniformData (bindless path).");
        return false;
    }

    std::vector<ForwardPlusBindlessDrawItem>& cachedItems = m_frameBindlessDrawItems[slot];
    cachedItems.assign(drawItems.begin(), drawItems.end());

    const ForwardPlusBindlessDrawItem* itemsPtr          = cachedItems.empty() ? nullptr : cachedItems.data();
    const usize                        itemsCount        = cachedItems.size();
    const RhiDescriptorSetHandle       sceneSet          = m_sceneSets[slot];
    const RhiDescriptorSetHandle       matSet            = materials.GetDescriptorSet();
    const RhiDescriptorSetHandle       iblSet            = m_iblDescriptorSet;
    const bool                         useExternalShadow = (shadowPass != nullptr) &&
                                                           shadowPass->IsInitialized() &&
                                                           shadowMapHandle.IsValid();
    const RhiDescriptorSetHandle       shadowSet         = useExternalShadow
                                                               ? shadowPass->GetDescriptorSet(slot)
                                                               : m_fallbackShadowSet;
    const bool                         useWireframe      = wireframe && SupportsWireframe();
    const bool                         usePrepass        = enableDepthPrepass && !useWireframe;

    if (usePrepass) {
        struct ZPrepassBindlessData {
            RhiPipelineHandle                  pipeBack;
            RhiPipelineHandle                  pipeDoubleSided;
            RhiDescriptorSetHandle             sceneSet;
            const ForwardPlusBindlessDrawItem* items;
            usize                              itemCount;
        };

        const bool addedZPrepass = graph.AddPass<ZPrepassBindlessData>(
            "ZPrepass",
            RgPassType::Graphics,
            [&](RgPassBuilder& b, ZPrepassBindlessData& d) {
                d.pipeBack        = m_depthPrepassPipeline;
                d.pipeDoubleSided = m_depthPrepassDoubleSidedPipeline;
                d.sceneSet        = sceneSet;
                d.items           = itemsPtr;
                d.itemCount       = itemsCount;
                b.WriteTexture(depthTarget, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            },
            [](const ZPrepassBindlessData& d, const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                RhiPipelineHandle boundPipe{};
                for (usize i = 0U; i < d.itemCount; ++i) {
                    const ForwardPlusBindlessDrawItem& item = d.items[i];
                    if (!item.vertexBuffer.IsValid() || !item.indexBuffer.IsValid() || item.indexCount == 0U) {
                        continue;
                    }
                    const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                    if (!(boundPipe == targetPipe)) {
                        cmd.BindPipeline(targetPipe);
                        cmd.BindDescriptorSet(0U, targetPipe, d.sceneSet);
                        boundPipe = targetPipe;
                    }
                    cmd.PushConstants(targetPipe,
                                      RhiShaderStageFlags::Vertex,
                                      0U,
                                      static_cast<u32>(sizeof(ObjectPushConstants)),
                                      &item.pushConstants);
                    cmd.BindVertexBuffer(0U, item.vertexBuffer, 0U);
                    cmd.BindIndexBuffer(item.indexBuffer, 0U, item.useU16Indices);
                    cmd.DrawIndexed(item.indexCount, 1U, item.firstIndex, 0, 0U);
                }
            });
        if (!addedZPrepass) {
            return false;
        }
    }

    struct BindlessOpaqueData {
        RhiPipelineHandle                  pipeBack;
        RhiPipelineHandle                  pipeDoubleSided;
        RhiDescriptorSetHandle             sceneSet;
        RhiDescriptorSetHandle             materialSet;
        RhiDescriptorSetHandle             iblSet;
        RhiDescriptorSetHandle             shadowSet;
        const ForwardPlusBindlessDrawItem* items;
        usize                              itemCount;
    };

    const bool addedOpaque = graph.AddPass<BindlessOpaqueData>(
        "ForwardPlusOpaque",
        RgPassType::Graphics,
        [&](RgPassBuilder& b, BindlessOpaqueData& d) {
            if (useWireframe) {
                d.pipeBack        = m_bindlessWireframePipeline;
                d.pipeDoubleSided = m_bindlessWireframePipeline;
            } else {
                d.pipeBack        = usePrepass ? m_bindlessPrepassPipeline : m_bindlessDirectPipeline;
                d.pipeDoubleSided = usePrepass ? m_bindlessPrepassDoubleSidedPipeline : m_bindlessDirectDoubleSidedPipeline;
            }
            d.sceneSet        = sceneSet;
            d.materialSet     = matSet;
            d.iblSet          = iblSet;
            d.shadowSet       = shadowSet;
            d.items           = itemsPtr;
            d.itemCount       = itemsCount;

            if (usePrepass) {
                b.ReadTexture(depthTarget, RgTextureUsage::DepthReadOnly);
            } else {
                b.WriteTexture(depthTarget, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            }
            if (useExternalShadow) {
                b.ReadTexture(shadowMapHandle,
                              RgTextureUsage::SampledFragment,
                              RhiTextureSubresourceRange{0U, 1U, 0U, kAllSubresources});
            }
            b.ReadBuffer(clusterHandles.lights, RgBufferUsage::StorageReadFragment);
            b.ReadBuffer(clusterHandles.lightGrid, RgBufferUsage::StorageReadFragment);
            b.ReadBuffer(clusterHandles.lightIndices, RgBufferUsage::StorageReadFragment);
            b.WriteTexture(hdrColorTarget, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::Clear, clearColor);
        },
        [](const BindlessOpaqueData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            RhiPipelineHandle boundPipe{};
            bool setsBound = false;

            for (usize i = 0U; i < d.itemCount; ++i) {
                const ForwardPlusBindlessDrawItem& item = d.items[i];
                if (!item.vertexBuffer.IsValid() || !item.indexBuffer.IsValid() || item.indexCount == 0U) {
                    continue;
                }

                const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                if (!(boundPipe == targetPipe)) {
                    cmd.BindPipeline(targetPipe);
                    boundPipe = targetPipe;
                    if (!setsBound) {
                        cmd.BindDescriptorSet(0U, targetPipe, d.sceneSet);
                        cmd.BindDescriptorSet(1U, targetPipe, d.materialSet);
                        cmd.BindDescriptorSet(2U, targetPipe, d.iblSet);
                        cmd.BindDescriptorSet(3U, targetPipe, d.shadowSet);
                        setsBound = true;
                    }
                }

                ObjectPushConstants pc = item.pushConstants;
                pc.normalMatrix[3][0]  = static_cast<f32>(item.materialId);
                cmd.PushConstants(targetPipe,
                                  RhiShaderStageFlags::Vertex,
                                  0U,
                                  static_cast<u32>(sizeof(ObjectPushConstants)),
                                  &pc);
                cmd.BindVertexBuffer(0U, item.vertexBuffer, 0U);
                cmd.BindIndexBuffer(item.indexBuffer, 0U, item.useU16Indices);
                cmd.DrawIndexed(item.indexCount, 1U, item.firstIndex, 0, 0U);
            }
        });

    return addedOpaque;
}

bool ForwardPlusPass::AddMeshShaderToRenderGraph(RenderGraph& graph,
                                                 u32 frameIndex,
                                                 const SceneUniformData& sceneUbo,
                                                 const ClusteredPassHandles& clusterHandles,
                                                 const BindlessMaterialRegistry& materials,
                                                 const ForwardPlusMeshShaderGeometryHandles& geometryHandles,
                                                 RgTextureHandle hdrColorTarget,
                                                 RgTextureHandle depthTarget,
                                                 std::span<const ForwardPlusMeshShaderDispatchItem> dispatchItems,
                                                 bool enableDepthPrepass,
                                                 RhiClearColor clearColor,
                                                 const ShadowMapPass* shadowPass,
                                                 RgTextureHandle shadowMapHandle,
                                                 bool wireframe) noexcept {
    if (!m_initialized || !m_bindlessInitialized || !m_meshShadersInitialized || !m_iblBound ||
        m_device == nullptr || !materials.IsInitialized() ||
        !hdrColorTarget.IsValid() || !depthTarget.IsValid() ||
        !clusterHandles.lights.IsValid() || !clusterHandles.lightGrid.IsValid() ||
        !clusterHandles.lightIndices.IsValid()) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    if (!m_device->UploadBufferData(m_sceneUbo[slot], &sceneUbo, sizeof(SceneUniformData), 0U)) {
        IX_LOG_ERROR("ForwardPlusPass", "Failed to upload SceneUniformData (mesh shader path).");
        return false;
    }

    std::vector<ForwardPlusMeshShaderDispatchItem>& cachedItems = m_frameMeshDispatchItems[slot];
    cachedItems.assign(dispatchItems.begin(), dispatchItems.end());

    const ForwardPlusMeshShaderDispatchItem* itemsPtr   = cachedItems.empty() ? nullptr : cachedItems.data();
    const usize                              itemsCount = cachedItems.size();
    const RhiDescriptorSetHandle             sceneSet   = m_meshSceneSets[slot];
    const RhiDescriptorSetHandle             matSet     = materials.GetDescriptorSet();
    const RhiDescriptorSetHandle             iblSet     = m_iblDescriptorSet;
    const bool                               useExternalShadow = (shadowPass != nullptr) &&
                                                                 shadowPass->IsInitialized() &&
                                                                 shadowMapHandle.IsValid();
    const RhiDescriptorSetHandle             shadowSet  = useExternalShadow
                                                              ? shadowPass->GetDescriptorSet(slot)
                                                              : m_fallbackShadowSet;
    const bool                               useWireframe = wireframe && SupportsMeshWireframe();
    const bool                               usePrepass   = enableDepthPrepass && !useWireframe;

    auto declareGeometryReads = [&](RgPassBuilder& b) {
        if (geometryHandles.IsValid()) {
            b.ReadBuffer(geometryHandles.frameObjects, RgBufferUsage::StorageReadMeshPipeline);
            b.ReadBuffer(geometryHandles.globalVertices, RgBufferUsage::StorageReadMeshPipeline);
            b.ReadBuffer(geometryHandles.globalMeshlets, RgBufferUsage::StorageReadMeshPipeline);
            b.ReadBuffer(geometryHandles.globalMeshletVertices, RgBufferUsage::StorageReadMeshPipeline);
            b.ReadBuffer(geometryHandles.globalMeshletTriangles, RgBufferUsage::StorageReadMeshPipeline);
        }
    };

    if (usePrepass) {
        struct MeshZPrepassData {
            RhiPipelineHandle                        pipeBack;
            RhiPipelineHandle                        pipeDoubleSided;
            RhiDescriptorSetHandle                   sceneSet;
            const ForwardPlusMeshShaderDispatchItem* items;
            usize                                    itemCount;
        };

        const bool addedZPrepass = graph.AddPass<MeshZPrepassData>(
            "ZPrepass",
            RgPassType::Graphics,
            [&](RgPassBuilder& b, MeshZPrepassData& d) {
                d.pipeBack        = m_meshDepthPrepassPipeline;
                d.pipeDoubleSided = m_meshDepthPrepassDoubleSidedPipeline;
                d.sceneSet        = sceneSet;
                d.items           = itemsPtr;
                d.itemCount       = itemsCount;
                declareGeometryReads(b);
                b.WriteTexture(depthTarget, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            },
            [](const MeshZPrepassData& d, const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                RhiPipelineHandle boundPipe{};
                bool setBound = false;
                for (usize i = 0U; i < d.itemCount; ++i) {
                    const ForwardPlusMeshShaderDispatchItem& item = d.items[i];
                    if (item.meshletCount == 0U) {
                        continue;
                    }
                    const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                    if (!(boundPipe == targetPipe)) {
                        cmd.BindPipeline(targetPipe);
                        boundPipe = targetPipe;
                        if (!setBound) {
                            cmd.BindDescriptorSet(0U, targetPipe, d.sceneSet);
                            setBound = true;
                        }
                    }
                    const MeshShaderPushConstants push{item.drawObjectIndex, 0U, 0U, 0U};
                    cmd.PushConstants(targetPipe,
                                      RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh,
                                      0U,
                                      static_cast<u32>(sizeof(MeshShaderPushConstants)),
                                      &push);
                    const u32 taskGroups = (item.meshletCount + 31U) / 32U;
                    cmd.DrawMeshTasks(taskGroups, 1U, 1U);
                }
            });
        if (!addedZPrepass) {
            return false;
        }
    }

    struct MeshOpaqueData {
        RhiPipelineHandle                        pipeBack;
        RhiPipelineHandle                        pipeDoubleSided;
        RhiDescriptorSetHandle                   sceneSet;
        RhiDescriptorSetHandle                   materialSet;
        RhiDescriptorSetHandle                   iblSet;
        RhiDescriptorSetHandle                   shadowSet;
        const ForwardPlusMeshShaderDispatchItem* items;
        usize                                    itemCount;
    };

    const bool addedOpaque = graph.AddPass<MeshOpaqueData>(
        "ForwardPlusOpaque",
        RgPassType::Graphics,
        [&](RgPassBuilder& b, MeshOpaqueData& d) {
            if (useWireframe) {
                d.pipeBack        = m_meshWireframePipeline;
                d.pipeDoubleSided = m_meshWireframePipeline;
            } else {
                d.pipeBack        = usePrepass ? m_meshOpaquePrepassPipeline : m_meshOpaqueDirectPipeline;
                d.pipeDoubleSided = usePrepass ? m_meshOpaquePrepassDoubleSidedPipeline : m_meshOpaqueDirectDoubleSidedPipeline;
            }
            d.sceneSet    = sceneSet;
            d.materialSet = matSet;
            d.iblSet      = iblSet;
            d.shadowSet   = shadowSet;
            d.items       = itemsPtr;
            d.itemCount   = itemsCount;

            if (usePrepass) {
                b.ReadTexture(depthTarget, RgTextureUsage::DepthReadOnly);
            } else {
                b.WriteTexture(depthTarget, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
            }
            if (useExternalShadow) {
                b.ReadTexture(shadowMapHandle,
                              RgTextureUsage::SampledFragment,
                              RhiTextureSubresourceRange{0U, 1U, 0U, kAllSubresources});
            }
            b.ReadBuffer(clusterHandles.lights, RgBufferUsage::StorageReadFragment);
            b.ReadBuffer(clusterHandles.lightGrid, RgBufferUsage::StorageReadFragment);
            b.ReadBuffer(clusterHandles.lightIndices, RgBufferUsage::StorageReadFragment);
            declareGeometryReads(b);
            b.WriteTexture(hdrColorTarget, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::Clear, clearColor);
        },
        [](const MeshOpaqueData& d, const RgPassContext& ctx) {
            IRhiCommandList& cmd = ctx.GetCommandList();
            RhiPipelineHandle boundPipe{};
            bool setsBound = false;

            for (usize i = 0U; i < d.itemCount; ++i) {
                const ForwardPlusMeshShaderDispatchItem& item = d.items[i];
                if (item.meshletCount == 0U) {
                    continue;
                }
                const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                if (!(boundPipe == targetPipe)) {
                    cmd.BindPipeline(targetPipe);
                    boundPipe = targetPipe;
                    if (!setsBound) {
                        cmd.BindDescriptorSet(0U, targetPipe, d.sceneSet);
                        cmd.BindDescriptorSet(1U, targetPipe, d.materialSet);
                        cmd.BindDescriptorSet(2U, targetPipe, d.iblSet);
                        cmd.BindDescriptorSet(3U, targetPipe, d.shadowSet);
                        setsBound = true;
                    }
                }
                const MeshShaderPushConstants push{item.drawObjectIndex, 0U, 0U, 0U};
                cmd.PushConstants(targetPipe,
                                  RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh,
                                  0U,
                                  static_cast<u32>(sizeof(MeshShaderPushConstants)),
                                  &push);
                const u32 taskGroups = (item.meshletCount + 31U) / 32U;
                cmd.DrawMeshTasks(taskGroups, 1U, 1U);
            }
        });

    return addedOpaque;
}

} // namespace ixion
