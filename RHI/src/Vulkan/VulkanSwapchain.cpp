#include "VulkanSwapchain.h"
#include "VulkanDevice.h"
#include "VulkanHelpers.h"
#include "ixion/core/Log.h"

#include <algorithm>
#include <array>
#include <limits>

namespace ixion {
namespace {

RhiFormat FromVkFormat(VkFormat format) noexcept {
    switch (format) {
        case VK_FORMAT_B8G8R8A8_SRGB:    return RhiFormat::BGRA8_SRGB;
        case VK_FORMAT_R8G8B8A8_SRGB:    return RhiFormat::RGBA8_SRGB;
        case VK_FORMAT_R8G8B8A8_UNORM:   return RhiFormat::RGBA8_UNORM;
        case VK_FORMAT_D32_SFLOAT:       return RhiFormat::D32_FLOAT;
        case VK_FORMAT_D24_UNORM_S8_UINT: return RhiFormat::D24_UNORM_S8_UINT;
        default:                         return RhiFormat::Unknown;
    }
}

VkFormat ChooseDepthFormat(VkPhysicalDevice physDev, RhiFormat preferred) noexcept {
    const VkFormat preferredVk = rhi::vk::IsDepthFormat(preferred)
                                     ? rhi::vk::ToVkFormat(preferred)
                                     : VK_FORMAT_UNDEFINED;
    const std::array<VkFormat, 3> candidates{
        preferredVk,
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT
    };

    for (const VkFormat fmt : candidates) {
        if (fmt == VK_FORMAT_UNDEFINED) {
            continue;
        }
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physDev, fmt, &props);
        if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0U) {
            return fmt;
        }
    }
    return VK_FORMAT_UNDEFINED;
}

VkSurfaceFormatKHR ChooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats,
                                       RhiFormat preferred) noexcept {
    const VkFormat targetFormat = (preferred == RhiFormat::RGBA8_SRGB)
                                      ? VK_FORMAT_R8G8B8A8_SRGB
                                      : VK_FORMAT_B8G8R8A8_SRGB;

    for (const auto& fmt : formats) {
        if (fmt.format == targetFormat && fmt.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return fmt;
        }
    }
    for (const auto& fmt : formats) {
        if (fmt.format == VK_FORMAT_B8G8R8A8_SRGB && fmt.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return fmt;
        }
    }
    return formats[0];
}

VkPresentModeKHR ChoosePresentMode(const std::vector<VkPresentModeKHR>& modes,
                                   RhiPresentMode preferred) noexcept {
    VkPresentModeKHR target = VK_PRESENT_MODE_FIFO_KHR;
    if (preferred == RhiPresentMode::Mailbox) {
        target = VK_PRESENT_MODE_MAILBOX_KHR;
    } else if (preferred == RhiPresentMode::Immediate) {
        target = VK_PRESENT_MODE_IMMEDIATE_KHR;
    }

    for (const auto mode : modes) {
        if (mode == target) {
            return mode;
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR; // Always guaranteed by Vulkan spec
}

const char* PresentModeToString(VkPresentModeKHR mode) noexcept {
    switch (mode) {
        case VK_PRESENT_MODE_FIFO_KHR:      return "FIFO";
        case VK_PRESENT_MODE_MAILBOX_KHR:   return "MAILBOX";
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
        default:                            return "OTHER";
    }
}

} // namespace

VulkanSwapchain::VulkanSwapchain(VulkanDevice& device, const RhiSwapchainDesc& desc) noexcept
    : m_device(device)
    , m_preferredPresentMode(desc.presentMode)
    , m_preferredFormat(desc.preferredFormat)
    , m_enableDepth(desc.enableDepth)
    , m_preferredDepthFormat(desc.preferredDepthFormat)
{
    if (!CreateSurface(desc.windowHandle)) {
        DestroyAll();
        return;
    }

    VkBool32 presentSupported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(m_device.GetVkPhysicalDevice(),
                                         m_device.GetGraphicsQueueFamily(),
                                         m_surface,
                                         &presentSupported);
    if (presentSupported != VK_TRUE) {
        IX_LOG_ERROR("Vulkan", "Selected graphics queue family does not support surface presentation.");
        DestroyAll();
        return;
    }

    if (!CreateFrameSyncAndClearPool()) {
        DestroyAll();
        return;
    }

    if (!RecreateSwapchain(desc.width, desc.height)) {
        DestroyAll();
        return;
    }
}

VulkanSwapchain::~VulkanSwapchain() {
    DestroyAll();
}

bool VulkanSwapchain::CreateSurface(const NativeWindowHandle& handle) noexcept {
#if defined(VK_USE_PLATFORM_WIN32_KHR) && !defined(IXION_VULKAN_HEADLESS)
    if (handle.backend != WsiBackend::Win32 || handle.primaryHandle == nullptr) {
        IX_LOG_ERROR("Vulkan", "CreateSurface expected valid Win32 NativeWindowHandle.");
        return false;
    }

    VkWin32SurfaceCreateInfoKHR createInfo{};
    createInfo.sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    createInfo.hwnd      = static_cast<HWND>(handle.primaryHandle);
    createInfo.hinstance = (handle.secondaryHandle != nullptr)
                               ? static_cast<HINSTANCE>(handle.secondaryHandle)
                               : GetModuleHandle(nullptr);

    const VkResult res = vkCreateWin32SurfaceKHR(m_device.GetVkInstance(), &createInfo, nullptr, &m_surface);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateWin32SurfaceKHR failed (VkResult=%d).", static_cast<int>(res));
        return false;
    }
    return true;
#else
    (void)handle;
    IX_LOG_WARN("Vulkan", "VulkanSwapchain::CreateSurface unavailable in headless or non-WSI build.");
    return false;
#endif
}

bool VulkanSwapchain::CreateFrameSyncAndClearPool() noexcept {
    VkDevice vkDev = m_device.GetVkDevice();

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (vkCreateSemaphore(vkDev, &semInfo, nullptr, &m_imageAvailableSemaphores[i]) != VK_SUCCESS ||
            vkCreateFence(vkDev, &fenceInfo, nullptr, &m_inFlightFences[i]) != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "Failed to create per-frame sync primitives.");
            return false;
        }
    }

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_device.GetGraphicsQueueFamily();

    if (vkCreateCommandPool(vkDev, &poolInfo, nullptr, &m_clearCommandPool) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to create swapchain clear command pool.");
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_clearCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = kMaxFramesInFlight;

    if (vkAllocateCommandBuffers(vkDev, &allocInfo, m_clearCommandBuffers.data()) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to allocate swapchain clear command buffers.");
        return false;
    }

    return true;
}

bool VulkanSwapchain::RecreateSwapchain(u32 requestedWidth, u32 requestedHeight) noexcept {
    VkPhysicalDevice physDev = m_device.GetVkPhysicalDevice();
    VkDevice         vkDev   = m_device.GetVkDevice();

    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physDev, m_surface, &caps) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed.");
        return false;
    }

    VkExtent2D extent{};
    if (caps.currentExtent.width != std::numeric_limits<u32>::max()) {
        extent = caps.currentExtent;
    } else {
        extent.width  = std::clamp(requestedWidth, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(requestedHeight, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    if (extent.width == 0 || extent.height == 0) {
        m_extent    = {0, 0};
        m_minimized = true;
        return true;
    }

    vkDeviceWaitIdle(vkDev);
    DestroySwapchainObjects();

    u32 formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physDev, m_surface, &formatCount, nullptr);
    u32 modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physDev, m_surface, &modeCount, nullptr);
    if (formatCount == 0 || modeCount == 0) {
        IX_LOG_ERROR("Vulkan", "Surface reported zero formats or present modes.");
        return false;
    }

    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physDev, m_surface, &formatCount, formats.data());
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physDev, m_surface, &modeCount, modes.data());

    const VkSurfaceFormatKHR surfaceFormat = ChooseSurfaceFormat(formats, m_preferredFormat);
    const VkPresentModeKHR   presentMode   = ChoosePresentMode(modes, m_preferredPresentMode);

    u32 imageCount = caps.minImageCount + 1U; // Prefer triple buffering
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    m_supportsTransferDst = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (m_supportsTransferDst) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface          = m_surface;
    createInfo.minImageCount    = imageCount;
    createInfo.imageFormat      = surfaceFormat.format;
    createInfo.imageColorSpace  = surfaceFormat.colorSpace;
    createInfo.imageExtent      = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage       = usage;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform     = caps.currentTransform;
    createInfo.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode      = presentMode;
    createInfo.clipped          = VK_TRUE;
    createInfo.oldSwapchain     = VK_NULL_HANDLE;

    const VkResult res = vkCreateSwapchainKHR(vkDev, &createInfo, nullptr, &m_swapchain);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateSwapchainKHR failed (VkResult=%d).", static_cast<int>(res));
        return false;
    }

    m_vkFormat  = surfaceFormat.format;
    m_rhiFormat = FromVkFormat(m_vkFormat);
    m_extent    = extent;
    m_minimized = false;

    u32 actualImageCount = 0;
    vkGetSwapchainImagesKHR(vkDev, m_swapchain, &actualImageCount, nullptr);
    m_images.resize(actualImageCount);
    vkGetSwapchainImagesKHR(vkDev, m_swapchain, &actualImageCount, m_images.data());

    m_imageViews.resize(actualImageCount, VK_NULL_HANDLE);
    m_renderFinishedSemaphores.resize(actualImageCount, VK_NULL_HANDLE);

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    for (u32 i = 0; i < actualImageCount; ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image                           = m_images[i];
        viewInfo.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format                          = m_vkFormat;
        viewInfo.components.r                    = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.g                    = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.b                    = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.a                    = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel   = 0;
        viewInfo.subresourceRange.levelCount     = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount     = 1;

        if (vkCreateImageView(vkDev, &viewInfo, nullptr, &m_imageViews[i]) != VK_SUCCESS ||
            vkCreateSemaphore(vkDev, &semInfo, nullptr, &m_renderFinishedSemaphores[i]) != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "Failed to create swapchain image view or per-image semaphore.");
            return false;
        }
    }
    if (m_enableDepth) {
        m_vkDepthFormat = ChooseDepthFormat(physDev, m_preferredDepthFormat);
        if (m_vkDepthFormat == VK_FORMAT_UNDEFINED) {
            IX_LOG_ERROR("Vulkan", "No supported depth attachment format found on physical device.");
            return false;
        }
        m_rhiDepthFormat = FromVkFormat(m_vkDepthFormat);

        VkImageCreateInfo depthImgInfo{};
        depthImgInfo.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        depthImgInfo.imageType     = VK_IMAGE_TYPE_2D;
        depthImgInfo.format        = m_vkDepthFormat;
        depthImgInfo.extent        = {m_extent.width, m_extent.height, 1};
        depthImgInfo.mipLevels     = 1;
        depthImgInfo.arrayLayers   = 1;
        depthImgInfo.samples       = VK_SAMPLE_COUNT_1_BIT;
        depthImgInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
        depthImgInfo.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        depthImgInfo.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        depthImgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VmaAllocationCreateInfo depthAllocInfo{};
        depthAllocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

        const VkResult depthImgRes = vmaCreateImage(
            m_device.GetVmaAllocator(), &depthImgInfo, &depthAllocInfo, &m_depthImage, &m_depthAllocation, nullptr);
        if (depthImgRes != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "vmaCreateImage failed for swapchain depth buffer (%ux%u, VkResult=%d).",
                         m_extent.width, m_extent.height, static_cast<int>(depthImgRes));
            return false;
        }

        VkImageViewCreateInfo depthViewInfo{};
        depthViewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        depthViewInfo.image                           = m_depthImage;
        depthViewInfo.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
        depthViewInfo.format                          = m_vkDepthFormat;
        depthViewInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
        depthViewInfo.subresourceRange.baseMipLevel   = 0;
        depthViewInfo.subresourceRange.levelCount     = 1;
        depthViewInfo.subresourceRange.baseArrayLayer = 0;
        depthViewInfo.subresourceRange.layerCount     = 1;

        const VkResult depthViewRes = vkCreateImageView(vkDev, &depthViewInfo, nullptr, &m_depthImageView);
        if (depthViewRes != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "vkCreateImageView failed for swapchain depth buffer (VkResult=%d).",
                         static_cast<int>(depthViewRes));
            return false;
        }

        m_compatibleRenderPass = m_device.GetOrCreateRenderPass(
            m_vkFormat, m_vkDepthFormat, RhiLoadOp::Clear, RhiStoreOp::Store, RhiLoadOp::Clear, RhiStoreOp::DontCare);
    } else {
        m_vkDepthFormat        = VK_FORMAT_UNDEFINED;
        m_rhiDepthFormat       = RhiFormat::Unknown;
        m_compatibleRenderPass = m_device.GetOrCreateRenderPass(
            m_vkFormat, VK_FORMAT_UNDEFINED, RhiLoadOp::Clear, RhiStoreOp::Store);
    }

    if (m_compatibleRenderPass == VK_NULL_HANDLE) {
        IX_LOG_ERROR("Vulkan", "Failed to obtain compatible render pass for swapchain framebuffers.");
        return false;
    }

    m_framebuffers.resize(actualImageCount, VK_NULL_HANDLE);
    for (u32 i = 0; i < actualImageCount; ++i) {
        VkImageView attachments[2] = {m_imageViews[i], m_depthImageView};
        VkFramebufferCreateInfo fbInfo{};
        fbInfo.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass      = m_compatibleRenderPass;
        fbInfo.attachmentCount = m_enableDepth ? 2U : 1U;
        fbInfo.pAttachments    = attachments;
        fbInfo.width           = m_extent.width;
        fbInfo.height          = m_extent.height;
        fbInfo.layers          = 1;

        if (vkCreateFramebuffer(vkDev, &fbInfo, nullptr, &m_framebuffers[i]) != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "vkCreateFramebuffer failed for swapchain image %u.", i);
            return false;
        }
    }
    // Recreate imageAvailable semaphores to guarantee clean unsignaled state after resize
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (m_imageAvailableSemaphores[i] != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDev, m_imageAvailableSemaphores[i], nullptr);
            m_imageAvailableSemaphores[i] = VK_NULL_HANDLE;
        }
        if (vkCreateSemaphore(vkDev, &semInfo, nullptr, &m_imageAvailableSemaphores[i]) != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "Failed to recreate imageAvailable semaphore.");
            return false;
        }
    }

    m_frameSubmitted = false;
    IX_LOG_INFO("Vulkan", "Swapchain ready (%ux%u, images=%u, format=%s, depth=%s, presentMode=%s).",
                m_extent.width,
                m_extent.height,
                actualImageCount,
                ToString(m_rhiFormat),
                ToString(m_rhiDepthFormat),
                PresentModeToString(presentMode));
    return true;
}

RhiResult VulkanSwapchain::AcquireNextImage(u32& outImageIndex) noexcept {
    if (m_minimized || m_swapchain == VK_NULL_HANDLE) {
        return RhiResult::Minimized;
    }

    VkDevice vkDev = m_device.GetVkDevice();
    vkWaitForFences(vkDev, 1, &m_inFlightFences[m_currentFrame], VK_TRUE, UINT64_MAX);

    const VkResult res = vkAcquireNextImageKHR(vkDev,
                                               m_swapchain,
                                               UINT64_MAX,
                                               m_imageAvailableSemaphores[m_currentFrame],
                                               VK_NULL_HANDLE,
                                               &outImageIndex);
    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        return RhiResult::OutOfDate;
    }
    if (res == VK_SUBOPTIMAL_KHR) {
        m_frameSubmitted = false;
        return RhiResult::Suboptimal;
    }
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkAcquireNextImageKHR failed (VkResult=%d).", static_cast<int>(res));
        return RhiResult::Error;
    }

    m_frameSubmitted = false;
    return RhiResult::Success;
}

bool VulkanSwapchain::SubmitFallbackClear(u32 imageIndex) noexcept {
    VkDevice        vkDev = m_device.GetVkDevice();
    VkCommandBuffer cmd   = m_clearCommandBuffers[m_currentFrame];

    vkResetFences(vkDev, 1, &m_inFlightFences[m_currentFrame]);
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        return false;
    }

    VkImageSubresourceRange range{};
    range.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    range.baseMipLevel   = 0;
    range.levelCount     = 1;
    range.baseArrayLayer = 0;
    range.layerCount     = 1;

    if (m_supportsTransferDst) {
        VkImageMemoryBarrier toTransfer{};
        toTransfer.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toTransfer.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
        toTransfer.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image               = m_images[imageIndex];
        toTransfer.subresourceRange    = range;
        toTransfer.srcAccessMask       = 0;
        toTransfer.dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,
                             0, nullptr,
                             0, nullptr,
                             1, &toTransfer);

        VkClearColorValue clearColor{};
        clearColor.float32[0] = 0.08f;
        clearColor.float32[1] = 0.11f;
        clearColor.float32[2] = 0.16f;
        clearColor.float32[3] = 1.0f;
        vkCmdClearColorImage(cmd, m_images[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearColor, 1, &range);

        VkImageMemoryBarrier toPresent{};
        toPresent.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toPresent.oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toPresent.newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toPresent.image               = m_images[imageIndex];
        toPresent.subresourceRange    = range;
        toPresent.srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
        toPresent.dstAccessMask       = 0;

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0,
                             0, nullptr,
                             0, nullptr,
                             1, &toPresent);
    } else {
        VkImageMemoryBarrier toPresent{};
        toPresent.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toPresent.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
        toPresent.newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toPresent.image               = m_images[imageIndex];
        toPresent.subresourceRange    = range;
        toPresent.srcAccessMask       = 0;
        toPresent.dstAccessMask       = 0;

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0,
                             0, nullptr,
                             0, nullptr,
                             1, &toPresent);
    }

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        return false;
    }

    const VkPipelineStageFlags waitStage = m_supportsTransferDst
                                               ? VK_PIPELINE_STAGE_TRANSFER_BIT
                                               : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphore waitSem   = m_imageAvailableSemaphores[m_currentFrame];
    VkSemaphore signalSem = m_renderFinishedSemaphores[imageIndex];

    VkSubmitInfo submitInfo{};
    submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount   = 1;
    submitInfo.pWaitSemaphores      = &waitSem;
    submitInfo.pWaitDstStageMask    = &waitStage;
    submitInfo.commandBufferCount   = 1;
    submitInfo.pCommandBuffers      = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores    = &signalSem;

    if (vkQueueSubmit(m_device.GetGraphicsQueue(), 1, &submitInfo, m_inFlightFences[m_currentFrame]) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Fallback clear vkQueueSubmit failed.");
        return false;
    }

    m_frameSubmitted = true;
    return true;
}

RhiResult VulkanSwapchain::Present(u32 imageIndex) noexcept {
    if (m_minimized || m_swapchain == VK_NULL_HANDLE) {
        return RhiResult::Minimized;
    }
    if (imageIndex >= m_images.size()) {
        return RhiResult::Error;
    }

    if (!m_frameSubmitted) {
        if (!SubmitFallbackClear(imageIndex)) {
            return RhiResult::Error;
        }
    }

    VkSemaphore waitSem = m_renderFinishedSemaphores[imageIndex];

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores    = &waitSem;
    presentInfo.swapchainCount     = 1;
    presentInfo.pSwapchains        = &m_swapchain;
    presentInfo.pImageIndices      = &imageIndex;

    const VkResult res = vkQueuePresentKHR(m_device.GetGraphicsQueue(), &presentInfo);
    m_currentFrame     = (m_currentFrame + 1U) % kMaxFramesInFlight;
    m_frameSubmitted   = false;

    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        return RhiResult::OutOfDate;
    }
    if (res == VK_SUBOPTIMAL_KHR) {
        return RhiResult::Suboptimal;
    }
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkQueuePresentKHR failed (VkResult=%d).", static_cast<int>(res));
        return RhiResult::Error;
    }
    return RhiResult::Success;
}

RhiResult VulkanSwapchain::Resize(u32 newWidth, u32 newHeight) noexcept {
    if (newWidth == 0 || newHeight == 0) {
        m_extent    = {0, 0};
        m_minimized = true;
        return RhiResult::Minimized;
    }

    if (!RecreateSwapchain(newWidth, newHeight)) {
        return RhiResult::Error;
    }
    return m_minimized ? RhiResult::Minimized : RhiResult::Success;
}

void VulkanSwapchain::DestroySwapchainObjects() noexcept {
    VkDevice vkDev = m_device.GetVkDevice();
    if (vkDev == VK_NULL_HANDLE) {
        return;
    }

    for (VkFramebuffer fb : m_framebuffers) {
        if (fb != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(vkDev, fb, nullptr);
        }
    }
    m_framebuffers.clear();
    m_compatibleRenderPass = VK_NULL_HANDLE;

    if (m_depthImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(vkDev, m_depthImageView, nullptr);
        m_depthImageView = VK_NULL_HANDLE;
    }
    if (m_depthImage != VK_NULL_HANDLE && m_device.GetVmaAllocator() != VK_NULL_HANDLE) {
        vmaDestroyImage(m_device.GetVmaAllocator(), m_depthImage, m_depthAllocation);
        m_depthImage      = VK_NULL_HANDLE;
        m_depthAllocation = VK_NULL_HANDLE;
    }
    m_vkDepthFormat  = VK_FORMAT_UNDEFINED;
    m_rhiDepthFormat = RhiFormat::Unknown;

    for (VkSemaphore sem : m_renderFinishedSemaphores) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDev, sem, nullptr);
        }
    }
    m_renderFinishedSemaphores.clear();

    for (VkImageView view : m_imageViews) {
        if (view != VK_NULL_HANDLE) {
            vkDestroyImageView(vkDev, view, nullptr);
        }
    }
    m_imageViews.clear();
    m_images.clear();

    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(vkDev, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
}

void VulkanSwapchain::DestroyAll() noexcept {
    VkDevice vkDev = m_device.GetVkDevice();
    if (vkDev != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vkDev);
        DestroySwapchainObjects();

        if (m_clearCommandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(vkDev, m_clearCommandPool, nullptr);
            m_clearCommandPool = VK_NULL_HANDLE;
        }

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (m_imageAvailableSemaphores[i] != VK_NULL_HANDLE) {
                vkDestroySemaphore(vkDev, m_imageAvailableSemaphores[i], nullptr);
                m_imageAvailableSemaphores[i] = VK_NULL_HANDLE;
            }
            if (m_inFlightFences[i] != VK_NULL_HANDLE) {
                vkDestroyFence(vkDev, m_inFlightFences[i], nullptr);
                m_inFlightFences[i] = VK_NULL_HANDLE;
            }
        }
    }

    if (m_surface != VK_NULL_HANDLE && m_device.GetVkInstance() != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_device.GetVkInstance(), m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
}

} // namespace ixion