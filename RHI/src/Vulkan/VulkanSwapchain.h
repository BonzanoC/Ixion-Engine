#pragma once

#include "ixion/rhi/IRhiSwapchain.h"
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <array>
#include <vector>

namespace ixion {

class VulkanDevice;

class VulkanSwapchain final : public IRhiSwapchain {
public:
    static constexpr u32 kMaxFramesInFlight = 2;

    VulkanSwapchain(VulkanDevice& device, const RhiSwapchainDesc& desc) noexcept;
    ~VulkanSwapchain() override;

    VulkanSwapchain(const VulkanSwapchain&) = delete;
    VulkanSwapchain& operator=(const VulkanSwapchain&) = delete;

    bool      IsValid() const noexcept { return m_surface != VK_NULL_HANDLE && (m_swapchain != VK_NULL_HANDLE || m_minimized); }

    u32       GetWidth() const noexcept override { return m_extent.width; }
    u32       GetHeight() const noexcept override { return m_extent.height; }
    RhiFormat GetFormat() const noexcept override { return m_rhiFormat; }
    RhiFormat GetDepthFormat() const noexcept override { return m_rhiDepthFormat; }
    bool      HasDepthBuffer() const noexcept override { return m_enableDepth && m_depthImageView != VK_NULL_HANDLE; }
    u32       GetImageCount() const noexcept override { return static_cast<u32>(m_images.size()); }
    u32       GetCurrentFrameIndex() const noexcept override { return m_currentFrame; }
    u32       GetMaxFramesInFlight() const noexcept override { return kMaxFramesInFlight; }

    RhiResult AcquireNextImage(u32& outImageIndex) noexcept override;
    RhiResult Present(u32 imageIndex) noexcept override;
    RhiResult Resize(u32 newWidth, u32 newHeight) noexcept override;

    // Internal accessors for Phase 3/5 (RenderPass, Framebuffers, CommandList)
    VkFormat       GetVkFormat() const noexcept { return m_vkFormat; }
    VkFormat       GetVkDepthFormat() const noexcept { return m_vkDepthFormat; }
    VkExtent2D     GetVkExtent() const noexcept { return m_extent; }
    VkImageView    GetImageView(u32 index) const noexcept { return m_imageViews[index]; }
    VkFramebuffer  GetFramebuffer(u32 index) const noexcept {
        return (index < m_framebuffers.size()) ? m_framebuffers[index] : VK_NULL_HANDLE;
    }
    VkSemaphore    GetCurrentImageAvailableSemaphore() const noexcept { return m_imageAvailableSemaphores[m_currentFrame]; }
    VkSemaphore    GetRenderFinishedSemaphore(u32 imageIndex) const noexcept { return m_renderFinishedSemaphores[imageIndex]; }
    VkFence        GetCurrentInFlightFence() const noexcept { return m_inFlightFences[m_currentFrame]; }
    void           MarkExternalSubmit() noexcept { m_frameSubmitted = true; }

private:
    bool CreateSurface(const NativeWindowHandle& handle) noexcept;
    bool CreateFrameSyncAndClearPool() noexcept;
    bool RecreateSwapchain(u32 requestedWidth, u32 requestedHeight) noexcept;
    bool SubmitFallbackClear(u32 imageIndex) noexcept;
    void DestroySwapchainObjects() noexcept;
    void DestroyAll() noexcept;

    VulkanDevice&            m_device;
    RhiPresentMode           m_preferredPresentMode = RhiPresentMode::Mailbox;
    RhiFormat                m_preferredFormat      = RhiFormat::BGRA8_SRGB;
    bool                     m_enableDepth          = false;
    RhiFormat                m_preferredDepthFormat = RhiFormat::D32_FLOAT;

    VkSurfaceKHR             m_surface              = VK_NULL_HANDLE;
    VkSwapchainKHR           m_swapchain            = VK_NULL_HANDLE;
    VkFormat                 m_vkFormat             = VK_FORMAT_UNDEFINED;
    RhiFormat                m_rhiFormat            = RhiFormat::Unknown;
    VkFormat                 m_vkDepthFormat        = VK_FORMAT_UNDEFINED;
    RhiFormat                m_rhiDepthFormat       = RhiFormat::Unknown;
    VkExtent2D               m_extent{0, 0};
    bool                     m_minimized            = false;
    bool                     m_supportsTransferDst  = false;

    std::vector<VkImage>     m_images{};
    std::vector<VkImageView> m_imageViews{};
    VkImage                  m_depthImage           = VK_NULL_HANDLE;
    VmaAllocation            m_depthAllocation      = VK_NULL_HANDLE;
    VkImageView              m_depthImageView       = VK_NULL_HANDLE;
    VkRenderPass             m_compatibleRenderPass = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> m_framebuffers{};
    std::vector<VkSemaphore> m_renderFinishedSemaphores{};

    std::array<VkSemaphore, kMaxFramesInFlight>     m_imageAvailableSemaphores{};
    std::array<VkFence, kMaxFramesInFlight>         m_inFlightFences{};
    VkCommandPool                                   m_clearCommandPool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, kMaxFramesInFlight> m_clearCommandBuffers{};

    u32  m_currentFrame   = 0;
    bool m_frameSubmitted = false;
};

} // namespace ixion