#pragma once

#include "ixion/rhi/IRhiDevice.h"
#include "../HandlePool.h"

#include <vulkan/vulkan.h>
#if defined(_MSC_VER)
    #pragma warning(push, 0)
#elif defined(__GNUC__) && !defined(__clang__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wall"
    #pragma GCC diagnostic ignored "-Wextra"
    #pragma GCC diagnostic ignored "-Wunused-parameter"
    #pragma GCC diagnostic ignored "-Wunused-variable"
    #pragma GCC diagnostic ignored "-Wmissing-field-initializers"
    #pragma GCC diagnostic ignored "-Wtype-limits"
    #pragma GCC diagnostic ignored "-Wparentheses"
    #pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
    #pragma GCC diagnostic ignored "-Wnull-dereference"
#elif defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wall"
    #pragma clang diagnostic ignored "-Wextra"
    #pragma clang diagnostic ignored "-Wunused-parameter"
    #pragma clang diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <vk_mem_alloc.h>
#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__GNUC__) && !defined(__clang__)
    #pragma GCC diagnostic pop
#elif defined(__clang__)
    #pragma clang diagnostic pop
#endif

#include <array>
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

struct VulkanSubresourceViewKey {
    VkImageViewType viewType   = VK_IMAGE_VIEW_TYPE_2D;
    u32             baseMip    = 0;
    u32             mipCount   = 1;
    u32             baseLayer  = 0;
    u32             layerCount = 1;

    bool operator==(const VulkanSubresourceViewKey&) const noexcept = default;
};

struct VulkanTextureEntry {
    VkImage                                                    image       = VK_NULL_HANDLE;
    VmaAllocation                                              allocation  = VK_NULL_HANDLE;
    VkImageView                                                view        = VK_NULL_HANDLE;
    VkFormat                                                   vkFormat    = VK_FORMAT_UNDEFINED;
    RhiFormat                                                  rhiFormat   = RhiFormat::Unknown;
    RhiTextureUsage                                            usage       = RhiTextureUsage::None;
    RhiTextureType                                             type        = RhiTextureType::Texture2D;
    VkImageLayout                                              layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    u32                                                        width       = 0;
    u32                                                        height      = 0;
    u32                                                        mipLevels   = 1;
    u32                                                        arrayLayers = 1;
    usize                                                      allocBytes  = 0;
    bool                                                       isDepth     = false;
    std::vector<VkImageLayout>                                 subresourceLayouts{};
    std::vector<std::pair<VulkanSubresourceViewKey, VkImageView>> subresourceViews{};
};

struct VulkanSamplerEntry {
    VkSampler sampler = VK_NULL_HANDLE;
};

struct VulkanDescriptorSetLayoutEntry {
    VkDescriptorSetLayout                                          layout = VK_NULL_HANDLE;
    std::array<RhiDescriptorBinding, kMaxDescriptorBindingsPerSet> bindings{};
    u32                                                            bindingCount        = 0;
    bool                                                           updateAfterBindPool = false;
};

struct VulkanDescriptorSetEntry {
    VkDescriptorSet              set = VK_NULL_HANDLE;
    RhiDescriptorSetLayoutHandle layoutHandle{};
    bool                         fromBindlessPool = false;
};

struct VulkanShaderEntry {
    VkShaderModule module = VK_NULL_HANDLE;
    RhiShaderStage stage  = RhiShaderStage::Vertex;
    std::string    entryPoint{"main"};
};

struct VulkanPipelineEntry {
    RhiPipelineBindPoint                                                    bindPoint      = RhiPipelineBindPoint::Graphics;
    bool                                                                    isMeshPipeline = false;
    VkPipeline                                                              pipeline       = VK_NULL_HANDLE;
    VkPipelineLayout                                                        pipelineLayout = VK_NULL_HANDLE;
    VkRenderPass                                                            renderPass     = VK_NULL_HANDLE; // Non-owning reference to cached render pass
    std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline> descriptorSetLayouts{};
    u32                                                                     descriptorSetLayoutCount = 0;
    std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline>     pushConstantRanges{};
    u32                                                                     pushConstantRangeCount = 0;
};

struct VulkanQueryPoolEntry {
    VkQueryPool pool       = VK_NULL_HANDLE;
    u32         queryCount = 0;
};

struct VulkanRenderPassKey {
    std::array<VkFormat, kMaxColorAttachments>   colorFormats{};
    std::array<RhiLoadOp, kMaxColorAttachments>  colorLoadOps{};
    std::array<RhiStoreOp, kMaxColorAttachments> colorStoreOps{};
    u32        colorAttachmentCount = 0;
    VkFormat   depthFormat          = VK_FORMAT_UNDEFINED;
    RhiLoadOp  depthLoadOp          = RhiLoadOp::Clear;
    RhiStoreOp depthStoreOp         = RhiStoreOp::DontCare;
    bool       depthReadOnly        = false;
    bool       isSwapchain          = false;

    bool operator==(const VulkanRenderPassKey&) const noexcept = default;
};

struct VulkanOffscreenFramebufferEntry {
    VkRenderPass                                       renderPass = VK_NULL_HANDLE;
    u32                                                width      = 0;
    u32                                                height     = 0;
    std::array<VkImageView, kMaxColorAttachments + 1U> attachments{};
    u32                                                attachmentCount = 0;
    VkFramebuffer                                      framebuffer     = VK_NULL_HANDLE;
};

class VulkanCommandList;

class VulkanDevice final : public IRhiDevice {
public:
    explicit VulkanDevice(const RhiDeviceDesc& desc) noexcept;
    ~VulkanDevice() override;

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    bool IsValid() const noexcept {
        return m_device != VK_NULL_HANDLE &&
               m_allocator != VK_NULL_HANDLE &&
               m_descriptorPool != VK_NULL_HANDLE &&
               m_commandList != nullptr;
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

    // Internal accessors for VulkanSwapchain / Phase 5 CommandList
    VkInstance                 GetVkInstance() const noexcept { return m_instance; }
    VkPhysicalDevice           GetVkPhysicalDevice() const noexcept { return m_physicalDevice; }
    VkDevice                   GetVkDevice() const noexcept { return m_device; }
    VmaAllocator               GetVmaAllocator() const noexcept { return m_allocator; }
    VkQueue                    GetGraphicsQueue() const noexcept { return m_graphicsQueue; }
    u32                        GetGraphicsQueueFamily() const noexcept { return m_graphicsQueueFamily; }

    PFN_vkCmdBeginDebugUtilsLabelEXT GetCmdBeginDebugUtilsLabelFn() const noexcept { return m_vkCmdBeginDebugUtilsLabelEXT; }
    PFN_vkCmdEndDebugUtilsLabelEXT   GetCmdEndDebugUtilsLabelFn() const noexcept { return m_vkCmdEndDebugUtilsLabelEXT; }
    bool                             SupportsMultiDrawIndirect() const noexcept { return m_supportsMultiDrawIndirect; }
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    PFN_vkCmdDrawMeshTasksEXT              GetCmdDrawMeshTasksFn() const noexcept { return m_vkCmdDrawMeshTasksEXT; }
    PFN_vkCmdDrawMeshTasksIndirectEXT      GetVkCmdDrawMeshTasksIndirectEXT() const noexcept { return m_vkCmdDrawMeshTasksIndirectEXT; }
    PFN_vkCmdDrawMeshTasksIndirectCountEXT GetVkCmdDrawMeshTasksIndirectCountEXT() const noexcept { return m_vkCmdDrawMeshTasksIndirectCountEXT; }
#endif

    const VulkanBufferEntry*              GetBufferEntry(RhiBufferHandle handle) const noexcept { return m_buffers.Get(handle); }
    const VulkanTextureEntry*             GetTextureEntry(RhiTextureHandle handle) const noexcept { return m_textures.Get(handle); }
    VulkanTextureEntry*                   GetMutableTextureEntry(RhiTextureHandle handle) noexcept { return m_textures.Get(handle); }
    const VulkanPipelineEntry*            GetPipelineEntry(RhiPipelineHandle handle) const noexcept { return m_pipelines.Get(handle); }
    const VulkanDescriptorSetEntry*       GetDescriptorSetEntry(RhiDescriptorSetHandle handle) const noexcept { return m_descriptorSets.Get(handle); }
    const VulkanDescriptorSetLayoutEntry* GetDescriptorSetLayoutEntry(RhiDescriptorSetLayoutHandle handle) const noexcept { return m_descriptorSetLayouts.Get(handle); }
    const VulkanQueryPoolEntry*           GetQueryPoolEntry(RhiQueryPoolHandle handle) const noexcept { return m_queryPools.Get(handle); }

    VkImageView   GetOrCreateTextureSubresourceView(VulkanTextureEntry& entry,
                                                    VkImageViewType viewType,
                                                    u32 baseMip,
                                                    u32 mipCount,
                                                    u32 baseLayer,
                                                    u32 layerCount) noexcept;
    VkRenderPass  GetOrCreateRenderPass(VkFormat colorFormat,
                                        VkFormat depthFormat,
                                        RhiLoadOp colorLoadOp,
                                        RhiStoreOp colorStoreOp,
                                        RhiLoadOp depthLoadOp = RhiLoadOp::Clear,
                                        RhiStoreOp depthStoreOp = RhiStoreOp::DontCare) noexcept;
    VkRenderPass  GetOrCreateOffscreenRenderPass(const VulkanRenderPassKey& key) noexcept;
    VkFramebuffer GetOrCreateOffscreenFramebuffer(VkRenderPass renderPass,
                                                  u32 width,
                                                  u32 height,
                                                  std::span<const VkImageView> attachments) noexcept;
    bool          TransitionTextureLayout(RhiTextureHandle handle, VkImageLayout newLayout) noexcept;

private:
    std::unique_ptr<VulkanCommandList> m_commandList{};

    bool CreateInstance(const RhiDeviceDesc& desc) noexcept;
    bool SetupDebugMessenger() noexcept;
    bool PickPhysicalDevice(bool preferDiscreteGpu) noexcept;
    bool CreateLogicalDevice() noexcept;
    bool CreateMemoryAllocatorAndTransferPool() noexcept;
    bool CreateDescriptorPool() noexcept;
    void ProbePhysicalDeviceCapabilities(VkPhysicalDevice device) noexcept;
    bool BuildPipelineLayout(std::span<const RhiDescriptorSetLayoutHandle> descriptorSetLayouts,
                             std::span<const RhiPushConstantRange> pushConstantRanges,
                             std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline>& outStoredLayouts,
                             std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline>& outStoredPushRanges,
                             VkPipelineLayout& outPipelineLayout) noexcept;
    void InvalidateOffscreenFramebuffersForViews(std::span<const VkImageView> views) noexcept;
    bool ExecuteImmediateCommands(const void* userContext, void (*recordFn)(VkCommandBuffer, const void*)) noexcept;
    void Cleanup() noexcept;

    VkInstance               m_instance                  = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger            = VK_NULL_HANDLE;
    VkPhysicalDevice         m_physicalDevice            = VK_NULL_HANDLE;
    VkDevice                 m_device                    = VK_NULL_HANDLE;
    VmaAllocator             m_allocator                 = VK_NULL_HANDLE;
    VkQueue                  m_graphicsQueue             = VK_NULL_HANDLE;
    VkCommandPool            m_transferCommandPool       = VK_NULL_HANDLE;
    VkDescriptorPool         m_descriptorPool            = VK_NULL_HANDLE;
    VkDescriptorPool         m_bindlessDescriptorPool    = VK_NULL_HANDLE;
    u32                      m_graphicsQueueFamily       = UINT32_MAX;
    u32                      m_physicalApiVersion        = 0;
    VkPhysicalDeviceType     m_physicalDeviceType        = VK_PHYSICAL_DEVICE_TYPE_OTHER;
    bool                     m_supportsSwapchain         = false;
    bool                     m_validationEnabled         = false;
    bool                     m_debugUtilsEnabled         = false;
    bool                     m_supportsSamplerAnisotropy = false;
    bool                     m_supportsImageCubeArray    = false;
    bool                     m_supportsMultiDrawIndirect = false;
    f32                      m_maxSamplerAnisotropy      = 0.0f;
    PFN_vkCmdBeginDebugUtilsLabelEXT m_vkCmdBeginDebugUtilsLabelEXT = nullptr;
    PFN_vkCmdEndDebugUtilsLabelEXT   m_vkCmdEndDebugUtilsLabelEXT   = nullptr;
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    PFN_vkCmdDrawMeshTasksEXT              m_vkCmdDrawMeshTasksEXT              = nullptr;
    PFN_vkCmdDrawMeshTasksIndirectEXT      m_vkCmdDrawMeshTasksIndirectEXT      = nullptr;
    PFN_vkCmdDrawMeshTasksIndirectCountEXT m_vkCmdDrawMeshTasksIndirectCountEXT = nullptr;
#endif
    GpuCapabilities          m_gpuCaps{};
    usize                    m_allocatedGpuBytes         = 0;

    std::vector<std::pair<VulkanRenderPassKey, VkRenderPass>> m_renderPassCache{};
    std::vector<VulkanOffscreenFramebufferEntry>              m_offscreenFramebufferCache{};

    rhi::detail::HandlePool<VulkanBufferEntry, RhiBufferHandle>                           m_buffers{};
    rhi::detail::HandlePool<VulkanTextureEntry, RhiTextureHandle>                         m_textures{};
    rhi::detail::HandlePool<VulkanSamplerEntry, RhiSamplerHandle>                         m_samplers{};
    rhi::detail::HandlePool<VulkanDescriptorSetLayoutEntry, RhiDescriptorSetLayoutHandle> m_descriptorSetLayouts{};
    rhi::detail::HandlePool<VulkanDescriptorSetEntry, RhiDescriptorSetHandle>             m_descriptorSets{};
    rhi::detail::HandlePool<VulkanShaderEntry, RhiShaderHandle>                           m_shaders{};
    rhi::detail::HandlePool<VulkanPipelineEntry, RhiPipelineHandle>                       m_pipelines{};
    rhi::detail::HandlePool<VulkanQueryPoolEntry, RhiQueryPoolHandle>                     m_queryPools{};
};

} // namespace ixion