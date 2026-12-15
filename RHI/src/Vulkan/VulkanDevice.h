#pragma once

#include "ixion/rhi/IRhiDevice.h"
#include "../HandlePool.h"

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <string>
#include <utility>
#include <vector>

namespace ixion {

struct VulkanBufferEntry {
    VkBuffer       buffer        = VK_NULL_HANDLE;
    VmaAllocation  allocation    = VK_NULL_HANDLE;
    void*          mappedData    = nullptr;
    usize          sizeBytes     = 0;
    usize          allocBytes    = 0;
    RhiBufferUsage usage         = RhiBufferUsage::None;
    RhiMemoryUsage memoryUsage   = RhiMemoryUsage::GpuOnly;
    bool           isHostVisible = false;
};

struct VulkanTextureEntry {
    VkImage       image      = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView   view       = VK_NULL_HANDLE;
    VkFormat      vkFormat   = VK_FORMAT_UNDEFINED;
    VkImageLayout layout     = VK_IMAGE_LAYOUT_UNDEFINED;
    u32           width      = 0;
    u32           height     = 0;
    u32           mipLevels  = 1;
    usize         allocBytes = 0;
    bool          isDepth    = false;
};

struct VulkanShaderEntry {
    VkShaderModule module = VK_NULL_HANDLE;
    RhiShaderStage stage  = RhiShaderStage::Vertex;
    std::string    entryPoint{"main"};
};

struct VulkanPipelineEntry {
    VkPipeline       pipeline       = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkRenderPass     renderPass     = VK_NULL_HANDLE; // Non-owning reference to cached render pass
};

class VulkanCommandList;

class VulkanDevice final : public IRhiDevice {
public:
    explicit VulkanDevice(const RhiDeviceDesc& desc) noexcept;
    ~VulkanDevice() override;

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

   bool             IsValid() const noexcept {
        return m_device != VK_NULL_HANDLE && m_allocator != VK_NULL_HANDLE && m_commandList != nullptr;
    }

    RhiBackend       GetBackend() const noexcept override { return RhiBackend::Vulkan; }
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

    // Internal accessors for VulkanSwapchain / Phase 5 CommandList
    VkInstance                 GetVkInstance() const noexcept { return m_instance; }
    VkPhysicalDevice           GetVkPhysicalDevice() const noexcept { return m_physicalDevice; }
    VkDevice                   GetVkDevice() const noexcept { return m_device; }
    VmaAllocator               GetVmaAllocator() const noexcept { return m_allocator; }
    VkQueue                    GetGraphicsQueue() const noexcept { return m_graphicsQueue; }
    u32                        GetGraphicsQueueFamily() const noexcept { return m_graphicsQueueFamily; }

    const VulkanBufferEntry*   GetBufferEntry(RhiBufferHandle handle) const noexcept { return m_buffers.Get(handle); }
    const VulkanTextureEntry*  GetTextureEntry(RhiTextureHandle handle) const noexcept { return m_textures.Get(handle); }
    const VulkanPipelineEntry* GetPipelineEntry(RhiPipelineHandle handle) const noexcept { return m_pipelines.Get(handle); }

    VkRenderPass GetOrCreateRenderPass(VkFormat colorFormat,
                                       VkFormat depthFormat,
                                       RhiLoadOp colorLoadOp,
                                       RhiStoreOp colorStoreOp) noexcept;
    bool         TransitionTextureLayout(RhiTextureHandle handle, VkImageLayout newLayout) noexcept;

private:
    
    std::unique_ptr<VulkanCommandList> m_commandList{};
    struct RenderPassKey {
        VkFormat   colorFormat  = VK_FORMAT_UNDEFINED;
        VkFormat   depthFormat  = VK_FORMAT_UNDEFINED;
        RhiLoadOp  colorLoadOp  = RhiLoadOp::Clear;
        RhiStoreOp colorStoreOp = RhiStoreOp::Store;

        bool operator==(const RenderPassKey&) const noexcept = default;
    };

    bool CreateInstance(const RhiDeviceDesc& desc) noexcept;
    bool SetupDebugMessenger() noexcept;
    bool PickPhysicalDevice(bool preferDiscreteGpu) noexcept;
    bool CreateLogicalDevice() noexcept;
    bool CreateMemoryAllocatorAndTransferPool() noexcept;
    void ProbePhysicalDeviceCapabilities(VkPhysicalDevice device) noexcept;
    bool ExecuteImmediateCommands(const void* userContext, void (*recordFn)(VkCommandBuffer, const void*)) noexcept;
    void Cleanup() noexcept;

    VkInstance               m_instance            = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger      = VK_NULL_HANDLE;
    VkPhysicalDevice         m_physicalDevice      = VK_NULL_HANDLE;
    VkDevice                 m_device              = VK_NULL_HANDLE;
    VmaAllocator             m_allocator           = VK_NULL_HANDLE;
    VkQueue                  m_graphicsQueue       = VK_NULL_HANDLE;
    VkCommandPool            m_transferCommandPool = VK_NULL_HANDLE;
    u32                      m_graphicsQueueFamily = UINT32_MAX;
    bool                     m_validationEnabled   = false;
    GpuCapabilities          m_gpuCaps{};
    usize                    m_allocatedGpuBytes   = 0;

    std::vector<std::pair<RenderPassKey, VkRenderPass>> m_renderPassCache{};

    rhi::detail::HandlePool<VulkanBufferEntry, RhiBufferHandle>     m_buffers{};
    rhi::detail::HandlePool<VulkanTextureEntry, RhiTextureHandle>   m_textures{};
    rhi::detail::HandlePool<VulkanShaderEntry, RhiShaderHandle>     m_shaders{};
    rhi::detail::HandlePool<VulkanPipelineEntry, RhiPipelineHandle> m_pipelines{};
};

} // namespace ixion