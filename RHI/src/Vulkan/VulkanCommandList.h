#pragma once

#include "ixion/rhi/IRhiCommandList.h"
#include "VulkanSwapchain.h"

#include <array>
#include <vulkan/vulkan.h>

namespace ixion {

class VulkanDevice;

class VulkanCommandList final : public IRhiCommandList {
public:
    explicit VulkanCommandList(VulkanDevice& device) noexcept;
    ~VulkanCommandList() override;

    VulkanCommandList(const VulkanCommandList&) = delete;
    VulkanCommandList& operator=(const VulkanCommandList&) = delete;

    bool IsValid() const noexcept { return m_commandPool != VK_NULL_HANDLE && m_immediateFence != VK_NULL_HANDLE; }
    bool IsReadyToSubmit() const noexcept { return m_closed && !m_inRenderPass; }

    VkCommandBuffer GetActiveVkCommandBuffer() const noexcept { return m_commandBuffers[m_currentSlot]; }
    VkFence         GetImmediateFence() const noexcept { return m_immediateFence; }
    void            MarkSubmitted(bool advanceSlot) noexcept;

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

private:
    static constexpr u32 kSlotCount = VulkanSwapchain::kMaxFramesInFlight;

    VulkanDevice&                       m_device;
    VkCommandPool                       m_commandPool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, kSlotCount> m_commandBuffers{};
    VkFence                             m_immediateFence  = VK_NULL_HANDLE;
    u32                                 m_currentSlot     = 0;
    bool                                m_recording       = false;
    bool                                m_closed          = false;
    bool                                m_inRenderPass    = false;
    u32                                 m_debugLabelDepth = 0;
    RhiPipelineHandle                   m_boundGraphicsPipeline{};
    RhiPipelineHandle                   m_boundComputePipeline{};
};

} // namespace ixion