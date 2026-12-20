#include "VulkanCommandList.h"
#include "VulkanDevice.h"
#include "VulkanHelpers.h"
#include "ixion/core/Log.h"

#include <array>
#include <cstddef>
#include <vector>

namespace ixion {
namespace {

static_assert(sizeof(RhiDrawIndexedIndirectCommand) == sizeof(VkDrawIndexedIndirectCommand),
              "RhiDrawIndexedIndirectCommand size must match VkDrawIndexedIndirectCommand");
static_assert(offsetof(RhiDrawIndexedIndirectCommand, indexCount) == offsetof(VkDrawIndexedIndirectCommand, indexCount) &&
                  offsetof(RhiDrawIndexedIndirectCommand, instanceCount) == offsetof(VkDrawIndexedIndirectCommand, instanceCount) &&
                  offsetof(RhiDrawIndexedIndirectCommand, firstIndex) == offsetof(VkDrawIndexedIndirectCommand, firstIndex) &&
                  offsetof(RhiDrawIndexedIndirectCommand, vertexOffset) == offsetof(VkDrawIndexedIndirectCommand, vertexOffset) &&
                  offsetof(RhiDrawIndexedIndirectCommand, firstInstance) == offsetof(VkDrawIndexedIndirectCommand, firstInstance),
              "RhiDrawIndexedIndirectCommand layout must match VkDrawIndexedIndirectCommand");

#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
static_assert(sizeof(RhiDrawMeshTasksIndirectCommand) == sizeof(VkDrawMeshTasksIndirectCommandEXT),
              "RhiDrawMeshTasksIndirectCommand size must match VkDrawMeshTasksIndirectCommandEXT");
static_assert(offsetof(RhiDrawMeshTasksIndirectCommand, groupCountX) == offsetof(VkDrawMeshTasksIndirectCommandEXT, groupCountX) &&
                  offsetof(RhiDrawMeshTasksIndirectCommand, groupCountY) == offsetof(VkDrawMeshTasksIndirectCommandEXT, groupCountY) &&
                  offsetof(RhiDrawMeshTasksIndirectCommand, groupCountZ) == offsetof(VkDrawMeshTasksIndirectCommandEXT, groupCountZ),
              "RhiDrawMeshTasksIndirectCommand layout must match VkDrawMeshTasksIndirectCommandEXT");
#endif

bool ValidateIndirectBufferRange(const VulkanBufferEntry* entry,
                                 usize offsetBytes,
                                 u32 drawCount,
                                 u32 strideBytes,
                                 usize commandSizeBytes) noexcept {
    if (entry == nullptr || entry->buffer == VK_NULL_HANDLE ||
        !HasFlag(entry->usage, RhiBufferUsage::Indirect)) {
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

bool ValidateIndirectCountBuffer(const VulkanBufferEntry* entry,
                                 usize countBufferOffsetBytes) noexcept {
    if (entry == nullptr || entry->buffer == VK_NULL_HANDLE ||
        !HasFlag(entry->usage, RhiBufferUsage::Indirect)) {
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

} // namespace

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

    m_recording             = true;
    m_closed                = false;
    m_inRenderPass          = false;
    m_debugLabelDepth       = 0;
    m_boundGraphicsPipeline = {};
    m_boundComputePipeline  = {};
    return true;
}

bool VulkanCommandList::End() noexcept {
    if (!m_recording || m_inRenderPass) {
        return false;
    }

    if (m_debugLabelDepth > 0U) {
        IX_LOG_WARN("Vulkan", "VulkanCommandList::End() closing %u unclosed debug label(s).", m_debugLabelDepth);
        auto endFn = m_device.GetCmdEndDebugUtilsLabelFn();
        while (m_debugLabelDepth > 0U) {
            if (endFn != nullptr) {
                endFn(m_commandBuffers[m_currentSlot]);
            }
            --m_debugLabelDepth;
        }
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
    if (!m_recording || m_inRenderPass) {
        return;
    }

    const bool hasOffscreenAttachments = (desc.colorAttachmentCount > 0U) || desc.depthAttachment.texture.IsValid();
    if (desc.swapchain != nullptr && hasOffscreenAttachments) {
        IX_LOG_WARN("Vulkan", "BeginRenderPass rejected: cannot mix swapchain with offscreen attachments.");
        return;
    }

    if (desc.swapchain != nullptr) {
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
        return;
    }

    // Offscreen RenderPass path
    if (desc.renderWidth == 0U || desc.renderHeight == 0U ||
        desc.colorAttachmentCount > kMaxColorAttachments || !hasOffscreenAttachments) {
        IX_LOG_WARN("Vulkan", "BeginRenderPass rejected: invalid offscreen extent or attachment count.");
        return;
    }

    VulkanRenderPassKey rpKey{};
    rpKey.colorAttachmentCount = desc.colorAttachmentCount;
    rpKey.isSwapchain          = false;

    std::array<VulkanTextureEntry*, kMaxColorAttachments> colorTextures{};
    std::array<VkImageView, kMaxColorAttachments + 1U>    attachmentViews{};
    std::array<VkClearValue, kMaxColorAttachments + 1U>   clearValues{};
    u32 attachmentCount = 0;

    for (u32 i = 0; i < desc.colorAttachmentCount; ++i) {
        const RhiRenderPassColorAttachment& att = desc.colorAttachments[i];
        VulkanTextureEntry* tex = m_device.GetMutableTextureEntry(att.texture);
        if (tex == nullptr || tex->image == VK_NULL_HANDLE || tex->isDepth ||
            !HasFlag(tex->usage, RhiTextureUsage::ColorAttachment)) {
            return;
        }
        if (att.mipLevel >= tex->mipLevels || att.arrayLayer >= tex->arrayLayers) {
            return;
        }
        if (rhi::vk::MipDimension(tex->width, att.mipLevel) != desc.renderWidth ||
            rhi::vk::MipDimension(tex->height, att.mipLevel) != desc.renderHeight) {
            return;
        }

        colorTextures[i]              = tex;
        rpKey.colorFormats[i]         = tex->vkFormat;
        rpKey.colorLoadOps[i]         = att.loadOp;
        rpKey.colorStoreOps[i]        = att.storeOp;
        clearValues[i].color.float32[0] = att.clearColor.r;
        clearValues[i].color.float32[1] = att.clearColor.g;
        clearValues[i].color.float32[2] = att.clearColor.b;
        clearValues[i].color.float32[3] = att.clearColor.a;
    }

    VulkanTextureEntry* depthTex = nullptr;
    if (desc.depthAttachment.texture.IsValid()) {
        depthTex = m_device.GetMutableTextureEntry(desc.depthAttachment.texture);
        if (depthTex == nullptr || depthTex->image == VK_NULL_HANDLE || !depthTex->isDepth ||
            !HasFlag(depthTex->usage, RhiTextureUsage::DepthStencil)) {
            return;
        }
        if (desc.depthAttachment.mipLevel >= depthTex->mipLevels ||
            desc.depthAttachment.arrayLayer >= depthTex->arrayLayers) {
            return;
        }
        if (rhi::vk::MipDimension(depthTex->width, desc.depthAttachment.mipLevel) != desc.renderWidth ||
            rhi::vk::MipDimension(depthTex->height, desc.depthAttachment.mipLevel) != desc.renderHeight) {
            return;
        }

        rpKey.depthFormat   = depthTex->vkFormat;
        rpKey.depthLoadOp   = desc.depthAttachment.loadOp;
        rpKey.depthStoreOp  = desc.depthAttachment.storeOp;
        rpKey.depthReadOnly = desc.depthAttachment.readOnly;
        clearValues[desc.colorAttachmentCount].depthStencil = {desc.depthAttachment.clearDepth, 0U};
    }

    // Request subresource views (mipCount=1, layerCount=1) after all validations succeeded
    for (u32 i = 0; i < desc.colorAttachmentCount; ++i) {
        const RhiRenderPassColorAttachment& att = desc.colorAttachments[i];
        VkImageView view = m_device.GetOrCreateTextureSubresourceView(
            *colorTextures[i], VK_IMAGE_VIEW_TYPE_2D, att.mipLevel, 1U, att.arrayLayer, 1U);
        if (view == VK_NULL_HANDLE) {
            return;
        }
        attachmentViews[attachmentCount++] = view;
    }
    if (depthTex != nullptr) {
        VkImageView depthView = m_device.GetOrCreateTextureSubresourceView(
            *depthTex, VK_IMAGE_VIEW_TYPE_2D, desc.depthAttachment.mipLevel, 1U, desc.depthAttachment.arrayLayer, 1U);
        if (depthView == VK_NULL_HANDLE) {
            return;
        }
        attachmentViews[attachmentCount++] = depthView;
    }

    VkRenderPass renderPass = m_device.GetOrCreateOffscreenRenderPass(rpKey);
    if (renderPass == VK_NULL_HANDLE) {
        return;
    }

    VkFramebuffer framebuffer = m_device.GetOrCreateOffscreenFramebuffer(
        renderPass,
        desc.renderWidth,
        desc.renderHeight,
        std::span<const VkImageView>(attachmentViews.data(), attachmentCount));
    if (framebuffer == VK_NULL_HANDLE) {
        return;
    }

    VkRenderPassBeginInfo rpBegin{};
    rpBegin.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpBegin.renderPass        = renderPass;
    rpBegin.framebuffer       = framebuffer;
    rpBegin.renderArea.offset = {0, 0};
    rpBegin.renderArea.extent = {desc.renderWidth, desc.renderHeight};
    rpBegin.clearValueCount   = attachmentCount;
    rpBegin.pClearValues      = clearValues.data();

    vkCmdBeginRenderPass(m_commandBuffers[m_currentSlot], &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
    m_inRenderPass = true;

    for (u32 i = 0; i < desc.colorAttachmentCount; ++i) {
        if (colorTextures[i]->mipLevels == 1U && colorTextures[i]->arrayLayers == 1U) {
            colorTextures[i]->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
    }
    if (depthTex != nullptr && depthTex->mipLevels == 1U && depthTex->arrayLayers == 1U) {
        depthTex->layout = desc.depthAttachment.readOnly
                               ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                               : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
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
    if (entry == nullptr || entry->pipeline == VK_NULL_HANDLE || entry->bindPoint != RhiPipelineBindPoint::Graphics) {
        m_boundGraphicsPipeline = {};
        return;
    }
    vkCmdBindPipeline(m_commandBuffers[m_currentSlot], VK_PIPELINE_BIND_POINT_GRAPHICS, entry->pipeline);
    m_boundGraphicsPipeline = pipeline;
}

bool VulkanCommandList::BindDescriptorSet(u32 setIndex,
                                          RhiPipelineHandle pipeline,
                                          RhiDescriptorSetHandle set) noexcept {
    if (!m_recording) {
        return false;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(pipeline);
    if (pipeEntry == nullptr || pipeEntry->pipelineLayout == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Graphics ||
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

void VulkanCommandList::DrawMeshTasks(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept {
#if !defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    (void)groupCountX;
    (void)groupCountY;
    (void)groupCountZ;
    return;
#else
    if (!m_recording || !m_inRenderPass || groupCountX == 0U || groupCountY == 0U || groupCountZ == 0U) {
        return;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(m_boundGraphicsPipeline);
    if (pipeEntry == nullptr || pipeEntry->pipeline == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Graphics || !pipeEntry->isMeshPipeline) {
        return;
    }

    const PFN_vkCmdDrawMeshTasksEXT drawMeshFn = m_device.GetCmdDrawMeshTasksFn();
    if (drawMeshFn == nullptr) {
        return;
    }

    drawMeshFn(m_commandBuffers[m_currentSlot], groupCountX, groupCountY, groupCountZ);
#endif
}

void VulkanCommandList::DrawIndexedIndirect(RhiBufferHandle indirectBuffer,
                                            usize offsetBytes,
                                            u32 drawCount,
                                            u32 strideBytes) noexcept {
    if (!m_recording || !m_inRenderPass) {
        return;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(m_boundGraphicsPipeline);
    if (pipeEntry == nullptr || pipeEntry->pipeline == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Graphics || pipeEntry->isMeshPipeline) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirect rejected: valid non-mesh graphics pipeline must be bound.");
        return;
    }

    const VulkanBufferEntry* indirectEntry = m_device.GetBufferEntry(indirectBuffer);
    if (!ValidateIndirectBufferRange(indirectEntry, offsetBytes, drawCount, strideBytes,
                                     sizeof(RhiDrawIndexedIndirectCommand))) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirect rejected: invalid indirect buffer, alignment, stride, or range.");
        return;
    }

    VkCommandBuffer cmd = m_commandBuffers[m_currentSlot];
    if (drawCount > 1U && !m_device.SupportsMultiDrawIndirect()) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirect: multiDrawIndirect unsupported; falling back to %u single-draw calls.",
                    drawCount);
        for (u32 i = 0U; i < drawCount; ++i) {
            const VkDeviceSize drawOffset =
                static_cast<VkDeviceSize>(offsetBytes) +
                static_cast<VkDeviceSize>(i) * static_cast<VkDeviceSize>(strideBytes);
            vkCmdDrawIndexedIndirect(cmd, indirectEntry->buffer, drawOffset, 1U, strideBytes);
        }
        return;
    }

    vkCmdDrawIndexedIndirect(cmd,
                             indirectEntry->buffer,
                             static_cast<VkDeviceSize>(offsetBytes),
                             drawCount,
                             strideBytes);
}

void VulkanCommandList::DrawIndexedIndirectCount(RhiBufferHandle indirectBuffer,
                                                 usize offsetBytes,
                                                 RhiBufferHandle countBuffer,
                                                 usize countBufferOffsetBytes,
                                                 u32 maxDrawCount,
                                                 u32 strideBytes) noexcept {
    if (!m_recording || !m_inRenderPass) {
        return;
    }

    if (!m_device.GetGpuCapabilities().supportsDrawIndirectCount) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirectCount rejected: GPU does not support drawIndirectCount.");
        return;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(m_boundGraphicsPipeline);
    if (pipeEntry == nullptr || pipeEntry->pipeline == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Graphics || pipeEntry->isMeshPipeline) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirectCount rejected: valid non-mesh graphics pipeline must be bound.");
        return;
    }

    const VulkanBufferEntry* indirectEntry = m_device.GetBufferEntry(indirectBuffer);
    if (!ValidateIndirectBufferRange(indirectEntry, offsetBytes, maxDrawCount, strideBytes,
                                     sizeof(RhiDrawIndexedIndirectCommand))) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirectCount rejected: invalid indirect buffer, alignment, stride, or range.");
        return;
    }

    const VulkanBufferEntry* countEntry = m_device.GetBufferEntry(countBuffer);
    if (!ValidateIndirectCountBuffer(countEntry, countBufferOffsetBytes)) {
        IX_LOG_WARN("Vulkan", "DrawIndexedIndirectCount rejected: invalid count buffer, alignment, or range.");
        return;
    }

    vkCmdDrawIndexedIndirectCount(m_commandBuffers[m_currentSlot],
                                  indirectEntry->buffer,
                                  static_cast<VkDeviceSize>(offsetBytes),
                                  countEntry->buffer,
                                  static_cast<VkDeviceSize>(countBufferOffsetBytes),
                                  maxDrawCount,
                                  strideBytes);
}

void VulkanCommandList::DrawMeshTasksIndirect(RhiBufferHandle indirectBuffer,
                                              usize offsetBytes,
                                              u32 drawCount,
                                              u32 strideBytes) noexcept {
#if !defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    (void)indirectBuffer;
    (void)offsetBytes;
    (void)drawCount;
    (void)strideBytes;
    IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirect unavailable: VK_EXT_mesh_shader headers not present.");
    return;
#else
    if (!m_recording || !m_inRenderPass) {
        return;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(m_boundGraphicsPipeline);
    if (pipeEntry == nullptr || pipeEntry->pipeline == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Graphics || !pipeEntry->isMeshPipeline) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirect rejected: valid mesh pipeline must be bound.");
        return;
    }

    const PFN_vkCmdDrawMeshTasksIndirectEXT drawMeshIndirectFn = m_device.GetVkCmdDrawMeshTasksIndirectEXT();
    if (drawMeshIndirectFn == nullptr) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirect unavailable: vkCmdDrawMeshTasksIndirectEXT not resolved.");
        return;
    }

    const VulkanBufferEntry* indirectEntry = m_device.GetBufferEntry(indirectBuffer);
    if (!ValidateIndirectBufferRange(indirectEntry, offsetBytes, drawCount, strideBytes,
                                     sizeof(RhiDrawMeshTasksIndirectCommand))) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirect rejected: invalid indirect buffer, alignment, stride, or range.");
        return;
    }

    VkCommandBuffer cmd = m_commandBuffers[m_currentSlot];
    if (drawCount > 1U && !m_device.SupportsMultiDrawIndirect()) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirect: multiDrawIndirect unsupported; falling back to %u single-draw calls.",
                    drawCount);
        for (u32 i = 0U; i < drawCount; ++i) {
            const VkDeviceSize drawOffset =
                static_cast<VkDeviceSize>(offsetBytes) +
                static_cast<VkDeviceSize>(i) * static_cast<VkDeviceSize>(strideBytes);
            drawMeshIndirectFn(cmd, indirectEntry->buffer, drawOffset, 1U, strideBytes);
        }
        return;
    }

    drawMeshIndirectFn(cmd,
                       indirectEntry->buffer,
                       static_cast<VkDeviceSize>(offsetBytes),
                       drawCount,
                       strideBytes);
#endif
}

void VulkanCommandList::DrawMeshTasksIndirectCount(RhiBufferHandle indirectBuffer,
                                                   usize offsetBytes,
                                                   RhiBufferHandle countBuffer,
                                                   usize countBufferOffsetBytes,
                                                   u32 maxDrawCount,
                                                   u32 strideBytes) noexcept {
#if !defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    (void)indirectBuffer;
    (void)offsetBytes;
    (void)countBuffer;
    (void)countBufferOffsetBytes;
    (void)maxDrawCount;
    (void)strideBytes;
    IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirectCount unavailable: VK_EXT_mesh_shader headers not present.");
    return;
#else
    if (!m_recording || !m_inRenderPass) {
        return;
    }

    if (!m_device.GetGpuCapabilities().supportsDrawIndirectCount) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirectCount rejected: GPU does not support drawIndirectCount.");
        return;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(m_boundGraphicsPipeline);
    if (pipeEntry == nullptr || pipeEntry->pipeline == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Graphics || !pipeEntry->isMeshPipeline) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirectCount rejected: valid mesh pipeline must be bound.");
        return;
    }

    const PFN_vkCmdDrawMeshTasksIndirectCountEXT drawMeshIndirectCountFn =
        m_device.GetVkCmdDrawMeshTasksIndirectCountEXT();
    if (drawMeshIndirectCountFn == nullptr) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirectCount unavailable: vkCmdDrawMeshTasksIndirectCountEXT not resolved.");
        return;
    }

    const VulkanBufferEntry* indirectEntry = m_device.GetBufferEntry(indirectBuffer);
    if (!ValidateIndirectBufferRange(indirectEntry, offsetBytes, maxDrawCount, strideBytes,
                                     sizeof(RhiDrawMeshTasksIndirectCommand))) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirectCount rejected: invalid indirect buffer, alignment, stride, or range.");
        return;
    }

    const VulkanBufferEntry* countEntry = m_device.GetBufferEntry(countBuffer);
    if (!ValidateIndirectCountBuffer(countEntry, countBufferOffsetBytes)) {
        IX_LOG_WARN("Vulkan", "DrawMeshTasksIndirectCount rejected: invalid count buffer, alignment, or range.");
        return;
    }

    drawMeshIndirectCountFn(m_commandBuffers[m_currentSlot],
                            indirectEntry->buffer,
                            static_cast<VkDeviceSize>(offsetBytes),
                            countEntry->buffer,
                            static_cast<VkDeviceSize>(countBufferOffsetBytes),
                            maxDrawCount,
                            strideBytes);
#endif
}

void VulkanCommandList::SetDepthBias(f32 constantFactor, f32 clamp, f32 slopeFactor) noexcept {
    if (!m_recording) {
        return;
    }
    vkCmdSetDepthBias(m_commandBuffers[m_currentSlot], constantFactor, clamp, slopeFactor);
}

bool VulkanCommandList::BindComputePipeline(RhiPipelineHandle pipeline) noexcept {
    if (!m_recording) {
        return false;
    }

    const VulkanPipelineEntry* entry = m_device.GetPipelineEntry(pipeline);
    if (entry == nullptr || entry->pipeline == VK_NULL_HANDLE || entry->bindPoint != RhiPipelineBindPoint::Compute) {
        return false;
    }

    vkCmdBindPipeline(m_commandBuffers[m_currentSlot], VK_PIPELINE_BIND_POINT_COMPUTE, entry->pipeline);
    m_boundComputePipeline = pipeline;
    return true;
}

bool VulkanCommandList::BindComputeDescriptorSet(u32 setIndex,
                                                 RhiPipelineHandle pipeline,
                                                 RhiDescriptorSetHandle set) noexcept {
    if (!m_recording) {
        return false;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(pipeline);
    if (pipeEntry == nullptr || pipeEntry->pipelineLayout == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Compute ||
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
                            VK_PIPELINE_BIND_POINT_COMPUTE,
                            pipeEntry->pipelineLayout,
                            setIndex,
                            1,
                            &setEntry->set,
                            0,
                            nullptr);
    return true;
}

bool VulkanCommandList::Dispatch(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept {
    if (!m_recording || m_inRenderPass || groupCountX == 0U || groupCountY == 0U || groupCountZ == 0U) {
        return false;
    }

    const VulkanPipelineEntry* pipeEntry = m_device.GetPipelineEntry(m_boundComputePipeline);
    if (pipeEntry == nullptr || pipeEntry->pipeline == VK_NULL_HANDLE ||
        pipeEntry->bindPoint != RhiPipelineBindPoint::Compute) {
        return false;
    }

    vkCmdDispatch(m_commandBuffers[m_currentSlot], groupCountX, groupCountY, groupCountZ);
    return true;
}

bool VulkanCommandList::BufferBarrier(std::span<const RhiBufferBarrier> barriers) noexcept {
    if (!m_recording || m_inRenderPass || barriers.empty()) {
        return false;
    }

    constexpr usize kStackCapacity = 16U;
    std::array<VkBufferMemoryBarrier, kStackCapacity> stackBarriers{};
    std::vector<VkBufferMemoryBarrier>                heapBarriers{};
    VkBufferMemoryBarrier* dstBarriers = stackBarriers.data();
    if (barriers.size() > kStackCapacity) {
        heapBarriers.resize(barriers.size());
        dstBarriers = heapBarriers.data();
    }

    VkPipelineStageFlags srcStageMask = 0;
    VkPipelineStageFlags dstStageMask = 0;

    for (usize i = 0; i < barriers.size(); ++i) {
        const RhiBufferBarrier&  b   = barriers[i];
        const VulkanBufferEntry* buf = m_device.GetBufferEntry(b.buffer);
        if (buf == nullptr || buf->buffer == VK_NULL_HANDLE ||
            b.srcStage == RhiPipelineStageFlags::None || b.dstStage == RhiPipelineStageFlags::None) {
            return false;
        }
        if (b.offset >= buf->sizeBytes) {
            return false;
        }
        if (b.size != 0U && b.size > (buf->sizeBytes - b.offset)) {
            return false;
        }

        const VkPipelineStageFlags vkSrc = rhi::vk::ToVkPipelineStageFlags(b.srcStage);
        const VkPipelineStageFlags vkDst = rhi::vk::ToVkPipelineStageFlags(b.dstStage);
        if (vkSrc == 0U || vkDst == 0U) {
            return false;
        }
        srcStageMask |= vkSrc;
        dstStageMask |= vkDst;

        VkBufferMemoryBarrier& vkB = dstBarriers[i];
        vkB                        = {};
        vkB.sType                  = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        vkB.srcAccessMask          = rhi::vk::ToVkAccessFlags(b.srcAccess);
        vkB.dstAccessMask          = rhi::vk::ToVkAccessFlags(b.dstAccess);
        vkB.srcQueueFamilyIndex    = VK_QUEUE_FAMILY_IGNORED;
        vkB.dstQueueFamilyIndex    = VK_QUEUE_FAMILY_IGNORED;
        vkB.buffer                 = buf->buffer;
        vkB.offset                 = static_cast<VkDeviceSize>(b.offset);
        vkB.size                   = (b.size == 0U) ? VK_WHOLE_SIZE : static_cast<VkDeviceSize>(b.size);
    }

    vkCmdPipelineBarrier(m_commandBuffers[m_currentSlot],
                         srcStageMask,
                         dstStageMask,
                         0,
                         0, nullptr,
                         static_cast<u32>(barriers.size()), dstBarriers,
                         0, nullptr);
    return true;
}

bool VulkanCommandList::TextureBarrier(std::span<const RhiTextureBarrier> barriers) noexcept {
    if (!m_recording || m_inRenderPass || barriers.empty()) {
        return false;
    }

    constexpr usize kStackCapacity = 16U;
    std::array<VkImageMemoryBarrier, kStackCapacity> stackBarriers{};
    std::vector<VkImageMemoryBarrier>                heapBarriers{};
    VkImageMemoryBarrier* dstBarriers = stackBarriers.data();
    if (barriers.size() > kStackCapacity) {
        heapBarriers.resize(barriers.size());
        dstBarriers = heapBarriers.data();
    }

    VkPipelineStageFlags srcStageMask = 0;
    VkPipelineStageFlags dstStageMask = 0;

    for (usize i = 0; i < barriers.size(); ++i) {
        const RhiTextureBarrier& b   = barriers[i];
        VulkanTextureEntry*      tex = m_device.GetMutableTextureEntry(b.texture);
        if (tex == nullptr || tex->image == VK_NULL_HANDLE ||
            b.srcStage == RhiPipelineStageFlags::None || b.dstStage == RhiPipelineStageFlags::None ||
            b.newLayout == RhiTextureLayout::Undefined) {
            return false;
        }
        const RhiTextureSubresourceRange& sub = b.subresource;
        if (sub.baseMipLevel >= tex->mipLevels || sub.baseArrayLayer >= tex->arrayLayers) {
            return false;
        }
        if (sub.mipLevelCount != kAllSubresources && sub.mipLevelCount > (tex->mipLevels - sub.baseMipLevel)) {
            return false;
        }
        if (sub.arrayLayerCount != kAllSubresources && sub.arrayLayerCount > (tex->arrayLayers - sub.baseArrayLayer)) {
            return false;
        }

        const VkPipelineStageFlags vkSrc = rhi::vk::ToVkPipelineStageFlags(b.srcStage);
        const VkPipelineStageFlags vkDst = rhi::vk::ToVkPipelineStageFlags(b.dstStage);
        if (vkSrc == 0U || vkDst == 0U) {
            return false;
        }
        srcStageMask |= vkSrc;
        dstStageMask |= vkDst;

        VkImageMemoryBarrier& vkB           = dstBarriers[i];
        vkB                                 = {};
        vkB.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        vkB.srcAccessMask                   = rhi::vk::ToVkAccessFlags(b.srcAccess);
        vkB.dstAccessMask                   = rhi::vk::ToVkAccessFlags(b.dstAccess);
        vkB.oldLayout                       = rhi::vk::ToVkImageLayout(b.oldLayout);
        vkB.newLayout                       = rhi::vk::ToVkImageLayout(b.newLayout);
        vkB.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
        vkB.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
        vkB.image                           = tex->image;
        vkB.subresourceRange.aspectMask     = rhi::vk::ToVkImageAspectFlags(tex->rhiFormat);
        vkB.subresourceRange.baseMipLevel   = sub.baseMipLevel;
        vkB.subresourceRange.levelCount     = (sub.mipLevelCount == kAllSubresources)
                                                  ? VK_REMAINING_MIP_LEVELS
                                                  : sub.mipLevelCount;
        vkB.subresourceRange.baseArrayLayer = sub.baseArrayLayer;
        vkB.subresourceRange.layerCount     = (sub.arrayLayerCount == kAllSubresources)
                                                  ? VK_REMAINING_ARRAY_LAYERS
                                                  : sub.arrayLayerCount;
    }

    vkCmdPipelineBarrier(m_commandBuffers[m_currentSlot],
                         srcStageMask,
                         dstStageMask,
                         0,
                         0, nullptr,
                         0, nullptr,
                         static_cast<u32>(barriers.size()), dstBarriers);

    for (usize i = 0; i < barriers.size(); ++i) {
        const RhiTextureBarrier&          b   = barriers[i];
        const RhiTextureSubresourceRange& sub = b.subresource;
        VulkanTextureEntry*               tex = m_device.GetMutableTextureEntry(b.texture);
        if (tex != nullptr) {
            const bool coversAllMips =
                (sub.baseMipLevel == 0U) &&
                (sub.mipLevelCount == kAllSubresources || sub.mipLevelCount == tex->mipLevels);
            const bool coversAllLayers =
                (sub.baseArrayLayer == 0U) &&
                (sub.arrayLayerCount == kAllSubresources || sub.arrayLayerCount == tex->arrayLayers);
            if (coversAllMips && coversAllLayers) {
                tex->layout = dstBarriers[i].newLayout;
            }
        }
    }
    return true;
}

bool VulkanCommandList::FillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes, u32 value) noexcept {
    if (!m_recording || m_inRenderPass || sizeBytes == 0U ||
        (offsetBytes % 4U) != 0U || (sizeBytes % 4U) != 0U) {
        return false;
    }

    const VulkanBufferEntry* buf = m_device.GetBufferEntry(buffer);
    if (buf == nullptr || buf->buffer == VK_NULL_HANDLE || !HasFlag(buf->usage, RhiBufferUsage::TransferDst)) {
        return false;
    }
    if (offsetBytes > buf->sizeBytes || sizeBytes > (buf->sizeBytes - offsetBytes)) {
        return false;
    }

    vkCmdFillBuffer(m_commandBuffers[m_currentSlot],
                    buf->buffer,
                    static_cast<VkDeviceSize>(offsetBytes),
                    static_cast<VkDeviceSize>(sizeBytes),
                    value);
    return true;
}

bool VulkanCommandList::CopyBuffer(RhiBufferHandle src,
                                   usize srcOffset,
                                   RhiBufferHandle dst,
                                   usize dstOffset,
                                   usize sizeBytes) noexcept {
    if (!m_recording || m_inRenderPass || sizeBytes == 0U) {
        return false;
    }

    const VulkanBufferEntry* srcBuf = m_device.GetBufferEntry(src);
    const VulkanBufferEntry* dstBuf = m_device.GetBufferEntry(dst);
    if (srcBuf == nullptr || srcBuf->buffer == VK_NULL_HANDLE ||
        dstBuf == nullptr || dstBuf->buffer == VK_NULL_HANDLE) {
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

    VkBufferCopy region{};
    region.srcOffset = static_cast<VkDeviceSize>(srcOffset);
    region.dstOffset = static_cast<VkDeviceSize>(dstOffset);
    region.size      = static_cast<VkDeviceSize>(sizeBytes);
    vkCmdCopyBuffer(m_commandBuffers[m_currentSlot], srcBuf->buffer, dstBuf->buffer, 1, &region);
    return true;
}

bool VulkanCommandList::ResetQueryPool(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) noexcept {
    if (!m_recording || m_inRenderPass || queryCount == 0U) {
        return false;
    }

    const VulkanQueryPoolEntry* entry = m_device.GetQueryPoolEntry(pool);
    if (entry == nullptr || entry->pool == VK_NULL_HANDLE ||
        firstQuery >= entry->queryCount || queryCount > (entry->queryCount - firstQuery)) {
        return false;
    }

    vkCmdResetQueryPool(m_commandBuffers[m_currentSlot], entry->pool, firstQuery, queryCount);
    return true;
}

bool VulkanCommandList::WriteTimestamp(RhiQueryPoolHandle pool,
                                       u32 queryIndex,
                                       RhiPipelineStageFlags stage) noexcept {
    if (!m_recording) {
        return false;
    }

    const VkPipelineStageFlagBits vkStage = rhi::vk::ToVkSinglePipelineStage(stage);
    if (vkStage == VK_PIPELINE_STAGE_FLAG_BITS_MAX_ENUM) {
        return false;
    }

    const VulkanQueryPoolEntry* entry = m_device.GetQueryPoolEntry(pool);
    if (entry == nullptr || entry->pool == VK_NULL_HANDLE || queryIndex >= entry->queryCount) {
        return false;
    }

    vkCmdWriteTimestamp(m_commandBuffers[m_currentSlot], vkStage, entry->pool, queryIndex);
    return true;
}

void VulkanCommandList::BeginDebugLabel(const char* name,
                                        f32 r,
                                        f32 g,
                                        f32 b,
                                        f32 a) noexcept {
    if (!m_recording || name == nullptr || name[0] == '\0') {
        return;
    }

    auto beginFn = m_device.GetCmdBeginDebugUtilsLabelFn();
    if (beginFn != nullptr) {
        VkDebugUtilsLabelEXT labelInfo{};
        labelInfo.sType      = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        labelInfo.pLabelName = name;
        labelInfo.color[0]   = r;
        labelInfo.color[1]   = g;
        labelInfo.color[2]   = b;
        labelInfo.color[3]   = a;
        beginFn(m_commandBuffers[m_currentSlot], &labelInfo);
    }
    ++m_debugLabelDepth;
}

void VulkanCommandList::EndDebugLabel() noexcept {
    if (!m_recording || m_debugLabelDepth == 0U) {
        return;
    }

    --m_debugLabelDepth;
    auto endFn = m_device.GetCmdEndDebugUtilsLabelFn();
    if (endFn != nullptr) {
        endFn(m_commandBuffers[m_currentSlot]);
    }
}

} // namespace ixion