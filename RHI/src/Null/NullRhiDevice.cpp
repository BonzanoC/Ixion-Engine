#include "NullRhiDevice.h"
#include "ixion/core/Log.h"

#include <cmath>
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

usize BytesPerPixel(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::BGRA8_SRGB:
        case RhiFormat::RGBA8_SRGB:
        case RhiFormat::RGBA8_UNORM:
        case RhiFormat::D32_FLOAT:
        case RhiFormat::D24_UNORM_S8_UINT:
            return 4;
        case RhiFormat::R32G32_FLOAT:
            return 8;
        case RhiFormat::R32G32B32_FLOAT:
            return 12;
        case RhiFormat::R32G32B32A32_FLOAT:
            return 16;
        case RhiFormat::Unknown:
            return 0;
    }
    return 0;
}

} // namespace

// --- NullRhiCommandList ---

bool NullRhiCommandList::Begin() noexcept {
    if (m_recording) {
        return false;
    }
    m_recording    = true;
    m_closed       = false;
    m_inRenderPass = false;
    m_drawCount    = 0;
    return true;
}

bool NullRhiCommandList::End() noexcept {
    if (!m_recording || m_inRenderPass) {
        return false;
    }
    m_recording = false;
    m_closed    = true;
    return true;
}

void NullRhiCommandList::BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept {
    if (!m_recording || m_inRenderPass) {
        return;
    }
    if (desc.depth.enableDepth && (desc.swapchain == nullptr || !desc.swapchain->HasDepthBuffer())) {
        IX_LOG_WARN("RHI", "NullRhiCommandList::BeginRenderPass rejected: depth enabled on swapchain without depth buffer.");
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
    (void)pipeline;
}

bool NullRhiCommandList::BindDescriptorSet(u32 setIndex,
                                           RhiPipelineHandle pipeline,
                                           RhiDescriptorSetHandle set) noexcept {
    if (!m_recording || m_device == nullptr) {
        return false;
    }
    return m_device->ValidateBindDescriptorSet(setIndex, pipeline, set);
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
    m_gpuCaps.probed = false;
    IX_LOG_INFO("RHI", "NullRhiDevice initialized (headless / validation backend).");
}

NullRhiDevice::~NullRhiDevice() {
    const RhiResourceStats stats = GetResourceStats();
    if (stats.HasLeaks()) {
        IX_LOG_WARN("RHI",
                    "NullRhiDevice destroyed with live resources (buffers=%u, textures=%u, shaders=%u, pipelines=%u, samplers=%u, descLayouts=%u, descSets=%u).",
                    stats.liveBuffers,
                    stats.liveTextures,
                    stats.liveShaders,
                    stats.livePipelines,
                    stats.liveSamplers,
                    stats.liveDescriptorLayouts,
                    stats.liveDescriptorSets);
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
    return m_buffers.Emplace(NullBufferEntry{desc.sizeBytes, desc.usage});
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

RhiTextureHandle NullRhiDevice::CreateTexture(const RhiTextureDesc& desc) noexcept {
    const usize bpp = BytesPerPixel(desc.format);
    if (desc.width == 0 || desc.height == 0 || desc.mipLevels == 0 ||
        desc.usage == RhiTextureUsage::None || bpp == 0) {
        return {};
    }
    const u64 pixelCount = static_cast<u64>(desc.width) * static_cast<u64>(desc.height);
    if (pixelCount > (static_cast<u64>(std::numeric_limits<usize>::max()) / static_cast<u64>(bpp))) {
        return {};
    }
    const usize estBytes = static_cast<usize>(pixelCount) * bpp;
    m_allocatedGpuBytes += estBytes;
    return m_textures.Emplace(NullTextureEntry{desc.width, desc.height, desc.mipLevels, desc.format, desc.usage, estBytes});
}

void NullRhiDevice::DestroyTexture(RhiTextureHandle handle) noexcept {
    NullTextureEntry removed{};
    if (m_textures.Remove(handle, &removed)) {
        m_allocatedGpuBytes = (removed.estBytes <= m_allocatedGpuBytes)
                                  ? (m_allocatedGpuBytes - removed.estBytes)
                                  : 0;
    }
}

bool NullRhiDevice::UploadTextureData(RhiTextureHandle handle,
                                      const void* data,
                                      usize sizeBytes,
                                      u32 width,
                                      u32 height,
                                      RhiFormat format) noexcept {
    const NullTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || data == nullptr || sizeBytes == 0 || width == 0 || height == 0) {
        return false;
    }
    if (format == RhiFormat::Unknown || format != entry->format || IsDepthFormat(entry->format)) {
        return false;
    }
    if (width != entry->width || height != entry->height) {
        return false;
    }
    if (!HasFlag(entry->usage, RhiTextureUsage::TransferDst)) {
        return false;
    }
    const usize bpp = BytesPerPixel(format);
    if (bpp == 0) {
        return false;
    }
    const u64 pixelCount = static_cast<u64>(width) * static_cast<u64>(height);
    if (pixelCount > (static_cast<u64>(std::numeric_limits<usize>::max()) / static_cast<u64>(bpp))) {
        return false;
    }
    const usize expectedBytes = static_cast<usize>(pixelCount) * bpp;
    if (sizeBytes != expectedBytes) {
        return false;
    }
    // Estimated GPU memory is already accounted for in CreateTexture / DestroyTexture.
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
        desc.maxAnisotropy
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
    entry.bindingCount = desc.bindingCount;

    for (u32 i = 0; i < desc.bindingCount; ++i) {
        const RhiDescriptorBinding& b = desc.bindings[i];
        if (b.count == 0U || b.stages == RhiShaderStageFlags::None) {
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
    const NullShaderEntry* fs = m_shaders.Get(desc.fragmentShader);
    if (vs == nullptr || fs == nullptr ||
        vs->stage != RhiShaderStage::Vertex || fs->stage != RhiShaderStage::Fragment) {
        return {};
    }
    if (desc.colorFormat == RhiFormat::Unknown) {
        return {};
    }
    if (desc.descriptorSetLayouts.size() > kMaxDescriptorSetsPerPipeline ||
        desc.pushConstantRanges.size() > kMaxPushConstantRangesPerPipeline) {
        return {};
    }

    NullPipelineEntry entry{};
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

void NullRhiDevice::DestroyPipeline(RhiPipelineHandle handle) noexcept {
    (void)m_pipelines.Remove(handle);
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

bool NullRhiDevice::ValidateBindDescriptorSet(u32 setIndex,
                                              RhiPipelineHandle pipeline,
                                              RhiDescriptorSetHandle set) const noexcept {
    const NullPipelineEntry* pipeEntry = m_pipelines.Get(pipeline);
    if (pipeEntry == nullptr || setIndex >= pipeEntry->descriptorSetLayoutCount) {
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

} // namespace ixion