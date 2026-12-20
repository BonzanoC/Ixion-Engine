#include <ixion/render/HiZPyramidPass.h>

#include <ixion/core/Log.h>
#include <ixion/rhi/IRhiCommandList.h>

#include <algorithm>

namespace ixion {

namespace {

struct HiZDownsamplePush {
    u32 srcWidth        = 1U;
    u32 srcHeight       = 1U;
    u32 dstWidth        = 1U;
    u32 dstHeight       = 1U;
    u32 isCopyFromDepth = 0U;
    u32 pad             = 0U;
};

static_assert(sizeof(HiZDownsamplePush) == 24 && alignof(HiZDownsamplePush) == 4,
              "Unexpected HiZDownsamplePush ABI layout");

constexpr u32 HiZMipDimension(u32 baseDim, u32 mipLevel) noexcept {
    const u32 shifted = (mipLevel < 32U) ? (baseDim >> mipLevel) : 1U;
    return (shifted > 0U) ? shifted : 1U;
}

} // namespace

u32 ComputeHiZMipCount(u32 width, u32 height) noexcept {
    const u32 maxDim = std::max(width, height);
    if (maxDim <= 1U) {
        return 1U;
    }
    u32 dim    = maxDim;
    u32 levels = 1U;
    while (dim > 1U && levels < kMaxHiZMipLevels) {
        dim >>= 1U;
        ++levels;
    }
    return levels;
}

HiZPyramidPass::~HiZPyramidPass() {
    Shutdown();
}

bool HiZPyramidPass::Initialize(IRhiDevice& device,
                                std::span<const u32> hiZDownsampleCompSpirv,
                                u32 width,
                                u32 height) noexcept {
    if (hiZDownsampleCompSpirv.empty() || width == 0U || height == 0U) {
        IX_LOG_ERROR("HiZPyramidPass", "Initialize rejected empty SPIR-V or invalid dimensions.");
        return false;
    }

    if (m_initialized) {
        Shutdown();
    }

    m_device = &device;

    m_downsampleShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Compute,
        hiZDownsampleCompSpirv,
        "main",
        "HiZDownsampleCS"
    });
    if (!m_downsampleShader.IsValid()) {
        IX_LOG_ERROR("HiZPyramidPass", "Failed to create hiz_downsample compute shader.");
        Shutdown();
        return false;
    }

    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 2U;
    layoutDesc.debugName    = "HiZDownsampleSetLayout";
    layoutDesc.bindings[0]  = RhiDescriptorBinding{
        0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute
    };
    layoutDesc.bindings[1] = RhiDescriptorBinding{
        1U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute
    };
    m_downsampleSetLayout = m_device->CreateDescriptorSetLayout(layoutDesc);
    if (!m_downsampleSetLayout.IsValid()) {
        IX_LOG_ERROR("HiZPyramidPass", "Failed to create HiZDownsample descriptor set layout.");
        Shutdown();
        return false;
    }

    const RhiPushConstantRange pushRange{
        RhiShaderStageFlags::Compute,
        0U,
        static_cast<u32>(sizeof(HiZDownsamplePush))
    };
    RhiComputePipelineDesc pipeDesc{};
    pipeDesc.computeShader        = m_downsampleShader;
    pipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&m_downsampleSetLayout, 1U);
    pipeDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&pushRange, 1U);
    pipeDesc.debugName            = "HiZDownsamplePipeline";
    m_downsamplePipeline          = m_device->CreateComputePipeline(pipeDesc);
    if (!m_downsamplePipeline.IsValid()) {
        IX_LOG_ERROR("HiZPyramidPass", "Failed to create HiZDownsample compute pipeline.");
        Shutdown();
        return false;
    }

    RhiSamplerDesc samplerDesc{};
    samplerDesc.minFilter     = RhiFilterMode::Nearest;
    samplerDesc.magFilter     = RhiFilterMode::Nearest;
    samplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    samplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    samplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    samplerDesc.maxAnisotropy = 1.0f;
    samplerDesc.compareEnable = false;
    samplerDesc.debugName     = "HiZNearestClampSampler";
    m_nearestClampSampler     = m_device->CreateSampler(samplerDesc);

    RhiTextureDesc fallbackDesc{};
    fallbackDesc.width       = 1U;
    fallbackDesc.height      = 1U;
    fallbackDesc.mipLevels   = 1U;
    fallbackDesc.format      = RhiFormat::R32_FLOAT;
    fallbackDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
    fallbackDesc.debugName   = "HiZFallbackFarDepth";
    fallbackDesc.type        = RhiTextureType::Texture2D;
    fallbackDesc.arrayLayers = 1U;
    m_fallbackFarDepthTex    = m_device->CreateTexture(fallbackDesc);

    const f32 farDepthValue = 1.0f;
    if (!m_nearestClampSampler.IsValid() || !m_fallbackFarDepthTex.IsValid() ||
        !m_device->UploadTextureData(m_fallbackFarDepthTex,
                                     &farDepthValue,
                                     sizeof(f32),
                                     1U,
                                     1U,
                                     RhiFormat::R32_FLOAT)) {
        IX_LOG_ERROR("HiZPyramidPass", "Failed to create Hi-Z sampler or fallback far-depth texture.");
        Shutdown();
        return false;
    }

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_mip0Sets[f] = m_device->CreateDescriptorSet(m_downsampleSetLayout);
        if (!m_mip0Sets[f].IsValid()) {
            IX_LOG_ERROR("HiZPyramidPass", "Failed to allocate Hi-Z mip0 descriptor set (slot %u).", f);
            Shutdown();
            return false;
        }
        for (u32 m = 1U; m < kMaxHiZMipLevels; ++m) {
            m_downsampleSets[f][m] = m_device->CreateDescriptorSet(m_downsampleSetLayout);
            if (!m_downsampleSets[f][m].IsValid()) {
                IX_LOG_ERROR("HiZPyramidPass", "Failed to allocate Hi-Z downsample descriptor set (slot %u, mip %u).", f, m);
                Shutdown();
                return false;
            }
        }
    }

    if (!RebuildPyramids(width, height)) {
        Shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void HiZPyramidPass::DestroyPyramids() noexcept {
    if (m_device != nullptr) {
        for (RhiTextureHandle& tex : m_hiZTextures) {
            if (tex.IsValid()) {
                m_device->DestroyTexture(tex);
                tex = {};
            }
        }
    }
    m_hiZValid.fill(false);
    m_cachedMip0Depth.fill({});
}

bool HiZPyramidPass::RebuildPyramids(u32 width, u32 height) noexcept {
    if (m_device == nullptr || width == 0U || height == 0U) {
        return false;
    }

    DestroyPyramids();

    const u32 mipCount = ComputeHiZMipCount(width, height);
    RhiTextureDesc hiZDesc{};
    hiZDesc.width       = width;
    hiZDesc.height      = height;
    hiZDesc.mipLevels   = mipCount;
    hiZDesc.format      = RhiFormat::R32_FLOAT;
    hiZDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::Storage |
                          RhiTextureUsage::TransferSrc | RhiTextureUsage::TransferDst;
    hiZDesc.debugName   = "HiZDepthPyramid";
    hiZDesc.type        = RhiTextureType::Texture2D;
    hiZDesc.arrayLayers = 1U;

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_hiZTextures[f] = m_device->CreateTexture(hiZDesc);
        if (!m_hiZTextures[f].IsValid()) {
            IX_LOG_ERROR("HiZPyramidPass", "Failed to create Hi-Z pyramid texture (%ux%u, %u mips, slot %u).",
                         width, height, mipCount, f);
            DestroyPyramids();
            return false;
        }

        // Pre-bind mip 0 destination (StorageImage) in m_mip0Sets[f]
        RhiDescriptorWrite wMip0Dst{};
        wMip0Dst.set             = m_mip0Sets[f];
        wMip0Dst.binding         = 1U;
        wMip0Dst.type            = RhiDescriptorType::StorageImage;
        wMip0Dst.texture         = m_hiZTextures[f];
        wMip0Dst.mipLevel        = 0U;
        wMip0Dst.mipLevelCount   = 1U;
        wMip0Dst.baseArrayLayer  = 0U;
        wMip0Dst.arrayLayerCount = 1U;
        if (!m_device->UpdateDescriptorSet(wMip0Dst)) {
            IX_LOG_ERROR("HiZPyramidPass", "Failed to bind mip 0 StorageImage (slot %u).", f);
            DestroyPyramids();
            return false;
        }

        // Pre-bind 1-mip downsample chain descriptors for m = 1 .. mipCount - 1
        for (u32 m = 1U; m < mipCount; ++m) {
            RhiDescriptorWrite wSrc{};
            wSrc.set             = m_downsampleSets[f][m];
            wSrc.binding         = 0U;
            wSrc.type            = RhiDescriptorType::CombinedImageSampler;
            wSrc.texture         = m_hiZTextures[f];
            wSrc.sampler         = m_nearestClampSampler;
            wSrc.mipLevel        = m - 1U;
            wSrc.mipLevelCount   = 1U;
            wSrc.baseArrayLayer  = 0U;
            wSrc.arrayLayerCount = 1U;

            RhiDescriptorWrite wDst{};
            wDst.set             = m_downsampleSets[f][m];
            wDst.binding         = 1U;
            wDst.type            = RhiDescriptorType::StorageImage;
            wDst.texture         = m_hiZTextures[f];
            wDst.mipLevel        = m;
            wDst.mipLevelCount   = 1U;
            wDst.baseArrayLayer  = 0U;
            wDst.arrayLayerCount = 1U;

            if (!m_device->UpdateDescriptorSet(wSrc) || !m_device->UpdateDescriptorSet(wDst)) {
                IX_LOG_ERROR("HiZPyramidPass", "Failed to bind downsample descriptors (slot %u, mip %u).", f, m);
                DestroyPyramids();
                return false;
            }
        }
    }

    m_width    = width;
    m_height   = height;
    m_mipCount = mipCount;
    m_hiZValid.fill(false);
    m_cachedMip0Depth.fill({});
    return true;
}

bool HiZPyramidPass::Resize(u32 newWidth, u32 newHeight) noexcept {
    if (!m_initialized || m_device == nullptr || newWidth == 0U || newHeight == 0U) {
        return false;
    }
    if (newWidth == m_width && newHeight == m_height) {
        return true;
    }

    m_device->WaitIdle();
    return RebuildPyramids(newWidth, newHeight);
}

void HiZPyramidPass::InvalidateHistory() noexcept {
    m_hiZValid.fill(false);
}

void HiZPyramidPass::Shutdown() noexcept {
    if (m_device != nullptr) {
        DestroyPyramids();

        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            for (u32 m = 0U; m < kMaxHiZMipLevels; ++m) {
                if (m_downsampleSets[f][m].IsValid()) {
                    m_device->DestroyDescriptorSet(m_downsampleSets[f][m]);
                    m_downsampleSets[f][m] = {};
                }
            }
            if (m_mip0Sets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_mip0Sets[f]);
                m_mip0Sets[f] = {};
            }
        }

        if (m_fallbackFarDepthTex.IsValid()) {
            m_device->DestroyTexture(m_fallbackFarDepthTex);
            m_fallbackFarDepthTex = {};
        }
        if (m_nearestClampSampler.IsValid()) {
            m_device->DestroySampler(m_nearestClampSampler);
            m_nearestClampSampler = {};
        }
        if (m_downsamplePipeline.IsValid()) {
            m_device->DestroyPipeline(m_downsamplePipeline);
            m_downsamplePipeline = {};
        }
        if (m_downsampleSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_downsampleSetLayout);
            m_downsampleSetLayout = {};
        }
        if (m_downsampleShader.IsValid()) {
            m_device->DestroyShader(m_downsampleShader);
            m_downsampleShader = {};
        }
    }

    m_device      = nullptr;
    m_initialized = false;
    m_width       = 0U;
    m_height      = 0U;
    m_mipCount    = 0U;
    m_hiZValid.fill(false);
    m_cachedMip0Depth.fill({});
}

void HiZPyramidPass::ExecuteBuildPass(const RgPassContext& ctx,
                                      u32 slot,
                                      RgTextureHandle depthTarget,
                                      RgTextureHandle hiZTarget) noexcept {
    const RhiTextureHandle physDepth = ctx.GetTexture(depthTarget);
    const RhiTextureHandle physHiZ   = ctx.GetTexture(hiZTarget);
    if (!physDepth.IsValid() || !physHiZ.IsValid() || m_device == nullptr || m_mipCount == 0U) {
        return;
    }

    // Update mip 0 depth descriptor only when physical depth handle changes
    if (!(m_cachedMip0Depth[slot] == physDepth)) {
        RhiDescriptorWrite wDepth{};
        wDepth.set             = m_mip0Sets[slot];
        wDepth.binding         = 0U;
        wDepth.type            = RhiDescriptorType::CombinedImageSampler;
        wDepth.texture         = physDepth;
        wDepth.sampler         = m_nearestClampSampler;
        wDepth.mipLevel        = 0U;
        wDepth.mipLevelCount   = 1U;
        wDepth.baseArrayLayer  = 0U;
        wDepth.arrayLayerCount = 1U;
        if (!m_device->UpdateDescriptorSet(wDepth)) {
            IX_LOG_ERROR("HiZPyramidPass", "Failed to bind depthTarget to Hi-Z mip0 set (slot %u).", slot);
            return;
        }
        m_cachedMip0Depth[slot] = physDepth;
    }

    IRhiCommandList& cmd = ctx.GetCommandList();
    cmd.BindComputePipeline(m_downsamplePipeline);

    // Mip 0: exact copy from D32_FLOAT (DepthStencilReadOnly) -> R32_FLOAT mip 0 (General)
    {
        const HiZDownsamplePush push{m_width, m_height, m_width, m_height, 1U, 0U};
        cmd.BindComputeDescriptorSet(0U, m_downsamplePipeline, m_mip0Sets[slot]);
        cmd.PushConstants(m_downsamplePipeline,
                          RhiShaderStageFlags::Compute,
                          0U,
                          static_cast<u32>(sizeof(HiZDownsamplePush)),
                          &push);
        cmd.Dispatch((m_width + 7U) / 8U, (m_height + 7U) / 8U, 1U);
    }

    // Mips 1 .. M-1: conservative max() downsample with odd-dimension extra taps
    for (u32 m = 1U; m < m_mipCount; ++m) {
        RhiTextureBarrier mipBarrier{};
        mipBarrier.texture     = physHiZ;
        mipBarrier.oldLayout   = RhiTextureLayout::General;
        mipBarrier.newLayout   = RhiTextureLayout::ShaderReadOnly;
        mipBarrier.srcStage    = RhiPipelineStageFlags::ComputeShader;
        mipBarrier.srcAccess   = RhiAccessFlags::ShaderWrite;
        mipBarrier.dstStage    = RhiPipelineStageFlags::ComputeShader;
        mipBarrier.dstAccess   = RhiAccessFlags::ShaderRead;
        mipBarrier.subresource = RhiTextureSubresourceRange{m - 1U, 1U, 0U, 1U};
        cmd.TextureBarrier(std::span<const RhiTextureBarrier>(&mipBarrier, 1U));

        const u32 srcW = HiZMipDimension(m_width, m - 1U);
        const u32 srcH = HiZMipDimension(m_height, m - 1U);
        const u32 dstW = HiZMipDimension(m_width, m);
        const u32 dstH = HiZMipDimension(m_height, m);

        const HiZDownsamplePush push{srcW, srcH, dstW, dstH, 0U, 0U};
        cmd.BindComputeDescriptorSet(0U, m_downsamplePipeline, m_downsampleSets[slot][m]);
        cmd.PushConstants(m_downsamplePipeline,
                          RhiShaderStageFlags::Compute,
                          0U,
                          static_cast<u32>(sizeof(HiZDownsamplePush)),
                          &push);
        cmd.Dispatch((dstW + 7U) / 8U, (dstH + 7U) / 8U, 1U);
    }

    // Restore mips 0 .. M-2 back to General so all mips 0 .. M-1 match RenderGraph's General state
    if (m_mipCount > 1U) {
        RhiTextureBarrier restoreBarrier{};
        restoreBarrier.texture     = physHiZ;
        restoreBarrier.oldLayout   = RhiTextureLayout::ShaderReadOnly;
        restoreBarrier.newLayout   = RhiTextureLayout::General;
        restoreBarrier.srcStage    = RhiPipelineStageFlags::ComputeShader;
        restoreBarrier.srcAccess   = RhiAccessFlags::ShaderRead;
        restoreBarrier.dstStage    = RhiPipelineStageFlags::ComputeShader;
        restoreBarrier.dstAccess   = RhiAccessFlags::ShaderWrite;
        restoreBarrier.subresource = RhiTextureSubresourceRange{0U, m_mipCount - 1U, 0U, 1U};
        cmd.TextureBarrier(std::span<const RhiTextureBarrier>(&restoreBarrier, 1U));
    }
}

bool HiZPyramidPass::AddBuildToRenderGraph(RenderGraph& graph,
                                           u32 frameIndex,
                                           RgTextureHandle depthTarget,
                                           RgTextureHandle& outHiZHandle) noexcept {
    outHiZHandle = {};
    if (!m_initialized || m_device == nullptr || !depthTarget.IsValid()) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    if (!m_hiZTextures[slot].IsValid()) {
        return false;
    }

    RhiTextureDesc hiZDesc{};
    hiZDesc.width       = m_width;
    hiZDesc.height      = m_height;
    hiZDesc.mipLevels   = m_mipCount;
    hiZDesc.format      = RhiFormat::R32_FLOAT;
    hiZDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::Storage |
                          RhiTextureUsage::TransferSrc | RhiTextureUsage::TransferDst;
    hiZDesc.debugName   = "HiZDepthPyramid";
    hiZDesc.type        = RhiTextureType::Texture2D;
    hiZDesc.arrayLayers = 1U;

    const RhiTextureLayout initialLayout =
        m_hiZValid[slot] ? RhiTextureLayout::ShaderReadOnly : RhiTextureLayout::Undefined;

    const RgTextureHandle hiZRg = graph.ImportTexture(
        "HiZDepthPyramid",
        m_hiZTextures[slot],
        hiZDesc,
        initialLayout,
        RhiTextureLayout::ShaderReadOnly);
    if (!hiZRg.IsValid()) {
        return false;
    }

    struct HiZBuildPassData {
        HiZPyramidPass* self;
        u32             slot;
        RgTextureHandle depthTarget;
        RgTextureHandle hiZTarget;
    };

    const bool added = graph.AddPass<HiZBuildPassData>(
        "HiZBuild",
        RgPassType::Compute,
        [&](RgPassBuilder& b, HiZBuildPassData& d) {
            d.self        = this;
            d.slot        = slot;
            d.depthTarget = depthTarget;
            d.hiZTarget   = hiZRg;

            b.ReadTexture(depthTarget,
                          RgTextureUsage::SampledCompute,
                          RhiTextureSubresourceRange{0U, 1U, 0U, 1U});
            b.WriteTexture(hiZRg,
                           RgTextureUsage::StorageWriteCompute,
                           RhiTextureSubresourceRange{0U, kAllSubresources, 0U, 1U});
            b.SetSideEffect(true);
        },
        [](const HiZBuildPassData& d, const RgPassContext& ctx) {
            d.self->ExecuteBuildPass(ctx, d.slot, d.depthTarget, d.hiZTarget);
        });
    if (!added) {
        return false;
    }

    m_hiZValid[slot] = true;
    outHiZHandle     = hiZRg;
    return true;
}

} // namespace ixion
