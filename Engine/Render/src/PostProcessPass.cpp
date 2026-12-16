#include <ixion/render/PostProcessPass.h>

#include <ixion/core/Log.h>
#include <ixion/engine/Material.h>
#include <ixion/rhi/IRhiCommandList.h>

#include <algorithm>
#include <cmath>

namespace ixion {

namespace {

struct BloomDownsamplePush {
    u32 dstWidth   = 1U;
    u32 dstHeight  = 1U;
    f32 invSrcW    = 1.0f;
    f32 invSrcH    = 1.0f;
    f32 threshold  = 1.0f;
    f32 softKnee   = 0.5f;
    u32 isFirstMip = 0U;
    u32 pad        = 0U;
};
static_assert(sizeof(BloomDownsamplePush) == 32, "Unexpected BloomDownsamplePush size");

struct BloomUpsamplePush {
    u32 dstWidth     = 1U;
    u32 dstHeight    = 1U;
    f32 invLowResW   = 1.0f;
    f32 invLowResH   = 1.0f;
    f32 filterRadius = 1.0f;
    u32 pad          = 0U;
};
static_assert(sizeof(BloomUpsamplePush) == 24, "Unexpected BloomUpsamplePush size");

constexpr std::array<const char*, kMaxBloomMipCount> kBloomDownPassNames{
    "BloomDownsample0",
    "BloomDownsample1",
    "BloomDownsample2",
    "BloomDownsample3",
    "BloomDownsample4",
    "BloomDownsample5"
};

constexpr std::array<const char*, kMaxBloomMipCount> kBloomUpPassNames{
    "BloomUpsample0",
    "BloomUpsample1",
    "BloomUpsample2",
    "BloomUpsample3",
    "BloomUpsample4",
    "BloomUpsample5"
};

f32 SanitizeClamped(f32 v, f32 lo, f32 hi, f32 fallback) noexcept {
    if (!std::isfinite(v)) {
        return fallback;
    }
    return std::clamp(v, lo, hi);
}

f32 SanitizeNonNegative(f32 v, f32 fallback) noexcept {
    if (!std::isfinite(v)) {
        return fallback;
    }
    return std::max(v, 0.0f);
}

} // namespace

void PostProcessSettings::Sanitize() noexcept {
    exposure          = SanitizeClamped(exposure, 0.0f, 32.0f, 1.0f);
    bloomThreshold    = SanitizeNonNegative(bloomThreshold, 1.0f);
    bloomSoftKnee     = SanitizeClamped(bloomSoftKnee, 0.0f, 1.0f, 0.5f);
    bloomIntensity    = SanitizeClamped(bloomIntensity, 0.0f, 4.0f, 0.08f);
    bloomFilterRadius = SanitizeClamped(bloomFilterRadius, 0.25f, 4.0f, 1.0f);
}

PostProcessPass::~PostProcessPass() {
    Shutdown();
}

bool PostProcessPass::Initialize(IRhiDevice& device,
                                 RhiFormat outputFormat,
                                 const PostProcessShaderBytecode& shaders,
                                 u32 width,
                                 u32 height,
                                 u32 bloomMipCount) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    if (outputFormat == RhiFormat::Unknown || width == 0U || height == 0U ||
        shaders.bloomDownsampleSpirv.empty() || shaders.bloomUpsampleSpirv.empty() ||
        shaders.tonemapVertSpirv.empty() || shaders.tonemapFragSpirv.empty()) {
        IX_LOG_ERROR("PostProcessPass", "Initialize rejected invalid format, dimensions, or SPIR-V.");
        return false;
    }

    m_device            = &device;
    m_outputFormat      = outputFormat;
    m_requestedMipCount = std::min(bloomMipCount, kMaxBloomMipCount);

    // 1. Create shaders
    m_bloomDownShader   = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, shaders.bloomDownsampleSpirv, "main", "BloomDownCS"});
    m_bloomUpShader     = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, shaders.bloomUpsampleSpirv, "main", "BloomUpCS"});
    m_tonemapVertShader = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, shaders.tonemapVertSpirv, "main", "TonemapVS"});
    m_tonemapFragShader = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, shaders.tonemapFragSpirv, "main", "TonemapFS"});
    if (!m_bloomDownShader.IsValid() || !m_bloomUpShader.IsValid() ||
        !m_tonemapVertShader.IsValid() || !m_tonemapFragShader.IsValid()) {
        IX_LOG_ERROR("PostProcessPass", "Failed to create post-process shaders.");
        Shutdown();
        return false;
    }

    // 2. Descriptor set layouts
    RhiDescriptorSetLayoutDesc downLayoutDesc{};
    downLayoutDesc.bindingCount = 2U;
    downLayoutDesc.debugName    = "BloomDownsampleLayout";
    downLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    downLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    m_bloomDownLayout = device.CreateDescriptorSetLayout(downLayoutDesc);

    RhiDescriptorSetLayoutDesc upLayoutDesc{};
    upLayoutDesc.bindingCount = 3U;
    upLayoutDesc.debugName    = "BloomUpsampleLayout";
    upLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    upLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    upLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    m_bloomUpLayout = device.CreateDescriptorSetLayout(upLayoutDesc);

    RhiDescriptorSetLayoutDesc tmLayoutDesc{};
    tmLayoutDesc.bindingCount = 3U;
    tmLayoutDesc.debugName    = "TonemapCompositeLayout";
    tmLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    tmLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    tmLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    m_tonemapLayout = device.CreateDescriptorSetLayout(tmLayoutDesc);

    if (!m_bloomDownLayout.IsValid() || !m_bloomUpLayout.IsValid() || !m_tonemapLayout.IsValid()) {
        IX_LOG_ERROR("PostProcessPass", "Failed to create post-process descriptor set layouts.");
        Shutdown();
        return false;
    }

    // 3. Pipelines
    const RhiPushConstantRange downPushRange{RhiShaderStageFlags::Compute, 0U, sizeof(BloomDownsamplePush)};
    m_bloomDownPipeline = device.CreateComputePipeline(RhiComputePipelineDesc{
        m_bloomDownShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&m_bloomDownLayout, 1U),
        std::span<const RhiPushConstantRange>(&downPushRange, 1U),
        "BloomDownsamplePipeline"
    });

    const RhiPushConstantRange upPushRange{RhiShaderStageFlags::Compute, 0U, sizeof(BloomUpsamplePush)};
    m_bloomUpPipeline = device.CreateComputePipeline(RhiComputePipelineDesc{
        m_bloomUpShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&m_bloomUpLayout, 1U),
        std::span<const RhiPushConstantRange>(&upPushRange, 1U),
        "BloomUpsamplePipeline"
    });

    RhiGraphicsPipelineDesc tmPipeDesc{};
    tmPipeDesc.vertexShader         = m_tonemapVertShader;
    tmPipeDesc.fragmentShader       = m_tonemapFragShader;
    tmPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_tonemapLayout, 1U);
    tmPipeDesc.cullMode             = RhiCullMode::None;
    tmPipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    tmPipeDesc.colorFormat          = m_outputFormat;
    tmPipeDesc.depthFormat          = RhiFormat::Unknown;
    tmPipeDesc.depthTestEnable      = false;
    tmPipeDesc.depthWriteEnable     = false;
    tmPipeDesc.debugName            = "TonemapCompositePipeline";
    m_tonemapPipeline = device.CreateGraphicsPipeline(tmPipeDesc);

    if (!m_bloomDownPipeline.IsValid() || !m_bloomUpPipeline.IsValid() || !m_tonemapPipeline.IsValid()) {
        IX_LOG_ERROR("PostProcessPass", "Failed to create post-process pipelines.");
        Shutdown();
        return false;
    }

    // 4. Sampler & 1x1 black fallback texture
    RhiSamplerDesc samplerDesc{};
    samplerDesc.minFilter     = RhiFilterMode::Linear;
    samplerDesc.magFilter     = RhiFilterMode::Linear;
    samplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    samplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    samplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    samplerDesc.maxAnisotropy = 1.0f;
    samplerDesc.debugName     = "PostProcessLinearClampSampler";
    m_linearClampSampler = device.CreateSampler(samplerDesc);

    const ImageData blackImg = CreateSolidColorImage(0U, 0U, 0U, 255U);
    m_blackFallbackTex = device.CreateTexture(RhiTextureDesc{
        1U, 1U, 1U, RhiFormat::RGBA8_UNORM, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "PostBlackFallback"
    });
    if (!m_linearClampSampler.IsValid() || !m_blackFallbackTex.IsValid() ||
        !device.UploadTextureData(m_blackFallbackTex, blackImg.pixels.data(), blackImg.pixels.size(),
                                  1U, 1U, RhiFormat::RGBA8_UNORM)) {
        IX_LOG_ERROR("PostProcessPass", "Failed to create post-process sampler/fallback texture.");
        Shutdown();
        return false;
    }

    // 5. Per-frame UBOs & DescriptorSets
    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_paramsUbo[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(GpuPostProcessParams),
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "PostProcessParamsUBO"
        });
        m_downsampleFirstSets[f] = device.CreateDescriptorSet(m_bloomDownLayout);
        m_tonemapSets[f]         = device.CreateDescriptorSet(m_tonemapLayout);

        if (!m_paramsUbo[f].IsValid() || !m_downsampleFirstSets[f].IsValid() || !m_tonemapSets[f].IsValid()) {
            IX_LOG_ERROR("PostProcessPass", "Failed to allocate per-frame post-process UBO/DescriptorSets.");
            Shutdown();
            return false;
        }

        RhiDescriptorWrite wUbo{};
        wUbo.set     = m_tonemapSets[f];
        wUbo.binding = 2U;
        wUbo.type    = RhiDescriptorType::UniformBuffer;
        wUbo.buffer  = m_paramsUbo[f];
        if (!device.UpdateDescriptorSet(wUbo)) {
            Shutdown();
            return false;
        }
    }

    for (u32 i = 1U; i < kMaxBloomMipCount; ++i) {
        m_downsampleChainSets[i] = device.CreateDescriptorSet(m_bloomDownLayout);
        if (!m_downsampleChainSets[i].IsValid()) {
            Shutdown();
            return false;
        }
    }
    for (u32 i = 0U; i + 1U < kMaxBloomMipCount; ++i) {
        m_upsampleSets[i] = device.CreateDescriptorSet(m_bloomUpLayout);
        if (!m_upsampleSets[i].IsValid()) {
            Shutdown();
            return false;
        }
    }

    if (!RebuildBloomChain(width, height)) {
        Shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void PostProcessPass::DestroyBloomChain() noexcept {
    if (m_device != nullptr) {
        for (RhiTextureHandle& tex : m_bloomDown) {
            if (tex.IsValid()) {
                m_device->DestroyTexture(tex);
                tex = {};
            }
        }
        for (RhiTextureHandle& tex : m_bloomUp) {
            if (tex.IsValid()) {
                m_device->DestroyTexture(tex);
                tex = {};
            }
        }
    }
    m_mipWidths.fill(0U);
    m_mipHeights.fill(0U);
    m_activeMipCount = 0U;
    m_cachedDownsampleHdr.fill({});
    m_cachedTonemapHdr.fill({});
    m_cachedTonemapBloom.fill({});
}

bool PostProcessPass::RebuildBloomChain(u32 width, u32 height) noexcept {
    DestroyBloomChain();

    m_width  = width;
    m_height = height;

    if (m_device == nullptr || m_requestedMipCount == 0U) {
        return true;
    }

    u32 count = 0U;
    for (u32 i = 0U; i < m_requestedMipCount; ++i) {
        const u32 mw = std::max(1U, width >> (i + 1U));
        const u32 mh = std::max(1U, height >> (i + 1U));
        if (i > 0U && mw == 1U && mh == 1U && m_mipWidths[i - 1U] == 1U && m_mipHeights[i - 1U] == 1U) {
            break;
        }
        m_mipWidths[i]  = mw;
        m_mipHeights[i] = mh;
        m_bloomDown[i]  = m_device->CreateTexture(RhiTextureDesc{
            mw, mh, 1U, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::Sampled | RhiTextureUsage::Storage, "BloomDownMip"
        });
        if (!m_bloomDown[i].IsValid()) {
            DestroyBloomChain();
            return false;
        }
        ++count;
    }

    for (u32 i = 0U; i + 1U < count; ++i) {
        m_bloomUp[i] = m_device->CreateTexture(RhiTextureDesc{
            m_mipWidths[i], m_mipHeights[i], 1U, RhiFormat::RGBA16_FLOAT,
            RhiTextureUsage::Sampled | RhiTextureUsage::Storage, "BloomUpMip"
        });
        if (!m_bloomUp[i].IsValid()) {
            DestroyBloomChain();
            return false;
        }
    }

    m_activeMipCount = count;

    // Bind fixed internal bloom mip descriptors once per Resize
    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        if (m_activeMipCount > 0U) {
            RhiDescriptorWrite wDst{};
            wDst.set     = m_downsampleFirstSets[f];
            wDst.binding = 1U;
            wDst.type    = RhiDescriptorType::StorageImage;
            wDst.texture = m_bloomDown[0];
            if (!m_device->UpdateDescriptorSet(wDst)) {
                DestroyBloomChain();
                return false;
            }
        }
    }

    for (u32 i = 1U; i < m_activeMipCount; ++i) {
        RhiDescriptorWrite wSrc{};
        wSrc.set     = m_downsampleChainSets[i];
        wSrc.binding = 0U;
        wSrc.type    = RhiDescriptorType::CombinedImageSampler;
        wSrc.texture = m_bloomDown[i - 1U];
        wSrc.sampler = m_linearClampSampler;

        RhiDescriptorWrite wDst{};
        wDst.set     = m_downsampleChainSets[i];
        wDst.binding = 1U;
        wDst.type    = RhiDescriptorType::StorageImage;
        wDst.texture = m_bloomDown[i];

        if (!m_device->UpdateDescriptorSet(wSrc) || !m_device->UpdateDescriptorSet(wDst)) {
            DestroyBloomChain();
            return false;
        }
    }

    for (u32 i = 0U; i + 1U < m_activeMipCount; ++i) {
        const RhiTextureHandle lowResTex = (i + 2U == m_activeMipCount)
                                               ? m_bloomDown[m_activeMipCount - 1U]
                                               : m_bloomUp[i + 1U];

        RhiDescriptorWrite wLow{};
        wLow.set     = m_upsampleSets[i];
        wLow.binding = 0U;
        wLow.type    = RhiDescriptorType::CombinedImageSampler;
        wLow.texture = lowResTex;
        wLow.sampler = m_linearClampSampler;

        RhiDescriptorWrite wHigh{};
        wHigh.set     = m_upsampleSets[i];
        wHigh.binding = 1U;
        wHigh.type    = RhiDescriptorType::CombinedImageSampler;
        wHigh.texture = m_bloomDown[i];
        wHigh.sampler = m_linearClampSampler;

        RhiDescriptorWrite wOut{};
        wOut.set     = m_upsampleSets[i];
        wOut.binding = 2U;
        wOut.type    = RhiDescriptorType::StorageImage;
        wOut.texture = m_bloomUp[i];

        if (!m_device->UpdateDescriptorSet(wLow) ||
            !m_device->UpdateDescriptorSet(wHigh) ||
            !m_device->UpdateDescriptorSet(wOut)) {
            DestroyBloomChain();
            return false;
        }
    }

    return true;
}

bool PostProcessPass::Resize(u32 newWidth, u32 newHeight) noexcept {
    if (!m_initialized || m_device == nullptr || newWidth == 0U || newHeight == 0U) {
        return false;
    }
    if (newWidth == m_width && newHeight == m_height) {
        return true;
    }
    m_device->WaitIdle();
    return RebuildBloomChain(newWidth, newHeight);
}

void PostProcessPass::Shutdown() noexcept {
    if (m_device != nullptr) {
        DestroyBloomChain();

        for (u32 i = 0U; i < kMaxBloomMipCount; ++i) {
            if (m_downsampleChainSets[i].IsValid()) {
                m_device->DestroyDescriptorSet(m_downsampleChainSets[i]);
                m_downsampleChainSets[i] = {};
            }
            if (m_upsampleSets[i].IsValid()) {
                m_device->DestroyDescriptorSet(m_upsampleSets[i]);
                m_upsampleSets[i] = {};
            }
        }
        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (m_tonemapSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_tonemapSets[f]);
                m_tonemapSets[f] = {};
            }
            if (m_downsampleFirstSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_downsampleFirstSets[f]);
                m_downsampleFirstSets[f] = {};
            }
            if (m_paramsUbo[f].IsValid()) {
                m_device->DestroyBuffer(m_paramsUbo[f]);
                m_paramsUbo[f] = {};
            }
        }
        if (m_blackFallbackTex.IsValid()) {
            m_device->DestroyTexture(m_blackFallbackTex);
            m_blackFallbackTex = {};
        }
        if (m_linearClampSampler.IsValid()) {
            m_device->DestroySampler(m_linearClampSampler);
            m_linearClampSampler = {};
        }
        if (m_tonemapPipeline.IsValid()) {
            m_device->DestroyPipeline(m_tonemapPipeline);
            m_tonemapPipeline = {};
        }
        if (m_bloomUpPipeline.IsValid()) {
            m_device->DestroyPipeline(m_bloomUpPipeline);
            m_bloomUpPipeline = {};
        }
        if (m_bloomDownPipeline.IsValid()) {
            m_device->DestroyPipeline(m_bloomDownPipeline);
            m_bloomDownPipeline = {};
        }
        if (m_tonemapLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_tonemapLayout);
            m_tonemapLayout = {};
        }
        if (m_bloomUpLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_bloomUpLayout);
            m_bloomUpLayout = {};
        }
        if (m_bloomDownLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_bloomDownLayout);
            m_bloomDownLayout = {};
        }
        if (m_tonemapFragShader.IsValid()) {
            m_device->DestroyShader(m_tonemapFragShader);
            m_tonemapFragShader = {};
        }
        if (m_tonemapVertShader.IsValid()) {
            m_device->DestroyShader(m_tonemapVertShader);
            m_tonemapVertShader = {};
        }
        if (m_bloomUpShader.IsValid()) {
            m_device->DestroyShader(m_bloomUpShader);
            m_bloomUpShader = {};
        }
        if (m_bloomDownShader.IsValid()) {
            m_device->DestroyShader(m_bloomDownShader);
            m_bloomDownShader = {};
        }
    }

    m_device            = nullptr;
    m_initialized       = false;
    m_width             = 0U;
    m_height            = 0U;
    m_requestedMipCount = 0U;
    m_activeMipCount    = 0U;
}

bool PostProcessPass::PrepareFrameDescriptors(u32 frameIndex,
                                              RhiTextureHandle hdrColorPhys,
                                              bool bloomEnabled) noexcept {
    if (!m_initialized || m_device == nullptr || !hdrColorPhys.IsValid()) {
        return false;
    }

    const u32  slot     = frameIndex % kRgMaxFramesInFlight;
    const bool runBloom = bloomEnabled && (m_activeMipCount > 0U);

    if (runBloom && !(m_cachedDownsampleHdr[slot] == hdrColorPhys)) {
        RhiDescriptorWrite wSrc{};
        wSrc.set     = m_downsampleFirstSets[slot];
        wSrc.binding = 0U;
        wSrc.type    = RhiDescriptorType::CombinedImageSampler;
        wSrc.texture = hdrColorPhys;
        wSrc.sampler = m_linearClampSampler;
        if (!m_device->UpdateDescriptorSet(wSrc)) {
            return false;
        }
        m_cachedDownsampleHdr[slot] = hdrColorPhys;
    }

    const RhiTextureHandle bloomPhys = runBloom
                                           ? ((m_activeMipCount > 1U) ? m_bloomUp[0] : m_bloomDown[0])
                                           : m_blackFallbackTex;

    if (!(m_cachedTonemapHdr[slot] == hdrColorPhys)) {
        RhiDescriptorWrite wHdr{};
        wHdr.set     = m_tonemapSets[slot];
        wHdr.binding = 0U;
        wHdr.type    = RhiDescriptorType::CombinedImageSampler;
        wHdr.texture = hdrColorPhys;
        wHdr.sampler = m_linearClampSampler;
        if (!m_device->UpdateDescriptorSet(wHdr)) {
            return false;
        }
        m_cachedTonemapHdr[slot] = hdrColorPhys;
    }

    if (bloomPhys.IsValid() && !(m_cachedTonemapBloom[slot] == bloomPhys)) {
        RhiDescriptorWrite wBloom{};
        wBloom.set     = m_tonemapSets[slot];
        wBloom.binding = 1U;
        wBloom.type    = RhiDescriptorType::CombinedImageSampler;
        wBloom.texture = bloomPhys;
        wBloom.sampler = m_linearClampSampler;
        if (!m_device->UpdateDescriptorSet(wBloom)) {
            return false;
        }
        m_cachedTonemapBloom[slot] = bloomPhys;
    }

    return true;
}

bool PostProcessPass::AddToRenderGraph(RenderGraph& graph,
                                       u32 frameIndex,
                                       RgTextureHandle hdrColorHandle,
                                       RgTextureHandle outputTargetHandle,
                                       const PostProcessSettings& settings) noexcept {
    if (!m_initialized || m_device == nullptr ||
        !hdrColorHandle.IsValid() || !outputTargetHandle.IsValid()) {
        return false;
    }

    PostProcessSettings clean = settings;
    clean.Sanitize();

    const u32  slot     = frameIndex % kRgMaxFramesInFlight;
    const bool runBloom = clean.bloomEnabled && (m_activeMipCount > 0U);

    GpuPostProcessParams ubo{};
    ubo.exposure          = clean.exposure;
    ubo.bloomIntensity    = clean.bloomIntensity;
    ubo.bloomEnabled      = runBloom ? 1U : 0U;
    ubo.tonemapOperator   = static_cast<u32>(clean.tonemapOperator);
    ubo.bloomThreshold    = clean.bloomThreshold;
    ubo.bloomSoftKnee     = clean.bloomSoftKnee;
    ubo.bloomFilterRadius = clean.bloomFilterRadius;
    ubo.padding           = 0U;

    if (!m_device->UploadBufferData(m_paramsUbo[slot], &ubo, sizeof(ubo), 0U)) {
        IX_LOG_ERROR("PostProcessPass", "Failed to upload GpuPostProcessParams.");
        return false;
    }

    RgTextureHandle  bloomResultRg{};
    RhiTextureHandle bloomResultPhys = m_blackFallbackTex;

    if (runBloom) {
        std::array<RgTextureHandle, kMaxBloomMipCount> rgDown{};
        std::array<RgTextureHandle, kMaxBloomMipCount> rgUp{};

        for (u32 i = 0U; i < m_activeMipCount; ++i) {
            rgDown[i] = graph.ImportTexture(
                "BloomDownMip",
                m_bloomDown[i],
                RhiTextureDesc{m_mipWidths[i], m_mipHeights[i], 1U, RhiFormat::RGBA16_FLOAT,
                               RhiTextureUsage::Sampled | RhiTextureUsage::Storage, "BloomDownMip"},
                RhiTextureLayout::Undefined);
            if (!rgDown[i].IsValid()) {
                return false;
            }
        }
        for (u32 i = 0U; i + 1U < m_activeMipCount; ++i) {
            rgUp[i] = graph.ImportTexture(
                "BloomUpMip",
                m_bloomUp[i],
                RhiTextureDesc{m_mipWidths[i], m_mipHeights[i], 1U, RhiFormat::RGBA16_FLOAT,
                               RhiTextureUsage::Sampled | RhiTextureUsage::Storage, "BloomUpMip"},
                RhiTextureLayout::Undefined);
            if (!rgUp[i].IsValid()) {
                return false;
            }
        }

        // Downsample 0: hdrColorHandle -> bloomDown[0] (Karis + soft-knee)
        {
            struct Down0Data {
                RhiPipelineHandle      pipeline;
                RhiDescriptorSetHandle set;
                RhiSamplerHandle       sampler;
                RgTextureHandle        hdrRg;
                RhiTextureHandle*      cachedHdrPtr;
                u32                    srcW;
                u32                    srcH;
                u32                    dstW;
                u32                    dstH;
                f32                    threshold;
                f32                    softKnee;
            };

            const bool added = graph.AddPass<Down0Data>(
                kBloomDownPassNames[0],
                RgPassType::Compute,
                [&](RgPassBuilder& b, Down0Data& d) {
                    d.pipeline     = m_bloomDownPipeline;
                    d.set          = m_downsampleFirstSets[slot];
                    d.sampler      = m_linearClampSampler;
                    d.hdrRg        = hdrColorHandle;
                    d.cachedHdrPtr = &m_cachedDownsampleHdr[slot];
                    d.srcW         = m_width;
                    d.srcH         = m_height;
                    d.dstW         = m_mipWidths[0];
                    d.dstH         = m_mipHeights[0];
                    d.threshold    = clean.bloomThreshold;
                    d.softKnee     = clean.bloomSoftKnee;

                    b.ReadTexture(hdrColorHandle, RgTextureUsage::SampledCompute);
                    b.WriteTexture(rgDown[0], RgTextureUsage::StorageWriteCompute);
                },
                [](const Down0Data& d, const RgPassContext& ctx) {
                    const RhiTextureHandle physHdr = ctx.GetTexture(d.hdrRg);
                    if (physHdr.IsValid() && !(*d.cachedHdrPtr == physHdr)) {
                        RhiDescriptorWrite wSrc{};
                        wSrc.set     = d.set;
                        wSrc.binding = 0U;
                        wSrc.type    = RhiDescriptorType::CombinedImageSampler;
                        wSrc.texture = physHdr;
                        wSrc.sampler = d.sampler;
                        if (ctx.GetDevice().UpdateDescriptorSet(wSrc)) {
                            *d.cachedHdrPtr = physHdr;
                        }
                    }

                    u32 srcW = d.srcW;
                    u32 srcH = d.srcH;
                    if (const RhiTextureDesc* hdrDesc = ctx.GetTextureDesc(d.hdrRg)) {
                        if (hdrDesc->width > 0U && hdrDesc->height > 0U) {
                            srcW = hdrDesc->width;
                            srcH = hdrDesc->height;
                        }
                    }

                    const BloomDownsamplePush pc{
                        d.dstW, d.dstH,
                        1.0f / static_cast<f32>(srcW),
                        1.0f / static_cast<f32>(srcH),
                        d.threshold, d.softKnee, 1U, 0U
                    };
                    IRhiCommandList& cmd = ctx.GetCommandList();
                    cmd.BindComputePipeline(d.pipeline);
                    cmd.BindComputeDescriptorSet(0U, d.pipeline, d.set);
                    cmd.PushConstants(d.pipeline, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc);
                    cmd.Dispatch((d.dstW + 7U) / 8U, (d.dstH + 7U) / 8U, 1U);
                });
            if (!added) {
                return false;
            }
        }

        // Downsample 1..N-1
        for (u32 i = 1U; i < m_activeMipCount; ++i) {
            struct DownChainData {
                RhiPipelineHandle      pipeline;
                RhiDescriptorSetHandle set;
                u32                    srcW;
                u32                    srcH;
                u32                    dstW;
                u32                    dstH;
            };

            const bool added = graph.AddPass<DownChainData>(
                kBloomDownPassNames[i],
                RgPassType::Compute,
                [&](RgPassBuilder& b, DownChainData& d) {
                    d.pipeline = m_bloomDownPipeline;
                    d.set      = m_downsampleChainSets[i];
                    d.srcW     = m_mipWidths[i - 1U];
                    d.srcH     = m_mipHeights[i - 1U];
                    d.dstW     = m_mipWidths[i];
                    d.dstH     = m_mipHeights[i];

                    b.ReadTexture(rgDown[i - 1U], RgTextureUsage::SampledCompute);
                    b.WriteTexture(rgDown[i], RgTextureUsage::StorageWriteCompute);
                },
                [](const DownChainData& d, const RgPassContext& ctx) {
                    const BloomDownsamplePush pc{
                        d.dstW, d.dstH,
                        1.0f / static_cast<f32>(d.srcW),
                        1.0f / static_cast<f32>(d.srcH),
                        0.0f, 0.0f, 0U, 0U
                    };
                    IRhiCommandList& cmd = ctx.GetCommandList();
                    cmd.BindComputePipeline(d.pipeline);
                    cmd.BindComputeDescriptorSet(0U, d.pipeline, d.set);
                    cmd.PushConstants(d.pipeline, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc);
                    cmd.Dispatch((d.dstW + 7U) / 8U, (d.dstH + 7U) / 8U, 1U);
                });
            if (!added) {
                return false;
            }
        }

        // Upsample N-2 .. 0
        for (i32 idx = static_cast<i32>(m_activeMipCount) - 2; idx >= 0; --idx) {
            const u32 i = static_cast<u32>(idx);
            const RgTextureHandle lowResRg = (i + 2U == m_activeMipCount)
                                                 ? rgDown[m_activeMipCount - 1U]
                                                 : rgUp[i + 1U];

            struct UpData {
                RhiPipelineHandle      pipeline;
                RhiDescriptorSetHandle set;
                u32                    lowW;
                u32                    lowH;
                u32                    dstW;
                u32                    dstH;
                f32                    filterRadius;
            };

            const bool added = graph.AddPass<UpData>(
                kBloomUpPassNames[i],
                RgPassType::Compute,
                [&](RgPassBuilder& b, UpData& d) {
                    d.pipeline     = m_bloomUpPipeline;
                    d.set          = m_upsampleSets[i];
                    d.lowW         = m_mipWidths[i + 1U];
                    d.lowH         = m_mipHeights[i + 1U];
                    d.dstW         = m_mipWidths[i];
                    d.dstH         = m_mipHeights[i];
                    d.filterRadius = clean.bloomFilterRadius;

                    b.ReadTexture(lowResRg, RgTextureUsage::SampledCompute);
                    b.ReadTexture(rgDown[i], RgTextureUsage::SampledCompute);
                    b.WriteTexture(rgUp[i], RgTextureUsage::StorageWriteCompute);
                },
                [](const UpData& d, const RgPassContext& ctx) {
                    const BloomUpsamplePush pc{
                        d.dstW, d.dstH,
                        1.0f / static_cast<f32>(d.lowW),
                        1.0f / static_cast<f32>(d.lowH),
                        d.filterRadius, 0U
                    };
                    IRhiCommandList& cmd = ctx.GetCommandList();
                    cmd.BindComputePipeline(d.pipeline);
                    cmd.BindComputeDescriptorSet(0U, d.pipeline, d.set);
                    cmd.PushConstants(d.pipeline, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc);
                    cmd.Dispatch((d.dstW + 7U) / 8U, (d.dstH + 7U) / 8U, 1U);
                });
            if (!added) {
                return false;
            }
        }

        if (m_activeMipCount > 1U) {
            bloomResultRg   = rgUp[0];
            bloomResultPhys = m_bloomUp[0];
        } else {
            bloomResultRg   = rgDown[0];
            bloomResultPhys = m_bloomDown[0];
        }
    }

    // Final TonemapComposite Graphics pass (LoadOp::DontCare for TBDR bandwidth)
    {
        struct TonemapData {
            RhiPipelineHandle      pipeline;
            RhiDescriptorSetHandle set;
            RhiSamplerHandle       sampler;
            RgTextureHandle        hdrRg;
            RhiTextureHandle       bloomPhys;
            RhiTextureHandle*      cachedHdrPtr;
            RhiTextureHandle*      cachedBloomPtr;
        };

        const bool added = graph.AddPass<TonemapData>(
            "TonemapComposite",
            RgPassType::Graphics,
            [&](RgPassBuilder& b, TonemapData& d) {
                d.pipeline       = m_tonemapPipeline;
                d.set            = m_tonemapSets[slot];
                d.sampler        = m_linearClampSampler;
                d.hdrRg          = hdrColorHandle;
                d.bloomPhys      = bloomResultPhys;
                d.cachedHdrPtr   = &m_cachedTonemapHdr[slot];
                d.cachedBloomPtr = &m_cachedTonemapBloom[slot];

                b.ReadTexture(hdrColorHandle, RgTextureUsage::SampledFragment);
                if (bloomResultRg.IsValid()) {
                    b.ReadTexture(bloomResultRg, RgTextureUsage::SampledFragment);
                }
                b.WriteTexture(outputTargetHandle, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::DontCare);
            },
            [](const TonemapData& d, const RgPassContext& ctx) {
                IRhiDevice&      dev     = ctx.GetDevice();
                IRhiCommandList& cmd     = ctx.GetCommandList();
                const RhiTextureHandle physHdr = ctx.GetTexture(d.hdrRg);

                if (physHdr.IsValid() && !(*d.cachedHdrPtr == physHdr)) {
                    RhiDescriptorWrite wHdr{};
                    wHdr.set     = d.set;
                    wHdr.binding = 0U;
                    wHdr.type    = RhiDescriptorType::CombinedImageSampler;
                    wHdr.texture = physHdr;
                    wHdr.sampler = d.sampler;
                    if (dev.UpdateDescriptorSet(wHdr)) {
                        *d.cachedHdrPtr = physHdr;
                    }
                }
                if (d.bloomPhys.IsValid() && !(*d.cachedBloomPtr == d.bloomPhys)) {
                    RhiDescriptorWrite wBloom{};
                    wBloom.set     = d.set;
                    wBloom.binding = 1U;
                    wBloom.type    = RhiDescriptorType::CombinedImageSampler;
                    wBloom.texture = d.bloomPhys;
                    wBloom.sampler = d.sampler;
                    if (dev.UpdateDescriptorSet(wBloom)) {
                        *d.cachedBloomPtr = d.bloomPhys;
                    }
                }

                cmd.BindPipeline(d.pipeline);
                cmd.BindDescriptorSet(0U, d.pipeline, d.set);
                cmd.Draw(3U, 1U, 0U, 0U);
            });
        if (!added) {
            return false;
        }
    }

    return true;
}

} // namespace ixion
