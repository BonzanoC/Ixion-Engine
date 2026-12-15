#pragma once

#include "ixion/rhi/IRhiDevice.h"
#include "../HandlePool.h"

namespace ixion {

class NullRhiCommandList final : public IRhiCommandList {
public:
    bool Begin() noexcept override;
    bool End() noexcept override;

    void BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept override;
    void EndRenderPass() noexcept override;

    void SetViewport(const RhiViewport& viewport) noexcept override;
    void SetScissor(const RhiRect2D& scissor) noexcept override;

    void BindPipeline(RhiPipelineHandle pipeline) noexcept override;
    void BindVertexBuffer(u32 binding, RhiBufferHandle buffer, usize offsetBytes) noexcept override;
    void BindIndexBuffer(RhiBufferHandle buffer, usize offsetBytes, bool useU16) noexcept override;

    void Draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) noexcept override;
    void DrawIndexed(u32 indexCount,
                     u32 instanceCount,
                     u32 firstIndex,
                     i32 vertexOffset,
                     u32 firstInstance) noexcept override;

    bool IsRecording() const noexcept { return m_recording; }
    bool IsSubmittedReady() const noexcept { return m_closed && !m_inRenderPass; }
    u32  GetRecordedDrawCount() const noexcept { return m_drawCount; }
    void MarkSubmitted() noexcept { m_closed = false; }

private:
    bool m_recording    = false;
    bool m_closed       = false;
    bool m_inRenderPass = false;
    u32  m_drawCount    = 0;
};

class NullRhiSwapchain final : public IRhiSwapchain {
public:
    explicit NullRhiSwapchain(const RhiSwapchainDesc& desc) noexcept;

    u32       GetWidth() const noexcept override { return m_width; }
    u32       GetHeight() const noexcept override { return m_height; }
    RhiFormat GetFormat() const noexcept override { return m_format; }
    u32       GetImageCount() const noexcept override { return m_imageCount; }

    RhiResult AcquireNextImage(u32& outImageIndex) noexcept override;
    RhiResult Present(u32 imageIndex) noexcept override;
    RhiResult Resize(u32 newWidth, u32 newHeight) noexcept override;

private:
    u32       m_width        = 0;
    u32       m_height       = 0;
    RhiFormat m_format       = RhiFormat::BGRA8_SRGB;
    u32       m_imageCount   = 3;
    u32       m_currentImage = 0;
};

class NullRhiDevice final : public IRhiDevice {
public:
    explicit NullRhiDevice(const RhiDeviceDesc& desc) noexcept;
    ~NullRhiDevice() override;

    RhiBackend       GetBackend() const noexcept override { return RhiBackend::Null; }
    GpuCapabilities  GetGpuCapabilities() const noexcept override { return m_gpuCaps; }
    RhiResourceStats GetResourceStats() const noexcept override;

    std::unique_ptr<IRhiSwapchain> CreateSwapchain(const RhiSwapchainDesc& desc) noexcept override;

    RhiBufferHandle   CreateBuffer(const RhiBufferDesc& desc) noexcept override;
    void              DestroyBuffer(RhiBufferHandle handle) noexcept override;
    bool              UploadBufferData(RhiBufferHandle handle,
                                       const void* data,
                                       usize sizeBytes,
                                       usize offsetBytes) noexcept override;

    RhiTextureHandle  CreateTexture(const RhiTextureDesc& desc) noexcept override;
    void              DestroyTexture(RhiTextureHandle handle) noexcept override;

    RhiShaderHandle   CreateShader(const RhiShaderDesc& desc) noexcept override;
    void              DestroyShader(RhiShaderHandle handle) noexcept override;

    RhiPipelineHandle CreateGraphicsPipeline(const RhiGraphicsPipelineDesc& desc) noexcept override;
    void              DestroyPipeline(RhiPipelineHandle handle) noexcept override;

    IRhiCommandList*  BeginCommandList() noexcept override;
    bool              SubmitCommandList(IRhiCommandList* cmdList,
                                        IRhiSwapchain* swapchain,
                                        u32 swapchainImageIndex) noexcept override;
    void              WaitIdle() noexcept override;

private:
    struct NullBufferEntry {
        usize          sizeBytes = 0;
        RhiBufferUsage usage     = RhiBufferUsage::None;
    };

    struct NullTextureEntry {
        u32       width     = 0;
        u32       height    = 0;
        RhiFormat format    = RhiFormat::Unknown;
        usize     estBytes  = 0;
    };

    struct NullShaderEntry {
        RhiShaderStage stage     = RhiShaderStage::Vertex;
        usize          wordCount = 0;
    };

    struct NullPipelineEntry {
        RhiShaderHandle vertexShader{};
        RhiShaderHandle fragmentShader{};
    };

    GpuCapabilities m_gpuCaps{};
    usize           m_allocatedGpuBytes = 0;
    NullRhiCommandList m_commandList{};

    rhi::detail::HandlePool<NullBufferEntry, RhiBufferHandle>     m_buffers{};
    rhi::detail::HandlePool<NullTextureEntry, RhiTextureHandle>   m_textures{};
    rhi::detail::HandlePool<NullShaderEntry, RhiShaderHandle>     m_shaders{};
    rhi::detail::HandlePool<NullPipelineEntry, RhiPipelineHandle> m_pipelines{};
};

} // namespace ixion