#pragma once

#include "ixion/rhi/IRhiDevice.h"
#include "../HandlePool.h"

namespace ixion {

class NullRhiDevice;

class NullRhiCommandList final : public IRhiCommandList {
public:
    explicit NullRhiCommandList(const NullRhiDevice* device = nullptr) noexcept
        : m_device(device) {}

    bool Begin() noexcept override;
    bool End() noexcept override;

    void BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept override;
    void EndRenderPass() noexcept override;

    void SetViewport(const RhiViewport& viewport) noexcept override;
    void SetScissor(const RhiRect2D& scissor) noexcept override;

    void BindPipeline(RhiPipelineHandle pipeline) noexcept override;
    bool BindDescriptorSet(u32 setIndex,
                           RhiPipelineHandle pipeline,
                           RhiDescriptorSetHandle set) noexcept override;
    bool PushConstants(RhiPipelineHandle pipeline,
                       RhiShaderStageFlags stages,
                       u32 offset,
                       u32 size,
                       const void* data) noexcept override;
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
    const NullRhiDevice* m_device       = nullptr;
    bool                 m_recording    = false;
    bool                 m_closed       = false;
    bool                 m_inRenderPass = false;
    u32                  m_drawCount    = 0;
};

class NullRhiSwapchain final : public IRhiSwapchain {
public:
    static constexpr u32 kMaxFramesInFlight = 2;

    explicit NullRhiSwapchain(const RhiSwapchainDesc& desc) noexcept;

    u32       GetWidth() const noexcept override { return m_width; }
    u32       GetHeight() const noexcept override { return m_height; }
    RhiFormat GetFormat() const noexcept override { return m_format; }
    RhiFormat GetDepthFormat() const noexcept override { return m_depthFormat; }
    bool      HasDepthBuffer() const noexcept override { return m_hasDepth; }
    u32       GetImageCount() const noexcept override { return m_imageCount; }
    u32       GetCurrentFrameIndex() const noexcept override { return m_currentFrame; }
    u32       GetMaxFramesInFlight() const noexcept override { return kMaxFramesInFlight; }

    RhiResult AcquireNextImage(u32& outImageIndex) noexcept override;
    RhiResult Present(u32 imageIndex) noexcept override;
    RhiResult Resize(u32 newWidth, u32 newHeight) noexcept override;

private:
    u32       m_width        = 0;
    u32       m_height       = 0;
    RhiFormat m_format       = RhiFormat::BGRA8_SRGB;
    bool      m_hasDepth     = false;
    RhiFormat m_depthFormat  = RhiFormat::Unknown;
    u32       m_imageCount   = 3;
    u32       m_currentImage = 0;
    u32       m_currentFrame = 0;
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
    bool              UploadTextureData(RhiTextureHandle handle,
                                        const void* data,
                                        usize sizeBytes,
                                        u32 width,
                                        u32 height,
                                        RhiFormat format) noexcept override;

    RhiSamplerHandle             CreateSampler(const RhiSamplerDesc& desc) noexcept override;
    void                         DestroySampler(RhiSamplerHandle handle) noexcept override;

    RhiDescriptorSetLayoutHandle CreateDescriptorSetLayout(const RhiDescriptorSetLayoutDesc& desc) noexcept override;
    void                         DestroyDescriptorSetLayout(RhiDescriptorSetLayoutHandle handle) noexcept override;

    RhiDescriptorSetHandle       CreateDescriptorSet(RhiDescriptorSetLayoutHandle layout) noexcept override;
    void                         DestroyDescriptorSet(RhiDescriptorSetHandle handle) noexcept override;
    bool                         UpdateDescriptorSet(const RhiDescriptorWrite& write) noexcept override;

    RhiShaderHandle   CreateShader(const RhiShaderDesc& desc) noexcept override;
    void              DestroyShader(RhiShaderHandle handle) noexcept override;

    RhiPipelineHandle CreateGraphicsPipeline(const RhiGraphicsPipelineDesc& desc) noexcept override;
    void              DestroyPipeline(RhiPipelineHandle handle) noexcept override;

    IRhiCommandList*  BeginCommandList() noexcept override;
    bool              SubmitCommandList(IRhiCommandList* cmdList,
                                        IRhiSwapchain* swapchain,
                                        u32 swapchainImageIndex) noexcept override;
    void              WaitIdle() noexcept override;

    bool ValidateBindDescriptorSet(u32 setIndex,
                                   RhiPipelineHandle pipeline,
                                   RhiDescriptorSetHandle set) const noexcept;
    bool ValidatePushConstants(RhiPipelineHandle pipeline,
                               RhiShaderStageFlags stages,
                               u32 offset,
                               u32 size,
                               const void* data) const noexcept;

private:
    struct NullBufferEntry {
        usize          sizeBytes = 0;
        RhiBufferUsage usage     = RhiBufferUsage::None;
    };

    struct NullTextureEntry {
        u32             width     = 0;
        u32             height    = 0;
        u32             mipLevels = 1;
        RhiFormat       format    = RhiFormat::Unknown;
        RhiTextureUsage usage     = RhiTextureUsage::None;
        usize           estBytes  = 0;
    };

    struct NullSamplerEntry {
        RhiFilterMode  minFilter     = RhiFilterMode::Linear;
        RhiFilterMode  magFilter     = RhiFilterMode::Linear;
        RhiAddressMode addressU      = RhiAddressMode::Repeat;
        RhiAddressMode addressV      = RhiAddressMode::Repeat;
        RhiAddressMode addressW      = RhiAddressMode::Repeat;
        f32            maxAnisotropy = 0.0f;
    };

    struct NullDescriptorSetLayoutEntry {
        std::array<RhiDescriptorBinding, kMaxDescriptorBindingsPerSet> bindings{};
        u32 bindingCount = 0;
    };

    struct NullDescriptorSetEntry {
        RhiDescriptorSetLayoutHandle layout{};
    };

    struct NullShaderEntry {
        RhiShaderStage stage     = RhiShaderStage::Vertex;
        usize          wordCount = 0;
    };

    struct NullPipelineEntry {
        RhiShaderHandle vertexShader{};
        RhiShaderHandle fragmentShader{};
        std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline> descriptorSetLayouts{};
        u32 descriptorSetLayoutCount = 0;
        std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline> pushConstantRanges{};
        u32 pushConstantRangeCount = 0;
    };

    GpuCapabilities    m_gpuCaps{};
    usize              m_allocatedGpuBytes = 0;
    NullRhiCommandList m_commandList;

    rhi::detail::HandlePool<NullBufferEntry, RhiBufferHandle>                       m_buffers{};
    rhi::detail::HandlePool<NullTextureEntry, RhiTextureHandle>                     m_textures{};
    rhi::detail::HandlePool<NullSamplerEntry, RhiSamplerHandle>                     m_samplers{};
    rhi::detail::HandlePool<NullDescriptorSetLayoutEntry, RhiDescriptorSetLayoutHandle> m_descriptorSetLayouts{};
    rhi::detail::HandlePool<NullDescriptorSetEntry, RhiDescriptorSetHandle>         m_descriptorSets{};
    rhi::detail::HandlePool<NullShaderEntry, RhiShaderHandle>                       m_shaders{};
    rhi::detail::HandlePool<NullPipelineEntry, RhiPipelineHandle>                   m_pipelines{};
};

} // namespace ixion