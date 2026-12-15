#include "NullRhiDevice.h"
#include "ixion/core/Log.h"

namespace ixion {
namespace {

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
    (void)desc;
    if (m_recording && !m_inRenderPass) {
        m_inRenderPass = true;
    }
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
{
    IX_LOG_INFO("RHI", "NullRhiSwapchain initialized (%ux%u, format=%s, images=%u)",
                m_width, m_height, ToString(m_format), m_imageCount);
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

NullRhiDevice::NullRhiDevice(const RhiDeviceDesc& desc) noexcept {
    (void)desc;
    m_gpuCaps.probed = false;
    IX_LOG_INFO("RHI", "NullRhiDevice initialized (headless / validation backend).");
}

NullRhiDevice::~NullRhiDevice() {
    const RhiResourceStats stats = GetResourceStats();
    if (stats.HasLeaks()) {
        IX_LOG_WARN("RHI", "NullRhiDevice destroyed with live resources (buffers=%u, textures=%u, shaders=%u, pipelines=%u).",
                    stats.liveBuffers, stats.liveTextures, stats.liveShaders, stats.livePipelines);
    }
}

RhiResourceStats NullRhiDevice::GetResourceStats() const noexcept {
    RhiResourceStats stats{};
    stats.liveBuffers       = m_buffers.GetLiveCount();
    stats.liveTextures      = m_textures.GetLiveCount();
    stats.liveShaders       = m_shaders.GetLiveCount();
    stats.livePipelines     = m_pipelines.GetLiveCount();
    stats.allocatedGpuBytes = m_allocatedGpuBytes;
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
    const usize estBytes = static_cast<usize>(desc.width) * static_cast<usize>(desc.height) * bpp;
    m_allocatedGpuBytes += estBytes;
    return m_textures.Emplace(NullTextureEntry{desc.width, desc.height, desc.format, estBytes});
}

void NullRhiDevice::DestroyTexture(RhiTextureHandle handle) noexcept {
    NullTextureEntry removed{};
    if (m_textures.Remove(handle, &removed)) {
        m_allocatedGpuBytes = (removed.estBytes <= m_allocatedGpuBytes)
                                  ? (m_allocatedGpuBytes - removed.estBytes)
                                  : 0;
    }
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
    if (m_shaders.Get(desc.vertexShader) == nullptr || m_shaders.Get(desc.fragmentShader) == nullptr) {
        return {};
    }
    if (desc.colorFormat == RhiFormat::Unknown) {
        return {};
    }
    return m_pipelines.Emplace(NullPipelineEntry{desc.vertexShader, desc.fragmentShader});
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

} // namespace ixion