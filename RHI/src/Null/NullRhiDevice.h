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
    void DrawMeshTasks(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept override;

    void DrawIndexedIndirect(RhiBufferHandle indirectBuffer,
                             usize offsetBytes,
                             u32 drawCount,
                             u32 strideBytes) noexcept override;
    void DrawIndexedIndirectCount(RhiBufferHandle indirectBuffer,
                                  usize offsetBytes,
                                  RhiBufferHandle countBuffer,
                                  usize countBufferOffsetBytes,
                                  u32 maxDrawCount,
                                  u32 strideBytes) noexcept override;
    void DrawMeshTasksIndirect(RhiBufferHandle indirectBuffer,
                               usize offsetBytes,
                               u32 drawCount,
                               u32 strideBytes) noexcept override;
    void DrawMeshTasksIndirectCount(RhiBufferHandle indirectBuffer,
                                    usize offsetBytes,
                                    RhiBufferHandle countBuffer,
                                    usize countBufferOffsetBytes,
                                    u32 maxDrawCount,
                                    u32 strideBytes) noexcept override;

    void SetDepthBias(f32 constantFactor, f32 clamp, f32 slopeFactor) noexcept override;

    bool BindComputePipeline(RhiPipelineHandle pipeline) noexcept override;
    bool BindComputeDescriptorSet(u32 setIndex,
                                  RhiPipelineHandle pipeline,
                                  RhiDescriptorSetHandle set) noexcept override;
    bool Dispatch(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept override;

    bool BufferBarrier(std::span<const RhiBufferBarrier> barriers) noexcept override;
    bool TextureBarrier(std::span<const RhiTextureBarrier> barriers) noexcept override;

    bool FillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes, u32 value) noexcept override;
    bool CopyBuffer(RhiBufferHandle src,
                    usize srcOffset,
                    RhiBufferHandle dst,
                    usize dstOffset,
                    usize sizeBytes) noexcept override;

    bool ResetQueryPool(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) noexcept override;
    bool WriteTimestamp(RhiQueryPoolHandle pool,
                        u32 queryIndex,
                        RhiPipelineStageFlags stage) noexcept override;

    void BeginDebugLabel(const char* name,
                         f32 r,
                         f32 g,
                         f32 b,
                         f32 a) noexcept override;
    void EndDebugLabel() noexcept override;

    bool IsRecording() const noexcept { return m_recording; }
    bool IsSubmittedReady() const noexcept { return m_closed && !m_inRenderPass; }
    u32  GetRecordedDrawCount() const noexcept { return m_drawCount; }
    u32  GetRecordedMeshTaskCount() const noexcept { return m_meshTaskCount; }
    u32  GetRecordedIndirectDrawCount() const noexcept { return m_indirectDrawCount; }
    u32  GetDebugLabelDepth() const noexcept { return m_debugLabelDepth; }
    u32  GetRecordedDebugLabelCount() const noexcept { return m_recordedDebugLabelCount; }
    void MarkSubmitted() noexcept { m_closed = false; }

private:
    const NullRhiDevice* m_device                  = nullptr;
    bool                 m_recording               = false;
    bool                 m_closed                  = false;
    bool                 m_inRenderPass            = false;
    u32                  m_drawCount               = 0;
    u32                  m_meshTaskCount           = 0;
    u32                  m_indirectDrawCount       = 0;
    u32                  m_debugLabelDepth         = 0;
    u32                  m_recordedDebugLabelCount = 0;
    RhiPipelineHandle    m_boundGraphicsPipeline{};
    RhiPipelineHandle    m_boundComputePipeline{};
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
    bool              ReadbackBufferData(RhiBufferHandle handle,
                                         void* outData,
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
    bool              UploadTextureMipData(RhiTextureHandle handle,
                                           u32 mipLevel,
                                           u32 arrayLayer,
                                           const void* data,
                                           usize sizeBytes) noexcept override;
    bool              ReadbackTextureData(RhiTextureHandle handle,
                                          void* outData,
                                          usize sizeBytes,
                                          RhiTextureLayout currentLayout) noexcept override;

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
    RhiPipelineHandle CreateComputePipeline(const RhiComputePipelineDesc& desc) noexcept override;
    RhiPipelineHandle CreateMeshPipeline(const RhiMeshPipelineDesc& desc) noexcept override;
    void              DestroyPipeline(RhiPipelineHandle handle) noexcept override;

    RhiQueryPoolHandle CreateTimestampQueryPool(const RhiQueryPoolDesc& desc) noexcept override;
    void               DestroyQueryPool(RhiQueryPoolHandle handle) noexcept override;
    bool               ResolveTimestampQueries(RhiQueryPoolHandle pool,
                                               u32 firstQuery,
                                               u32 queryCount,
                                               std::span<u64> outTimestamps) noexcept override;

    IRhiCommandList*  BeginCommandList() noexcept override;
    bool              SubmitCommandList(IRhiCommandList* cmdList,
                                        IRhiSwapchain* swapchain,
                                        u32 swapchainImageIndex) noexcept override;
    void              WaitIdle() noexcept override;

    bool IsPipelineBindPoint(RhiPipelineHandle pipeline, RhiPipelineBindPoint expectedBindPoint) const noexcept;
    bool IsMeshPipeline(RhiPipelineHandle pipeline) const noexcept;
    bool ValidateBindDescriptorSet(u32 setIndex,
                                   RhiPipelineHandle pipeline,
                                   RhiDescriptorSetHandle set,
                                   RhiPipelineBindPoint expectedBindPoint) const noexcept;
    bool ValidatePushConstants(RhiPipelineHandle pipeline,
                               RhiShaderStageFlags stages,
                               u32 offset,
                               u32 size,
                               const void* data) const noexcept;
    bool ValidateOffscreenRenderPass(const RhiRenderPassBeginDesc& desc) const noexcept;
    bool ValidateBufferBarrier(const RhiBufferBarrier& barrier) const noexcept;
    bool ValidateTextureBarrier(const RhiTextureBarrier& barrier) const noexcept;
    bool ValidateFillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes) const noexcept;
    bool ValidateCopyBuffer(RhiBufferHandle src,
                            usize srcOffset,
                            RhiBufferHandle dst,
                            usize dstOffset,
                            usize sizeBytes) const noexcept;
    bool ValidateQueryPoolRange(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) const noexcept;
    bool ValidateWriteTimestamp(RhiQueryPoolHandle pool, u32 queryIndex) const noexcept;
    bool ValidateIndirectBufferRange(RhiBufferHandle buffer,
                                     usize offsetBytes,
                                     u32 drawCount,
                                     u32 strideBytes,
                                     usize commandSizeBytes) const noexcept;
    bool ValidateIndirectCountBuffer(RhiBufferHandle countBuffer,
                                     usize countBufferOffsetBytes) const noexcept;

private:
    struct NullBufferEntry {
        usize          sizeBytes   = 0;
        RhiBufferUsage usage       = RhiBufferUsage::None;
        RhiMemoryUsage memoryUsage = RhiMemoryUsage::GpuOnly;
    };

    struct NullTextureEntry {
        u32             width       = 0;
        u32             height      = 0;
        u32             mipLevels   = 1;
        RhiFormat       format      = RhiFormat::Unknown;
        RhiTextureUsage usage       = RhiTextureUsage::None;
        RhiTextureType  type        = RhiTextureType::Texture2D;
        u32             arrayLayers = 1;
        usize           estBytes    = 0;
    };

    struct NullSamplerEntry {
        RhiFilterMode  minFilter     = RhiFilterMode::Linear;
        RhiFilterMode  magFilter     = RhiFilterMode::Linear;
        RhiAddressMode addressU      = RhiAddressMode::Repeat;
        RhiAddressMode addressV      = RhiAddressMode::Repeat;
        RhiAddressMode addressW      = RhiAddressMode::Repeat;
        f32            maxAnisotropy = 0.0f;
        bool           compareEnable = false;
        RhiCompareOp   compareOp     = RhiCompareOp::LessOrEqual;
    };

    struct NullDescriptorSetLayoutEntry {
        std::array<RhiDescriptorBinding, kMaxDescriptorBindingsPerSet> bindings{};
        u32  bindingCount        = 0;
        bool updateAfterBindPool = false;
    };

    struct NullDescriptorSetEntry {
        RhiDescriptorSetLayoutHandle layout{};
    };

    struct NullShaderEntry {
        RhiShaderStage stage     = RhiShaderStage::Vertex;
        usize          wordCount = 0;
    };

    struct NullPipelineEntry {
        RhiPipelineBindPoint bindPoint      = RhiPipelineBindPoint::Graphics;
        bool                 isMeshPipeline = false;
        RhiShaderHandle      vertexShader{};
        RhiShaderHandle      taskShader{};
        RhiShaderHandle      meshShader{};
        RhiShaderHandle      fragmentShader{};
        RhiShaderHandle      computeShader{};
        std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline> descriptorSetLayouts{};
        u32 descriptorSetLayoutCount = 0;
        std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline> pushConstantRanges{};
        u32 pushConstantRangeCount = 0;
    };

    struct NullQueryPoolEntry {
        u32 queryCount = 0;
    };

    GpuCapabilities    m_gpuCaps{};
    usize              m_allocatedGpuBytes = 0;
    NullRhiCommandList m_commandList;

    rhi::detail::HandlePool<NullBufferEntry, RhiBufferHandle>                           m_buffers{};
    rhi::detail::HandlePool<NullTextureEntry, RhiTextureHandle>                         m_textures{};
    rhi::detail::HandlePool<NullSamplerEntry, RhiSamplerHandle>                         m_samplers{};
    rhi::detail::HandlePool<NullDescriptorSetLayoutEntry, RhiDescriptorSetLayoutHandle> m_descriptorSetLayouts{};
    rhi::detail::HandlePool<NullDescriptorSetEntry, RhiDescriptorSetHandle>             m_descriptorSets{};
    rhi::detail::HandlePool<NullShaderEntry, RhiShaderHandle>                           m_shaders{};
    rhi::detail::HandlePool<NullPipelineEntry, RhiPipelineHandle>                       m_pipelines{};
    rhi::detail::HandlePool<NullQueryPoolEntry, RhiQueryPoolHandle>                     m_queryPools{};
};

} // namespace ixion