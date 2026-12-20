#include <ixion/render/RenderGraph.h>

#include <ixion/core/Log.h>

#include <algorithm>
#include <cstring>

namespace ixion {

namespace {

constexpr u32 kInvalidPassIndex = 0xFFFFFFFFU;

struct TextureStateSpec {
    RhiTextureLayout      layout = RhiTextureLayout::Undefined;
    RhiPipelineStageFlags stage  = RhiPipelineStageFlags::TopOfPipe;
    RhiAccessFlags        access = RhiAccessFlags::None;
    bool                  writes = false;
};

struct BufferStateSpec {
    RhiPipelineStageFlags stage  = RhiPipelineStageFlags::TopOfPipe;
    RhiAccessFlags        access = RhiAccessFlags::None;
    bool                  writes = false;
};

constexpr bool IsDepthFormat(RhiFormat format) noexcept {
    return format == RhiFormat::D32_FLOAT || format == RhiFormat::D24_UNORM_S8_UINT;
}

constexpr u32 MipDimension(u32 baseDim, u32 mipLevel) noexcept {
    const u32 shifted = (mipLevel < 32U) ? (baseDim >> mipLevel) : 1U;
    return shifted > 0U ? shifted : 1U;
}

constexpr bool IsTextureReadUsage(RgTextureUsage usage) noexcept {
    switch (usage) {
    case RgTextureUsage::SampledVertex:
    case RgTextureUsage::SampledFragment:
    case RgTextureUsage::SampledCompute:
    case RgTextureUsage::SampledGraphics:
    case RgTextureUsage::StorageReadCompute:
    case RgTextureUsage::DepthReadOnly:
    case RgTextureUsage::TransferSrc:
        return true;
    default:
        return false;
    }
}

constexpr bool IsTextureWriteUsage(RgTextureUsage usage) noexcept {
    switch (usage) {
    case RgTextureUsage::ColorAttachment:
    case RgTextureUsage::DepthAttachment:
    case RgTextureUsage::StorageWriteCompute:
    case RgTextureUsage::StorageReadWriteCompute:
    case RgTextureUsage::TransferDst:
        return true;
    default:
        return false;
    }
}

constexpr bool IsBufferReadUsage(RgBufferUsage usage) noexcept {
    switch (usage) {
    case RgBufferUsage::UniformVertex:
    case RgBufferUsage::UniformFragment:
    case RgBufferUsage::UniformGraphics:
    case RgBufferUsage::UniformCompute:
    case RgBufferUsage::StorageReadVertex:
    case RgBufferUsage::StorageReadFragment:
    case RgBufferUsage::StorageReadGraphics:
    case RgBufferUsage::StorageReadMeshPipeline:
    case RgBufferUsage::StorageReadCompute:
    case RgBufferUsage::Vertex:
    case RgBufferUsage::Index:
    case RgBufferUsage::Indirect:
    case RgBufferUsage::IndirectRead:
    case RgBufferUsage::TransferSrc:
    case RgBufferUsage::TransferRead:
        return true;
    default:
        return false;
    }
}

constexpr bool IsBufferWriteUsage(RgBufferUsage usage) noexcept {
    switch (usage) {
    case RgBufferUsage::StorageWriteCompute:
    case RgBufferUsage::StorageReadWriteCompute:
    case RgBufferUsage::TransferDst:
    case RgBufferUsage::TransferWrite:
        return true;
    default:
        return false;
    }
}

constexpr bool IsTextureUsageValidForPass(RgTextureUsage usage, RgPassType passType) noexcept {
    switch (usage) {
    case RgTextureUsage::ColorAttachment:
    case RgTextureUsage::DepthAttachment:
    case RgTextureUsage::DepthReadOnly:
    case RgTextureUsage::SampledVertex:
    case RgTextureUsage::SampledFragment:
    case RgTextureUsage::SampledGraphics:
        return passType == RgPassType::Graphics;
    case RgTextureUsage::SampledCompute:
    case RgTextureUsage::StorageReadCompute:
    case RgTextureUsage::StorageWriteCompute:
    case RgTextureUsage::StorageReadWriteCompute:
        return passType == RgPassType::Compute;
    case RgTextureUsage::TransferSrc:
    case RgTextureUsage::TransferDst:
        return passType == RgPassType::Transfer;
    }
    return false;
}

constexpr bool IsBufferUsageValidForPass(RgBufferUsage usage, RgPassType passType) noexcept {
    switch (usage) {
    case RgBufferUsage::UniformVertex:
    case RgBufferUsage::UniformFragment:
    case RgBufferUsage::UniformGraphics:
    case RgBufferUsage::StorageReadVertex:
    case RgBufferUsage::StorageReadFragment:
    case RgBufferUsage::StorageReadGraphics:
    case RgBufferUsage::StorageReadMeshPipeline:
    case RgBufferUsage::Vertex:
    case RgBufferUsage::Index:
    case RgBufferUsage::Indirect:
    case RgBufferUsage::IndirectRead:
        return passType == RgPassType::Graphics;
    case RgBufferUsage::UniformCompute:
    case RgBufferUsage::StorageReadCompute:
    case RgBufferUsage::StorageWriteCompute:
    case RgBufferUsage::StorageReadWriteCompute:
        return passType == RgPassType::Compute;
    case RgBufferUsage::TransferSrc:
    case RgBufferUsage::TransferDst:
        return passType == RgPassType::Transfer;
    case RgBufferUsage::TransferRead:
    case RgBufferUsage::TransferWrite:
        return passType == RgPassType::Transfer || passType == RgPassType::Compute;
    }
    return false;
}

constexpr RhiTextureUsage RequiredRhiTextureUsage(RgTextureUsage usage) noexcept {
    switch (usage) {
    case RgTextureUsage::SampledVertex:
    case RgTextureUsage::SampledFragment:
    case RgTextureUsage::SampledCompute:
    case RgTextureUsage::SampledGraphics:
        return RhiTextureUsage::Sampled;
    case RgTextureUsage::StorageReadCompute:
    case RgTextureUsage::StorageWriteCompute:
    case RgTextureUsage::StorageReadWriteCompute:
        return RhiTextureUsage::Storage;
    case RgTextureUsage::ColorAttachment:
        return RhiTextureUsage::ColorAttachment;
    case RgTextureUsage::DepthAttachment:
    case RgTextureUsage::DepthReadOnly:
        return RhiTextureUsage::DepthStencil;
    case RgTextureUsage::TransferSrc:
        return RhiTextureUsage::TransferSrc;
    case RgTextureUsage::TransferDst:
        return RhiTextureUsage::TransferDst;
    }
    return RhiTextureUsage::None;
}

constexpr RhiBufferUsage RequiredRhiBufferUsage(RgBufferUsage usage) noexcept {
    switch (usage) {
    case RgBufferUsage::UniformVertex:
    case RgBufferUsage::UniformFragment:
    case RgBufferUsage::UniformGraphics:
    case RgBufferUsage::UniformCompute:
        return RhiBufferUsage::Uniform;
    case RgBufferUsage::StorageReadVertex:
    case RgBufferUsage::StorageReadFragment:
    case RgBufferUsage::StorageReadGraphics:
    case RgBufferUsage::StorageReadMeshPipeline:
    case RgBufferUsage::StorageReadCompute:
    case RgBufferUsage::StorageWriteCompute:
    case RgBufferUsage::StorageReadWriteCompute:
        return RhiBufferUsage::Storage;
    case RgBufferUsage::Vertex:
        return RhiBufferUsage::Vertex;
    case RgBufferUsage::Index:
        return RhiBufferUsage::Index;
    case RgBufferUsage::Indirect:
    case RgBufferUsage::IndirectRead:
        return RhiBufferUsage::Indirect;
    case RgBufferUsage::TransferSrc:
    case RgBufferUsage::TransferRead:
        return RhiBufferUsage::TransferSrc;
    case RgBufferUsage::TransferDst:
    case RgBufferUsage::TransferWrite:
        return RhiBufferUsage::TransferDst;
    }
    return RhiBufferUsage::None;
}

constexpr TextureStateSpec MapTextureUsage(RgTextureUsage usage, RhiFormat format) noexcept {
    const RhiTextureLayout sampledLayout =
        IsDepthFormat(format) ? RhiTextureLayout::DepthStencilReadOnly : RhiTextureLayout::ShaderReadOnly;

    switch (usage) {
    case RgTextureUsage::ColorAttachment:
        return {
            RhiTextureLayout::ColorAttachment,
            RhiPipelineStageFlags::ColorAttachmentOutput,
            RhiAccessFlags::ColorAttachmentWrite | RhiAccessFlags::ColorAttachmentRead,
            true
        };
    case RgTextureUsage::DepthAttachment:
        return {
            RhiTextureLayout::DepthStencilAttachment,
            RhiPipelineStageFlags::EarlyFragmentTests | RhiPipelineStageFlags::LateFragmentTests,
            RhiAccessFlags::DepthStencilAttachmentRead | RhiAccessFlags::DepthStencilAttachmentWrite,
            true
        };
    case RgTextureUsage::DepthReadOnly:
        // Use DepthStencilAttachment layout so the offscreen VkRenderPass subpass dependency
        // matches VulkanDevice::CreateGraphicsPipeline (VUID-vkCmdDrawIndexed-renderPass-02684)
        // while keeping depth read-only semantics (writes=false, depthWriteEnable=false).
        return {
            RhiTextureLayout::DepthStencilAttachment,
            RhiPipelineStageFlags::EarlyFragmentTests | RhiPipelineStageFlags::LateFragmentTests,
            RhiAccessFlags::DepthStencilAttachmentRead,
            false
        };
    case RgTextureUsage::SampledVertex:
        return {sampledLayout, RhiPipelineStageFlags::VertexShader, RhiAccessFlags::ShaderRead, false};
    case RgTextureUsage::SampledFragment:
        return {sampledLayout, RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::ShaderRead, false};
    case RgTextureUsage::SampledCompute:
        return {sampledLayout, RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderRead, false};
    case RgTextureUsage::SampledGraphics:
        return {
            sampledLayout,
            RhiPipelineStageFlags::VertexShader | RhiPipelineStageFlags::FragmentShader,
            RhiAccessFlags::ShaderRead,
            false
        };
    case RgTextureUsage::StorageReadCompute:
        return {RhiTextureLayout::General, RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderRead, false};
    case RgTextureUsage::StorageWriteCompute:
        return {RhiTextureLayout::General, RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite, true};
    case RgTextureUsage::StorageReadWriteCompute:
        return {
            RhiTextureLayout::General,
            RhiPipelineStageFlags::ComputeShader,
            RhiAccessFlags::ShaderRead | RhiAccessFlags::ShaderWrite,
            true
        };
    case RgTextureUsage::TransferSrc:
        return {RhiTextureLayout::TransferSrc, RhiPipelineStageFlags::Transfer, RhiAccessFlags::TransferRead, false};
    case RgTextureUsage::TransferDst:
        return {RhiTextureLayout::TransferDst, RhiPipelineStageFlags::Transfer, RhiAccessFlags::TransferWrite, true};
    }
    return {};
}

constexpr BufferStateSpec MapBufferUsage(RgBufferUsage usage, bool supportsMeshShaders) noexcept {
    switch (usage) {
    case RgBufferUsage::UniformVertex:
        return {RhiPipelineStageFlags::VertexShader, RhiAccessFlags::UniformRead, false};
    case RgBufferUsage::UniformFragment:
        return {RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::UniformRead, false};
    case RgBufferUsage::UniformGraphics:
        return {RhiPipelineStageFlags::VertexShader | RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::UniformRead, false};
    case RgBufferUsage::UniformCompute:
        return {RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::UniformRead, false};
    case RgBufferUsage::StorageReadVertex:
        return {RhiPipelineStageFlags::VertexShader, RhiAccessFlags::ShaderRead, false};
    case RgBufferUsage::StorageReadFragment:
        return {RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::ShaderRead, false};
    case RgBufferUsage::StorageReadGraphics:
        return {RhiPipelineStageFlags::AllGraphics, RhiAccessFlags::ShaderRead, false};
    case RgBufferUsage::StorageReadMeshPipeline:
        return {
            supportsMeshShaders
                ? (RhiPipelineStageFlags::TaskShader | RhiPipelineStageFlags::MeshShader)
                : RhiPipelineStageFlags::VertexShader,
            RhiAccessFlags::ShaderRead,
            false
        };
    case RgBufferUsage::StorageReadCompute:
        return {RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderRead, false};
    case RgBufferUsage::StorageWriteCompute:
        return {RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite, true};
    case RgBufferUsage::StorageReadWriteCompute:
        return {RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderRead | RhiAccessFlags::ShaderWrite, true};
    case RgBufferUsage::Vertex:
        return {RhiPipelineStageFlags::VertexInput, RhiAccessFlags::VertexAttributeRead, false};
    case RgBufferUsage::Index:
        return {RhiPipelineStageFlags::VertexInput, RhiAccessFlags::IndexRead, false};
    case RgBufferUsage::Indirect:
    case RgBufferUsage::IndirectRead:
        return {RhiPipelineStageFlags::DrawIndirect, RhiAccessFlags::IndirectCommandRead, false};
    case RgBufferUsage::TransferSrc:
    case RgBufferUsage::TransferRead:
        return {RhiPipelineStageFlags::Transfer, RhiAccessFlags::TransferRead, false};
    case RgBufferUsage::TransferDst:
    case RgBufferUsage::TransferWrite:
        return {RhiPipelineStageFlags::Transfer, RhiAccessFlags::TransferWrite, true};
    }
    return {};
}

constexpr void MapFinalLayoutTarget(RhiTextureLayout finalLayout,
                                    RhiPipelineStageFlags& outStage,
                                    RhiAccessFlags& outAccess) noexcept {
    switch (finalLayout) {
    case RhiTextureLayout::ShaderReadOnly:
        outStage  = RhiPipelineStageFlags::FragmentShader | RhiPipelineStageFlags::ComputeShader;
        outAccess = RhiAccessFlags::ShaderRead;
        return;
    case RhiTextureLayout::DepthStencilReadOnly:
        outStage  = RhiPipelineStageFlags::EarlyFragmentTests | RhiPipelineStageFlags::LateFragmentTests |
                    RhiPipelineStageFlags::FragmentShader | RhiPipelineStageFlags::ComputeShader;
        outAccess = RhiAccessFlags::DepthStencilAttachmentRead | RhiAccessFlags::ShaderRead;
        return;
    case RhiTextureLayout::ColorAttachment:
        outStage  = RhiPipelineStageFlags::ColorAttachmentOutput;
        outAccess = RhiAccessFlags::ColorAttachmentRead | RhiAccessFlags::ColorAttachmentWrite;
        return;
    case RhiTextureLayout::DepthStencilAttachment:
        outStage  = RhiPipelineStageFlags::EarlyFragmentTests | RhiPipelineStageFlags::LateFragmentTests;
        outAccess = RhiAccessFlags::DepthStencilAttachmentRead | RhiAccessFlags::DepthStencilAttachmentWrite;
        return;
    case RhiTextureLayout::TransferSrc:
        outStage  = RhiPipelineStageFlags::Transfer;
        outAccess = RhiAccessFlags::TransferRead;
        return;
    case RhiTextureLayout::TransferDst:
        outStage  = RhiPipelineStageFlags::Transfer;
        outAccess = RhiAccessFlags::TransferWrite;
        return;
    case RhiTextureLayout::General:
        outStage  = RhiPipelineStageFlags::AllCommands;
        outAccess = RhiAccessFlags::ShaderRead | RhiAccessFlags::ShaderWrite;
        return;
    case RhiTextureLayout::PresentSrc:
    case RhiTextureLayout::Undefined:
    default:
        outStage  = RhiPipelineStageFlags::BottomOfPipe;
        outAccess = RhiAccessFlags::None;
        return;
    }
}

constexpr RhiPipelineStageFlags InitialStageForLayout(RhiTextureLayout layout) noexcept {
    switch (layout) {
    case RhiTextureLayout::Undefined:
        return RhiPipelineStageFlags::TopOfPipe;
    case RhiTextureLayout::ColorAttachment:
        return RhiPipelineStageFlags::ColorAttachmentOutput;
    case RhiTextureLayout::DepthStencilAttachment:
    case RhiTextureLayout::DepthStencilReadOnly:
        return RhiPipelineStageFlags::EarlyFragmentTests | RhiPipelineStageFlags::LateFragmentTests;
    case RhiTextureLayout::ShaderReadOnly:
        return RhiPipelineStageFlags::FragmentShader | RhiPipelineStageFlags::ComputeShader;
    case RhiTextureLayout::TransferSrc:
    case RhiTextureLayout::TransferDst:
        return RhiPipelineStageFlags::Transfer;
    case RhiTextureLayout::General:
        return RhiPipelineStageFlags::AllCommands;
    case RhiTextureLayout::PresentSrc:
        return RhiPipelineStageFlags::BottomOfPipe;
    }
    return RhiPipelineStageFlags::TopOfPipe;
}

constexpr RhiAccessFlags WriteOnlyAccessBits(RhiAccessFlags access) noexcept {
    const RhiAccessFlags kWriteMask =
        RhiAccessFlags::ShaderWrite |
        RhiAccessFlags::ColorAttachmentWrite |
        RhiAccessFlags::DepthStencilAttachmentWrite |
        RhiAccessFlags::TransferWrite |
        RhiAccessFlags::HostWrite;
    return access & kWriteMask;
}

} // namespace

// ============================================================================
// RgPassContext
// ============================================================================

RhiTextureHandle RgPassContext::GetTexture(RgTextureHandle handle) const noexcept {
    return m_graph.ResolveTexture(handle);
}

RhiBufferHandle RgPassContext::GetBuffer(RgBufferHandle handle) const noexcept {
    return m_graph.ResolveBuffer(handle);
}

const RhiTextureDesc* RgPassContext::GetTextureDesc(RgTextureHandle handle) const noexcept {
    return m_graph.ResolveTextureDesc(handle);
}

const RhiBufferDesc* RgPassContext::GetBufferDesc(RgBufferHandle handle) const noexcept {
    return m_graph.ResolveBufferDesc(handle);
}

// ============================================================================
// RgPassBuilder
// ============================================================================

bool RgPassBuilder::ReadTexture(RgTextureHandle handle,
                                RgTextureUsage usage,
                                RhiTextureSubresourceRange subresource) noexcept {
    if (!m_graph.ValidateTextureHandle(handle)) {
        IX_LOG_ERROR("RenderGraph", "ReadTexture rejected invalid or stale handle.");
        m_valid = false;
        return false;
    }

    RenderGraph::PassNode& pass = m_graph.m_passes[m_passIndex];
    const RenderGraph::TextureResourceNode& res = m_graph.m_textures[handle.index];

    if (res.isSwapchain) {
        IX_LOG_ERROR("RenderGraph", "ReadTexture rejected swapchain resource '%s' in pass '%s'.",
                     res.name ? res.name : "<unnamed>", pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (!IsTextureReadUsage(usage)) {
        IX_LOG_ERROR("RenderGraph", "ReadTexture rejected non-read usage in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (!IsTextureUsageValidForPass(usage, pass.type)) {
        IX_LOG_ERROR("RenderGraph", "ReadTexture rejected usage incompatible with pass type in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (usage == RgTextureUsage::DepthReadOnly) {
        if (pass.usesSwapchain) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' cannot mix swapchain with offscreen DepthReadOnly.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (pass.hasDepthAttachment) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded maximum of 1 depth attachment.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (!IsDepthFormat(res.desc.format)) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' DepthReadOnly requires a depth format.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        pass.hasDepthAttachment = true;
    }
    if (pass.textureAccessCount >= RenderGraph::kMaxAccessesPerPass) {
        IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded max texture accesses (%u).",
                     pass.name ? pass.name : "<unnamed>", RenderGraph::kMaxAccessesPerPass);
        m_valid = false;
        return false;
    }

    RenderGraph::TextureAccess& access = pass.textureAccesses[pass.textureAccessCount++];
    access = {};
    access.resourceIndex   = handle.index;
    access.usage           = usage;
    access.subresource     = subresource;
    access.requestedLoadOp = RhiLoadOp::Load;
    access.resolvedLoadOp  = RhiLoadOp::Load;
    access.resolvedStoreOp = RhiStoreOp::Store;
    access.isWrite         = false;
    return true;
}

bool RgPassBuilder::WriteTexture(RgTextureHandle handle,
                                 RgTextureUsage usage,
                                 RhiTextureSubresourceRange subresource,
                                 RhiLoadOp loadOp,
                                 RhiClearColor clearColor,
                                 f32 clearDepth) noexcept {
    if (!m_graph.ValidateTextureHandle(handle)) {
        IX_LOG_ERROR("RenderGraph", "WriteTexture rejected invalid or stale handle.");
        m_valid = false;
        return false;
    }

    RenderGraph::PassNode& pass = m_graph.m_passes[m_passIndex];
    const RenderGraph::TextureResourceNode& res = m_graph.m_textures[handle.index];

    if (!IsTextureWriteUsage(usage)) {
        IX_LOG_ERROR("RenderGraph", "WriteTexture rejected non-write usage in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (!IsTextureUsageValidForPass(usage, pass.type)) {
        IX_LOG_ERROR("RenderGraph", "WriteTexture rejected usage incompatible with pass type in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }

    if (res.isSwapchain) {
        if (pass.type != RgPassType::Graphics || usage != RgTextureUsage::ColorAttachment) {
            IX_LOG_ERROR("RenderGraph", "Swapchain '%s' can only be written as ColorAttachment in a Graphics pass.",
                         res.name ? res.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (pass.colorAttachmentCount > 0U || pass.hasDepthAttachment || pass.usesSwapchain) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' cannot mix swapchain with other color/depth attachments.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        pass.usesSwapchain        = true;
        pass.colorAttachmentCount = 1U;
    } else if (usage == RgTextureUsage::ColorAttachment) {
        if (pass.usesSwapchain) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' cannot mix offscreen ColorAttachment with swapchain.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (IsDepthFormat(res.desc.format)) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' ColorAttachment cannot use depth format.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (pass.colorAttachmentCount >= kMaxColorAttachments) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded kMaxColorAttachments (%u).",
                         pass.name ? pass.name : "<unnamed>", kMaxColorAttachments);
            m_valid = false;
            return false;
        }
        ++pass.colorAttachmentCount;
    } else if (usage == RgTextureUsage::DepthAttachment) {
        if (pass.usesSwapchain) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' cannot mix offscreen DepthAttachment with swapchain.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (!IsDepthFormat(res.desc.format)) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' DepthAttachment requires a depth format.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        if (pass.hasDepthAttachment) {
            IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded maximum of 1 depth attachment.",
                         pass.name ? pass.name : "<unnamed>");
            m_valid = false;
            return false;
        }
        pass.hasDepthAttachment = true;
    }

    if (pass.textureAccessCount >= RenderGraph::kMaxAccessesPerPass) {
        IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded max texture accesses (%u).",
                     pass.name ? pass.name : "<unnamed>", RenderGraph::kMaxAccessesPerPass);
        m_valid = false;
        return false;
    }

    RenderGraph::TextureAccess& access = pass.textureAccesses[pass.textureAccessCount++];
    access = {};
    access.resourceIndex   = handle.index;
    access.usage           = usage;
    access.subresource     = subresource;
    access.requestedLoadOp = loadOp;
    access.resolvedLoadOp  = loadOp;
    access.resolvedStoreOp = RhiStoreOp::Store;
    access.clearColor      = clearColor;
    access.clearDepth      = clearDepth;
    access.isWrite         = true;
    return true;
}

bool RgPassBuilder::ReadBuffer(RgBufferHandle handle, RgBufferUsage usage) noexcept {
    if (!m_graph.ValidateBufferHandle(handle)) {
        IX_LOG_ERROR("RenderGraph", "ReadBuffer rejected invalid or stale handle.");
        m_valid = false;
        return false;
    }

    RenderGraph::PassNode& pass = m_graph.m_passes[m_passIndex];
    if (!IsBufferReadUsage(usage)) {
        IX_LOG_ERROR("RenderGraph", "ReadBuffer rejected non-read usage in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (!IsBufferUsageValidForPass(usage, pass.type)) {
        IX_LOG_ERROR("RenderGraph", "ReadBuffer rejected usage incompatible with pass type in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (pass.bufferAccessCount >= RenderGraph::kMaxAccessesPerPass) {
        IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded max buffer accesses (%u).",
                     pass.name ? pass.name : "<unnamed>", RenderGraph::kMaxAccessesPerPass);
        m_valid = false;
        return false;
    }

    RenderGraph::BufferAccess& access = pass.bufferAccesses[pass.bufferAccessCount++];
    access = {};
    access.resourceIndex = handle.index;
    access.usage         = usage;
    access.isWrite       = false;
    return true;
}

bool RgPassBuilder::WriteBuffer(RgBufferHandle handle, RgBufferUsage usage) noexcept {
    if (!m_graph.ValidateBufferHandle(handle)) {
        IX_LOG_ERROR("RenderGraph", "WriteBuffer rejected invalid or stale handle.");
        m_valid = false;
        return false;
    }

    RenderGraph::PassNode& pass = m_graph.m_passes[m_passIndex];
    if (!IsBufferWriteUsage(usage)) {
        IX_LOG_ERROR("RenderGraph", "WriteBuffer rejected non-write usage in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (!IsBufferUsageValidForPass(usage, pass.type)) {
        IX_LOG_ERROR("RenderGraph", "WriteBuffer rejected usage incompatible with pass type in pass '%s'.",
                     pass.name ? pass.name : "<unnamed>");
        m_valid = false;
        return false;
    }
    if (pass.bufferAccessCount >= RenderGraph::kMaxAccessesPerPass) {
        IX_LOG_ERROR("RenderGraph", "Pass '%s' exceeded max buffer accesses (%u).",
                     pass.name ? pass.name : "<unnamed>", RenderGraph::kMaxAccessesPerPass);
        m_valid = false;
        return false;
    }

    RenderGraph::BufferAccess& access = pass.bufferAccesses[pass.bufferAccessCount++];
    access = {};
    access.resourceIndex = handle.index;
    access.usage         = usage;
    access.isWrite       = true;
    return true;
}

void RgPassBuilder::SetSideEffect(bool enabled) noexcept {
    m_graph.m_passes[m_passIndex].sideEffect = enabled;
}

// ============================================================================
// RenderGraph
// ============================================================================

RenderGraph::RenderGraph(IRhiDevice& device,
                         usize arenaCapacityBytes,
                         MemoryBudget* memoryBudget) noexcept
    : m_device(device)
    , m_arena(arenaCapacityBytes > 0U ? arenaCapacityBytes : Kilobytes(256), memoryBudget)
    , m_pool(device, 4U)
{
}

RenderGraph::~RenderGraph() {
    Shutdown();
}

void RenderGraph::Reset() noexcept {
    m_arena.Reset();
    ++m_generation;
    if (m_generation == 0U) {
        m_generation = 1U;
    }

    m_compiled                    = false;
    m_textureCount                = 0U;
    m_bufferCount                 = 0U;
    m_passCount                   = 0U;
    m_executedPassCount           = 0U;
    m_epilogueTextureBarriers     = nullptr;
    m_epilogueTextureBarrierCount = 0U;
    m_stats                       = {};
    m_compiledPassCount           = 0U;

    m_pool.BeginFrame();
}

void RenderGraph::Shutdown() noexcept {
    for (RhiQueryPoolHandle& pool : m_timestampPools) {
        if (pool.IsValid()) {
            m_device.DestroyQueryPool(pool);
            pool = {};
        }
    }
    for (RecordedFrameTimings& rec : m_recordedTimings) {
        rec.passCount = 0U;
    }

    m_pool.Shutdown();
    m_arena.Reset();
    m_compiled                    = false;
    m_textureCount                = 0U;
    m_bufferCount                 = 0U;
    m_passCount                   = 0U;
    m_executedPassCount           = 0U;
    m_epilogueTextureBarriers     = nullptr;
    m_epilogueTextureBarrierCount = 0U;
    m_stats                       = {};
    m_compiledPassCount           = 0U;
}

void RenderGraph::PurgeTransientPool() noexcept {
    m_pool.PurgeUnused();
}

void RenderGraph::EnableGpuTimestamps(bool enabled) noexcept {
    if (enabled && !m_device.GetGpuCapabilities().supportsTimestampQueries) {
        m_timestampsEnabled = false;
        return;
    }
    m_timestampsEnabled = enabled;
}

RgTextureHandle RenderGraph::CreateTexture(const char* name, const RhiTextureDesc& desc) noexcept {
    if (m_textureCount >= kRgMaxResources) {
        IX_LOG_ERROR("RenderGraph", "CreateTexture exceeded kRgMaxResources (%u).", kRgMaxResources);
        return {};
    }
    if (desc.width == 0U || desc.height == 0U || desc.mipLevels == 0U ||
        desc.arrayLayers == 0U || desc.format == RhiFormat::Unknown) {
        IX_LOG_ERROR("RenderGraph", "CreateTexture rejected invalid descriptor.");
        return {};
    }

    const u32 idx = m_textureCount++;
    TextureResourceNode& node = m_textures[idx];
    node = {};
    node.name          = (name != nullptr) ? name : "TransientTexture";
    node.desc          = desc;
    node.desc.debugName = node.name;
    node.initialLayout = RhiTextureLayout::Undefined;
    node.finalLayout   = RhiTextureLayout::Undefined;
    node.imported      = false;
    node.isSwapchain   = false;
    return RgTextureHandle{idx, m_generation};
}

RgBufferHandle RenderGraph::CreateBuffer(const char* name, const RhiBufferDesc& desc) noexcept {
    if (m_bufferCount >= kRgMaxResources) {
        IX_LOG_ERROR("RenderGraph", "CreateBuffer exceeded kRgMaxResources (%u).", kRgMaxResources);
        return {};
    }
    if (desc.sizeBytes == 0U) {
        IX_LOG_ERROR("RenderGraph", "CreateBuffer rejected zero-sized buffer.");
        return {};
    }

    const u32 idx = m_bufferCount++;
    BufferResourceNode& node = m_buffers[idx];
    node = {};
    node.name           = (name != nullptr) ? name : "TransientBuffer";
    node.desc           = desc;
    node.desc.debugName = node.name;
    node.imported       = false;
    return RgBufferHandle{idx, m_generation};
}

RgTextureHandle RenderGraph::ImportTexture(const char* name,
                                           RhiTextureHandle physicalHandle,
                                           const RhiTextureDesc& desc,
                                           RhiTextureLayout initialLayout,
                                           RhiTextureLayout finalLayout) noexcept {
    if (m_textureCount >= kRgMaxResources || !physicalHandle.IsValid()) {
        IX_LOG_ERROR("RenderGraph", "ImportTexture rejected invalid handle or resource limit.");
        return {};
    }
    if (desc.width == 0U || desc.height == 0U || desc.format == RhiFormat::Unknown) {
        IX_LOG_ERROR("RenderGraph", "ImportTexture rejected invalid texture descriptor.");
        return {};
    }

    const u32 idx = m_textureCount++;
    TextureResourceNode& node = m_textures[idx];
    node = {};
    node.name           = (name != nullptr) ? name : "ImportedTexture";
    node.desc           = desc;
    node.physicalHandle = physicalHandle;
    node.initialLayout  = initialLayout;
    node.finalLayout    = finalLayout;
    node.imported       = true;
    node.isSwapchain    = false;
    return RgTextureHandle{idx, m_generation};
}

RgTextureHandle RenderGraph::ImportSwapchain(const char* name,
                                             IRhiSwapchain* swapchain,
                                             u32 imageIndex) noexcept {
    if (m_textureCount >= kRgMaxResources || swapchain == nullptr) {
        IX_LOG_ERROR("RenderGraph", "ImportSwapchain rejected null swapchain or resource limit.");
        return {};
    }

    const u32 idx = m_textureCount++;
    TextureResourceNode& node = m_textures[idx];
    node = {};
    node.name                = (name != nullptr) ? name : "Swapchain";
    node.desc.width          = swapchain->GetWidth();
    node.desc.height         = swapchain->GetHeight();
    node.desc.mipLevels      = 1U;
    node.desc.arrayLayers    = 1U;
    node.desc.format         = swapchain->GetFormat();
    node.desc.usage          = RhiTextureUsage::ColorAttachment;
    node.swapchain           = swapchain;
    node.swapchainImageIndex = imageIndex;
    node.initialLayout       = RhiTextureLayout::Undefined;
    node.finalLayout         = RhiTextureLayout::PresentSrc;
    node.imported            = true;
    node.isSwapchain         = true;
    return RgTextureHandle{idx, m_generation};
}

RgBufferHandle RenderGraph::ImportBuffer(const char* name,
                                         RhiBufferHandle physicalHandle,
                                         const RhiBufferDesc& desc,
                                         RhiPipelineStageFlags initialStage,
                                         RhiAccessFlags initialAccess) noexcept {
    if (m_bufferCount >= kRgMaxResources || !physicalHandle.IsValid() || desc.sizeBytes == 0U) {
        IX_LOG_ERROR("RenderGraph", "ImportBuffer rejected invalid handle/descriptor or resource limit.");
        return {};
    }

    const u32 idx = m_bufferCount++;
    BufferResourceNode& node = m_buffers[idx];
    node = {};
    node.name           = (name != nullptr) ? name : "ImportedBuffer";
    node.desc           = desc;
    node.physicalHandle = physicalHandle;
    node.initialStage   = initialStage;
    node.initialAccess  = initialAccess;
    node.imported       = true;
    return RgBufferHandle{idx, m_generation};
}

bool RenderGraph::BeginPassRegistration(const char* name, RgPassType type, u32& outPassIndex) noexcept {
    if (m_passCount >= kRgMaxPasses) {
        IX_LOG_ERROR("RenderGraph", "AddPass exceeded kRgMaxPasses (%u).", kRgMaxPasses);
        return false;
    }
    const u32 idx = m_passCount++;
    PassNode& node = m_passes[idx];
    node = {};
    node.name = (name != nullptr) ? name : "UnnamedPass";
    node.type = type;
    outPassIndex = idx;
    return true;
}

void RenderGraph::CancelPassRegistration(u32 passIndex) noexcept {
    if (passIndex + 1U == m_passCount) {
        m_passes[passIndex] = {};
        --m_passCount;
    }
}

void RenderGraph::CommitPassRegistration(u32 passIndex,
                                         const void* passData,
                                         void* executeFn,
                                         ExecuteThunkFn thunk) noexcept {
    PassNode& node = m_passes[passIndex];
    node.passData     = passData;
    node.executeFn    = executeFn;
    node.executeThunk = thunk;
    m_compiled        = false;
}

bool RenderGraph::ValidateTextureHandle(RgTextureHandle handle) const noexcept {
    return handle.IsValid() && handle.generation == m_generation && handle.index < m_textureCount;
}

bool RenderGraph::ValidateBufferHandle(RgBufferHandle handle) const noexcept {
    return handle.IsValid() && handle.generation == m_generation && handle.index < m_bufferCount;
}

RhiTextureHandle RenderGraph::ResolveTexture(RgTextureHandle handle) const noexcept {
    if (!ValidateTextureHandle(handle)) {
        return {};
    }
    return m_textures[handle.index].physicalHandle;
}

RhiBufferHandle RenderGraph::ResolveBuffer(RgBufferHandle handle) const noexcept {
    if (!ValidateBufferHandle(handle)) {
        return {};
    }
    return m_buffers[handle.index].physicalHandle;
}

const RhiTextureDesc* RenderGraph::ResolveTextureDesc(RgTextureHandle handle) const noexcept {
    if (!ValidateTextureHandle(handle)) {
        return nullptr;
    }
    return &m_textures[handle.index].desc;
}

const RhiBufferDesc* RenderGraph::ResolveBufferDesc(RgBufferHandle handle) const noexcept {
    if (!ValidateBufferHandle(handle)) {
        return nullptr;
    }
    return &m_buffers[handle.index].desc;
}

bool RenderGraph::Compile() noexcept {
    m_compiled                    = false;
    m_executedPassCount           = 0U;
    m_epilogueTextureBarriers     = nullptr;
    m_epilogueTextureBarrierCount = 0U;
    m_stats                       = {};
    m_compiledPassCount           = 0U;

    const u32 passCount = m_passCount;
    m_stats.totalPasses = passCount;

    if (passCount == 0U) {
        m_stats.arenaUsedBytes = m_arena.GetUsedBytes();
        m_compiled = true;
        return true;
    }

    // ------------------------------------------------------------------------
    // 1. Build DAG adjacency matrix (RAW / WAW / WAR) in m_arena.
    // ------------------------------------------------------------------------
    u8* adj = static_cast<u8*>(m_arena.Allocate(static_cast<usize>(passCount) * passCount, alignof(u8)));
    u32* indegree = static_cast<u32*>(m_arena.Allocate(sizeof(u32) * passCount, alignof(u32)));
    u32* topoOrder = static_cast<u32*>(m_arena.Allocate(sizeof(u32) * passCount, alignof(u32)));
    u8* visited = static_cast<u8*>(m_arena.Allocate(passCount, alignof(u8)));
    if (adj == nullptr || indegree == nullptr || topoOrder == nullptr || visited == nullptr) {
        IX_LOG_ERROR("RenderGraph", "RenderGraph arena exhausted during Compile().");
        return false;
    }

    std::memset(adj, 0, static_cast<usize>(passCount) * passCount);
    std::memset(indegree, 0, sizeof(u32) * passCount);
    std::memset(visited, 0, passCount);

    auto addEdge = [&](u32 src, u32 dst) noexcept {
        if (src == dst || src >= passCount || dst >= passCount) {
            return;
        }
        u8& cell = adj[src * passCount + dst];
        if (cell == 0U) {
            cell = 1U;
            ++indegree[dst];
        }
    };

    // Helper: process one resource's accesses across passes 0..passCount-1.
    // Resources without initial contents (transient resources and imported textures with
    // initialLayout == Undefined) cannot satisfy a read before their first writer, so any
    // reader registered before firstWriter gets a RAW edge firstWriter -> reader.
    auto buildResourceEdges = [&](bool isTexture, u32 resIdx, bool hasInitialData) noexcept {
        u32 firstWriter = kInvalidPassIndex;
        std::array<u32, kRgMaxPasses> preReaders{};
        u32 preReaderCount = 0U;

        // First scan: detect firstWriter and pre-readers (if !hasInitialData).
        for (u32 p = 0U; p < passCount; ++p) {
            const PassNode& pass = m_passes[p];
            bool reads  = false;
            bool writes = false;
            if (isTexture) {
                for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
                    if (pass.textureAccesses[a].resourceIndex == resIdx) {
                        if (pass.textureAccesses[a].isWrite) {
                            writes = true;
                        } else {
                            reads = true;
                        }
                    }
                }
            } else {
                for (u32 a = 0U; a < pass.bufferAccessCount; ++a) {
                    if (pass.bufferAccesses[a].resourceIndex == resIdx) {
                        if (pass.bufferAccesses[a].isWrite) {
                            writes = true;
                        } else {
                            reads = true;
                        }
                    }
                }
            }

            if (writes && firstWriter == kInvalidPassIndex) {
                firstWriter = p;
            } else if (reads && !writes && firstWriter == kInvalidPassIndex && !hasInitialData) {
                preReaders[preReaderCount++] = p;
            }
        }

        u32 lastWriter = kInvalidPassIndex;
        std::array<u32, kRgMaxPasses> readersSinceWrite{};
        u32 readerCount = 0U;

        for (u32 p = 0U; p < passCount; ++p) {
            const PassNode& pass = m_passes[p];
            bool reads  = false;
            bool writes = false;
            if (isTexture) {
                for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
                    if (pass.textureAccesses[a].resourceIndex == resIdx) {
                        if (pass.textureAccesses[a].isWrite) {
                            writes = true;
                        } else {
                            reads = true;
                        }
                    }
                }
            } else {
                for (u32 a = 0U; a < pass.bufferAccessCount; ++a) {
                    if (pass.bufferAccesses[a].resourceIndex == resIdx) {
                        if (pass.bufferAccesses[a].isWrite) {
                            writes = true;
                        } else {
                            reads = true;
                        }
                    }
                }
            }

            if (!reads && !writes) {
                continue;
            }

            if (!hasInitialData && firstWriter != kInvalidPassIndex && p < firstWriter) {
                // Handled when we reach firstWriter so pre-readers depend on firstWriter (RAW).
                continue;
            }

            if (writes) {
                if (lastWriter != kInvalidPassIndex) {
                    addEdge(lastWriter, p); // WAW
                }
                for (u32 r = 0U; r < readerCount; ++r) {
                    addEdge(readersSinceWrite[r], p); // WAR
                }
                lastWriter  = p;
                readerCount = 0U;

                if (p == firstWriter && preReaderCount > 0U) {
                    for (u32 r = 0U; r < preReaderCount; ++r) {
                        const u32 preReader = preReaders[r];
                        addEdge(firstWriter, preReader); // RAW for reverse-registered readers
                        readersSinceWrite[readerCount++] = preReader;
                    }
                }
            } else {
                // Read-only access.
                if (lastWriter != kInvalidPassIndex) {
                    addEdge(lastWriter, p); // RAW
                }
                readersSinceWrite[readerCount++] = p;
            }
        }
    };

    for (u32 t = 0U; t < m_textureCount; ++t) {
        const TextureResourceNode& res = m_textures[t];
        const bool hasInitialData = res.imported && !res.isSwapchain &&
                                    res.initialLayout != RhiTextureLayout::Undefined;
        buildResourceEdges(true, t, hasInitialData);
    }
    for (u32 b = 0U; b < m_bufferCount; ++b) {
        const BufferResourceNode& res = m_buffers[b];
        const bool hasInitialData = res.imported;
        buildResourceEdges(false, b, hasInitialData);
    }

    // ------------------------------------------------------------------------
    // 2. Deterministic Kahn's Topological Sort + Cycle Detection.
    // ------------------------------------------------------------------------
    u32 sortedCount = 0U;
    for (u32 iter = 0U; iter < passCount; ++iter) {
        u32 nextPass = kInvalidPassIndex;
        for (u32 p = 0U; p < passCount; ++p) {
            if (visited[p] == 0U && indegree[p] == 0U) {
                nextPass = p;
                break;
            }
        }
        if (nextPass == kInvalidPassIndex) {
            break;
        }
        visited[nextPass]        = 1U;
        topoOrder[sortedCount++] = nextPass;
        for (u32 dst = 0U; dst < passCount; ++dst) {
            if (adj[nextPass * passCount + dst] != 0U && indegree[dst] > 0U) {
                --indegree[dst];
            }
        }
    }

    if (sortedCount < passCount) {
        IX_LOG_ERROR("RenderGraph",
                     "Cycle detected in RenderGraph (%u/%u passes sorted). Compilation failed.",
                     sortedCount, passCount);
        return false;
    }

    // ------------------------------------------------------------------------
    // 3. Dead-Pass Culling (backward reachability from side-effects & imported writes).
    // ------------------------------------------------------------------------
    std::array<u32, kRgMaxPasses> liveQueue{};
    u32 queueHead = 0U;
    u32 queueTail = 0U;

    for (u32 p = 0U; p < passCount; ++p) {
        PassNode& pass = m_passes[p];
        pass.alive = false;

        bool isRoot = pass.sideEffect;
        if (!isRoot) {
            for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
                if (pass.textureAccesses[a].isWrite &&
                    m_textures[pass.textureAccesses[a].resourceIndex].imported) {
                    isRoot = true;
                    break;
                }
            }
        }
        if (!isRoot) {
            for (u32 a = 0U; a < pass.bufferAccessCount; ++a) {
                if (pass.bufferAccesses[a].isWrite &&
                    m_buffers[pass.bufferAccesses[a].resourceIndex].imported) {
                    isRoot = true;
                    break;
                }
            }
        }

        if (isRoot) {
            pass.alive = true;
            liveQueue[queueTail++] = p;
        }
    }

    while (queueHead < queueTail) {
        const u32 dst = liveQueue[queueHead++];
        for (u32 src = 0U; src < passCount; ++src) {
            if (adj[src * passCount + dst] != 0U && !m_passes[src].alive) {
                m_passes[src].alive = true;
                liveQueue[queueTail++] = src;
            }
        }
    }

    // Collect live passes in topological execution order.
    m_executedPassCount = 0U;
    for (u32 i = 0U; i < passCount; ++i) {
        const u32 p = topoOrder[i];
        if (m_passes[p].alive) {
            m_passes[p].execOrder = m_executedPassCount;
            m_executionOrder[m_executedPassCount++] = p;
        } else {
            m_passes[p].execOrder = kInvalidPassIndex;
        }
    }

    m_stats.executedPasses = m_executedPassCount;
    m_stats.culledPasses   = passCount - m_executedPassCount;

    // ------------------------------------------------------------------------
    // 4. Fuse usage flags, compute lifetimes [firstPass, lastPass], acquire physical handles.
    // ------------------------------------------------------------------------
    for (u32 t = 0U; t < m_textureCount; ++t) {
        TextureResourceNode& res = m_textures[t];
        res.firstExecPass  = kRgMaxPasses;
        res.lastExecPass   = 0U;
        res.usedByLivePass = false;
        if (!res.imported) {
            res.physicalHandle = {};
        }
    }
    for (u32 b = 0U; b < m_bufferCount; ++b) {
        BufferResourceNode& res = m_buffers[b];
        res.firstExecPass  = kRgMaxPasses;
        res.lastExecPass   = 0U;
        res.usedByLivePass = false;
        if (!res.imported) {
            res.physicalHandle = {};
        }
    }

    for (u32 execIdx = 0U; execIdx < m_executedPassCount; ++execIdx) {
        const PassNode& pass = m_passes[m_executionOrder[execIdx]];
        for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
            const TextureAccess& acc = pass.textureAccesses[a];
            TextureResourceNode& res = m_textures[acc.resourceIndex];
            res.usedByLivePass = true;
            res.firstExecPass  = std::min(res.firstExecPass, execIdx);
            res.lastExecPass   = std::max(res.lastExecPass, execIdx);
            if (!res.imported) {
                res.desc.usage = res.desc.usage | RequiredRhiTextureUsage(acc.usage);
            }
        }
        for (u32 a = 0U; a < pass.bufferAccessCount; ++a) {
            const BufferAccess& acc = pass.bufferAccesses[a];
            BufferResourceNode& res = m_buffers[acc.resourceIndex];
            res.usedByLivePass = true;
            res.firstExecPass  = std::min(res.firstExecPass, execIdx);
            res.lastExecPass   = std::max(res.lastExecPass, execIdx);
            if (!res.imported) {
                res.desc.usage = res.desc.usage | RequiredRhiBufferUsage(acc.usage);
            }
        }
    }

    for (u32 t = 0U; t < m_textureCount; ++t) {
        TextureResourceNode& res = m_textures[t];
        if (!res.imported && res.usedByLivePass) {
            bool aliased = false;
            res.physicalHandle = m_pool.AcquireTexture(res.desc, res.firstExecPass, res.lastExecPass, &aliased);
            if (!res.physicalHandle.IsValid()) {
                IX_LOG_ERROR("RenderGraph", "Failed to acquire transient texture '%s'.",
                             res.name ? res.name : "<unnamed>");
                return false;
            }
            if (aliased) {
                ++m_stats.transientTexturesAliased;
            } else {
                ++m_stats.transientTexturesAllocated;
            }
        }
    }

    for (u32 b = 0U; b < m_bufferCount; ++b) {
        BufferResourceNode& res = m_buffers[b];
        if (!res.imported && res.usedByLivePass) {
            bool aliased = false;
            res.physicalHandle = m_pool.AcquireBuffer(res.desc, res.firstExecPass, res.lastExecPass, &aliased);
            if (!res.physicalHandle.IsValid()) {
                IX_LOG_ERROR("RenderGraph", "Failed to acquire transient buffer '%s'.",
                             res.name ? res.name : "<unnamed>");
                return false;
            }
            if (aliased) {
                ++m_stats.transientBuffersAliased;
            } else {
                ++m_stats.transientBuffersAllocated;
            }
        }
    }

    // ------------------------------------------------------------------------
    // 5. TBDR LoadOp / StoreOp Inference for live Graphics passes.
    // ------------------------------------------------------------------------
    for (u32 execIdx = 0U; execIdx < m_executedPassCount; ++execIdx) {
        PassNode& pass = m_passes[m_executionOrder[execIdx]];
        if (pass.type != RgPassType::Graphics) {
            continue;
        }
        for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
            TextureAccess& acc = pass.textureAccesses[a];
            if (acc.usage != RgTextureUsage::ColorAttachment &&
                acc.usage != RgTextureUsage::DepthAttachment &&
                acc.usage != RgTextureUsage::DepthReadOnly) {
                continue;
            }

            const TextureResourceNode& res = m_textures[acc.resourceIndex];

            // LoadOp inference: first use of a transient resource cannot meaningfully Load.
            if (!res.imported && execIdx == res.firstExecPass && acc.requestedLoadOp == RhiLoadOp::Load) {
                acc.resolvedLoadOp = RhiLoadOp::DontCare;
            } else {
                acc.resolvedLoadOp = acc.requestedLoadOp;
            }

            // StoreOp inference: transient resource ending its lifetime in this pass -> DontCare (TBDR).
            if (acc.usage == RgTextureUsage::DepthReadOnly) {
                acc.resolvedStoreOp = (!res.imported && execIdx == res.lastExecPass)
                                          ? RhiStoreOp::DontCare
                                          : RhiStoreOp::Store;
            } else if (!res.imported && execIdx == res.lastExecPass) {
                acc.resolvedStoreOp = RhiStoreOp::DontCare;
            } else {
                acc.resolvedStoreOp = RhiStoreOp::Store;
            }
        }
    }

    // ------------------------------------------------------------------------
    // 6. Automatic Barrier Synthesis tracked per PHYSICAL resource (aliasing-safe + per-layer).
    // ------------------------------------------------------------------------
    static constexpr u32 kMaxTrackedLayers = 8U;

    struct PhysicalTextureState {
        RhiTextureHandle                                handle{};
        u32                                             layerCount      = 1U;
        std::array<RhiTextureLayout, kMaxTrackedLayers> layerLayouts{};
        RhiPipelineStageFlags                           lastStage       = RhiPipelineStageFlags::TopOfPipe;
        RhiAccessFlags                                  lastWriteAccess = RhiAccessFlags::None;
        RhiPipelineStageFlags                           readStages      = RhiPipelineStageFlags::None;
        bool                                            hasPendingWrite = false;
        bool                                            hasReads        = false;
    };

    struct PhysicalBufferState {
        RhiBufferHandle       handle{};
        RhiPipelineStageFlags lastStage       = RhiPipelineStageFlags::None;
        RhiAccessFlags        lastWriteAccess = RhiAccessFlags::None;
        RhiPipelineStageFlags readStages      = RhiPipelineStageFlags::None;
        bool                  hasPendingWrite = false;
        bool                  hasReads        = false;
    };

    std::array<PhysicalTextureState, kRgMaxResources> physTexStates{};
    u32 physTexStateCount = 0U;
    std::array<PhysicalBufferState, kRgMaxResources> physBufStates{};
    u32 physBufStateCount = 0U;

    auto getOrInitPhysTexture = [&](const TextureResourceNode& res) noexcept -> PhysicalTextureState& {
        for (u32 i = 0U; i < physTexStateCount; ++i) {
            if (physTexStates[i].handle == res.physicalHandle) {
                return physTexStates[i];
            }
        }
        PhysicalTextureState& st = physTexStates[physTexStateCount++];
        st = {};
        st.handle     = res.physicalHandle;
        st.layerCount = std::max(1U, std::min(res.desc.arrayLayers, kMaxTrackedLayers));
        const RhiTextureLayout initLayout = res.imported ? res.initialLayout : RhiTextureLayout::Undefined;
        st.layerLayouts.fill(initLayout);
        st.lastStage = InitialStageForLayout(initLayout);
        return st;
    };

    auto getOrInitPhysBuffer = [&](const BufferResourceNode& res) noexcept -> PhysicalBufferState& {
        for (u32 i = 0U; i < physBufStateCount; ++i) {
            if (physBufStates[i].handle == res.physicalHandle) {
                return physBufStates[i];
            }
        }
        PhysicalBufferState& st = physBufStates[physBufStateCount++];
        st = {};
        st.handle = res.physicalHandle;
        if (res.imported && res.initialStage != RhiPipelineStageFlags::None) {
            st.lastStage       = res.initialStage;
            st.lastWriteAccess = WriteOnlyAccessBits(res.initialAccess);
            st.hasPendingWrite = (st.lastWriteAccess != RhiAccessFlags::None);
            if (!st.hasPendingWrite && res.initialAccess != RhiAccessFlags::None) {
                st.readStages = res.initialStage;
                st.hasReads   = true;
            }
        }
        return st;
    };

    for (u32 execIdx = 0U; execIdx < m_executedPassCount; ++execIdx) {
        PassNode& pass = m_passes[m_executionOrder[execIdx]];

        std::array<RhiTextureBarrier, kMaxAccessesPerPass> tempTexBarriers{};
        u32 tempTexCount = 0U;
        std::array<RhiBufferBarrier, kMaxAccessesPerPass> tempBufBarriers{};
        u32 tempBufCount = 0U;

        // Texture barriers before this pass.
        for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
            const TextureAccess& acc = pass.textureAccesses[a];
            const TextureResourceNode& res = m_textures[acc.resourceIndex];
            if (res.isSwapchain || !res.physicalHandle.IsValid()) {
                continue;
            }

            PhysicalTextureState& st = getOrInitPhysTexture(res);
            const TextureStateSpec target = MapTextureUsage(acc.usage, res.desc.format);

            const u32 startLayer = std::min(acc.subresource.baseArrayLayer, st.layerCount - 1U);
            const u32 reqLayers  = (acc.subresource.arrayLayerCount == kAllSubresources)
                                       ? (st.layerCount - startLayer)
                                       : std::max(1U, acc.subresource.arrayLayerCount);
            const u32 endLayer   = std::min(startLayer + reqLayers, st.layerCount);

            const RhiTextureLayout firstLayout = st.layerLayouts[startLayer];
            bool allUniform = true;
            for (u32 layer = startLayer + 1U; layer < endLayer; ++layer) {
                if (st.layerLayouts[layer] != firstLayout) {
                    allUniform = false;
                    break;
                }
            }

            const bool needsRawOrWaw = st.hasPendingWrite;
            const bool needsWar      = target.writes && st.hasReads;

            auto emitTextureBarrier = [&](RhiTextureLayout oldLayout,
                                          const RhiTextureSubresourceRange& sub) noexcept {
                RhiTextureBarrier barrier{};
                barrier.texture     = res.physicalHandle;
                barrier.oldLayout   = oldLayout;
                barrier.newLayout   = target.layout;
                barrier.dstStage    = target.stage;
                barrier.dstAccess   = target.access;
                barrier.subresource = sub;

                if (oldLayout == RhiTextureLayout::Undefined) {
                    barrier.srcStage  = RhiPipelineStageFlags::TopOfPipe;
                    barrier.srcAccess = RhiAccessFlags::None;
                } else if (st.hasPendingWrite) {
                    barrier.srcStage  = (st.lastStage != RhiPipelineStageFlags::None)
                                            ? st.lastStage
                                            : RhiPipelineStageFlags::AllCommands;
                    barrier.srcAccess = st.lastWriteAccess;
                } else if (st.hasReads) {
                    barrier.srcStage  = (st.readStages != RhiPipelineStageFlags::None)
                                            ? st.readStages
                                            : st.lastStage;
                    barrier.srcAccess = RhiAccessFlags::None;
                } else {
                    barrier.srcStage  = (st.lastStage != RhiPipelineStageFlags::None)
                                            ? st.lastStage
                                            : RhiPipelineStageFlags::TopOfPipe;
                    barrier.srcAccess = RhiAccessFlags::None;
                }

                if (tempTexCount < kMaxAccessesPerPass) {
                    tempTexBarriers[tempTexCount++] = barrier;
                }
            };

            if (allUniform) {
                const bool layoutChanged = (firstLayout != target.layout);
                if (layoutChanged || needsRawOrWaw || needsWar) {
                    emitTextureBarrier(firstLayout, acc.subresource);
                }
            } else {
                for (u32 layer = startLayer; layer < endLayer; ++layer) {
                    const RhiTextureLayout curLayout = st.layerLayouts[layer];
                    if (curLayout != target.layout || needsRawOrWaw || needsWar) {
                        RhiTextureSubresourceRange layerSub = acc.subresource;
                        layerSub.baseArrayLayer  = layer;
                        layerSub.arrayLayerCount = 1U;
                        emitTextureBarrier(curLayout, layerSub);
                    }
                }
            }

            // Advance physical texture state after this pass completes.
            for (u32 layer = startLayer; layer < endLayer; ++layer) {
                st.layerLayouts[layer] = target.layout;
            }
            if (target.writes) {
                st.lastStage       = target.stage;
                st.lastWriteAccess = WriteOnlyAccessBits(target.access);
                st.hasPendingWrite = true;
                st.readStages      = RhiPipelineStageFlags::None;
                st.hasReads        = false;
            } else {
                st.lastStage       = target.stage;
                st.lastWriteAccess = RhiAccessFlags::None;
                st.hasPendingWrite = false;
                st.readStages      = st.readStages | target.stage;
                st.hasReads        = true;
            }
        }

        // Buffer barriers before this pass.
        for (u32 a = 0U; a < pass.bufferAccessCount; ++a) {
            const BufferAccess& acc = pass.bufferAccesses[a];
            const BufferResourceNode& res = m_buffers[acc.resourceIndex];
            if (!res.physicalHandle.IsValid()) {
                continue;
            }

            PhysicalBufferState& st = getOrInitPhysBuffer(res);
            const BufferStateSpec target = MapBufferUsage(acc.usage, m_device.GetGpuCapabilities().supportsMeshShaders);

            const bool needsRawOrWaw = st.hasPendingWrite;
            const bool needsWar      = target.writes && st.hasReads;

            if (needsRawOrWaw || needsWar) {
                RhiBufferBarrier barrier{};
                barrier.buffer   = res.physicalHandle;
                barrier.offset   = 0U;
                barrier.size     = 0U; // whole buffer
                barrier.dstStage = target.stage;
                barrier.dstAccess = target.access;

                if (st.hasPendingWrite) {
                    barrier.srcStage  = (st.lastStage != RhiPipelineStageFlags::None)
                                            ? st.lastStage
                                            : RhiPipelineStageFlags::AllCommands;
                    barrier.srcAccess = st.lastWriteAccess;
                } else {
                    barrier.srcStage  = (st.readStages != RhiPipelineStageFlags::None)
                                            ? st.readStages
                                            : RhiPipelineStageFlags::TopOfPipe;
                    barrier.srcAccess = RhiAccessFlags::None;
                }

                if (tempBufCount < kMaxAccessesPerPass) {
                    tempBufBarriers[tempBufCount++] = barrier;
                }
            }

            // Advance physical buffer state after this pass completes.
            if (target.writes) {
                st.lastStage       = target.stage;
                st.lastWriteAccess = WriteOnlyAccessBits(target.access);
                st.hasPendingWrite = true;
                st.readStages      = RhiPipelineStageFlags::None;
                st.hasReads        = false;
            } else {
                if (needsRawOrWaw) {
                    st.lastWriteAccess = RhiAccessFlags::None;
                    st.hasPendingWrite = false;
                }
                st.lastStage  = target.stage;
                st.readStages = st.readStages | target.stage;
                st.hasReads   = true;
            }
        }

        if (tempTexCount > 0U) {
            auto* dst = static_cast<RhiTextureBarrier*>(
                m_arena.Allocate(sizeof(RhiTextureBarrier) * tempTexCount, alignof(RhiTextureBarrier)));
            if (dst == nullptr) {
                IX_LOG_ERROR("RenderGraph", "RenderGraph arena exhausted allocating texture barriers.");
                return false;
            }
            std::memcpy(dst, tempTexBarriers.data(), sizeof(RhiTextureBarrier) * tempTexCount);
            pass.textureBarriers     = dst;
            pass.textureBarrierCount = tempTexCount;
            m_stats.textureBarrierCount += tempTexCount;
        }

        if (tempBufCount > 0U) {
            auto* dst = static_cast<RhiBufferBarrier*>(
                m_arena.Allocate(sizeof(RhiBufferBarrier) * tempBufCount, alignof(RhiBufferBarrier)));
            if (dst == nullptr) {
                IX_LOG_ERROR("RenderGraph", "RenderGraph arena exhausted allocating buffer barriers.");
                return false;
            }
            std::memcpy(dst, tempBufBarriers.data(), sizeof(RhiBufferBarrier) * tempBufCount);
            pass.bufferBarriers     = dst;
            pass.bufferBarrierCount = tempBufCount;
            m_stats.bufferBarrierCount += tempBufCount;
        }
    }

    // Epilogue barriers for imported textures requiring a specific finalLayout.
    std::array<RhiTextureBarrier, kRgMaxResources> tempEpilogue{};
    u32 epilogueCount = 0U;
    for (u32 t = 0U; t < m_textureCount; ++t) {
        const TextureResourceNode& res = m_textures[t];
        if (!res.imported || res.isSwapchain || !res.physicalHandle.IsValid() ||
            res.finalLayout == RhiTextureLayout::Undefined) {
            continue;
        }
        if (!res.usedByLivePass && res.initialLayout == res.finalLayout) {
            continue;
        }

        PhysicalTextureState& st = getOrInitPhysTexture(res);
        const RhiTextureLayout firstLayout = st.layerLayouts[0];
        bool allUniform = true;
        for (u32 layer = 1U; layer < st.layerCount; ++layer) {
            if (st.layerLayouts[layer] != firstLayout) {
                allUniform = false;
                break;
            }
        }

        RhiPipelineStageFlags dstStage = RhiPipelineStageFlags::BottomOfPipe;
        RhiAccessFlags        dstAccess = RhiAccessFlags::None;
        MapFinalLayoutTarget(res.finalLayout, dstStage, dstAccess);

        if (allUniform) {
            if (firstLayout != res.finalLayout || st.hasPendingWrite) {
                RhiTextureBarrier barrier{};
                barrier.texture     = res.physicalHandle;
                barrier.oldLayout   = firstLayout;
                barrier.newLayout   = res.finalLayout;
                barrier.srcStage    = (firstLayout != RhiTextureLayout::Undefined && st.lastStage != RhiPipelineStageFlags::None)
                                          ? st.lastStage
                                          : RhiPipelineStageFlags::TopOfPipe;
                barrier.srcAccess   = (firstLayout != RhiTextureLayout::Undefined && st.hasPendingWrite)
                                          ? st.lastWriteAccess
                                          : RhiAccessFlags::None;
                barrier.dstStage    = dstStage;
                barrier.dstAccess   = dstAccess;
                barrier.subresource = RhiTextureSubresourceRange{0U, kAllSubresources, 0U, kAllSubresources};

                if (epilogueCount < kRgMaxResources) {
                    tempEpilogue[epilogueCount++] = barrier;
                }
                st.layerLayouts.fill(res.finalLayout);
                st.lastStage       = dstStage;
                st.lastWriteAccess = RhiAccessFlags::None;
                st.hasPendingWrite = false;
            }
        } else {
            for (u32 layer = 0U; layer < st.layerCount; ++layer) {
                const RhiTextureLayout curLayout = st.layerLayouts[layer];
                if (curLayout != res.finalLayout || st.hasPendingWrite) {
                    RhiTextureBarrier barrier{};
                    barrier.texture     = res.physicalHandle;
                    barrier.oldLayout   = curLayout;
                    barrier.newLayout   = res.finalLayout;
                    barrier.srcStage    = (curLayout != RhiTextureLayout::Undefined && st.lastStage != RhiPipelineStageFlags::None)
                                              ? st.lastStage
                                              : RhiPipelineStageFlags::TopOfPipe;
                    barrier.srcAccess   = (curLayout != RhiTextureLayout::Undefined && st.hasPendingWrite)
                                              ? st.lastWriteAccess
                                              : RhiAccessFlags::None;
                    barrier.dstStage    = dstStage;
                    barrier.dstAccess   = dstAccess;
                    barrier.subresource = RhiTextureSubresourceRange{0U, kAllSubresources, layer, 1U};

                    if (epilogueCount < kRgMaxResources) {
                        tempEpilogue[epilogueCount++] = barrier;
                    }
                    st.layerLayouts[layer] = res.finalLayout;
                }
            }
            st.lastStage       = dstStage;
            st.lastWriteAccess = RhiAccessFlags::None;
            st.hasPendingWrite = false;
        }
    }

    if (epilogueCount > 0U) {
        auto* dst = static_cast<RhiTextureBarrier*>(
            m_arena.Allocate(sizeof(RhiTextureBarrier) * epilogueCount, alignof(RhiTextureBarrier)));
        if (dst == nullptr) {
            IX_LOG_ERROR("RenderGraph", "RenderGraph arena exhausted allocating epilogue barriers.");
            return false;
        }
        std::memcpy(dst, tempEpilogue.data(), sizeof(RhiTextureBarrier) * epilogueCount);
        m_epilogueTextureBarriers     = dst;
        m_epilogueTextureBarrierCount = epilogueCount;
        m_stats.textureBarrierCount  += epilogueCount;
    }

    // ------------------------------------------------------------------------
    // 7. Populate read-only diagnostics (RgCompiledPassInfo).
    // ------------------------------------------------------------------------
    m_compiledPassCount = passCount;
    for (u32 p = 0U; p < passCount; ++p) {
        const PassNode& pass = m_passes[p];
        RgCompiledPassInfo& info = m_compiledPasses[p];
        info = {};
        info.name                  = pass.name;
        info.type                  = pass.type;
        info.executionOrder        = pass.alive ? pass.execOrder : 0U;
        info.culled                = !pass.alive;
        info.bufferBarriersBefore  = pass.bufferBarrierCount;
        info.textureBarriersBefore = pass.textureBarrierCount;
        info.usesSwapchain         = pass.usesSwapchain;

        u32 colorIdx = 0U;
        for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
            const TextureAccess& acc = pass.textureAccesses[a];
            if (acc.usage == RgTextureUsage::ColorAttachment && colorIdx < kMaxColorAttachments) {
                info.colorLoadOps[colorIdx]  = acc.resolvedLoadOp;
                info.colorStoreOps[colorIdx] = acc.resolvedStoreOp;
                ++colorIdx;
            } else if (acc.usage == RgTextureUsage::DepthAttachment ||
                       acc.usage == RgTextureUsage::DepthReadOnly) {
                info.hasDepthAttachment = true;
                info.depthLoadOp        = acc.resolvedLoadOp;
                info.depthStoreOp       = acc.resolvedStoreOp;
            }
        }
        info.colorAttachmentCount = colorIdx;
    }

    m_stats.arenaUsedBytes = m_arena.GetUsedBytes();
    m_compiled             = true;
    return true;
}

bool RenderGraph::Execute(IRhiCommandList& cmd, u32 frameIndex) noexcept {
    if (!m_compiled) {
        IX_LOG_ERROR("RenderGraph", "Execute() called before a successful Compile().");
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;
    const bool recordTimestamps =
        m_timestampsEnabled &&
        m_device.GetGpuCapabilities().supportsTimestampQueries &&
        m_executedPassCount > 0U;

    RhiQueryPoolHandle activePool{};
    if (recordTimestamps) {
        if (!m_timestampPools[slot].IsValid()) {
            m_timestampPools[slot] = m_device.CreateTimestampQueryPool(RhiQueryPoolDesc{
                kRgMaxPasses * 2U,
                "RenderGraphTimestampPool"
            });
        }
        activePool = m_timestampPools[slot];
        if (activePool.IsValid()) {
            cmd.ResetQueryPool(activePool, 0U, m_executedPassCount * 2U);
            m_recordedTimings[slot].passCount = m_executedPassCount;
        } else {
            m_recordedTimings[slot].passCount = 0U;
        }
    } else {
        m_recordedTimings[slot].passCount = 0U;
    }

    RgPassContext ctx(*this, m_device, cmd);

    for (u32 execIdx = 0U; execIdx < m_executedPassCount; ++execIdx) {
        const PassNode& pass = m_passes[m_executionOrder[execIdx]];
        const char* passName = (pass.name != nullptr && pass.name[0] != '\0') ? pass.name : "RenderGraphPass";

        f32 labelR = 0.20f;
        f32 labelG = 0.65f;
        f32 labelB = 1.00f;
        if (pass.type == RgPassType::Compute) {
            labelR = 0.25f;
            labelG = 0.85f;
            labelB = 0.45f;
        } else if (pass.type == RgPassType::Transfer) {
            labelR = 1.00f;
            labelG = 0.70f;
            labelB = 0.20f;
        }
        cmd.BeginDebugLabel(passName, labelR, labelG, labelB, 1.0f);

        if (pass.bufferBarrierCount > 0U) {
            if (!cmd.BufferBarrier(std::span<const RhiBufferBarrier>(pass.bufferBarriers, pass.bufferBarrierCount))) {
                IX_LOG_ERROR("RenderGraph", "BufferBarrier failed before pass '%s'.", passName);
                cmd.EndDebugLabel();
                return false;
            }
        }
        if (pass.textureBarrierCount > 0U) {
            if (!cmd.TextureBarrier(std::span<const RhiTextureBarrier>(pass.textureBarriers, pass.textureBarrierCount))) {
                IX_LOG_ERROR("RenderGraph", "TextureBarrier failed before pass '%s'.", passName);
                cmd.EndDebugLabel();
                return false;
            }
        }

        if (activePool.IsValid()) {
            m_recordedTimings[slot].passNames[execIdx] = pass.name;
            cmd.WriteTimestamp(activePool, execIdx * 2U, RhiPipelineStageFlags::TopOfPipe);
        }

        const bool hasRenderPassAttachments =
            (pass.type == RgPassType::Graphics) &&
            (pass.usesSwapchain || pass.colorAttachmentCount > 0U || pass.hasDepthAttachment);

        if (hasRenderPassAttachments) {
            RhiRenderPassBeginDesc rpDesc{};
            u32 renderWidth  = 0U;
            u32 renderHeight = 0U;

            if (pass.usesSwapchain) {
                for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
                    const TextureAccess& acc = pass.textureAccesses[a];
                    const TextureResourceNode& res = m_textures[acc.resourceIndex];
                    if (res.isSwapchain) {
                        rpDesc.swapchain           = res.swapchain;
                        rpDesc.swapchainImageIndex = res.swapchainImageIndex;
                        rpDesc.colorLoadOp         = acc.resolvedLoadOp;
                        rpDesc.colorStoreOp        = acc.resolvedStoreOp;
                        rpDesc.clearColor          = acc.clearColor;
                        rpDesc.depth.enableDepth   = (res.swapchain != nullptr) && res.swapchain->HasDepthBuffer();
                        rpDesc.depth.depthLoadOp   = RhiLoadOp::Clear;
                        rpDesc.depth.depthStoreOp  = RhiStoreOp::DontCare;
                        rpDesc.depth.clearDepth    = 1.0f;
                        renderWidth                = (res.swapchain != nullptr) ? res.swapchain->GetWidth() : 0U;
                        renderHeight               = (res.swapchain != nullptr) ? res.swapchain->GetHeight() : 0U;
                        break;
                    }
                }
            } else {
                u32 colorCount = 0U;
                for (u32 a = 0U; a < pass.textureAccessCount; ++a) {
                    const TextureAccess& acc = pass.textureAccesses[a];
                    const TextureResourceNode& res = m_textures[acc.resourceIndex];
                    if (acc.usage == RgTextureUsage::ColorAttachment && colorCount < kMaxColorAttachments) {
                        RhiRenderPassColorAttachment& target = rpDesc.colorAttachments[colorCount++];
                        target.texture    = res.physicalHandle;
                        target.mipLevel   = acc.subresource.baseMipLevel;
                        target.arrayLayer = acc.subresource.baseArrayLayer;
                        target.loadOp     = acc.resolvedLoadOp;
                        target.storeOp    = acc.resolvedStoreOp;
                        target.clearColor = acc.clearColor;
                        if (renderWidth == 0U && renderHeight == 0U) {
                            renderWidth  = MipDimension(res.desc.width, target.mipLevel);
                            renderHeight = MipDimension(res.desc.height, target.mipLevel);
                        }
                    } else if (acc.usage == RgTextureUsage::DepthAttachment ||
                               acc.usage == RgTextureUsage::DepthReadOnly) {
                        rpDesc.depthAttachment.texture    = res.physicalHandle;
                        rpDesc.depthAttachment.mipLevel   = acc.subresource.baseMipLevel;
                        rpDesc.depthAttachment.arrayLayer = acc.subresource.baseArrayLayer;
                        rpDesc.depthAttachment.loadOp     = acc.resolvedLoadOp;
                        rpDesc.depthAttachment.storeOp    = acc.resolvedStoreOp;
                        rpDesc.depthAttachment.clearDepth = acc.clearDepth;
                        // Keep readOnly=false to match VulkanDevice::CreateGraphicsPipeline's compatible
                        // VkRenderPass dependency access mask (VUID-vkCmdDrawIndexed-renderPass-02684).
                        rpDesc.depthAttachment.readOnly   = false;
                        if (renderWidth == 0U && renderHeight == 0U) {
                            renderWidth  = MipDimension(res.desc.width, rpDesc.depthAttachment.mipLevel);
                            renderHeight = MipDimension(res.desc.height, rpDesc.depthAttachment.mipLevel);
                        }
                    }
                }
                rpDesc.colorAttachmentCount = colorCount;
                rpDesc.renderWidth          = renderWidth;
                rpDesc.renderHeight         = renderHeight;
            }

            cmd.BeginRenderPass(rpDesc);
            if (renderWidth > 0U && renderHeight > 0U) {
                cmd.SetViewport(RhiViewport{
                    0.0f, 0.0f,
                    static_cast<f32>(renderWidth),
                    static_cast<f32>(renderHeight),
                    0.0f, 1.0f
                });
                cmd.SetScissor(RhiRect2D{0, 0, renderWidth, renderHeight});
            }
            if (pass.executeThunk != nullptr) {
                pass.executeThunk(pass.passData, pass.executeFn, ctx);
            }
            cmd.EndRenderPass();
        } else {
            if (pass.executeThunk != nullptr) {
                pass.executeThunk(pass.passData, pass.executeFn, ctx);
            }
        }

        if (activePool.IsValid()) {
            cmd.WriteTimestamp(activePool, execIdx * 2U + 1U, RhiPipelineStageFlags::BottomOfPipe);
        }

        cmd.EndDebugLabel();
    }

    if (m_epilogueTextureBarrierCount > 0U) {
        if (!cmd.TextureBarrier(std::span<const RhiTextureBarrier>(
                m_epilogueTextureBarriers, m_epilogueTextureBarrierCount))) {
            IX_LOG_ERROR("RenderGraph", "Epilogue TextureBarrier failed.");
            return false;
        }
    }

    return true;
}

bool RenderGraph::CollectGpuTimings(u32 completedFrameIndex,
                                    std::vector<RgPassTiming>& outTimings) noexcept {
    outTimings.clear();

    if (!m_timestampsEnabled) {
        return false;
    }

    const GpuCapabilities& caps = m_device.GetGpuCapabilities();
    if (!caps.supportsTimestampQueries) {
        return false;
    }

    const u32 slot = completedFrameIndex % kRgMaxFramesInFlight;
    const RhiQueryPoolHandle pool = m_timestampPools[slot];
    const RecordedFrameTimings& rec = m_recordedTimings[slot];

    if (!pool.IsValid() || rec.passCount == 0U || rec.passCount > kRgMaxPasses) {
        return false;
    }

    const u32 queryCount = rec.passCount * 2U;
    std::array<u64, kRgMaxPasses * 2U> rawTimestamps{};
    if (!m_device.ResolveTimestampQueries(pool, 0U, queryCount,
                                          std::span<u64>(rawTimestamps.data(), queryCount))) {
        return false;
    }

    const f64 periodNs = static_cast<f64>(caps.timestampPeriodNs);
    outTimings.reserve(rec.passCount);
    for (u32 i = 0U; i < rec.passCount; ++i) {
        const u64 beginTick = rawTimestamps[i * 2U];
        const u64 endTick   = rawTimestamps[i * 2U + 1U];
        const bool valid    = (endTick >= beginTick) && (periodNs > 0.0);
        const f64 gpuMs     = valid ? (static_cast<f64>(endTick - beginTick) * periodNs * 1e-6) : 0.0;
        outTimings.push_back(RgPassTiming{rec.passNames[i], gpuMs, valid});
    }

    return true;
}

} // namespace ixion
