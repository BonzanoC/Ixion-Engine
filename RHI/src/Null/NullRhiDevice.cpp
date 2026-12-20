#include "NullRhiDevice.h"
#include "ixion/core/Log.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace ixion {
namespace {

bool IsDepthFormat(RhiFormat format) noexcept {
    return format == RhiFormat::D32_FLOAT || format == RhiFormat::D24_UNORM_S8_UINT;
}

bool IsValidPushConstantRange(RhiShaderStageFlags stages, u32 offset, u32 size) noexcept {
    if (stages == RhiShaderStageFlags::None || size == 0U) {
        return false;
    }
    if ((offset % kPushConstantAlignmentBytes) != 0U || (size % kPushConstantAlignmentBytes) != 0U) {
        return false;
    }
    if (offset > kMaxPushConstantSizeBytes || size > (kMaxPushConstantSizeBytes - offset)) {
        return false;
    }
    return true;
}

u32 MaxPossibleMips(u32 width, u32 height) noexcept {
    u32 dim  = (width > height) ? width : height;
    u32 mips = 1U;
    while (dim > 1U) {
        dim >>= 1U;
        ++mips;
    }
    return mips;
}

u32 MipDimension(u32 baseDim, u32 mipLevel) noexcept {
    if (mipLevel >= 32U) {
        return 1U;
    }
    const u32 shifted = baseDim >> mipLevel;
    return (shifted > 0U) ? shifted : 1U;
}

} // namespace

// --- NullRhiCommandList ---

bool NullRhiCommandList::Begin() noexcept {
    if (m_recording) {
        return false;
    }
    m_recording               = true;
    m_closed                  = false;
    m_inRenderPass            = false;
    m_drawCount               = 0;
    m_meshTaskCount           = 0;
    m_indirectDrawCount       = 0;
    m_debugLabelDepth         = 0;
    m_recordedDebugLabelCount = 0;
    m_boundGraphicsPipeline   = {};
    m_boundComputePipeline    = {};
    return true;
}

bool NullRhiCommandList::End() noexcept {
    if (!m_recording || m_inRenderPass) {
        return false;
    }
    m_debugLabelDepth = 0;
    m_recording       = false;
    m_closed          = true;
    return true;
}

void NullRhiCommandList::BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept {
    if (!m_recording || m_inRenderPass) {
        return;
    }

    const bool hasOffscreenAttachments = (desc.colorAttachmentCount > 0U) || desc.depthAttachment.texture.IsValid();
    if (desc.swapchain != nullptr && hasOffscreenAttachments) {
        IX_LOG_WARN("RHI", "NullRhiCommandList::BeginRenderPass rejected: cannot mix swapchain with offscreen attachments.");
        return;
    }

    if (desc.swapchain != nullptr) {
        if (desc.depth.enableDepth && !desc.swapchain->HasDepthBuffer()) {
            IX_LOG_WARN("RHI", "NullRhiCommandList::BeginRenderPass rejected: depth enabled on swapchain without depth buffer.");
            return;
        }
        m_inRenderPass = true;
        return;
    }

    if (m_device == nullptr || !m_device->ValidateOffscreenRenderPass(desc)) {
        IX_LOG_WARN("RHI", "NullRhiCommandList::BeginRenderPass rejected: invalid offscreen render pass descriptor.");
        return;
    }
    m_inRenderPass = true;
}

void NullRhiCommandList::EndRenderPass() noexcept {
    if (m_recording && m_inRenderPass) {
        m_inRenderPass = false;
    }
}

void NullRhiCommandList::SetViewport(const RhiViewport& viewport) noexcept {
    (void)viewport;
}

void NullRhiCommandList::SetScissor(const RhiRect2D& scissor) noexcept {
    (void)scissor;
}

void NullRhiCommandList::BindPipeline(RhiPipelineHandle pipeline) noexcept {
    if (!m_recording || m_device == nullptr) {
        return;
    }
    if (!m_device->IsPipelineBindPoint(pipeline, RhiPipelineBindPoint::Graphics)) {
        m_boundGraphicsPipeline = {};
        return;
    }
    m_boundGraphicsPipeline = pipeline;
}

bool NullRhiCommandList::BindDescriptorSet(u32 setIndex,
                                           RhiPipelineHandle pipeline,
                                           RhiDescriptorSetHandle set) noexcept {
    if (!m_recording || m_device == nullptr) {
        return false;
    }
    return m_device->ValidateBindDescriptorSet(setIndex, pipeline, set, RhiPipelineBindPoint::Graphics);
}

bool NullRhiCommandList::PushConstants(RhiPipelineHandle pipeline,
                                       RhiShaderStageFlags stages,
                                       u32 offset,
                                       u32 size,
                                       const void* data) noexcept {
    if (!m_recording || m_device == nullptr) {
        return false;
    }
    return m_device->ValidatePushConstants(pipeline, stages, offset, size, data);
}

void NullRhiCommandList::BindVertexBuffer(u32 binding, RhiBufferHandle buffer, usize offsetBytes) noexcept {
    (void)binding;
    (void)buffer;
    (void)offsetBytes;
}

void NullRhiCommandList::BindIndexBuffer(RhiBufferHandle buffer, usize offsetBytes, bool useU16) noexcept {
    (void)buffer;
    (void)offsetBytes;
    (void)useU16;
}

void NullRhiCommandList::Draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) noexcept {
    (void)vertexCount;
    (void)instanceCount;
    (void)firstVertex;
    (void)firstInstance;
    if (m_recording && m_inRenderPass) {
        ++m_drawCount;
    }
}

void NullRhiCommandList::DrawIndexed(u32 indexCount,
                                     u32 instanceCount,
                                     u32 firstIndex,
                                     i32 vertexOffset,
                                     u32 firstInstance) noexcept {
    (void)indexCount;
    (void)instanceCount;
    (void)firstIndex;
    (void)vertexOffset;
    (void)firstInstance;
    if (m_recording && m_inRenderPass) {
        ++m_drawCount;
    }
}

void NullRhiCommandList::DrawMeshTasks(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept {
    if (!m_recording || !m_inRenderPass || m_device == nullptr) {
        return;
    }
    if (groupCountX == 0U || groupCountY == 0U || groupCountZ == 0U) {
        return;
    }
    if (!m_boundGraphicsPipeline.IsValid() || !m_device->IsMeshPipeline(m_boundGraphicsPipeline)) {
        return;
    }
    ++m_drawCount;
    ++m_meshTaskCount;
}

void NullRhiCommandList::DrawIndexedIndirect(RhiBufferHandle indirectBuffer,
                                             usize offsetBytes,
                                             u32 drawCount,
                                             u32 strideBytes) noexcept {
    if (!m_recording || !m_inRenderPass || m_device == nullptr) {
        return;
    }
    if (!m_boundGraphicsPipeline.IsValid() ||
        !m_device->IsPipelineBindPoint(m_boundGraphicsPipeline, RhiPipelineBindPoint::Graphics) ||
        m_device->IsMeshPipeline(m_boundGraphicsPipeline)) {
        return;
    }
    if (!m_device->ValidateIndirectBufferRange(
            indirectBuffer, offsetBytes, drawCount, strideBytes, sizeof(RhiDrawIndexedIndirectCommand))) {
        return;
    }
    ++m_drawCount;
    ++m_indirectDrawCount;
}

void NullRhiCommandList::DrawIndexedIndirectCount(RhiBufferHandle indirectBuffer,
                                                  usize offsetBytes,
                                                  RhiBufferHandle countBuffer,
                                                  usize countBufferOffsetBytes,
                                                  u32 maxDrawCount,
                                                  u32 strideBytes) noexcept {
    if (!m_recording || !m_inRenderPass || m_device == nullptr) {
        return;
    }
    if (!m_device->GetGpuCapabilities().supportsDrawIndirectCount) {
        return;
    }
    if (!m_boundGraphicsPipeline.IsValid() ||
        !m_device->IsPipelineBindPoint(m_boundGraphicsPipeline, RhiPipelineBindPoint::Graphics) ||
        m_device->IsMeshPipeline(m_boundGraphicsPipeline)) {
        return;
    }
    if (!m_device->ValidateIndirectBufferRange(
            indirectBuffer, offsetBytes, maxDrawCount, strideBytes, sizeof(RhiDrawIndexedIndirectCommand))) {
        return;
    }
    if (!m_device->ValidateIndirectCountBuffer(countBuffer, countBufferOffsetBytes)) {
        return;
    }
    ++m_drawCount;
    ++m_indirectDrawCount;
}

void NullRhiCommandList::DrawMeshTasksIndirect(RhiBufferHandle indirectBuffer,
                                               usize offsetBytes,
                                               u32 drawCount,
                                               u32 strideBytes) noexcept {
    if (!m_recording || !m_inRenderPass || m_device == nullptr) {
        return;
    }
    if (!m_boundGraphicsPipeline.IsValid() || !m_device->IsMeshPipeline(m_boundGraphicsPipeline)) {
        return;
    }
    if (!m_device->ValidateIndirectBufferRange(
            indirectBuffer, offsetBytes, drawCount, strideBytes, sizeof(RhiDrawMeshTasksIndirectCommand))) {
        return;
    }
    ++m_drawCount;
    ++m_meshTaskCount;
    ++m_indirectDrawCount;
}

void NullRhiCommandList::DrawMeshTasksIndirectCount(RhiBufferHandle indirectBuffer,
                                                    usize offsetBytes,
                                                    RhiBufferHandle countBuffer,
                                                    usize countBufferOffsetBytes,
                                                    u32 maxDrawCount,
                                                    u32 strideBytes) noexcept {
    if (!m_recording || !m_inRenderPass || m_device == nullptr) {
        return;
    }
    if (!m_device->GetGpuCapabilities().supportsDrawIndirectCount) {
        return;
    }
    if (!m_boundGraphicsPipeline.IsValid() || !m_device->IsMeshPipeline(m_boundGraphicsPipeline)) {
        return;
    }
    if (!m_device->ValidateIndirectBufferRange(
            indirectBuffer, offsetBytes, maxDrawCount, strideBytes, sizeof(RhiDrawMeshTasksIndirectCommand))) {
        return;
    }
    if (!m_device->ValidateIndirectCountBuffer(countBuffer, countBufferOffsetBytes)) {
        return;
    }
    ++m_drawCount;
    ++m_meshTaskCount;
    ++m_indirectDrawCount;
}

void NullRhiCommandList::SetDepthBias(f32 constantFactor, f32 clamp, f32 slopeFactor) noexcept {
    (void)constantFactor;
    (void)clamp;
    (void)slopeFactor;
}

bool NullRhiCommandList::BindComputePipeline(RhiPipelineHandle pipeline) noexcept {
    if (!m_recording || m_device == nullptr) {
        return false;
    }
    if (!m_device->IsPipelineBindPoint(pipeline, RhiPipelineBindPoint::Compute)) {
        return false;
    }
    m_boundComputePipeline = pipeline;
    return true;
}

bool NullRhiCommandList::BindComputeDescriptorSet(u32 setIndex,
                                                  RhiPipelineHandle pipeline,
                                                  RhiDescriptorSetHandle set) noexcept {
    if (!m_recording || m_device == nullptr) {
        return false;
    }
    return m_device->ValidateBindDescriptorSet(setIndex, pipeline, set, RhiPipelineBindPoint::Compute);
}

bool NullRhiCommandList::Dispatch(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept {
    if (!m_recording || m_inRenderPass || m_device == nullptr) {
        return false;
    }
    if (!m_boundComputePipeline.IsValid() ||
        !m_device->IsPipelineBindPoint(m_boundComputePipeline, RhiPipelineBindPoint::Compute)) {
        return false;
    }
    if (groupCountX == 0U || groupCountY == 0U || groupCountZ == 0U) {
        return false;
    }
    return true;
}

bool NullRhiCommandList::BufferBarrier(std::span<const RhiBufferBarrier> barriers) noexcept {
    if (!m_recording || m_inRenderPass || m_device == nullptr || barriers.empty()) {
        return false;
    }
    for (const RhiBufferBarrier& barrier : barriers) {
        if (!m_device->ValidateBufferBarrier(barrier)) {
            return false;
        }
    }
    return true;
}

bool NullRhiCommandList::TextureBarrier(std::span<const RhiTextureBarrier> barriers) noexcept {
    if (!m_recording || m_inRenderPass || m_device == nullptr || barriers.empty()) {
        return false;
    }
    for (const RhiTextureBarrier& barrier : barriers) {
        if (!m_device->ValidateTextureBarrier(barrier)) {
            return false;
        }
    }
    return true;
}

bool NullRhiCommandList::FillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes, u32 value) noexcept {
    (void)value;
    if (!m_recording || m_inRenderPass || m_device == nullptr) {
        return false;
    }
    return m_device->ValidateFillBuffer(buffer, offsetBytes, sizeBytes);
}

bool NullRhiCommandList::CopyBuffer(RhiBufferHandle src,
                                    usize srcOffset,
                                    RhiBufferHandle dst,
                                    usize dstOffset,
                                    usize sizeBytes) noexcept {
    if (!m_recording || m_inRenderPass || m_device == nullptr) {
        return false;
    }
    return m_device->ValidateCopyBuffer(src, srcOffset, dst, dstOffset, sizeBytes);
}

bool NullRhiCommandList::ResetQueryPool(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) noexcept {
    if (!m_recording || m_inRenderPass || m_device == nullptr) {
        return false;
    }
    return m_device->ValidateQueryPoolRange(pool, firstQuery, queryCount);
}

bool NullRhiCommandList::WriteTimestamp(RhiQueryPoolHandle pool,
                                        u32 queryIndex,
                                        RhiPipelineStageFlags stage) noexcept {
    if (!m_recording || m_device == nullptr || stage == RhiPipelineStageFlags::None) {
        return false;
    }
    return m_device->ValidateWriteTimestamp(pool, queryIndex);
}

void NullRhiCommandList::BeginDebugLabel(const char* name,
                                         f32 r,
                                         f32 g,
                                         f32 b,
                                         f32 a) noexcept {
    (void)r;
    (void)g;
    (void)b;
    (void)a;
    if (!m_recording || name == nullptr || name[0] == '\0') {
        return;
    }
    ++m_debugLabelDepth;
    ++m_recordedDebugLabelCount;
}

void NullRhiCommandList::EndDebugLabel() noexcept {
    if (!m_recording || m_debugLabelDepth == 0U) {
        return;
    }
    --m_debugLabelDepth;
}

// --- NullRhiSwapchain ---

NullRhiSwapchain::NullRhiSwapchain(const RhiSwapchainDesc& desc) noexcept
    : m_width(desc.width)
    , m_height(desc.height)
    , m_format(desc.preferredFormat != RhiFormat::Unknown ? desc.preferredFormat : RhiFormat::BGRA8_SRGB)
    , m_hasDepth(desc.enableDepth)
    , m_depthFormat(desc.enableDepth
                        ? (IsDepthFormat(desc.preferredDepthFormat) ? desc.preferredDepthFormat : RhiFormat::D32_FLOAT)
                        : RhiFormat::Unknown)
{
    IX_LOG_INFO("RHI", "NullRhiSwapchain initialized (%ux%u, format=%s, depth=%s, images=%u)",
                m_width, m_height, ToString(m_format), ToString(m_depthFormat), m_imageCount);
}

RhiResult NullRhiSwapchain::AcquireNextImage(u32& outImageIndex) noexcept {
    if (m_width == 0 || m_height == 0) {
        return RhiResult::Minimized;
    }
    outImageIndex  = m_currentImage;
    m_currentImage = (m_currentImage + 1U) % m_imageCount;
    return RhiResult::Success;
}

RhiResult NullRhiSwapchain::Present(u32 imageIndex) noexcept {
    if (m_width == 0 || m_height == 0) {
        return RhiResult::Minimized;
    }
    if (imageIndex >= m_imageCount) {
        return RhiResult::Error;
    }
    m_currentFrame = (m_currentFrame + 1U) % kMaxFramesInFlight;
    return RhiResult::Success;
}

RhiResult NullRhiSwapchain::Resize(u32 newWidth, u32 newHeight) noexcept {
    m_width  = newWidth;
    m_height = newHeight;
    if (m_width == 0 || m_height == 0) {
        return RhiResult::Minimized;
    }
    return RhiResult::Success;
}

// --- NullRhiDevice ---

NullRhiDevice::NullRhiDevice(const RhiDeviceDesc& desc) noexcept
    : m_commandList(this)
{
    (void)desc;
    m_gpuCaps.probed                    = false;
    m_gpuCaps.supportsDrawIndirectCount = true;
    m_gpuCaps.supportsMeshShaders       = true;
    m_gpuCaps.supportsWireframe         = true;
    m_gpuCaps.supportsBcCompression     = true;
    m_gpuCaps.supportsAstcLdr           = true;
    IX_LOG_INFO("RHI", "NullRhiDevice initialized (headless / validation backend).");
}

NullRhiDevice::~NullRhiDevice() {
    const RhiResourceStats stats = GetResourceStats();
    if (stats.HasLeaks()) {
        IX_LOG_WARN("RHI",
                    "NullRhiDevice destroyed with live resources (buffers=%u, textures=%u, shaders=%u, pipelines=%u, samplers=%u, descLayouts=%u, descSets=%u, queryPools=%u).",
                    stats.liveBuffers,
                    stats.liveTextures,
                    stats.liveShaders,
                    stats.livePipelines,
                    stats.liveSamplers,
                    stats.liveDescriptorLayouts,
                    stats.liveDescriptorSets,
                    stats.liveQueryPools);
    }
}

RhiResourceStats NullRhiDevice::GetResourceStats() const noexcept {
    RhiResourceStats stats{};
    stats.liveBuffers           = m_buffers.GetLiveCount();
    stats.liveTextures          = m_textures.GetLiveCount();
    stats.liveShaders           = m_shaders.GetLiveCount();
    stats.livePipelines         = m_pipelines.GetLiveCount();
    stats.liveSamplers          = m_samplers.GetLiveCount();
    stats.liveDescriptorLayouts = m_descriptorSetLayouts.GetLiveCount();
    stats.liveDescriptorSets    = m_descriptorSets.GetLiveCount();
    stats.liveQueryPools        = m_queryPools.GetLiveCount();
    stats.allocatedGpuBytes     = m_allocatedGpuBytes;
    return stats;
}

std::unique_ptr<IRhiSwapchain> NullRhiDevice::CreateSwapchain(const RhiSwapchainDesc& desc) noexcept {
    if (!desc.windowHandle.IsValid() || desc.width == 0 || desc.height == 0) {
        IX_LOG_ERROR("RHI", "NullRhiDevice::CreateSwapchain rejected invalid window handle or extent.");
        return nullptr;
    }
    return std::make_unique<NullRhiSwapchain>(desc);
}

RhiBufferHandle NullRhiDevice::CreateBuffer(const RhiBufferDesc& desc) noexcept {
    if (desc.sizeBytes == 0 || desc.usage == RhiBufferUsage::None) {
        return {};
    }
    m_allocatedGpuBytes += desc.sizeBytes;
    return m_buffers.Emplace(NullBufferEntry{desc.sizeBytes, desc.usage, desc.memoryUsage});
}

void NullRhiDevice::DestroyBuffer(RhiBufferHandle handle) noexcept {
    NullBufferEntry removed{};
    if (m_buffers.Remove(handle, &removed)) {
        m_allocatedGpuBytes = (removed.sizeBytes <= m_allocatedGpuBytes)
                                  ? (m_allocatedGpuBytes - removed.sizeBytes)
                                  : 0;
    }
}

bool NullRhiDevice::UploadBufferData(RhiBufferHandle handle,
                                     const void* data,
                                     usize sizeBytes,
                                     usize offsetBytes) noexcept {
    const NullBufferEntry* entry = m_buffers.Get(handle);
    if (entry == nullptr || data == nullptr || sizeBytes == 0) {
        return false;
    }
    if (offsetBytes > entry->sizeBytes || sizeBytes > (entry->sizeBytes - offsetBytes)) {
        return false;
    }
    return true;
}

bool NullRhiDevice::ReadbackBufferData(RhiBufferHandle handle,
                                       void* outData,
                                       usize sizeBytes,
                                       usize offsetBytes) noexcept {
    const NullBufferEntry* entry = m_buffers.Get(handle);
    if (entry == nullptr || outData == nullptr || sizeBytes == 0) {
        return false;
    }
    if (entry->memoryUsage != RhiMemoryUsage::GpuToCpu) {
        return false;
    }
    if (offsetBytes > entry->sizeBytes || sizeBytes > (entry->sizeBytes - offsetBytes)) {
        return false;
    }
    std::memset(outData, 0, sizeBytes);
    return true;
}

RhiTextureHandle NullRhiDevice::CreateTexture(const RhiTextureDesc& desc) noexcept {
    if (desc.width == 0U || desc.height == 0U || desc.mipLevels == 0U ||
        desc.arrayLayers == 0U || desc.usage == RhiTextureUsage::None ||
        desc.format == RhiFormat::Unknown) {
        return {};
    }
    if (desc.type == RhiTextureType::TextureCube) {
        if (desc.width != desc.height || desc.arrayLayers < 6U || (desc.arrayLayers % 6U) != 0U) {
            return {};
        }
    }
    if (desc.mipLevels > MaxPossibleMips(desc.width, desc.height)) {
        return {};
    }

    u64 totalBytes = 0;
    for (u32 mip = 0; mip < desc.mipLevels; ++mip) {
        const u32 mw = MipDimension(desc.width, mip);
        const u32 mh = MipDimension(desc.height, mip);
        const usize mipBytesSz = ComputeTextureMipSizeBytes(desc.format, mw, mh);
        if (mipBytesSz == 0U) {
            return {};
        }
        const u64 mipBytes = static_cast<u64>(mipBytesSz);
        if (mipBytes > (static_cast<u64>(std::numeric_limits<usize>::max()) / static_cast<u64>(desc.arrayLayers))) {
            return {};
        }
        const u64 layerBytes = mipBytes * static_cast<u64>(desc.arrayLayers);
        if (layerBytes > (static_cast<u64>(std::numeric_limits<usize>::max()) - totalBytes)) {
            return {};
        }
        totalBytes += layerBytes;
    }

    const usize estBytes = static_cast<usize>(totalBytes);
    m_allocatedGpuBytes += estBytes;
    return m_textures.Emplace(NullTextureEntry{
        desc.width,
        desc.height,
        desc.mipLevels,
        desc.format,
        desc.usage,
        desc.type,
        desc.arrayLayers,
        estBytes
    });
}

void NullRhiDevice::DestroyTexture(RhiTextureHandle handle) noexcept {
    NullTextureEntry removed{};
    if (m_textures.Remove(handle, &removed)) {
        m_allocatedGpuBytes = (removed.estBytes <= m_allocatedGpuBytes)
                                  ? (m_allocatedGpuBytes - removed.estBytes)
                                  : 0;
    }
}

bool NullRhiDevice::UploadTextureMipData(RhiTextureHandle handle,
                                         u32 mipLevel,
                                         u32 arrayLayer,
                                         const void* data,
                                         usize sizeBytes) noexcept {
    const NullTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || data == nullptr || sizeBytes == 0U) {
        return false;
    }
    if (entry->format == RhiFormat::Unknown || IsDepthFormat(entry->format)) {
        return false;
    }
    if (!HasFlag(entry->usage, RhiTextureUsage::TransferDst)) {
        return false;
    }
    if (mipLevel >= entry->mipLevels || arrayLayer >= entry->arrayLayers) {
        return false;
    }
    const u32   mipW          = MipDimension(entry->width, mipLevel);
    const u32   mipH          = MipDimension(entry->height, mipLevel);
    const usize expectedBytes = ComputeTextureMipSizeBytes(entry->format, mipW, mipH);
    if (expectedBytes == 0U || sizeBytes != expectedBytes) {
        return false;
    }
    // Estimated GPU memory is already accounted for in CreateTexture / DestroyTexture.
    return true;
}

bool NullRhiDevice::UploadTextureData(RhiTextureHandle handle,
                                      const void* data,
                                      usize sizeBytes,
                                      u32 width,
                                      u32 height,
                                      RhiFormat format) noexcept {
    const NullTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || width == 0U || height == 0U) {
        return false;
    }
    if (format == RhiFormat::Unknown || format != entry->format) {
        return false;
    }
    if (width != entry->width || height != entry->height) {
        return false;
    }
    return UploadTextureMipData(handle, 0U, 0U, data, sizeBytes);
}

bool NullRhiDevice::ReadbackTextureData(RhiTextureHandle handle,
                                        void* outData,
                                        usize sizeBytes,
                                        RhiTextureLayout currentLayout) noexcept {
    (void)currentLayout;
    const NullTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || outData == nullptr || sizeBytes == 0U) {
        return false;
    }
    if (entry->type != RhiTextureType::Texture2D ||
        entry->format == RhiFormat::Unknown ||
        IsDepthFormat(entry->format) ||
        IsCompressedFormat(entry->format)) {
        return false;
    }
    if (!HasFlag(entry->usage, RhiTextureUsage::TransferSrc)) {
        return false;
    }
    const usize expectedBytes = ComputeTextureMipSizeBytes(entry->format, entry->width, entry->height);
    if (expectedBytes == 0U || sizeBytes < expectedBytes) {
        return false;
    }
    std::memset(outData, 0x40, expectedBytes);
    return true;
}

RhiSamplerHandle NullRhiDevice::CreateSampler(const RhiSamplerDesc& desc) noexcept {
    if (!std::isfinite(desc.maxAnisotropy) || desc.maxAnisotropy < 0.0f) {
        return {};
    }
    return m_samplers.Emplace(NullSamplerEntry{
        desc.minFilter,
        desc.magFilter,
        desc.addressU,
        desc.addressV,
        desc.addressW,
        desc.maxAnisotropy,
        desc.compareEnable,
        desc.compareOp
    });
}

void NullRhiDevice::DestroySampler(RhiSamplerHandle handle) noexcept {
    (void)m_samplers.Remove(handle);
}

RhiDescriptorSetLayoutHandle NullRhiDevice::CreateDescriptorSetLayout(const RhiDescriptorSetLayoutDesc& desc) noexcept {
    if (desc.bindingCount == 0U || desc.bindingCount > kMaxDescriptorBindingsPerSet) {
        return {};
    }

    NullDescriptorSetLayoutEntry entry{};
    entry.bindingCount        = desc.bindingCount;
    entry.updateAfterBindPool = desc.updateAfterBindPool;

    for (u32 i = 0; i < desc.bindingCount; ++i) {
        const RhiDescriptorBinding& b = desc.bindings[i];
        if (b.count == 0U || b.count > kDefaultMaxBindlessTextures || b.stages == RhiShaderStageFlags::None) {
            return {};
        }
        if (HasFlag(b.flags, RhiDescriptorBindingFlags::UpdateAfterBind) && !desc.updateAfterBindPool) {
            return {};
        }
        for (u32 j = 0; j < i; ++j) {
            if (desc.bindings[j].binding == b.binding) {
                return {};
            }
        }
        entry.bindings[i] = b;
    }

    return m_descriptorSetLayouts.Emplace(entry);
}

void NullRhiDevice::DestroyDescriptorSetLayout(RhiDescriptorSetLayoutHandle handle) noexcept {
    (void)m_descriptorSetLayouts.Remove(handle);
}

RhiDescriptorSetHandle NullRhiDevice::CreateDescriptorSet(RhiDescriptorSetLayoutHandle layout) noexcept {
    if (m_descriptorSetLayouts.Get(layout) == nullptr) {
        return {};
    }
    return m_descriptorSets.Emplace(NullDescriptorSetEntry{layout});
}

void NullRhiDevice::DestroyDescriptorSet(RhiDescriptorSetHandle handle) noexcept {
    (void)m_descriptorSets.Remove(handle);
}

bool NullRhiDevice::UpdateDescriptorSet(const RhiDescriptorWrite& write) noexcept {
    const NullDescriptorSetEntry* setEntry = m_descriptorSets.Get(write.set);
    if (setEntry == nullptr) {
        return false;
    }

    const NullDescriptorSetLayoutEntry* layoutEntry = m_descriptorSetLayouts.Get(setEntry->layout);
    if (layoutEntry == nullptr) {
        return false;
    }

    const RhiDescriptorBinding* targetBinding = nullptr;
    for (u32 i = 0; i < layoutEntry->bindingCount; ++i) {
        if (layoutEntry->bindings[i].binding == write.binding) {
            targetBinding = &layoutEntry->bindings[i];
            break;
        }
    }
    if (targetBinding == nullptr) {
        return false;
    }

    if (write.arrayElement >= targetBinding->count || write.type != targetBinding->type) {
        return false;
    }

    switch (write.type) {
        case RhiDescriptorType::UniformBuffer:
        case RhiDescriptorType::StorageBuffer: {
            const NullBufferEntry* bufEntry = m_buffers.Get(write.buffer);
            if (bufEntry == nullptr) {
                return false;
            }
            const RhiBufferUsage requiredUsage = (write.type == RhiDescriptorType::UniformBuffer)
                                                     ? RhiBufferUsage::Uniform
                                                     : RhiBufferUsage::Storage;
            if (!HasFlag(bufEntry->usage, requiredUsage)) {
                return false;
            }
            if (write.bufferOffset >= bufEntry->sizeBytes) {
                return false;
            }
            if (write.bufferRange != 0U && write.bufferRange > (bufEntry->sizeBytes - write.bufferOffset)) {
                return false;
            }
            return true;
        }

        case RhiDescriptorType::CombinedImageSampler: {
            const NullTextureEntry* texEntry = m_textures.Get(write.texture);
            if (texEntry == nullptr || !HasFlag(texEntry->usage, RhiTextureUsage::Sampled)) {
                return false;
            }
            if (m_samplers.Get(write.sampler) == nullptr) {
                return false;
            }
            if (write.mipLevel >= texEntry->mipLevels || write.baseArrayLayer >= texEntry->arrayLayers) {
                return false;
            }
            if (write.mipLevelCount != kAllSubresources &&
                write.mipLevelCount > (texEntry->mipLevels - write.mipLevel)) {
                return false;
            }
            if (write.arrayLayerCount != kAllSubresources &&
                write.arrayLayerCount > (texEntry->arrayLayers - write.baseArrayLayer)) {
                return false;
            }
            return true;
        }

        case RhiDescriptorType::StorageImage: {
            const NullTextureEntry* texEntry = m_textures.Get(write.texture);
            if (texEntry == nullptr || IsDepthFormat(texEntry->format) ||
                !HasFlag(texEntry->usage, RhiTextureUsage::Storage)) {
                return false;
            }
            if (write.mipLevel >= texEntry->mipLevels || write.baseArrayLayer >= texEntry->arrayLayers) {
                return false;
            }
            if (write.mipLevelCount != kAllSubresources && write.mipLevelCount != 1U) {
                return false;
            }
            if (write.arrayLayerCount != kAllSubresources &&
                write.arrayLayerCount > (texEntry->arrayLayers - write.baseArrayLayer)) {
                return false;
            }
            return true;
        }
    }
    return false;
}

RhiShaderHandle NullRhiDevice::CreateShader(const RhiShaderDesc& desc) noexcept {
    if (desc.spirvCode.empty() || desc.spirvCode[0] != kSpirvMagicNumber) {
        return {};
    }
    return m_shaders.Emplace(NullShaderEntry{desc.stage, desc.spirvCode.size()});
}

void NullRhiDevice::DestroyShader(RhiShaderHandle handle) noexcept {
    (void)m_shaders.Remove(handle);
}

RhiPipelineHandle NullRhiDevice::CreateGraphicsPipeline(const RhiGraphicsPipelineDesc& desc) noexcept {
    const NullShaderEntry* vs = m_shaders.Get(desc.vertexShader);
    if (vs == nullptr || vs->stage != RhiShaderStage::Vertex) {
        return {};
    }
    if (desc.colorFormat == RhiFormat::Unknown && desc.depthFormat == RhiFormat::Unknown) {
        return {};
    }
    if (desc.colorFormat != RhiFormat::Unknown && IsDepthFormat(desc.colorFormat)) {
        return {};
    }
    if (desc.depthFormat != RhiFormat::Unknown && !IsDepthFormat(desc.depthFormat)) {
        return {};
    }
    if (desc.colorFormat != RhiFormat::Unknown) {
        const NullShaderEntry* fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            return {};
        }
    } else if (desc.fragmentShader.IsValid()) {
        const NullShaderEntry* fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            return {};
        }
    }
    if (desc.descriptorSetLayouts.size() > kMaxDescriptorSetsPerPipeline ||
        desc.pushConstantRanges.size() > kMaxPushConstantRangesPerPipeline) {
        return {};
    }
    if (desc.blendMode != RhiBlendMode::None && desc.blendMode != RhiBlendMode::Alpha) {
        return {};
    }
    if (desc.polygonMode != RhiPolygonMode::Fill && desc.polygonMode != RhiPolygonMode::Line) {
        return {};
    }
    if (desc.polygonMode == RhiPolygonMode::Line && !m_gpuCaps.supportsWireframe) {
        return {};
    }

    NullPipelineEntry entry{};
    entry.bindPoint      = RhiPipelineBindPoint::Graphics;
    entry.vertexShader   = desc.vertexShader;
    entry.fragmentShader = desc.fragmentShader;

    for (usize i = 0; i < desc.descriptorSetLayouts.size(); ++i) {
        if (m_descriptorSetLayouts.Get(desc.descriptorSetLayouts[i]) == nullptr) {
            return {};
        }
        entry.descriptorSetLayouts[i] = desc.descriptorSetLayouts[i];
    }
    entry.descriptorSetLayoutCount = static_cast<u32>(desc.descriptorSetLayouts.size());

    for (usize i = 0; i < desc.pushConstantRanges.size(); ++i) {
        const RhiPushConstantRange& range = desc.pushConstantRanges[i];
        if (!IsValidPushConstantRange(range.stages, range.offset, range.size)) {
            return {};
        }
        entry.pushConstantRanges[i] = range;
    }
    entry.pushConstantRangeCount = static_cast<u32>(desc.pushConstantRanges.size());

    return m_pipelines.Emplace(entry);
}

RhiPipelineHandle NullRhiDevice::CreateComputePipeline(const RhiComputePipelineDesc& desc) noexcept {
    const NullShaderEntry* cs = m_shaders.Get(desc.computeShader);
    if (cs == nullptr || cs->stage != RhiShaderStage::Compute) {
        return {};
    }
    if (desc.descriptorSetLayouts.size() > kMaxDescriptorSetsPerPipeline ||
        desc.pushConstantRanges.size() > kMaxPushConstantRangesPerPipeline) {
        return {};
    }

    NullPipelineEntry entry{};
    entry.bindPoint     = RhiPipelineBindPoint::Compute;
    entry.computeShader = desc.computeShader;

    for (usize i = 0; i < desc.descriptorSetLayouts.size(); ++i) {
        if (m_descriptorSetLayouts.Get(desc.descriptorSetLayouts[i]) == nullptr) {
            return {};
        }
        entry.descriptorSetLayouts[i] = desc.descriptorSetLayouts[i];
    }
    entry.descriptorSetLayoutCount = static_cast<u32>(desc.descriptorSetLayouts.size());

    for (usize i = 0; i < desc.pushConstantRanges.size(); ++i) {
        const RhiPushConstantRange& range = desc.pushConstantRanges[i];
        if (!IsValidPushConstantRange(range.stages, range.offset, range.size)) {
            return {};
        }
        entry.pushConstantRanges[i] = range;
    }
    entry.pushConstantRangeCount = static_cast<u32>(desc.pushConstantRanges.size());

    return m_pipelines.Emplace(entry);
}

RhiPipelineHandle NullRhiDevice::CreateMeshPipeline(const RhiMeshPipelineDesc& desc) noexcept {
    if (!m_gpuCaps.supportsMeshShaders) {
        return {};
    }
    const NullShaderEntry* ms = m_shaders.Get(desc.meshShader);
    if (ms == nullptr || ms->stage != RhiShaderStage::Mesh) {
        return {};
    }
    if (desc.taskShader.IsValid()) {
        const NullShaderEntry* ts = m_shaders.Get(desc.taskShader);
        if (ts == nullptr || ts->stage != RhiShaderStage::Task) {
            return {};
        }
    }
    if (desc.colorFormat == RhiFormat::Unknown && desc.depthFormat == RhiFormat::Unknown) {
        return {};
    }
    if (desc.colorFormat != RhiFormat::Unknown && IsDepthFormat(desc.colorFormat)) {
        return {};
    }
    if (desc.depthFormat != RhiFormat::Unknown && !IsDepthFormat(desc.depthFormat)) {
        return {};
    }
    if (desc.colorFormat != RhiFormat::Unknown) {
        const NullShaderEntry* fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            return {};
        }
    } else if (desc.fragmentShader.IsValid()) {
        const NullShaderEntry* fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            return {};
        }
    }
    if (desc.descriptorSetLayouts.size() > kMaxDescriptorSetsPerPipeline ||
        desc.pushConstantRanges.size() > kMaxPushConstantRangesPerPipeline) {
        return {};
    }
    if (desc.blendMode != RhiBlendMode::None && desc.blendMode != RhiBlendMode::Alpha) {
        return {};
    }
    if (desc.polygonMode != RhiPolygonMode::Fill && desc.polygonMode != RhiPolygonMode::Line) {
        return {};
    }
    if (desc.polygonMode == RhiPolygonMode::Line && !m_gpuCaps.supportsWireframe) {
        return {};
    }

    NullPipelineEntry entry{};
    entry.bindPoint      = RhiPipelineBindPoint::Graphics;
    entry.isMeshPipeline = true;
    entry.taskShader     = desc.taskShader;
    entry.meshShader     = desc.meshShader;
    entry.fragmentShader = desc.fragmentShader;

    for (usize i = 0; i < desc.descriptorSetLayouts.size(); ++i) {
        if (m_descriptorSetLayouts.Get(desc.descriptorSetLayouts[i]) == nullptr) {
            return {};
        }
        entry.descriptorSetLayouts[i] = desc.descriptorSetLayouts[i];
    }
    entry.descriptorSetLayoutCount = static_cast<u32>(desc.descriptorSetLayouts.size());

    for (usize i = 0; i < desc.pushConstantRanges.size(); ++i) {
        const RhiPushConstantRange& range = desc.pushConstantRanges[i];
        if (!IsValidPushConstantRange(range.stages, range.offset, range.size)) {
            return {};
        }
        entry.pushConstantRanges[i] = range;
    }
    entry.pushConstantRangeCount = static_cast<u32>(desc.pushConstantRanges.size());

    return m_pipelines.Emplace(entry);
}

void NullRhiDevice::DestroyPipeline(RhiPipelineHandle handle) noexcept {
    (void)m_pipelines.Remove(handle);
}

RhiQueryPoolHandle NullRhiDevice::CreateTimestampQueryPool(const RhiQueryPoolDesc& desc) noexcept {
    if (desc.queryCount == 0U) {
        return {};
    }
    return m_queryPools.Emplace(NullQueryPoolEntry{desc.queryCount});
}

void NullRhiDevice::DestroyQueryPool(RhiQueryPoolHandle handle) noexcept {
    (void)m_queryPools.Remove(handle);
}

bool NullRhiDevice::ResolveTimestampQueries(RhiQueryPoolHandle pool,
                                            u32 firstQuery,
                                            u32 queryCount,
                                            std::span<u64> outTimestamps) noexcept {
    if (!ValidateQueryPoolRange(pool, firstQuery, queryCount) || outTimestamps.size() < queryCount) {
        return false;
    }
    for (u32 i = 0; i < queryCount; ++i) {
        outTimestamps[i] = static_cast<u64>(firstQuery + i + 1U) * 1000ULL;
    }
    return true;
}

IRhiCommandList* NullRhiDevice::BeginCommandList() noexcept {
    if (!m_commandList.Begin()) {
        return nullptr;
    }
    return &m_commandList;
}

bool NullRhiDevice::SubmitCommandList(IRhiCommandList* cmdList,
                                      IRhiSwapchain* swapchain,
                                      u32 swapchainImageIndex) noexcept {
    (void)swapchain;
    (void)swapchainImageIndex;
    if (cmdList != &m_commandList || !m_commandList.IsSubmittedReady()) {
        return false;
    }
    m_commandList.MarkSubmitted();
    return true;
}

void NullRhiDevice::WaitIdle() noexcept {
}

bool NullRhiDevice::IsPipelineBindPoint(RhiPipelineHandle pipeline, RhiPipelineBindPoint expectedBindPoint) const noexcept {
    const NullPipelineEntry* pipeEntry = m_pipelines.Get(pipeline);
    return pipeEntry != nullptr && pipeEntry->bindPoint == expectedBindPoint;
}

bool NullRhiDevice::IsMeshPipeline(RhiPipelineHandle pipeline) const noexcept {
    const NullPipelineEntry* pipeEntry = m_pipelines.Get(pipeline);
    return pipeEntry != nullptr &&
           pipeEntry->bindPoint == RhiPipelineBindPoint::Graphics &&
           pipeEntry->isMeshPipeline;
}

bool NullRhiDevice::ValidateBindDescriptorSet(u32 setIndex,
                                              RhiPipelineHandle pipeline,
                                              RhiDescriptorSetHandle set,
                                              RhiPipelineBindPoint expectedBindPoint) const noexcept {
    const NullPipelineEntry* pipeEntry = m_pipelines.Get(pipeline);
    if (pipeEntry == nullptr || pipeEntry->bindPoint != expectedBindPoint ||
        setIndex >= pipeEntry->descriptorSetLayoutCount) {
        return false;
    }

    const NullDescriptorSetEntry* setEntry = m_descriptorSets.Get(set);
    if (setEntry == nullptr) {
        return false;
    }

    if (m_descriptorSetLayouts.Get(setEntry->layout) == nullptr) {
        return false;
    }

    return setEntry->layout == pipeEntry->descriptorSetLayouts[setIndex];
}

bool NullRhiDevice::ValidatePushConstants(RhiPipelineHandle pipeline,
                                          RhiShaderStageFlags stages,
                                          u32 offset,
                                          u32 size,
                                          const void* data) const noexcept {
    if (data == nullptr || !IsValidPushConstantRange(stages, offset, size)) {
        return false;
    }

    const NullPipelineEntry* pipeEntry = m_pipelines.Get(pipeline);
    if (pipeEntry == nullptr) {
        return false;
    }

    const u32 pushEnd = offset + size; // Safe: IsValidPushConstantRange bounds offset + size <= 128
    bool covered = false;
    for (u32 i = 0; i < pipeEntry->pushConstantRangeCount; ++i) {
        const RhiPushConstantRange& range = pipeEntry->pushConstantRanges[i];
        const u32  rangeEnd = range.offset + range.size;
        const bool overlaps = (offset < rangeEnd) && (pushEnd > range.offset);
        if (overlaps && (stages & range.stages) != range.stages) {
            return false;
        }
        const bool stagesMatch = (range.stages & stages) == stages;
        if (stagesMatch && offset >= range.offset && pushEnd <= rangeEnd) {
            covered = true;
        }
    }
    return covered;
}

bool NullRhiDevice::ValidateOffscreenRenderPass(const RhiRenderPassBeginDesc& desc) const noexcept {
    if (desc.renderWidth == 0U || desc.renderHeight == 0U || desc.colorAttachmentCount > kMaxColorAttachments) {
        return false;
    }
    if (desc.colorAttachmentCount == 0U && !desc.depthAttachment.texture.IsValid()) {
        return false;
    }

    for (u32 i = 0; i < desc.colorAttachmentCount; ++i) {
        const RhiRenderPassColorAttachment& att = desc.colorAttachments[i];
        const NullTextureEntry* tex = m_textures.Get(att.texture);
        if (tex == nullptr || IsDepthFormat(tex->format) || !HasFlag(tex->usage, RhiTextureUsage::ColorAttachment)) {
            return false;
        }
        if (att.mipLevel >= tex->mipLevels || att.arrayLayer >= tex->arrayLayers) {
            return false;
        }
        if (MipDimension(tex->width, att.mipLevel) != desc.renderWidth ||
            MipDimension(tex->height, att.mipLevel) != desc.renderHeight) {
            return false;
        }
    }

    if (desc.depthAttachment.texture.IsValid()) {
        const NullTextureEntry* depthTex = m_textures.Get(desc.depthAttachment.texture);
        if (depthTex == nullptr || !IsDepthFormat(depthTex->format) ||
            !HasFlag(depthTex->usage, RhiTextureUsage::DepthStencil)) {
            return false;
        }
        if (desc.depthAttachment.mipLevel >= depthTex->mipLevels ||
            desc.depthAttachment.arrayLayer >= depthTex->arrayLayers) {
            return false;
        }
        if (MipDimension(depthTex->width, desc.depthAttachment.mipLevel) != desc.renderWidth ||
            MipDimension(depthTex->height, desc.depthAttachment.mipLevel) != desc.renderHeight) {
            return false;
        }
    }

    return true;
}

bool NullRhiDevice::ValidateBufferBarrier(const RhiBufferBarrier& barrier) const noexcept {
    const NullBufferEntry* buf = m_buffers.Get(barrier.buffer);
    if (buf == nullptr ||
        barrier.srcStage == RhiPipelineStageFlags::None ||
        barrier.dstStage == RhiPipelineStageFlags::None) {
        return false;
    }
    if (barrier.offset >= buf->sizeBytes) {
        return false;
    }
    if (barrier.size != 0U && barrier.size > (buf->sizeBytes - barrier.offset)) {
        return false;
    }
    return true;
}

bool NullRhiDevice::ValidateTextureBarrier(const RhiTextureBarrier& barrier) const noexcept {
    const NullTextureEntry* tex = m_textures.Get(barrier.texture);
    if (tex == nullptr ||
        barrier.srcStage == RhiPipelineStageFlags::None ||
        barrier.dstStage == RhiPipelineStageFlags::None ||
        barrier.newLayout == RhiTextureLayout::Undefined) {
        return false;
    }
    const RhiTextureSubresourceRange& sub = barrier.subresource;
    if (sub.baseMipLevel >= tex->mipLevels || sub.baseArrayLayer >= tex->arrayLayers) {
        return false;
    }
    if (sub.mipLevelCount != kAllSubresources && sub.mipLevelCount > (tex->mipLevels - sub.baseMipLevel)) {
        return false;
    }
    if (sub.arrayLayerCount != kAllSubresources && sub.arrayLayerCount > (tex->arrayLayers - sub.baseArrayLayer)) {
        return false;
    }
    return true;
}

bool NullRhiDevice::ValidateFillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes) const noexcept {
    const NullBufferEntry* buf = m_buffers.Get(buffer);
    if (buf == nullptr || !HasFlag(buf->usage, RhiBufferUsage::TransferDst)) {
        return false;
    }
    if (sizeBytes == 0U || (offsetBytes % 4U) != 0U || (sizeBytes % 4U) != 0U) {
        return false;
    }
    if (offsetBytes > buf->sizeBytes || sizeBytes > (buf->sizeBytes - offsetBytes)) {
        return false;
    }
    return true;
}

bool NullRhiDevice::ValidateCopyBuffer(RhiBufferHandle src,
                                       usize srcOffset,
                                       RhiBufferHandle dst,
                                       usize dstOffset,
                                       usize sizeBytes) const noexcept {
    const NullBufferEntry* srcBuf = m_buffers.Get(src);
    const NullBufferEntry* dstBuf = m_buffers.Get(dst);
    if (srcBuf == nullptr || dstBuf == nullptr || sizeBytes == 0U) {
        return false;
    }
    if (!HasFlag(srcBuf->usage, RhiBufferUsage::TransferSrc) ||
        !HasFlag(dstBuf->usage, RhiBufferUsage::TransferDst)) {
        return false;
    }
    if (srcOffset > srcBuf->sizeBytes || sizeBytes > (srcBuf->sizeBytes - srcOffset)) {
        return false;
    }
    if (dstOffset > dstBuf->sizeBytes || sizeBytes > (dstBuf->sizeBytes - dstOffset)) {
        return false;
    }
    return true;
}

bool NullRhiDevice::ValidateQueryPoolRange(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) const noexcept {
    const NullQueryPoolEntry* entry = m_queryPools.Get(pool);
    if (entry == nullptr || queryCount == 0U || firstQuery >= entry->queryCount) {
        return false;
    }
    return queryCount <= (entry->queryCount - firstQuery);
}

bool NullRhiDevice::ValidateWriteTimestamp(RhiQueryPoolHandle pool, u32 queryIndex) const noexcept {
    const NullQueryPoolEntry* entry = m_queryPools.Get(pool);
    return entry != nullptr && queryIndex < entry->queryCount;
}

bool NullRhiDevice::ValidateIndirectBufferRange(RhiBufferHandle buffer,
                                                usize offsetBytes,
                                                u32 drawCount,
                                                u32 strideBytes,
                                                usize commandSizeBytes) const noexcept {
    const NullBufferEntry* entry = m_buffers.Get(buffer);
    if (entry == nullptr || !HasFlag(entry->usage, RhiBufferUsage::Indirect)) {
        return false;
    }
    if (drawCount == 0U || strideBytes < commandSizeBytes ||
        (strideBytes % 4U) != 0U || (offsetBytes % 4U) != 0U) {
        return false;
    }
    if (offsetBytes > entry->sizeBytes) {
        return false;
    }
    const usize remaining = entry->sizeBytes - offsetBytes;
    if (remaining < commandSizeBytes) {
        return false;
    }
    const u64 spanAfterFirst = static_cast<u64>(drawCount - 1U) * static_cast<u64>(strideBytes);
    if (spanAfterFirst > static_cast<u64>(remaining - commandSizeBytes)) {
        return false;
    }
    return true;
}

bool NullRhiDevice::ValidateIndirectCountBuffer(RhiBufferHandle countBuffer,
                                                usize countBufferOffsetBytes) const noexcept {
    const NullBufferEntry* entry = m_buffers.Get(countBuffer);
    if (entry == nullptr || !HasFlag(entry->usage, RhiBufferUsage::Indirect)) {
        return false;
    }
    if ((countBufferOffsetBytes % 4U) != 0U) {
        return false;
    }
    if (countBufferOffsetBytes > entry->sizeBytes ||
        (entry->sizeBytes - countBufferOffsetBytes) < sizeof(u32)) {
        return false;
    }
    return true;
}

} // namespace ixion