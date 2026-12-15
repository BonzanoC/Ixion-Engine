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

private:
    static constexpr u32 kSlotCount = VulkanSwapchain::kMaxFramesInFlight;

    VulkanDevice&                       m_device;
    VkCommandPool                       m_commandPool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, kSlotCount> m_commandBuffers{};
    VkFence                             m_immediateFence = VK_NULL_HANDLE;
    u32                                 m_currentSlot    = 0;
    bool                                m_recording      = false;
    bool                                m_closed         = false;
    bool                                m_inRenderPass   = false;
};

} // namespace ixion