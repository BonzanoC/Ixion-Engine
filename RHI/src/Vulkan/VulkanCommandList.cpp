#include "VulkanCommandList.h"
#include "VulkanDevice.h"
#include "VulkanHelpers.h"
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

    const bool swapchainHasDepth = vkSwapchain->HasDepthBuffer();
    if (desc.depth.enableDepth && !swapchainHasDepth) {
        IX_LOG_ERROR("Vulkan", "BeginRenderPass: depth requested on a swapchain created without depth buffer.");
        return;
    }

    VkRenderPass renderPass = VK_NULL_HANDLE;
    if (swapchainHasDepth) {
        const RhiLoadOp  depthLoadOp  = desc.depth.enableDepth ? desc.depth.depthLoadOp : RhiLoadOp::DontCare;
        const RhiStoreOp depthStoreOp = desc.depth.enableDepth ? desc.depth.depthStoreOp : RhiStoreOp::DontCare;
        renderPass = m_device.GetOrCreateRenderPass(vkSwapchain->GetVkFormat(),
                                                    vkSwapchain->GetVkDepthFormat(),
                                                    desc.colorLoadOp,
                                                    desc.colorStoreOp,
                                                    depthLoadOp,
                                                    depthStoreOp);
    } else {
        renderPass = m_device.GetOrCreateRenderPass(
            vkSwapchain->GetVkFormat(), VK_FORMAT_UNDEFINED, desc.colorLoadOp, desc.colorStoreOp);
    }

    VkFramebuffer framebuffer = vkSwapchain->GetFramebuffer(desc.swapchainImageIndex);
    if (renderPass == VK_NULL_HANDLE || framebuffer == VK_NULL_HANDLE) {
        IX_LOG_ERROR("Vulkan", "BeginRenderPass: invalid renderPass or framebuffer.");
        return;
    }

    VkClearValue clearValues[2]{};
    clearValues[0].color.float32[0] = desc.clearColor.r;
    clearValues[0].color.float32[1] = desc.clearColor.g;
    clearValues[0].color.float32[2] = desc.clearColor.b;
    clearValues[0].color.float32[3] = desc.clearColor.a;
    clearValues[1].depthStencil     = {desc.depth.clearDepth, 0U};

    VkRenderPassBeginInfo rpBegin{};
    rpBegin.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpBegin.renderPass        = renderPass;
    rpBegin.framebuffer       = framebuffer;
    rpBegin.renderArea.offset = {0, 0};
    rpBegin.renderArea.extent = vkSwapchain->GetVkExtent();
    if (swapchainHasDepth) {
        rpBegin.clearValueCount = 2;
        rpBegin.pClearValues    = clearValues;
    } else if (desc.colorLoadOp == RhiLoadOp::Clear) {
        rpBegin.clearValueCount = 1;
        rpBegin.pClearValues    = clearValues;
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

bool VulkanCommandList::BindDescriptorSet(u32 setIndex,
                                          RhiPipelineHandle pipeline,
                                          RhiDescriptorSetHandle set) noexcept {
    if (!m_recording) {
        return false;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(pipeline);
    if (pipeEntry == nullptr || pipeEntry->pipelineLayout == VK_NULL_HANDLE ||
        setIndex >= pipeEntry->descriptorSetLayoutCount) {
        return false;
    }

    const VulkanDescriptorSetEntry* setEntry = m_device.GetDescriptorSetEntry(set);
    if (setEntry == nullptr || setEntry->set == VK_NULL_HANDLE) {
        return false;
    }

    if (m_device.GetDescriptorSetLayoutEntry(setEntry->layoutHandle) == nullptr ||
        setEntry->layoutHandle != pipeEntry->descriptorSetLayouts[setIndex]) {
        return false;
    }

    vkCmdBindDescriptorSets(m_commandBuffers[m_currentSlot],
                            VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeEntry->pipelineLayout,
                            setIndex,
                            1,
                            &setEntry->set,
                            0,
                            nullptr);
    return true;
}

bool VulkanCommandList::PushConstants(RhiPipelineHandle pipeline,
                                      RhiShaderStageFlags stages,
                                      u32 offset,
                                      u32 size,
                                      const void* data) noexcept {
    if (!m_recording || data == nullptr || !rhi::vk::IsValidPushConstantRange(stages, offset, size)) {
        return false;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(pipeline);
    if (pipeEntry == nullptr || pipeEntry->pipelineLayout == VK_NULL_HANDLE) {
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
    if (!covered) {
        return false;
    }

    vkCmdPushConstants(m_commandBuffers[m_currentSlot],
                       pipeEntry->pipelineLayout,
                       rhi::vk::ToVkShaderStageFlags(stages),
                       offset,
                       size,
                       data);
    return true;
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