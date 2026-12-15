#include "VulkanCommandList.h"
#include "VulkanDevice.h"
#include "ixion/core/Log.h"

namespace ixion {

VulkanCommandList::VulkanCommandList(VulkanDevice& device) noexcept
    : m_device(device)
{
    VkDevice vkDev = m_device.GetVkDevice();
    if (vkDev == VK_NULL_HANDLE) {
        return;
    }

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_device.GetGraphicsQueueFamily();

    if (vkCreateCommandPool(vkDev, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to create graphics command pool for VulkanCommandList.");
        return;
    }

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_commandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = kSlotCount;

    if (vkAllocateCommandBuffers(vkDev, &allocInfo, m_commandBuffers.data()) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to allocate graphics command buffers.");
        vkDestroyCommandPool(vkDev, m_commandPool, nullptr);
        m_commandPool = VK_NULL_HANDLE;
        return;
    }

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(vkDev, &fenceInfo, nullptr, &m_immediateFence) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to create immediate submit fence.");
        vkDestroyCommandPool(vkDev, m_commandPool, nullptr);
        m_commandPool = VK_NULL_HANDLE;
        return;
    }
}

VulkanCommandList::~VulkanCommandList() {
    VkDevice vkDev = m_device.GetVkDevice();
    if (vkDev == VK_NULL_HANDLE) {
        return;
    }

    if (m_immediateFence != VK_NULL_HANDLE) {
        vkDestroyFence(vkDev, m_immediateFence, nullptr);
        m_immediateFence = VK_NULL_HANDLE;
    }
    if (m_commandPool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(vkDev, m_commandPool, nullptr);
        m_commandPool = VK_NULL_HANDLE;
    }
}

void VulkanCommandList::MarkSubmitted(bool advanceSlot) noexcept {
    m_closed = false;
    if (advanceSlot) {
        m_currentSlot = (m_currentSlot + 1U) % kSlotCount;
    }
}

bool VulkanCommandList::Begin() noexcept {
    if (!IsValid() || m_recording) {
        return false;
    }

    VkCommandBuffer cmd = m_commandBuffers[m_currentSlot];
    if (vkResetCommandBuffer(cmd, 0) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkResetCommandBuffer failed.");
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkBeginCommandBuffer failed.");
        return false;
    }

    m_recording    = true;
    m_closed       = false;
    m_inRenderPass = false;
    return true;
}

bool VulkanCommandList::End() noexcept {
    if (!m_recording || m_inRenderPass) {
        return false;
    }

    VkCommandBuffer cmd = m_commandBuffers[m_currentSlot];
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkEndCommandBuffer failed.");
        return false;
    }

    m_recording = false;
    m_closed    = true;
    return true;
}

void VulkanCommandList::BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept {
    if (!m_recording || m_inRenderPass || desc.swapchain == nullptr) {
        return;
    }

    auto* vkSwapchain = static_cast<VulkanSwapchain*>(desc.swapchain);
    if (desc.swapchainImageIndex >= vkSwapchain->GetImageCount()) {
        IX_LOG_ERROR("Vulkan", "BeginRenderPass: swapchainImageIndex out of range.");
        return;
    }

    VkRenderPass renderPass = m_device.GetOrCreateRenderPass(
        vkSwapchain->GetVkFormat(),
        VK_FORMAT_UNDEFINED,
        desc.colorLoadOp,
        desc.colorStoreOp);
    VkFramebuffer framebuffer = vkSwapchain->GetFramebuffer(desc.swapchainImageIndex);
    if (renderPass == VK_NULL_HANDLE || framebuffer == VK_NULL_HANDLE) {
        IX_LOG_ERROR("Vulkan", "BeginRenderPass: invalid renderPass or framebuffer.");
        return;
    }

    VkClearValue clearValue{};
    clearValue.color.float32[0] = desc.clearColor.r;
    clearValue.color.float32[1] = desc.clearColor.g;
    clearValue.color.float32[2] = desc.clearColor.b;
    clearValue.color.float32[3] = desc.clearColor.a;

    VkRenderPassBeginInfo rpBegin{};
    rpBegin.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpBegin.renderPass        = renderPass;
    rpBegin.framebuffer       = framebuffer;
    rpBegin.renderArea.offset = {0, 0};
    rpBegin.renderArea.extent = vkSwapchain->GetVkExtent();
    if (desc.colorLoadOp == RhiLoadOp::Clear) {
        rpBegin.clearValueCount = 1;
        rpBegin.pClearValues    = &clearValue;
    }

    vkCmdBeginRenderPass(m_commandBuffers[m_currentSlot], &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
    m_inRenderPass = true;
}

void VulkanCommandList::EndRenderPass() noexcept {
    if (!m_recording || !m_inRenderPass) {
        return;
    }

    vkCmdEndRenderPass(m_commandBuffers[m_currentSlot]);
    m_inRenderPass = false;
}

void VulkanCommandList::SetViewport(const RhiViewport& viewport) noexcept {
    if (!m_recording) {
        return;
    }

    VkViewport vkVp{};
    vkVp.x        = viewport.x;
    vkVp.y        = viewport.y;
    vkVp.width    = viewport.width;
    vkVp.height   = viewport.height;
    vkVp.minDepth = viewport.minDepth;
    vkVp.maxDepth = viewport.maxDepth;
    vkCmdSetViewport(m_commandBuffers[m_currentSlot], 0, 1, &vkVp);
}

void VulkanCommandList::SetScissor(const RhiRect2D& scissor) noexcept {
    if (!m_recording) {
        return;
    }

    VkRect2D vkScissor{};
    vkScissor.offset = {scissor.x, scissor.y};
    vkScissor.extent = {scissor.width, scissor.height};
    vkCmdSetScissor(m_commandBuffers[m_currentSlot], 0, 1, &vkScissor);
}

void VulkanCommandList::BindPipeline(RhiPipelineHandle pipeline) noexcept {
    if (!m_recording) {
        return;
    }

    const VulkanPipelineEntry* entry = m_device.GetPipelineEntry(pipeline);
    if (entry != nullptr && entry->pipeline != VK_NULL_HANDLE) {
        vkCmdBindPipeline(m_commandBuffers[m_currentSlot], VK_PIPELINE_BIND_POINT_GRAPHICS, entry->pipeline);
    }
}

void VulkanCommandList::BindVertexBuffer(u32 binding, RhiBufferHandle buffer, usize offsetBytes) noexcept {
    if (!m_recording) {
        return;
    }

    const VulkanBufferEntry* entry = m_device.GetBufferEntry(buffer);
    if (entry != nullptr && entry->buffer != VK_NULL_HANDLE) {
        VkBuffer     vkBuffers[] = {entry->buffer};
        VkDeviceSize vkOffsets[] = {static_cast<VkDeviceSize>(offsetBytes)};
        vkCmdBindVertexBuffers(m_commandBuffers[m_currentSlot], binding, 1, vkBuffers, vkOffsets);
    }
}

void VulkanCommandList::BindIndexBuffer(RhiBufferHandle buffer, usize offsetBytes, bool useU16) noexcept {
    if (!m_recording) {
        return;
    }

    const VulkanBufferEntry* entry = m_device.GetBufferEntry(buffer);
    if (entry != nullptr && entry->buffer != VK_NULL_HANDLE) {
        vkCmdBindIndexBuffer(m_commandBuffers[m_currentSlot],
                             entry->buffer,
                             static_cast<VkDeviceSize>(offsetBytes),
                             useU16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    }
}

void VulkanCommandList::Draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) noexcept {
    if (!m_recording || !m_inRenderPass) {
        return;
    }
    vkCmdDraw(m_commandBuffers[m_currentSlot], vertexCount, instanceCount, firstVertex, firstInstance);
}

void VulkanCommandList::DrawIndexed(u32 indexCount,
                                    u32 instanceCount,
                                    u32 firstIndex,
                                    i32 vertexOffset,
                                    u32 firstInstance) noexcept {
    if (!m_recording || !m_inRenderPass) {
        return;
    }
    vkCmdDrawIndexed(m_commandBuffers[m_currentSlot], indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

} // namespace ixion