#include "VulkanDevice.h"
#include "VulkanHelpers.h"
#include "VulkanSwapchain.h"
#include "VulkanCommandList.h"
#include "ixion/core/Log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace ixion {
namespace {

constexpr const char* kValidationLayerName = "VK_LAYER_KHRONOS_validation";

bool IsLayerAvailable(const char* layerName) noexcept {
    u32 count = 0;
    if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS || count == 0) {
        return false;
    }
    std::vector<VkLayerProperties> layers(count);
    if (vkEnumerateInstanceLayerProperties(&count, layers.data()) != VK_SUCCESS) {
        return false;
    }
    for (const auto& layer : layers) {
        if (std::strcmp(layer.layerName, layerName) == 0) {
            return true;
        }
    }
    return false;
}

bool IsInstanceExtensionAvailable(const char* extName) noexcept {
    u32 count = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS || count == 0) {
        return false;
    }
    std::vector<VkExtensionProperties> exts(count);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data()) != VK_SUCCESS) {
        return false;
    }
    for (const auto& ext : exts) {
        if (std::strcmp(ext.extensionName, extName) == 0) {
            return true;
        }
    }
    return false;
}

bool HasDeviceExtension(const std::vector<VkExtensionProperties>& exts, const char* name) noexcept {
    for (const auto& ext : exts) {
        if (std::strcmp(ext.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

u32 FindGraphicsPresentQueueFamily(VkPhysicalDevice device) noexcept {
    u32 count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    if (count == 0) {
        return UINT32_MAX;
    }

    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());

    for (u32 i = 0; i < count; ++i) {
        const bool hasGraphics = (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
        if (!hasGraphics) {
            continue;
        }

#if defined(VK_USE_PLATFORM_WIN32_KHR)
        if (vkGetPhysicalDeviceWin32PresentationSupportKHR(device, i) == VK_TRUE) {
            return i;
        }
#else
        return i;
#endif
    }

    return UINT32_MAX;
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanDebugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
    void* userData)
{
    (void)type;
    (void)userData;
    const char* msg = (callbackData != nullptr && callbackData->pMessage != nullptr)
                          ? callbackData->pMessage
                          : "(null message)";

    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
        IX_LOG_ERROR("Vulkan", "%s", msg);
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0) {
        IX_LOG_WARN("Vulkan", "%s", msg);
    } else {
        IX_LOG_DEBUG("Vulkan", "%s", msg);
    }
    return VK_FALSE;
}

void PopulateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& info) noexcept {
    info                 = {};
    info.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    info.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    info.pfnUserCallback = VulkanDebugCallback;
}

bool DetectTbdrArchitecture(const VkPhysicalDeviceProperties& props) noexcept {
    switch (props.vendorID) {
        case 0x5143U: // Qualcomm Adreno (Quest 2)
        case 0x13B5U: // ARM Mali
        case 0x1010U: // Imagination PowerVR
        case 0x106BU: // Apple
        case 0x14E4U: // Broadcom
            return true;
        case 0x10DEU: // NVIDIA: Jetson integrated vs discrete desktop
            return props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
        case 0x1002U: // AMD (IMR)
        case 0x8086U: // Intel (IMR, e.g. X1200)
            return false;
        default:
            return props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    }
}

struct BufferCopyContext {
    VkBuffer     srcBuffer = VK_NULL_HANDLE;
    VkBuffer     dstBuffer = VK_NULL_HANDLE;
    VkDeviceSize dstOffset = 0;
    VkDeviceSize size      = 0;
};

void RecordBufferCopy(VkCommandBuffer cmd, const void* rawCtx) {
    const auto* ctx = static_cast<const BufferCopyContext*>(rawCtx);
    VkBufferCopy region{};
    region.srcOffset = 0;
    region.dstOffset = ctx->dstOffset;
    region.size      = ctx->size;
    vkCmdCopyBuffer(cmd, ctx->srcBuffer, ctx->dstBuffer, 1, &region);
}

struct ImageBarrierContext {
    VkImage            image     = VK_NULL_HANDLE;
    VkImageLayout      oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout      newLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageAspectFlags aspect    = VK_IMAGE_ASPECT_COLOR_BIT;
    u32                mipLevels = 1;
};

void RecordImageLayoutTransition(VkCommandBuffer cmd, const void* rawCtx) {
    const auto* ctx = static_cast<const ImageBarrierContext*>(rawCtx);

    VkImageMemoryBarrier barrier{};
    barrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout                       = ctx->oldLayout;
    barrier.newLayout                       = ctx->newLayout;
    barrier.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    barrier.image                           = ctx->image;
    barrier.subresourceRange.aspectMask     = ctx->aspect;
    barrier.subresourceRange.baseMipLevel   = 0;
    barrier.subresourceRange.levelCount     = ctx->mipLevels;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount     = 1;

    VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;

    if (ctx->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
        ctx->newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        srcStage              = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dstStage              = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (ctx->oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
               ctx->newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        srcStage              = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dstStage              = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (ctx->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
               ctx->newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        srcStage              = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dstStage              = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    } else {
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        srcStage              = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        dstStage              = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }

    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

struct TextureUploadContext {
    VkBuffer      stagingBuffer = VK_NULL_HANDLE;
    VkImage       dstImage      = VK_NULL_HANDLE;
    VkImageLayout oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
    u32           width         = 0;
    u32           height        = 0;
    u32           mipLevel      = 0;
    u32           arrayLayer    = 0;
};

void RecordTextureUpload(VkCommandBuffer cmd, const void* rawCtx) {
    const auto* ctx = static_cast<const TextureUploadContext*>(rawCtx);

    // 1. Transition ONLY this subresource (mipLevel, arrayLayer) oldLayout -> TRANSFER_DST_OPTIMAL
    if (ctx->oldLayout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        VkImageMemoryBarrier toTransfer{};
        toTransfer.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toTransfer.oldLayout                       = ctx->oldLayout;
        toTransfer.newLayout                       = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toTransfer.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image                           = ctx->dstImage;
        toTransfer.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        toTransfer.subresourceRange.baseMipLevel   = ctx->mipLevel;
        toTransfer.subresourceRange.levelCount     = 1;
        toTransfer.subresourceRange.baseArrayLayer = ctx->arrayLayer;
        toTransfer.subresourceRange.layerCount     = 1;
        toTransfer.dstAccessMask                   = VK_ACCESS_TRANSFER_WRITE_BIT;

        VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        if (ctx->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) {
            toTransfer.srcAccessMask = 0;
            srcStage                 = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        } else if (ctx->oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            toTransfer.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            srcStage                 = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        } else {
            toTransfer.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            srcStage                 = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        }

        vkCmdPipelineBarrier(cmd,
                             srcStage,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,
                             0, nullptr,
                             0, nullptr,
                             1, &toTransfer);
    }

    // 2. Copy staging buffer into target subresource (mipLevel, arrayLayer)
    VkBufferImageCopy region{};
    region.bufferOffset                    = 0;
    region.bufferRowLength                 = 0;
    region.bufferImageHeight               = 0;
    region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel       = ctx->mipLevel;
    region.imageSubresource.baseArrayLayer = ctx->arrayLayer;
    region.imageSubresource.layerCount     = 1;
    region.imageOffset                     = {0, 0, 0};
    region.imageExtent                     = {ctx->width, ctx->height, 1};

    vkCmdCopyBufferToImage(cmd,
                           ctx->stagingBuffer,
                           ctx->dstImage,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1,
                           &region);

    // 3. Transition target subresource TRANSFER_DST_OPTIMAL -> SHADER_READ_ONLY_OPTIMAL
    VkImageMemoryBarrier toSampled{};
    toSampled.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toSampled.oldLayout                       = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toSampled.newLayout                       = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toSampled.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    toSampled.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    toSampled.image                           = ctx->dstImage;
    toSampled.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    toSampled.subresourceRange.baseMipLevel   = ctx->mipLevel;
    toSampled.subresourceRange.levelCount     = 1;
    toSampled.subresourceRange.baseArrayLayer = ctx->arrayLayer;
    toSampled.subresourceRange.layerCount     = 1;
    toSampled.srcAccessMask                   = VK_ACCESS_TRANSFER_WRITE_BIT;
    toSampled.dstAccessMask                   = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0,
                         0, nullptr,
                         0, nullptr,
                         1, &toSampled);
}

const char* PhysicalDeviceTypeToString(VkPhysicalDeviceType type) noexcept {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return "Discrete";
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "Integrated";
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return "Virtual";
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            return "CPU";
        case VK_PHYSICAL_DEVICE_TYPE_OTHER:
        default:                                     return "Other";
    }
}

struct TextureReadbackContext {
    VkImage       srcImage      = VK_NULL_HANDLE;
    VkBuffer      stagingBuffer = VK_NULL_HANDLE;
    VkImageLayout currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    u32           width         = 0;
    u32           height        = 0;
};

void RecordTextureReadback(VkCommandBuffer cmd, const void* rawCtx) {
    const auto* ctx = static_cast<const TextureReadbackContext*>(rawCtx);

    // 1. Ensure prior writes are visible and transition mip 0, layer 0 to TRANSFER_SRC_OPTIMAL
    VkImageMemoryBarrier toTransfer{};
    toTransfer.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.oldLayout                       = ctx->currentLayout;
    toTransfer.newLayout                       = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toTransfer.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image                           = ctx->srcImage;
    toTransfer.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    toTransfer.subresourceRange.baseMipLevel   = 0;
    toTransfer.subresourceRange.levelCount     = 1;
    toTransfer.subresourceRange.baseArrayLayer = 0;
    toTransfer.subresourceRange.layerCount     = 1;
    toTransfer.srcAccessMask                   = VK_ACCESS_MEMORY_WRITE_BIT;
    toTransfer.dstAccessMask                   = VK_ACCESS_TRANSFER_READ_BIT;

    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,
                         0, nullptr,
                         0, nullptr,
                         1, &toTransfer);

    // 2. Copy mip 0, layer 0 into host-visible staging buffer
    VkBufferImageCopy region{};
    region.bufferOffset                    = 0;
    region.bufferRowLength                 = 0;
    region.bufferImageHeight               = 0;
    region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel       = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount     = 1;
    region.imageOffset                     = {0, 0, 0};
    region.imageExtent                     = {ctx->width, ctx->height, 1};

    vkCmdCopyImageToBuffer(cmd,
                           ctx->srcImage,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           ctx->stagingBuffer,
                           1,
                           &region);

    // 3. Restore original layout when different from TRANSFER_SRC_OPTIMAL (and not UNDEFINED)
    if (ctx->currentLayout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
        ctx->currentLayout != VK_IMAGE_LAYOUT_UNDEFINED) {
        VkImageMemoryBarrier restore{};
        restore.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        restore.oldLayout                       = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        restore.newLayout                       = ctx->currentLayout;
        restore.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
        restore.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
        restore.image                           = ctx->srcImage;
        restore.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        restore.subresourceRange.baseMipLevel   = 0;
        restore.subresourceRange.levelCount     = 1;
        restore.subresourceRange.baseArrayLayer = 0;
        restore.subresourceRange.layerCount     = 1;
        restore.srcAccessMask                   = VK_ACCESS_TRANSFER_READ_BIT;
        restore.dstAccessMask                   = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0,
                             0, nullptr,
                             0, nullptr,
                             1, &restore);
    }
}

} // namespace

VulkanDevice::VulkanDevice(const RhiDeviceDesc& desc) noexcept {
    if (!CreateInstance(desc)) {
        Cleanup();
        return;
    }

    if (m_validationEnabled) {
        (void)SetupDebugMessenger();
    }

    if (!PickPhysicalDevice(desc.preferDiscreteGpu)) {
        Cleanup();
        return;
    }

    if (!CreateLogicalDevice()) {
        Cleanup();
        return;
    }

    if (!CreateMemoryAllocatorAndTransferPool()) {
        Cleanup();
        return;
    }

    if (!CreateDescriptorPool()) {
        Cleanup();
        return;
    }

    m_commandList = std::make_unique<VulkanCommandList>(*this);
    if (!m_commandList->IsValid()) {
        Cleanup();
        return;
    }

    IX_LOG_INFO("RHI", "VulkanDevice initialized (queueFamily=%u, deviceType=%s, validation=%s, debugUtils=%s, VMA=ON, mem=%s, bindless=%s(max=%u), timestamps=%s(period=%.2fns), wireframe=%s, BC=%s, ASTC=%s, meshShader=%s, indirectCount=%s, multiDraw=%s).",
                m_graphicsQueueFamily,
                PhysicalDeviceTypeToString(m_physicalDeviceType),
                m_validationEnabled ? "ON" : "OFF",
                m_debugUtilsEnabled ? "ON" : "OFF",
                m_gpuCaps.isUma ? "UMA" : "Discrete",
                m_gpuCaps.supportsBindless ? "ON" : "OFF",
                m_gpuCaps.maxBindlessTextures,
                m_gpuCaps.supportsTimestampQueries ? "ON" : "OFF",
                m_gpuCaps.timestampPeriodNs,
                m_gpuCaps.supportsWireframe ? "ON" : "OFF",
                m_gpuCaps.supportsBcCompression ? "yes" : "no",
                m_gpuCaps.supportsAstcLdr ? "yes" : "no",
                m_gpuCaps.supportsMeshShaders ? "ON" : "OFF",
                m_gpuCaps.supportsDrawIndirectCount ? "ON" : "OFF",
                m_supportsMultiDrawIndirect ? "ON" : "OFF");
}

VulkanDevice::~VulkanDevice() {
    Cleanup();
}

void VulkanDevice::Cleanup() noexcept {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
        m_commandList.reset();

        const RhiResourceStats stats = GetResourceStats();
        if (stats.HasLeaks()) {
            IX_LOG_WARN("Vulkan",
                        "VulkanDevice shutting down with live resources (buffers=%u, textures=%u, shaders=%u, pipelines=%u, samplers=%u, descLayouts=%u, descSets=%u, queryPools=%u). Cleaning up automatically.",
                        stats.liveBuffers,
                        stats.liveTextures,
                        stats.liveShaders,
                        stats.livePipelines,
                        stats.liveSamplers,
                        stats.liveDescriptorLayouts,
                        stats.liveDescriptorSets,
                        stats.liveQueryPools);
        }

        m_pipelines.ForEachLive([this](VulkanPipelineEntry& entry) {
            if (entry.pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(m_device, entry.pipeline, nullptr);
            }
            if (entry.pipelineLayout != VK_NULL_HANDLE) {
                vkDestroyPipelineLayout(m_device, entry.pipelineLayout, nullptr);
            }
        });
        m_pipelines.Clear();

        m_shaders.ForEachLive([this](VulkanShaderEntry& entry) {
            if (entry.module != VK_NULL_HANDLE) {
                vkDestroyShaderModule(m_device, entry.module, nullptr);
            }
        });
        m_shaders.Clear();

        m_queryPools.ForEachLive([this](VulkanQueryPoolEntry& entry) {
            if (entry.pool != VK_NULL_HANDLE) {
                vkDestroyQueryPool(m_device, entry.pool, nullptr);
            }
        });
        m_queryPools.Clear();

        m_descriptorSets.ForEachLive([this](VulkanDescriptorSetEntry& entry) {
            VkDescriptorPool ownerPool = entry.fromBindlessPool ? m_bindlessDescriptorPool : m_descriptorPool;
            if (entry.set != VK_NULL_HANDLE && ownerPool != VK_NULL_HANDLE) {
                vkFreeDescriptorSets(m_device, ownerPool, 1, &entry.set);
            }
        });
        m_descriptorSets.Clear();

        if (m_bindlessDescriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(m_device, m_bindlessDescriptorPool, nullptr);
            m_bindlessDescriptorPool = VK_NULL_HANDLE;
        }

        if (m_descriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(m_device, m_descriptorPool, nullptr);
            m_descriptorPool = VK_NULL_HANDLE;
        }

        m_descriptorSetLayouts.ForEachLive([this](VulkanDescriptorSetLayoutEntry& entry) {
            if (entry.layout != VK_NULL_HANDLE) {
                vkDestroyDescriptorSetLayout(m_device, entry.layout, nullptr);
            }
        });
        m_descriptorSetLayouts.Clear();

        m_samplers.ForEachLive([this](VulkanSamplerEntry& entry) {
            if (entry.sampler != VK_NULL_HANDLE) {
                vkDestroySampler(m_device, entry.sampler, nullptr);
            }
        });
        m_samplers.Clear();

        for (auto& fbEntry : m_offscreenFramebufferCache) {
            if (fbEntry.framebuffer != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(m_device, fbEntry.framebuffer, nullptr);
            }
        }
        m_offscreenFramebufferCache.clear();

        m_textures.ForEachLive([this](VulkanTextureEntry& entry) {
            for (auto& kv : entry.subresourceViews) {
                if (kv.second != VK_NULL_HANDLE) {
                    vkDestroyImageView(m_device, kv.second, nullptr);
                }
            }
            entry.subresourceViews.clear();
            if (entry.view != VK_NULL_HANDLE) {
                vkDestroyImageView(m_device, entry.view, nullptr);
            }
            if (entry.image != VK_NULL_HANDLE && m_allocator != VK_NULL_HANDLE) {
                vmaDestroyImage(m_allocator, entry.image, entry.allocation);
            }
        });
        m_textures.Clear();

        m_buffers.ForEachLive([this](VulkanBufferEntry& entry) {
            if (entry.buffer != VK_NULL_HANDLE && m_allocator != VK_NULL_HANDLE) {
                vmaDestroyBuffer(m_allocator, entry.buffer, entry.allocation);
            }
        });
        m_buffers.Clear();
        m_allocatedGpuBytes = 0;

        for (auto& kv : m_renderPassCache) {
            if (kv.second != VK_NULL_HANDLE) {
                vkDestroyRenderPass(m_device, kv.second, nullptr);
            }
        }
        m_renderPassCache.clear();

        if (m_transferCommandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_device, m_transferCommandPool, nullptr);
            m_transferCommandPool = VK_NULL_HANDLE;
        }

        if (m_allocator != VK_NULL_HANDLE) {
            vmaDestroyAllocator(m_allocator);
            m_allocator = VK_NULL_HANDLE;
        }

        vkDestroyDevice(m_device, nullptr);
        m_device        = VK_NULL_HANDLE;
        m_graphicsQueue = VK_NULL_HANDLE;
    }

    if (m_debugMessenger != VK_NULL_HANDLE && m_instance != VK_NULL_HANDLE) {
        auto destroyFn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroyFn != nullptr) {
            destroyFn(m_instance, m_debugMessenger, nullptr);
        }
        m_debugMessenger = VK_NULL_HANDLE;
    }

    if (m_instance != VK_NULL_HANDLE) {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }

    m_vkCmdBeginDebugUtilsLabelEXT = nullptr;
    m_vkCmdEndDebugUtilsLabelEXT   = nullptr;
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    m_vkCmdDrawMeshTasksEXT              = nullptr;
    m_vkCmdDrawMeshTasksIndirectEXT      = nullptr;
    m_vkCmdDrawMeshTasksIndirectCountEXT = nullptr;
#endif
    m_debugUtilsEnabled            = false;
    m_supportsSwapchain            = false;
    m_supportsMultiDrawIndirect    = false;
    m_physicalDeviceType           = VK_PHYSICAL_DEVICE_TYPE_OTHER;
    m_physicalDevice               = VK_NULL_HANDLE;
    m_graphicsQueueFamily          = UINT32_MAX;
}

bool VulkanDevice::CreateInstance(const RhiDeviceDesc& desc) noexcept {
    VkApplicationInfo appInfo{};
    appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName   = (desc.appName != nullptr) ? desc.appName : "Ixion Engine";
    appInfo.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    appInfo.pEngineName        = "Ixion Engine";
    appInfo.engineVersion      = VK_MAKE_API_VERSION(0, 0, 1, 0);
    appInfo.apiVersion         = VK_API_VERSION_1_3;

    std::vector<const char*> extensions{};
#if !defined(IXION_VULKAN_HEADLESS)
    if (IsInstanceExtensionAvailable(VK_KHR_SURFACE_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
    }
#if defined(VK_USE_PLATFORM_WIN32_KHR)
    if (IsInstanceExtensionAvailable(VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
    }
#elif defined(VK_USE_PLATFORM_WAYLAND_KHR)
    if (IsInstanceExtensionAvailable(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
    }
#elif defined(VK_USE_PLATFORM_XLIB_KHR)
    if (IsInstanceExtensionAvailable(VK_KHR_XLIB_SURFACE_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
    }
#endif
#endif

    std::vector<const char*> layers{};
    const bool hasDebugUtils = IsInstanceExtensionAvailable(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (desc.enableValidation) {
        if (IsLayerAvailable(kValidationLayerName) && hasDebugUtils) {
            layers.push_back(kValidationLayerName);
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            m_validationEnabled = true;
            m_debugUtilsEnabled = true;
        } else {
            IX_LOG_WARN("Vulkan", "Validation layer or VK_EXT_debug_utils unavailable; continuing without validation.");
            if (hasDebugUtils) {
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                m_debugUtilsEnabled = true;
            }
        }
    } else if (hasDebugUtils) {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        m_debugUtilsEnabled = true;
    }

    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
    VkInstanceCreateInfo createInfo{};
    createInfo.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo        = &appInfo;
    createInfo.enabledExtensionCount   = static_cast<u32>(extensions.size());
    createInfo.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    createInfo.enabledLayerCount       = static_cast<u32>(layers.size());
    createInfo.ppEnabledLayerNames     = layers.empty() ? nullptr : layers.data();

    if (m_validationEnabled) {
        PopulateDebugMessengerCreateInfo(debugCreateInfo);
        createInfo.pNext = &debugCreateInfo;
    }

    const VkResult result = vkCreateInstance(&createInfo, nullptr, &m_instance);
    if (result != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateInstance failed (VkResult=%d).", static_cast<int>(result));
        return false;
    }

    if (m_debugUtilsEnabled) {
        m_vkCmdBeginDebugUtilsLabelEXT = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
            vkGetInstanceProcAddr(m_instance, "vkCmdBeginDebugUtilsLabelEXT"));
        m_vkCmdEndDebugUtilsLabelEXT = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(
            vkGetInstanceProcAddr(m_instance, "vkCmdEndDebugUtilsLabelEXT"));
    }
    return true;
}

bool VulkanDevice::SetupDebugMessenger() noexcept {
    VkDebugUtilsMessengerCreateInfoEXT createInfo{};
    PopulateDebugMessengerCreateInfo(createInfo);

    auto createFn = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
    if (createFn == nullptr) {
        IX_LOG_WARN("Vulkan", "vkCreateDebugUtilsMessengerEXT not found.");
        return false;
    }

    const VkResult res = createFn(m_instance, &createInfo, nullptr, &m_debugMessenger);
    if (res != VK_SUCCESS) {
        IX_LOG_WARN("Vulkan", "Failed to create Vulkan debug messenger (VkResult=%d).", static_cast<int>(res));
        return false;
    }
    return true;
}

bool VulkanDevice::PickPhysicalDevice(bool preferDiscreteGpu) noexcept {
    u32 deviceCount = 0;
    if (vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr) != VK_SUCCESS || deviceCount == 0) {
        IX_LOG_ERROR("Vulkan", "No Vulkan-capable physical devices found.");
        return false;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    if (vkEnumeratePhysicalDevices(m_instance, &deviceCount, devices.data()) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkEnumeratePhysicalDevices failed.");
        return false;
    }

    VkPhysicalDevice bestDevice            = VK_NULL_HANDLE;
    u32              bestQueueFamily       = UINT32_MAX;
    u32              bestScore             = 0;
    bool             bestSupportsSwapchain = false;

    for (const VkPhysicalDevice candidate : devices) {
        const u32 queueFamily = FindGraphicsPresentQueueFamily(candidate);
        if (queueFamily == UINT32_MAX) {
            continue;
        }

        u32 extCount = 0;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> exts(extCount);
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, exts.data());
        const bool hasSwapchain = HasDeviceExtension(exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
#if !defined(IXION_VULKAN_HEADLESS)
        if (!hasSwapchain) {
            continue;
        }
#endif

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);

        u32 score = 10U;
        switch (props.deviceType) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                score = preferDiscreteGpu ? 1000U : 300U;
                break;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                score = 200U;
                break;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                score = 100U;
                break;
            case VK_PHYSICAL_DEVICE_TYPE_CPU:
                score = 20U; // Mesa Lavapipe / llvmpipe software Vulkan ICD
                break;
            case VK_PHYSICAL_DEVICE_TYPE_OTHER:
            default:
                score = 10U;
                break;
        }

        if (score > bestScore) {
            bestScore             = score;
            bestDevice            = candidate;
            bestQueueFamily       = queueFamily;
            bestSupportsSwapchain = hasSwapchain;
        }
    }

    if (bestDevice == VK_NULL_HANDLE) {
        IX_LOG_ERROR("Vulkan", "No suitable Vulkan physical device supports required graphics queues.");
        return false;
    }

    m_physicalDevice      = bestDevice;
    m_graphicsQueueFamily = bestQueueFamily;
    m_supportsSwapchain   = bestSupportsSwapchain;
    ProbePhysicalDeviceCapabilities(m_physicalDevice);
    return true;
}

void VulkanDevice::ProbePhysicalDeviceCapabilities(VkPhysicalDevice device) noexcept {
    VkPhysicalDeviceProperties baseProps{};
    vkGetPhysicalDeviceProperties(device, &baseProps);
    m_physicalApiVersion = baseProps.apiVersion;
    m_physicalDeviceType = baseProps.deviceType;

    u32 extCount = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> exts(extCount);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, exts.data());
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    const bool hasMeshShaderExt = HasDeviceExtension(exts, VK_EXT_MESH_SHADER_EXTENSION_NAME);
#endif

    VkPhysicalDeviceVulkan12Properties vk12Props{};
    vk12Props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;

#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    VkPhysicalDeviceMeshShaderPropertiesEXT meshShaderProps{};
    meshShaderProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
#endif

    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    void** propsNextTail = &props2.pNext;
    if (baseProps.apiVersion >= VK_API_VERSION_1_2) {
        *propsNextTail = &vk12Props;
        propsNextTail  = &vk12Props.pNext;
    }
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    if (hasMeshShaderExt) {
        *propsNextTail = &meshShaderProps;
        propsNextTail  = &meshShaderProps.pNext;
    }
#endif
    vkGetPhysicalDeviceProperties2(device, &props2);

    VkPhysicalDeviceVulkan12Features vk12Features{};
    vk12Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;

#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatures{};
    meshShaderFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
#endif

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    void** featuresNextTail = &features2.pNext;
    if (baseProps.apiVersion >= VK_API_VERSION_1_2) {
        *featuresNextTail = &vk12Features;
        featuresNextTail  = &vk12Features.pNext;
    }
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    if (hasMeshShaderExt) {
        *featuresNextTail = &meshShaderFeatures;
        featuresNextTail  = &meshShaderFeatures.pNext;
    }
#endif
    vkGetPhysicalDeviceFeatures2(device, &features2);

    u32 queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);
    u32 timestampValidBits = 0;
    if (queueFamilyCount > 0U && m_graphicsQueueFamily < queueFamilyCount) {
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());
        timestampValidBits = queueFamilies[m_graphicsQueueFamily].timestampValidBits;
    }

    VkPhysicalDeviceMemoryProperties memProps{};
    vkGetPhysicalDeviceMemoryProperties(device, &memProps);

    u64 vramBytes = 0;
    for (u32 i = 0; i < memProps.memoryHeapCount; ++i) {
        if ((memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) {
            vramBytes += static_cast<u64>(memProps.memoryHeaps[i].size);
        }
    }

    bool hasPureDeviceLocal        = false;
    bool hasDeviceLocalHostVisible = false;
    for (u32 i = 0; i < memProps.memoryTypeCount; ++i) {
        const VkMemoryPropertyFlags flags = memProps.memoryTypes[i].propertyFlags;
        const bool isDeviceLocal          = (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
        const bool isHostVisible          = (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
        if (isDeviceLocal && !isHostVisible) {
            hasPureDeviceLocal = true;
        }
        if (isDeviceLocal && isHostVisible) {
            hasDeviceLocalHostVisible = true;
        }
    }

    const bool supportsBindlessFeatures =
        (baseProps.apiVersion >= VK_API_VERSION_1_2) &&
        (vk12Features.descriptorBindingPartiallyBound == VK_TRUE) &&
        (vk12Features.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE) &&
        (vk12Features.shaderSampledImageArrayNonUniformIndexing == VK_TRUE);
    const u32 maxBindlessTextures = supportsBindlessFeatures
                                        ? std::min<u32>(vk12Props.maxDescriptorSetUpdateAfterBindSampledImages,
                                                        kDefaultMaxBindlessTextures)
                                        : 0U;
    const bool supportsBindless   = supportsBindlessFeatures && (maxBindlessTextures > 0U);
    const bool supportsTimestamps = (baseProps.limits.timestampPeriod > 0.0f) && (timestampValidBits > 0U);

#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    const bool supportsMeshShaders =
        hasMeshShaderExt &&
        (meshShaderFeatures.taskShader == VK_TRUE) &&
        (meshShaderFeatures.meshShader == VK_TRUE) &&
        (meshShaderProps.maxMeshOutputVertices >= 64U) &&
        (meshShaderProps.maxMeshOutputPrimitives >= 124U);
#else
    const bool supportsMeshShaders = false;
#endif

    m_supportsMultiDrawIndirect = (features2.features.multiDrawIndirect == VK_TRUE);
    const bool supportsDrawIndirectCountCore =
        (baseProps.apiVersion >= VK_API_VERSION_1_2) &&
        (vk12Features.drawIndirectCount == VK_TRUE);

    VkFormatProperties r32FloatProps{};
    vkGetPhysicalDeviceFormatProperties(device, VK_FORMAT_R32_SFLOAT, &r32FloatProps);
    constexpr VkFormatFeatureFlags kRequiredHiZFeatures =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    if ((r32FloatProps.optimalTilingFeatures & kRequiredHiZFeatures) != kRequiredHiZFeatures) {
        IX_LOG_WARN("Vulkan",
                    "Physical device lacks SAMPLED|STORAGE optimal tiling features for VK_FORMAT_R32_SFLOAT (flags=0x%X).",
                    static_cast<u32>(r32FloatProps.optimalTilingFeatures));
    }

    m_gpuCaps                           = {};
    m_gpuCaps.probed                    = true;
    m_gpuCaps.supportsVulkan            = true;
    m_gpuCaps.supportsBufferDeviceAddr  = (vk12Features.bufferDeviceAddress == VK_TRUE) ||
                                          HasDeviceExtension(exts, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
    m_gpuCaps.supportsDrawIndirectCount = m_supportsMultiDrawIndirect && supportsDrawIndirectCountCore;
    m_gpuCaps.supportsMeshShaders       = supportsMeshShaders;
    m_gpuCaps.isTbdr                    = DetectTbdrArchitecture(baseProps);
    m_gpuCaps.isUma                     = (baseProps.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) ||
                                          (hasDeviceLocalHostVisible && !hasPureDeviceLocal);
    m_gpuCaps.vramBytes                 = vramBytes;
    m_gpuCaps.supportsBindless          = supportsBindless;
    m_gpuCaps.maxBindlessTextures       = maxBindlessTextures;
    m_gpuCaps.supportsTimestampQueries  = supportsTimestamps;
    m_gpuCaps.timestampPeriodNs         = supportsTimestamps ? baseProps.limits.timestampPeriod : 0.0f;
    m_gpuCaps.supportsWireframe         = (features2.features.fillModeNonSolid == VK_TRUE);
    m_gpuCaps.supportsBcCompression     = (features2.features.textureCompressionBC == VK_TRUE);
    m_gpuCaps.supportsAstcLdr           = (features2.features.textureCompressionASTC_LDR == VK_TRUE);

    m_supportsSamplerAnisotropy         = (features2.features.samplerAnisotropy == VK_TRUE);
    m_supportsImageCubeArray            = (features2.features.imageCubeArray == VK_TRUE);
    m_maxSamplerAnisotropy              = m_supportsSamplerAnisotropy ? baseProps.limits.maxSamplerAnisotropy : 0.0f;

    IX_LOG_INFO("Vulkan", "Selected GPU: %s (type=%s, API %u.%u.%u, vendor=0x%04X, maxAniso=%.1f, BC=%s, ASTC=%s, meshShader=%s, indirectCount=%s, multiDraw=%s)",
                baseProps.deviceName,
                PhysicalDeviceTypeToString(baseProps.deviceType),
                VK_API_VERSION_MAJOR(baseProps.apiVersion),
                VK_API_VERSION_MINOR(baseProps.apiVersion),
                VK_API_VERSION_PATCH(baseProps.apiVersion),
                baseProps.vendorID,
                m_maxSamplerAnisotropy,
                m_gpuCaps.supportsBcCompression ? "yes" : "no",
                m_gpuCaps.supportsAstcLdr ? "yes" : "no",
                m_gpuCaps.supportsMeshShaders ? "ON" : "OFF",
                m_gpuCaps.supportsDrawIndirectCount ? "ON" : "OFF",
                m_supportsMultiDrawIndirect ? "ON" : "OFF");
}

bool VulkanDevice::CreateLogicalDevice() noexcept {
    const f32 queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = m_graphicsQueueFamily;
    queueInfo.queueCount       = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    std::vector<const char*> deviceExtensions{};
#if !defined(IXION_VULKAN_HEADLESS)
    if (m_supportsSwapchain) {
        deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
#endif
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    if (m_gpuCaps.supportsMeshShaders) {
        deviceExtensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);
    }
#endif

    VkPhysicalDeviceFeatures enabledFeatures{};
    enabledFeatures.samplerAnisotropy          = m_supportsSamplerAnisotropy ? VK_TRUE : VK_FALSE;
    enabledFeatures.imageCubeArray             = m_supportsImageCubeArray ? VK_TRUE : VK_FALSE;
    enabledFeatures.fillModeNonSolid           = m_gpuCaps.supportsWireframe ? VK_TRUE : VK_FALSE;
    enabledFeatures.textureCompressionBC       = m_gpuCaps.supportsBcCompression ? VK_TRUE : VK_FALSE;
    enabledFeatures.textureCompressionASTC_LDR = m_gpuCaps.supportsAstcLdr ? VK_TRUE : VK_FALSE;
    enabledFeatures.multiDrawIndirect          = m_supportsMultiDrawIndirect ? VK_TRUE : VK_FALSE;

    VkDeviceCreateInfo createInfo{};
    createInfo.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.pNext                   = nullptr;
    createInfo.queueCreateInfoCount    = 1;
    createInfo.pQueueCreateInfos       = &queueInfo;
    createInfo.pEnabledFeatures        = &enabledFeatures;
    createInfo.enabledExtensionCount   = static_cast<u32>(deviceExtensions.size());
    createInfo.ppEnabledExtensionNames = deviceExtensions.empty() ? nullptr : deviceExtensions.data();
    createInfo.enabledLayerCount       = 0;
    createInfo.ppEnabledLayerNames     = nullptr;

    void** pNextTail = const_cast<void**>(&createInfo.pNext);

    VkPhysicalDeviceVulkan12Features enabledVulkan12{};
    const bool enableVk12Bindless      = (m_physicalApiVersion >= VK_API_VERSION_1_2) && m_gpuCaps.supportsBindless;
    const bool enableVk12IndirectCount = (m_physicalApiVersion >= VK_API_VERSION_1_2) && m_gpuCaps.supportsDrawIndirectCount;
    if (enableVk12Bindless || enableVk12IndirectCount) {
        enabledVulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        if (enableVk12Bindless) {
            enabledVulkan12.descriptorBindingPartiallyBound              = VK_TRUE;
            enabledVulkan12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
            enabledVulkan12.shaderSampledImageArrayNonUniformIndexing    = VK_TRUE;
        }
        if (enableVk12IndirectCount) {
            enabledVulkan12.drawIndirectCount = VK_TRUE;
        }
        *pNextTail = &enabledVulkan12;
        pNextTail  = &enabledVulkan12.pNext;
    }

    VkPhysicalDeviceVulkan13Features enabledVulkan13{};
    if (m_physicalApiVersion >= VK_API_VERSION_1_3) {
        VkPhysicalDeviceVulkan13Features supportedVulkan13{};
        supportedVulkan13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;

        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &supportedVulkan13;
        vkGetPhysicalDeviceFeatures2(m_physicalDevice, &features2);

        if (supportedVulkan13.shaderDemoteToHelperInvocation == VK_TRUE ||
            supportedVulkan13.maintenance4 == VK_TRUE) {
            enabledVulkan13.sType                          = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
            enabledVulkan13.shaderDemoteToHelperInvocation = supportedVulkan13.shaderDemoteToHelperInvocation;
            enabledVulkan13.maintenance4                   = supportedVulkan13.maintenance4;
            *pNextTail = &enabledVulkan13;
            pNextTail  = &enabledVulkan13.pNext;
        }
    }

#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    VkPhysicalDeviceMeshShaderFeaturesEXT enabledMeshShader{};
    if (m_gpuCaps.supportsMeshShaders) {
        enabledMeshShader.sType      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        enabledMeshShader.taskShader = VK_TRUE;
        enabledMeshShader.meshShader = VK_TRUE;
        *pNextTail = &enabledMeshShader;
        pNextTail  = &enabledMeshShader.pNext;
    }
#endif

    const VkResult res = vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateDevice failed (VkResult=%d).", static_cast<int>(res));
        return false;
    }

    vkGetDeviceQueue(m_device, m_graphicsQueueFamily, 0, &m_graphicsQueue);

#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    if (m_gpuCaps.supportsMeshShaders) {
        m_vkCmdDrawMeshTasksEXT = reinterpret_cast<PFN_vkCmdDrawMeshTasksEXT>(
            vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksEXT"));
        if (m_vkCmdDrawMeshTasksEXT == nullptr) {
            IX_LOG_WARN("Vulkan", "vkCmdDrawMeshTasksEXT could not be resolved; disabling mesh shader support.");
            m_gpuCaps.supportsMeshShaders = false;
        } else {
            m_vkCmdDrawMeshTasksIndirectEXT = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectEXT>(
                vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksIndirectEXT"));
            m_vkCmdDrawMeshTasksIndirectCountEXT = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectCountEXT>(
                vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksIndirectCountEXT"));
        }
    }
#endif
    return true;
}

bool VulkanDevice::CreateMemoryAllocatorAndTransferPool() noexcept {
    VmaAllocatorCreateInfo allocInfo{};
    allocInfo.vulkanApiVersion = (m_physicalApiVersion >= VK_API_VERSION_1_1)
                                     ? std::min<u32>(m_physicalApiVersion, VK_API_VERSION_1_3)
                                     : VK_API_VERSION_1_1;
    allocInfo.physicalDevice   = m_physicalDevice;
    allocInfo.device           = m_device;
    allocInfo.instance         = m_instance;

    const VkResult vmaRes = vmaCreateAllocator(&allocInfo, &m_allocator);
    if (vmaRes != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vmaCreateAllocator failed (VkResult=%d).", static_cast<int>(vmaRes));
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_graphicsQueueFamily;

    const VkResult poolRes = vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_transferCommandPool);
    if (poolRes != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to create transient transfer command pool (VkResult=%d).", static_cast<int>(poolRes));
        return false;
    }
    return true;
}

bool VulkanDevice::CreateDescriptorPool() noexcept {
    constexpr std::array<VkDescriptorPoolSize, 4> poolSizes{{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 128U},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 128U},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 128U},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 128U}
    }};

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets       = 256U;
    poolInfo.poolSizeCount = static_cast<u32>(poolSizes.size());
    poolInfo.pPoolSizes    = poolSizes.data();

    const VkResult res = vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_descriptorPool);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateDescriptorPool failed (VkResult=%d).", static_cast<int>(res));
        return false;
    }

    if (m_gpuCaps.supportsBindless && m_gpuCaps.maxBindlessTextures > 0U) {
        constexpr u32 kMaxBindlessSets = 32U;
        const std::array<VkDescriptorPoolSize, 4> bindlessSizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxBindlessSets * m_gpuCaps.maxBindlessTextures},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 128U},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64U},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64U}
        }};

        VkDescriptorPoolCreateInfo bindlessPoolInfo{};
        bindlessPoolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        bindlessPoolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT |
                                         VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        bindlessPoolInfo.maxSets       = kMaxBindlessSets;
        bindlessPoolInfo.poolSizeCount = static_cast<u32>(bindlessSizes.size());
        bindlessPoolInfo.pPoolSizes    = bindlessSizes.data();

        const VkResult bRes = vkCreateDescriptorPool(m_device, &bindlessPoolInfo, nullptr, &m_bindlessDescriptorPool);
        if (bRes != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "vkCreateDescriptorPool (bindless) failed (VkResult=%d).", static_cast<int>(bRes));
            return false;
        }
    }

    return true;
}

bool VulkanDevice::ExecuteImmediateCommands(const void* userContext,
                                            void (*recordFn)(VkCommandBuffer, const void*)) noexcept {
    if (m_device == VK_NULL_HANDLE || m_transferCommandPool == VK_NULL_HANDLE || recordFn == nullptr) {
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_transferCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_device, &allocInfo, &cmd) != VK_SUCCESS) {
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        vkFreeCommandBuffers(m_device, m_transferCommandPool, 1, &cmd);
        return false;
    }

    recordFn(cmd, userContext);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        vkFreeCommandBuffers(m_device, m_transferCommandPool, 1, &cmd);
        return false;
    }

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence   = VK_NULL_HANDLE;
    if (vkCreateFence(m_device, &fenceInfo, nullptr, &fence) != VK_SUCCESS) {
        vkFreeCommandBuffers(m_device, m_transferCommandPool, 1, &cmd);
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &cmd;

    const VkResult submitRes = vkQueueSubmit(m_graphicsQueue, 1, &submitInfo, fence);
    if (submitRes == VK_SUCCESS) {
        vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
    }

    vkDestroyFence(m_device, fence, nullptr);
    vkFreeCommandBuffers(m_device, m_transferCommandPool, 1, &cmd);
    return submitRes == VK_SUCCESS;
}

RhiResourceStats VulkanDevice::GetResourceStats() const noexcept {
    RhiResourceStats stats{};
    stats.liveBuffers           = m_buffers.GetLiveCount();
    stats.liveTextures          = m_textures.GetLiveCount();
    stats.liveShaders           = m_shaders.GetLiveCount();
    stats.livePipelines         = m_pipelines.GetLiveCount();
    stats.liveSamplers          = m_samplers.GetLiveCount();
    stats.liveDescriptorLayouts = m_descriptorSetLayouts.GetLiveCount();
    stats.liveDescriptorSets    = m_descriptorSets.GetLiveCount();
    stats.liveQueryPools        = m_queryPools.GetLiveCount();
    stats.allocatedGpuBytes     = m_allocatedGpuBytes;
    return stats;
}

std::unique_ptr<IRhiSwapchain> VulkanDevice::CreateSwapchain(const RhiSwapchainDesc& desc) noexcept {
#if defined(IXION_VULKAN_HEADLESS)
    (void)desc;
    IX_LOG_WARN("Vulkan", "CreateSwapchain is unavailable when IXION_VULKAN_HEADLESS is enabled.");
    return nullptr;
#else
    if (!IsValid() || !m_supportsSwapchain || !desc.windowHandle.IsValid()) {
        IX_LOG_ERROR("Vulkan", "CreateSwapchain failed: invalid device, unsupported swapchain, or invalid window handle.");
        return nullptr;
    }

    auto swapchain = std::make_unique<VulkanSwapchain>(*this, desc);
    if (!swapchain->IsValid()) {
        return nullptr;
    }
    return swapchain;
#endif
}

RhiBufferHandle VulkanDevice::CreateBuffer(const RhiBufferDesc& desc) noexcept {
    if (!IsValid() || desc.sizeBytes == 0 || desc.usage == RhiBufferUsage::None) {
        return {};
    }

    VkBufferUsageFlags vkUsage = rhi::vk::ToVkBufferUsage(desc.usage);
    if (desc.memoryUsage == RhiMemoryUsage::GpuOnly) {
        vkUsage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size        = static_cast<VkDeviceSize>(desc.sizeBytes);
    bufferInfo.usage       = vkUsage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocCreateInfo{};
    switch (desc.memoryUsage) {
        case RhiMemoryUsage::GpuOnly:
            if (m_gpuCaps.isUma) {
                // UMA optimization: allow direct mapped write to device-local memory when available
                allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
                allocCreateInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                        VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT |
                                        VMA_ALLOCATION_CREATE_MAPPED_BIT;
            } else {
                allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                allocCreateInfo.flags = 0;
            }
            break;

        case RhiMemoryUsage::CpuToGpu:
            allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
            allocCreateInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
            break;

        case RhiMemoryUsage::GpuToCpu:
            allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
            allocCreateInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
            break;
    }

    VkBuffer          vkBuffer   = VK_NULL_HANDLE;
    VmaAllocation     allocation = VK_NULL_HANDLE;
    VmaAllocationInfo allocInfo{};

    const VkResult res = vmaCreateBuffer(m_allocator, &bufferInfo, &allocCreateInfo, &vkBuffer, &allocation, &allocInfo);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vmaCreateBuffer failed (size=%zu, VkResult=%d).", desc.sizeBytes, static_cast<int>(res));
        return {};
    }

    VkMemoryPropertyFlags memFlags = 0;
    vmaGetAllocationMemoryProperties(m_allocator, allocation, &memFlags);
    const bool isHostVisible = ((memFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) && (allocInfo.pMappedData != nullptr);

    VulkanBufferEntry entry{};
    entry.buffer        = vkBuffer;
    entry.allocation    = allocation;
    entry.mappedData    = isHostVisible ? allocInfo.pMappedData : nullptr;
    entry.sizeBytes     = desc.sizeBytes;
    entry.allocBytes    = static_cast<usize>(allocInfo.size);
    entry.usage         = desc.usage;
    entry.memoryUsage   = desc.memoryUsage;
    entry.isHostVisible = isHostVisible;

    m_allocatedGpuBytes += entry.allocBytes;
    return m_buffers.Emplace(entry);
}

void VulkanDevice::DestroyBuffer(RhiBufferHandle handle) noexcept {
    VulkanBufferEntry removed{};
    if (!m_buffers.Remove(handle, &removed)) {
        return;
    }

    if (removed.buffer != VK_NULL_HANDLE && m_allocator != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_allocator, removed.buffer, removed.allocation);
    }

    m_allocatedGpuBytes = (removed.allocBytes <= m_allocatedGpuBytes)
                              ? (m_allocatedGpuBytes - removed.allocBytes)
                              : 0;
}

bool VulkanDevice::UploadBufferData(RhiBufferHandle handle,
                                    const void* data,
                                    usize sizeBytes,
                                    usize offsetBytes) noexcept {
    const VulkanBufferEntry* entry = m_buffers.Get(handle);
    if (entry == nullptr || data == nullptr || sizeBytes == 0) {
        return false;
    }
    if (offsetBytes > entry->sizeBytes || sizeBytes > (entry->sizeBytes - offsetBytes)) {
        return false;
    }

    // Fast path: host-visible buffers (CpuToGpu or UMA device-local mapped memory)
    if (entry->isHostVisible && entry->mappedData != nullptr) {
        u8* dst = static_cast<u8*>(entry->mappedData) + offsetBytes;
        std::memcpy(dst, data, sizeBytes);
        vmaFlushAllocation(m_allocator, entry->allocation, static_cast<VkDeviceSize>(offsetBytes), static_cast<VkDeviceSize>(sizeBytes));
        return true;
    }

    // Discrete GPU path: transient staging buffer + GPU copy
    VkBufferCreateInfo stagingBufInfo{};
    stagingBufInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    stagingBufInfo.size        = static_cast<VkDeviceSize>(sizeBytes);
    stagingBufInfo.usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    stagingBufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo stagingAllocCreate{};
    stagingAllocCreate.usage = VMA_MEMORY_USAGE_AUTO;
    stagingAllocCreate.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                               VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VkBuffer          stagingBuffer = VK_NULL_HANDLE;
    VmaAllocation     stagingAlloc  = VK_NULL_HANDLE;
    VmaAllocationInfo stagingInfo{};
    if (vmaCreateBuffer(m_allocator, &stagingBufInfo, &stagingAllocCreate, &stagingBuffer, &stagingAlloc, &stagingInfo) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to allocate transient staging buffer (%zu bytes).", sizeBytes);
        return false;
    }

    std::memcpy(stagingInfo.pMappedData, data, sizeBytes);
    vmaFlushAllocation(m_allocator, stagingAlloc, 0, static_cast<VkDeviceSize>(sizeBytes));

    BufferCopyContext copyCtx{};
    copyCtx.srcBuffer = stagingBuffer;
    copyCtx.dstBuffer = entry->buffer;
    copyCtx.dstOffset = static_cast<VkDeviceSize>(offsetBytes);
    copyCtx.size      = static_cast<VkDeviceSize>(sizeBytes);

    const bool ok = ExecuteImmediateCommands(&copyCtx, RecordBufferCopy);
    vmaDestroyBuffer(m_allocator, stagingBuffer, stagingAlloc);
    return ok;
}

RhiTextureHandle VulkanDevice::CreateTexture(const RhiTextureDesc& desc) noexcept {
    const VkFormat vkFormat = rhi::vk::ToVkFormat(desc.format);
    if (!IsValid() || desc.width == 0U || desc.height == 0U || desc.mipLevels == 0U ||
        desc.arrayLayers == 0U || vkFormat == VK_FORMAT_UNDEFINED || desc.usage == RhiTextureUsage::None) {
        return {};
    }
    if (desc.mipLevels > rhi::vk::MaxMipLevelsForExtent(desc.width, desc.height)) {
        return {};
    }
    if (IsBcCompressedFormat(desc.format) && !m_gpuCaps.supportsBcCompression) {
        IX_LOG_WARN("Vulkan", "CreateTexture rejected compressed BC format '%s': GPU does not support textureCompressionBC.",
                    ToString(desc.format));
        return {};
    }
    if (IsAstcCompressedFormat(desc.format) && !m_gpuCaps.supportsAstcLdr) {
        IX_LOG_WARN("Vulkan", "CreateTexture rejected compressed ASTC format '%s': GPU does not support textureCompressionASTC_LDR.",
                    ToString(desc.format));
        return {};
    }
    if (desc.type == RhiTextureType::TextureCube) {
        if (desc.width != desc.height || desc.arrayLayers < 6U || (desc.arrayLayers % 6U) != 0U) {
            return {};
        }
        if (desc.arrayLayers > 6U && !m_supportsImageCubeArray) {
            return {};
        }
    }

    VkImageCreateInfo imageInfo{};
    imageInfo.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.flags         = (desc.type == RhiTextureType::TextureCube)
                                  ? static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT)
                                  : static_cast<VkImageCreateFlags>(0U);
    imageInfo.imageType     = VK_IMAGE_TYPE_2D;
    imageInfo.format        = vkFormat;
    imageInfo.extent        = {desc.width, desc.height, 1};
    imageInfo.mipLevels     = desc.mipLevels;
    imageInfo.arrayLayers   = desc.arrayLayers;
    imageInfo.samples       = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage         = rhi::vk::ToVkImageUsage(desc.usage);
    imageInfo.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocCreateInfo{};
    allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    VkImage           vkImage    = VK_NULL_HANDLE;
    VmaAllocation     allocation = VK_NULL_HANDLE;
    VmaAllocationInfo allocInfo{};
    const VkResult imgRes = vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &vkImage, &allocation, &allocInfo);
    if (imgRes != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vmaCreateImage failed (%ux%u, VkResult=%d).", desc.width, desc.height, static_cast<int>(imgRes));
        return {};
    }

    const bool isDepth = rhi::vk::IsDepthFormat(desc.format);

    VkImageViewType defaultViewType = VK_IMAGE_VIEW_TYPE_2D;
    if (desc.type == RhiTextureType::TextureCube) {
        defaultViewType = (desc.arrayLayers > 6U) ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
    } else if (desc.type == RhiTextureType::Texture2DArray || desc.arrayLayers > 1U) {
        defaultViewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image                           = vkImage;
    viewInfo.viewType                        = defaultViewType;
    viewInfo.format                          = vkFormat;
    viewInfo.subresourceRange.aspectMask     = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel   = 0;
    viewInfo.subresourceRange.levelCount     = desc.mipLevels;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount     = desc.arrayLayers;

    VkImageView vkView = VK_NULL_HANDLE;
    const VkResult viewRes = vkCreateImageView(m_device, &viewInfo, nullptr, &vkView);
    if (viewRes != VK_SUCCESS) {
        vmaDestroyImage(m_allocator, vkImage, allocation);
        IX_LOG_ERROR("Vulkan", "vkCreateImageView failed (VkResult=%d).", static_cast<int>(viewRes));
        return {};
    }

    VulkanTextureEntry entry{};
    entry.image       = vkImage;
    entry.allocation  = allocation;
    entry.view        = vkView;
    entry.vkFormat    = vkFormat;
    entry.rhiFormat   = desc.format;
    entry.usage       = desc.usage;
    entry.type        = desc.type;
    entry.layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    entry.width       = desc.width;
    entry.height      = desc.height;
    entry.mipLevels   = desc.mipLevels;
    entry.arrayLayers = desc.arrayLayers;
    entry.allocBytes         = static_cast<usize>(allocInfo.size);
    entry.isDepth            = isDepth;
    entry.subresourceLayouts.assign(static_cast<usize>(desc.mipLevels) * static_cast<usize>(desc.arrayLayers),
                                    VK_IMAGE_LAYOUT_UNDEFINED);

    m_allocatedGpuBytes += entry.allocBytes;
    return m_textures.Emplace(std::move(entry));
}

VkImageView VulkanDevice::GetOrCreateTextureSubresourceView(VulkanTextureEntry& entry,
                                                            VkImageViewType viewType,
                                                            u32 baseMip,
                                                            u32 mipCount,
                                                            u32 baseLayer,
                                                            u32 layerCount) noexcept {
    if (m_device == VK_NULL_HANDLE || entry.image == VK_NULL_HANDLE || mipCount == 0U || layerCount == 0U) {
        return VK_NULL_HANDLE;
    }
    if (baseMip >= entry.mipLevels || mipCount > (entry.mipLevels - baseMip)) {
        return VK_NULL_HANDLE;
    }
    if (baseLayer >= entry.arrayLayers || layerCount > (entry.arrayLayers - baseLayer)) {
        return VK_NULL_HANDLE;
    }

    const VulkanSubresourceViewKey key{viewType, baseMip, mipCount, baseLayer, layerCount};
    for (const auto& kv : entry.subresourceViews) {
        if (kv.first == key) {
            return kv.second;
        }
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image                           = entry.image;
    viewInfo.viewType                        = viewType;
    viewInfo.format                          = entry.vkFormat;
    viewInfo.subresourceRange.aspectMask     = entry.isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel   = baseMip;
    viewInfo.subresourceRange.levelCount     = mipCount;
    viewInfo.subresourceRange.baseArrayLayer = baseLayer;
    viewInfo.subresourceRange.layerCount     = layerCount;

    VkImageView vkView = VK_NULL_HANDLE;
    const VkResult res = vkCreateImageView(m_device, &viewInfo, nullptr, &vkView);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateImageView (subresource) failed (VkResult=%d).", static_cast<int>(res));
        return VK_NULL_HANDLE;
    }

    entry.subresourceViews.emplace_back(key, vkView);
    return vkView;
}

void VulkanDevice::InvalidateOffscreenFramebuffersForViews(std::span<const VkImageView> views) noexcept {
    if (views.empty() || m_offscreenFramebufferCache.empty()) {
        return;
    }

    auto it = m_offscreenFramebufferCache.begin();
    while (it != m_offscreenFramebufferCache.end()) {
        bool matches = false;
        for (u32 i = 0; i < it->attachmentCount && !matches; ++i) {
            for (const VkImageView v : views) {
                if (v != VK_NULL_HANDLE && it->attachments[i] == v) {
                    matches = true;
                    break;
                }
            }
        }
        if (matches) {
            if (it->framebuffer != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(m_device, it->framebuffer, nullptr);
            }
            it = m_offscreenFramebufferCache.erase(it);
        } else {
            ++it;
        }
    }
}

void VulkanDevice::DestroyTexture(RhiTextureHandle handle) noexcept {
    VulkanTextureEntry removed{};
    if (!m_textures.Remove(handle, &removed)) {
        return;
    }

    std::vector<VkImageView> ownedViews{};
    ownedViews.reserve(removed.subresourceViews.size() + 1U);
    if (removed.view != VK_NULL_HANDLE) {
        ownedViews.push_back(removed.view);
    }
    for (const auto& kv : removed.subresourceViews) {
        if (kv.second != VK_NULL_HANDLE) {
            ownedViews.push_back(kv.second);
        }
    }

    InvalidateOffscreenFramebuffersForViews(ownedViews);

    if (m_device != VK_NULL_HANDLE) {
        for (const auto& kv : removed.subresourceViews) {
            if (kv.second != VK_NULL_HANDLE) {
                vkDestroyImageView(m_device, kv.second, nullptr);
            }
        }
        if (removed.view != VK_NULL_HANDLE) {
            vkDestroyImageView(m_device, removed.view, nullptr);
        }
    }
    if (removed.image != VK_NULL_HANDLE && m_allocator != VK_NULL_HANDLE) {
        vmaDestroyImage(m_allocator, removed.image, removed.allocation);
    }

    m_allocatedGpuBytes = (removed.allocBytes <= m_allocatedGpuBytes)
                              ? (m_allocatedGpuBytes - removed.allocBytes)
                              : 0;
}

bool VulkanDevice::UploadTextureMipData(RhiTextureHandle handle,
                                        u32 mipLevel,
                                        u32 arrayLayer,
                                        const void* data,
                                        usize sizeBytes) noexcept {
    if (!IsValid() || data == nullptr || sizeBytes == 0U) {
        return false;
    }

    VulkanTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || entry->image == VK_NULL_HANDLE) {
        return false;
    }
    if (entry->isDepth || entry->rhiFormat == RhiFormat::Unknown) {
        return false;
    }
    if (!HasFlag(entry->usage, RhiTextureUsage::TransferDst)) {
        return false;
    }
    if (mipLevel >= entry->mipLevels || arrayLayer >= entry->arrayLayers) {
        return false;
    }

    const u32   mipW          = rhi::vk::MipDimension(entry->width, mipLevel);
    const u32   mipH          = rhi::vk::MipDimension(entry->height, mipLevel);
    const usize expectedBytes = ComputeTextureMipSizeBytes(entry->rhiFormat, mipW, mipH);
    if (expectedBytes == 0U || sizeBytes != expectedBytes) {
        return false;
    }

    VkBufferCreateInfo stagingBufInfo{};
    stagingBufInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    stagingBufInfo.size        = static_cast<VkDeviceSize>(sizeBytes);
    stagingBufInfo.usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    stagingBufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo stagingAllocCreate{};
    stagingAllocCreate.usage = VMA_MEMORY_USAGE_AUTO;
    stagingAllocCreate.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                               VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VkBuffer          stagingBuffer = VK_NULL_HANDLE;
    VmaAllocation     stagingAlloc  = VK_NULL_HANDLE;
    VmaAllocationInfo stagingInfo{};
    if (vmaCreateBuffer(m_allocator, &stagingBufInfo, &stagingAllocCreate, &stagingBuffer, &stagingAlloc, &stagingInfo) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Failed to allocate transient texture mip staging buffer (%zu bytes).", sizeBytes);
        return false;
    }

    std::memcpy(stagingInfo.pMappedData, data, sizeBytes);
    vmaFlushAllocation(m_allocator, stagingAlloc, 0, static_cast<VkDeviceSize>(sizeBytes));

    const usize subIdx = static_cast<usize>(arrayLayer) * static_cast<usize>(entry->mipLevels) +
                         static_cast<usize>(mipLevel);
    const VkImageLayout prevLayout = (subIdx < entry->subresourceLayouts.size())
                                         ? entry->subresourceLayouts[subIdx]
                                         : entry->layout;

    TextureUploadContext uploadCtx{};
    uploadCtx.stagingBuffer = stagingBuffer;
    uploadCtx.dstImage      = entry->image;
    uploadCtx.oldLayout     = prevLayout;
    uploadCtx.width         = mipW;
    uploadCtx.height        = mipH;
    uploadCtx.mipLevel      = mipLevel;
    uploadCtx.arrayLayer    = arrayLayer;

    const bool ok = ExecuteImmediateCommands(&uploadCtx, RecordTextureUpload);
    vmaDestroyBuffer(m_allocator, stagingBuffer, stagingAlloc);
    if (ok) {
        if (subIdx < entry->subresourceLayouts.size()) {
            entry->subresourceLayouts[subIdx] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        bool allShaderReadOnly = !entry->subresourceLayouts.empty();
        for (const VkImageLayout lay : entry->subresourceLayouts) {
            if (lay != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                allShaderReadOnly = false;
                break;
            }
        }
        if (allShaderReadOnly) {
            entry->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    return ok;
}

bool VulkanDevice::UploadTextureData(RhiTextureHandle handle,
                                     const void* data,
                                     usize sizeBytes,
                                     u32 width,
                                     u32 height,
                                     RhiFormat format) noexcept {
    if (!IsValid() || data == nullptr || sizeBytes == 0U || width == 0U || height == 0U) {
        return false;
    }
    const VulkanTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || format == RhiFormat::Unknown || format != entry->rhiFormat) {
        return false;
    }
    if (width != entry->width || height != entry->height) {
        return false;
    }
    return UploadTextureMipData(handle, 0U, 0U, data, sizeBytes);
}

bool VulkanDevice::ReadbackTextureData(RhiTextureHandle handle,
                                       void* outData,
                                       usize sizeBytes,
                                       RhiTextureLayout currentLayout) noexcept {
    if (!IsValid() || outData == nullptr || sizeBytes == 0U) {
        return false;
    }

    const VulkanTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || entry->image == VK_NULL_HANDLE) {
        return false;
    }
    if (entry->type != RhiTextureType::Texture2D ||
        entry->isDepth ||
        entry->rhiFormat == RhiFormat::Unknown ||
        IsCompressedFormat(entry->rhiFormat) ||
        !HasFlag(entry->usage, RhiTextureUsage::TransferSrc)) {
        return false;
    }

    const usize expectedBytes = ComputeTextureMipSizeBytes(entry->rhiFormat, entry->width, entry->height);
    if (expectedBytes == 0U || sizeBytes < expectedBytes) {
        return false;
    }

    VkBufferCreateInfo stagingBufInfo{};
    stagingBufInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    stagingBufInfo.size        = static_cast<VkDeviceSize>(expectedBytes);
    stagingBufInfo.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    stagingBufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo stagingAllocCreate{};
    stagingAllocCreate.usage = VMA_MEMORY_USAGE_AUTO;
    stagingAllocCreate.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                               VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VkBuffer          stagingBuffer = VK_NULL_HANDLE;
    VmaAllocation     stagingAlloc  = VK_NULL_HANDLE;
    VmaAllocationInfo stagingInfo{};
    if (vmaCreateBuffer(m_allocator, &stagingBufInfo, &stagingAllocCreate, &stagingBuffer, &stagingAlloc, &stagingInfo) != VK_SUCCESS ||
        stagingInfo.pMappedData == nullptr) {
        if (stagingBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_allocator, stagingBuffer, stagingAlloc);
        }
        IX_LOG_ERROR("Vulkan", "ReadbackTextureData failed to allocate staging buffer (%zu bytes).", expectedBytes);
        return false;
    }

    TextureReadbackContext ctx{};
    ctx.srcImage      = entry->image;
    ctx.stagingBuffer = stagingBuffer;
    ctx.currentLayout = rhi::vk::ToVkImageLayout(currentLayout);
    ctx.width         = entry->width;
    ctx.height        = entry->height;

    bool ok = ExecuteImmediateCommands(&ctx, RecordTextureReadback);
    if (ok) {
        if (vmaInvalidateAllocation(m_allocator, stagingAlloc, 0, static_cast<VkDeviceSize>(expectedBytes)) != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "vmaInvalidateAllocation failed during ReadbackTextureData.");
            ok = false;
        } else {
            std::memcpy(outData, stagingInfo.pMappedData, expectedBytes);
        }
    }

    vmaDestroyBuffer(m_allocator, stagingBuffer, stagingAlloc);
    return ok;
}

RhiSamplerHandle VulkanDevice::CreateSampler(const RhiSamplerDesc& desc) noexcept {
    if (!IsValid() || !std::isfinite(desc.maxAnisotropy) || desc.maxAnisotropy < 0.0f) {
        return {};
    }

    const bool enableAniso = (desc.maxAnisotropy > 0.0f) && m_supportsSamplerAnisotropy;

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter               = rhi::vk::ToVkFilter(desc.magFilter);
    samplerInfo.minFilter               = rhi::vk::ToVkFilter(desc.minFilter);
    samplerInfo.mipmapMode              = (desc.minFilter == RhiFilterMode::Nearest)
                                              ? VK_SAMPLER_MIPMAP_MODE_NEAREST
                                              : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.addressModeU            = rhi::vk::ToVkSamplerAddressMode(desc.addressU);
    samplerInfo.addressModeV            = rhi::vk::ToVkSamplerAddressMode(desc.addressV);
    samplerInfo.addressModeW            = rhi::vk::ToVkSamplerAddressMode(desc.addressW);
    samplerInfo.mipLodBias              = 0.0f;
    samplerInfo.anisotropyEnable        = enableAniso ? VK_TRUE : VK_FALSE;
    samplerInfo.maxAnisotropy           = enableAniso ? std::min(desc.maxAnisotropy, m_maxSamplerAnisotropy) : 1.0f;
    samplerInfo.compareEnable           = desc.compareEnable ? VK_TRUE : VK_FALSE;
    samplerInfo.compareOp               = rhi::vk::ToVkCompareOp(desc.compareOp);
    samplerInfo.minLod                  = 0.0f;
    samplerInfo.maxLod                  = VK_LOD_CLAMP_NONE;
    samplerInfo.borderColor             = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;

    VkSampler vkSampler = VK_NULL_HANDLE;
    const VkResult res  = vkCreateSampler(m_device, &samplerInfo, nullptr, &vkSampler);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateSampler failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    return m_samplers.Emplace(VulkanSamplerEntry{vkSampler});
}

void VulkanDevice::DestroySampler(RhiSamplerHandle handle) noexcept {
    VulkanSamplerEntry removed{};
    if (!m_samplers.Remove(handle, &removed)) {
        return;
    }
    if (removed.sampler != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
        vkDestroySampler(m_device, removed.sampler, nullptr);
    }
}

RhiDescriptorSetLayoutHandle VulkanDevice::CreateDescriptorSetLayout(const RhiDescriptorSetLayoutDesc& desc) noexcept {
    if (!IsValid() || desc.bindingCount == 0U || desc.bindingCount > kMaxDescriptorBindingsPerSet) {
        return {};
    }

    std::array<VkDescriptorSetLayoutBinding, kMaxDescriptorBindingsPerSet> vkBindings{};
    std::array<VkDescriptorBindingFlags, kMaxDescriptorBindingsPerSet>     vkBindingFlags{};
    VulkanDescriptorSetLayoutEntry entry{};
    entry.bindingCount        = desc.bindingCount;
    entry.updateAfterBindPool = desc.updateAfterBindPool;

    bool hasAnyBindingFlags = false;
    for (u32 i = 0; i < desc.bindingCount; ++i) {
        const RhiDescriptorBinding& b = desc.bindings[i];
        if (b.count == 0U || b.count > kDefaultMaxBindlessTextures || b.stages == RhiShaderStageFlags::None) {
            return {};
        }
        if (HasFlag(b.flags, RhiDescriptorBindingFlags::UpdateAfterBind) && !desc.updateAfterBindPool) {
            return {};
        }
        if ((desc.updateAfterBindPool || b.flags != RhiDescriptorBindingFlags::None) && !m_gpuCaps.supportsBindless) {
            return {};
        }
        if (desc.updateAfterBindPool && b.type == RhiDescriptorType::CombinedImageSampler &&
            b.count > m_gpuCaps.maxBindlessTextures) {
            return {};
        }
        for (u32 j = 0; j < i; ++j) {
            if (desc.bindings[j].binding == b.binding) {
                return {};
            }
        }

        vkBindings[i].binding            = b.binding;
        vkBindings[i].descriptorType     = rhi::vk::ToVkDescriptorType(b.type);
        vkBindings[i].descriptorCount    = b.count;
        vkBindings[i].stageFlags         = rhi::vk::ToVkShaderStageFlags(b.stages);
        vkBindings[i].pImmutableSamplers = nullptr;

        VkDescriptorBindingFlags bFlags = 0;
        if (HasFlag(b.flags, RhiDescriptorBindingFlags::PartiallyBound)) {
            bFlags |= VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        }
        if (HasFlag(b.flags, RhiDescriptorBindingFlags::UpdateAfterBind)) {
            bFlags |= VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
        }
        if (bFlags != 0U) {
            hasAnyBindingFlags = true;
        }
        vkBindingFlags[i] = bFlags;
        entry.bindings[i] = b;
    }

    if (desc.updateAfterBindPool && m_bindlessDescriptorPool == VK_NULL_HANDLE) {
        return {};
    }

    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
    flagsInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flagsInfo.bindingCount  = desc.bindingCount;
    flagsInfo.pBindingFlags = vkBindingFlags.data();

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.pNext        = hasAnyBindingFlags ? &flagsInfo : nullptr;
    layoutInfo.flags        = desc.updateAfterBindPool
                                  ? static_cast<VkDescriptorSetLayoutCreateFlags>(VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT)
                                  : static_cast<VkDescriptorSetLayoutCreateFlags>(0U);
    layoutInfo.bindingCount = desc.bindingCount;
    layoutInfo.pBindings    = vkBindings.data();

    const VkResult res = vkCreateDescriptorSetLayout(m_device, &layoutInfo, nullptr, &entry.layout);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateDescriptorSetLayout failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    return m_descriptorSetLayouts.Emplace(entry);
}

void VulkanDevice::DestroyDescriptorSetLayout(RhiDescriptorSetLayoutHandle handle) noexcept {
    VulkanDescriptorSetLayoutEntry removed{};
    if (!m_descriptorSetLayouts.Remove(handle, &removed)) {
        return;
    }
    if (removed.layout != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(m_device, removed.layout, nullptr);
    }
}

RhiDescriptorSetHandle VulkanDevice::CreateDescriptorSet(RhiDescriptorSetLayoutHandle layout) noexcept {
    if (!IsValid()) {
        return {};
    }
    const VulkanDescriptorSetLayoutEntry* layoutEntry = m_descriptorSetLayouts.Get(layout);
    if (layoutEntry == nullptr || layoutEntry->layout == VK_NULL_HANDLE) {
        return {};
    }

    const bool       useBindless = layoutEntry->updateAfterBindPool;
    VkDescriptorPool targetPool  = useBindless ? m_bindlessDescriptorPool : m_descriptorPool;
    if (targetPool == VK_NULL_HANDLE) {
        return {};
    }

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool     = targetPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts        = &layoutEntry->layout;

    VkDescriptorSet vkSet = VK_NULL_HANDLE;
    const VkResult  res   = vkAllocateDescriptorSets(m_device, &allocInfo, &vkSet);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkAllocateDescriptorSets failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    return m_descriptorSets.Emplace(VulkanDescriptorSetEntry{vkSet, layout, useBindless});
}

void VulkanDevice::DestroyDescriptorSet(RhiDescriptorSetHandle handle) noexcept {
    VulkanDescriptorSetEntry removed{};
    if (!m_descriptorSets.Remove(handle, &removed)) {
        return;
    }
    VkDescriptorPool ownerPool = removed.fromBindlessPool ? m_bindlessDescriptorPool : m_descriptorPool;
    if (removed.set != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE && ownerPool != VK_NULL_HANDLE) {
        vkFreeDescriptorSets(m_device, ownerPool, 1, &removed.set);
    }
}

bool VulkanDevice::UpdateDescriptorSet(const RhiDescriptorWrite& write) noexcept {
    if (!IsValid()) {
        return false;
    }

    const VulkanDescriptorSetEntry* setEntry = m_descriptorSets.Get(write.set);
    if (setEntry == nullptr || setEntry->set == VK_NULL_HANDLE) {
        return false;
    }

    const VulkanDescriptorSetLayoutEntry* layoutEntry = m_descriptorSetLayouts.Get(setEntry->layoutHandle);
    if (layoutEntry == nullptr) {
        return false;
    }

    const RhiDescriptorBinding* targetBinding = nullptr;
    for (u32 i = 0; i < layoutEntry->bindingCount; ++i) {
        if (layoutEntry->bindings[i].binding == write.binding) {
            targetBinding = &layoutEntry->bindings[i];
            break;
        }
    }
    if (targetBinding == nullptr || write.arrayElement >= targetBinding->count || write.type != targetBinding->type) {
        return false;
    }

    VkWriteDescriptorSet vkWrite{};
    vkWrite.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    vkWrite.dstSet          = setEntry->set;
    vkWrite.dstBinding      = write.binding;
    vkWrite.dstArrayElement = write.arrayElement;
    vkWrite.descriptorCount = 1;
    vkWrite.descriptorType  = rhi::vk::ToVkDescriptorType(write.type);

    VkDescriptorBufferInfo bufferInfo{};
    VkDescriptorImageInfo  imageInfo{};

    switch (write.type) {
        case RhiDescriptorType::UniformBuffer:
        case RhiDescriptorType::StorageBuffer: {
            const VulkanBufferEntry* bufEntry = m_buffers.Get(write.buffer);
            if (bufEntry == nullptr || bufEntry->buffer == VK_NULL_HANDLE) {
                return false;
            }
            const RhiBufferUsage requiredUsage = (write.type == RhiDescriptorType::UniformBuffer)
                                                     ? RhiBufferUsage::Uniform
                                                     : RhiBufferUsage::Storage;
            if (!HasFlag(bufEntry->usage, requiredUsage)) {
                return false;
            }
            if (write.bufferOffset >= bufEntry->sizeBytes) {
                return false;
            }
            if (write.bufferRange != 0U && write.bufferRange > (bufEntry->sizeBytes - write.bufferOffset)) {
                return false;
            }

            bufferInfo.buffer   = bufEntry->buffer;
            bufferInfo.offset   = static_cast<VkDeviceSize>(write.bufferOffset);
            bufferInfo.range    = (write.bufferRange == 0U)
                                      ? VK_WHOLE_SIZE
                                      : static_cast<VkDeviceSize>(write.bufferRange);
            vkWrite.pBufferInfo = &bufferInfo;
            break;
        }

        case RhiDescriptorType::CombinedImageSampler: {
            VulkanTextureEntry* texEntry = m_textures.Get(write.texture);
            if (texEntry == nullptr || texEntry->view == VK_NULL_HANDLE ||
                !HasFlag(texEntry->usage, RhiTextureUsage::Sampled)) {
                return false;
            }
            const VulkanSamplerEntry* samplerEntry = m_samplers.Get(write.sampler);
            if (samplerEntry == nullptr || samplerEntry->sampler == VK_NULL_HANDLE) {
                return false;
            }
            if (write.mipLevel >= texEntry->mipLevels || write.baseArrayLayer >= texEntry->arrayLayers) {
                return false;
            }
            if (write.mipLevelCount != kAllSubresources &&
                write.mipLevelCount > (texEntry->mipLevels - write.mipLevel)) {
                return false;
            }
            if (write.arrayLayerCount != kAllSubresources &&
                write.arrayLayerCount > (texEntry->arrayLayers - write.baseArrayLayer)) {
                return false;
            }

            const u32 resolvedMipCount = (write.mipLevelCount == kAllSubresources)
                                             ? (texEntry->mipLevels - write.mipLevel)
                                             : write.mipLevelCount;
            const u32 resolvedLayerCount = (write.arrayLayerCount == kAllSubresources)
                                               ? (texEntry->arrayLayers - write.baseArrayLayer)
                                               : write.arrayLayerCount;
            VkImageView view = VK_NULL_HANDLE;
            if (write.mipLevel == 0U &&
                resolvedMipCount == texEntry->mipLevels &&
                write.baseArrayLayer == 0U &&
                resolvedLayerCount == texEntry->arrayLayers) {
                view = texEntry->view;
            } else {
                VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
                if (texEntry->type == RhiTextureType::TextureCube &&
                    resolvedLayerCount == 6U && (write.baseArrayLayer % 6U) == 0U) {
                    viewType = VK_IMAGE_VIEW_TYPE_CUBE;
                } else if (resolvedLayerCount > 1U) {
                    viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
                }
                view = GetOrCreateTextureSubresourceView(
                    *texEntry,
                    viewType,
                    write.mipLevel,
                    resolvedMipCount,
                    write.baseArrayLayer,
                    resolvedLayerCount);
            }
            if (view == VK_NULL_HANDLE) {
                return false;
            }

            imageInfo.sampler     = samplerEntry->sampler;
            imageInfo.imageView   = view;
            imageInfo.imageLayout = texEntry->isDepth
                                        ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                        : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkWrite.pImageInfo    = &imageInfo;
            break;
        }

        case RhiDescriptorType::StorageImage: {
            VulkanTextureEntry* texEntry = m_textures.Get(write.texture);
            if (texEntry == nullptr || texEntry->image == VK_NULL_HANDLE ||
                texEntry->isDepth || !HasFlag(texEntry->usage, RhiTextureUsage::Storage)) {
                return false;
            }
            if (write.mipLevel >= texEntry->mipLevels || write.baseArrayLayer >= texEntry->arrayLayers) {
                return false;
            }
            if (write.mipLevelCount != kAllSubresources && write.mipLevelCount != 1U) {
                return false;
            }
            if (write.arrayLayerCount != kAllSubresources &&
                write.arrayLayerCount > (texEntry->arrayLayers - write.baseArrayLayer)) {
                return false;
            }

            const u32 resolvedLayerCount = (write.arrayLayerCount == kAllSubresources)
                                               ? (texEntry->arrayLayers - write.baseArrayLayer)
                                               : write.arrayLayerCount;
            const VkImageViewType viewType =
                (resolvedLayerCount == 1U && texEntry->type == RhiTextureType::Texture2D)
                    ? VK_IMAGE_VIEW_TYPE_2D
                    : VK_IMAGE_VIEW_TYPE_2D_ARRAY;

            VkImageView view = GetOrCreateTextureSubresourceView(
                *texEntry, viewType, write.mipLevel, 1U, write.baseArrayLayer, resolvedLayerCount);
            if (view == VK_NULL_HANDLE) {
                return false;
            }

            imageInfo.sampler     = VK_NULL_HANDLE;
            imageInfo.imageView   = view;
            imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            vkWrite.pImageInfo    = &imageInfo;
            break;
        }
    }

    vkUpdateDescriptorSets(m_device, 1, &vkWrite, 0, nullptr);
    return true;
}

bool VulkanDevice::TransitionTextureLayout(RhiTextureHandle handle, VkImageLayout newLayout) noexcept {
    VulkanTextureEntry* entry = m_textures.Get(handle);
    if (entry == nullptr || entry->image == VK_NULL_HANDLE) {
        return false;
    }
    if (entry->layout == newLayout) {
        return true;
    }

    ImageBarrierContext barrierCtx{};
    barrierCtx.image     = entry->image;
    barrierCtx.oldLayout = entry->layout;
    barrierCtx.newLayout = newLayout;
    barrierCtx.aspect    = entry->isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    barrierCtx.mipLevels = entry->mipLevels;

    if (!ExecuteImmediateCommands(&barrierCtx, RecordImageLayoutTransition)) {
        return false;
    }

    entry->layout = newLayout;
    return true;
}

RhiShaderHandle VulkanDevice::CreateShader(const RhiShaderDesc& desc) noexcept {
    if (!IsValid() || desc.spirvCode.empty() || desc.spirvCode[0] != kSpirvMagicNumber) {
        return {};
    }

    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = desc.spirvCode.size() * sizeof(u32);
    createInfo.pCode    = desc.spirvCode.data();

    VkShaderModule module = VK_NULL_HANDLE;
    const VkResult res = vkCreateShaderModule(m_device, &createInfo, nullptr, &module);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateShaderModule failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    VulkanShaderEntry entry{};
    entry.module     = module;
    entry.stage      = desc.stage;
    entry.entryPoint = (desc.entryPoint != nullptr && desc.entryPoint[0] != '\0') ? desc.entryPoint : "main";
    return m_shaders.Emplace(std::move(entry));
}

void VulkanDevice::DestroyShader(RhiShaderHandle handle) noexcept {
    VulkanShaderEntry removed{};
    if (!m_shaders.Remove(handle, &removed)) {
        return;
    }
    if (removed.module != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
        vkDestroyShaderModule(m_device, removed.module, nullptr);
    }
}

VkRenderPass VulkanDevice::GetOrCreateRenderPass(VkFormat colorFormat,
                                                 VkFormat depthFormat,
                                                 RhiLoadOp colorLoadOp,
                                                 RhiStoreOp colorStoreOp,
                                                 RhiLoadOp depthLoadOp,
                                                 RhiStoreOp depthStoreOp) noexcept {
    if (colorFormat == VK_FORMAT_UNDEFINED) {
        return VK_NULL_HANDLE;
    }

    VulkanRenderPassKey key{};
    key.colorFormats[0]      = colorFormat;
    key.colorLoadOps[0]      = colorLoadOp;
    key.colorStoreOps[0]     = colorStoreOp;
    key.colorAttachmentCount = 1;
    key.depthFormat          = depthFormat;
    key.depthLoadOp          = depthLoadOp;
    key.depthStoreOp         = depthStoreOp;
    key.depthReadOnly        = false;
    key.isSwapchain          = true;
    return GetOrCreateOffscreenRenderPass(key);
}

VkRenderPass VulkanDevice::GetOrCreateOffscreenRenderPass(const VulkanRenderPassKey& key) noexcept {
    if (m_device == VK_NULL_HANDLE || key.colorAttachmentCount > kMaxColorAttachments) {
        return VK_NULL_HANDLE;
    }
    if (key.colorAttachmentCount == 0U && key.depthFormat == VK_FORMAT_UNDEFINED) {
        return VK_NULL_HANDLE;
    }

    for (const auto& kv : m_renderPassCache) {
        if (kv.first == key) {
            return kv.second;
        }
    }

    std::vector<VkAttachmentDescription> attachments{};
    attachments.reserve(key.colorAttachmentCount + 1U);

#if defined(IXION_VULKAN_HEADLESS)
    const bool useSwapchainLayout = false;
#else
    const bool useSwapchainLayout = key.isSwapchain && m_supportsSwapchain;
#endif
    std::array<VkAttachmentReference, kMaxColorAttachments> colorRefs{};
    for (u32 i = 0; i < key.colorAttachmentCount; ++i) {
        if (key.colorFormats[i] == VK_FORMAT_UNDEFINED) {
            return VK_NULL_HANDLE;
        }
        VkAttachmentDescription colorAtt{};
        colorAtt.format         = key.colorFormats[i];
        colorAtt.samples        = VK_SAMPLE_COUNT_1_BIT;
        colorAtt.loadOp         = rhi::vk::ToVkLoadOp(key.colorLoadOps[i]);
        colorAtt.storeOp        = rhi::vk::ToVkStoreOp(key.colorStoreOps[i]);
        colorAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        if (useSwapchainLayout) {
            colorAtt.initialLayout = (key.colorLoadOps[i] == RhiLoadOp::Load)
                                         ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                                         : VK_IMAGE_LAYOUT_UNDEFINED;
            colorAtt.finalLayout   = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        } else {
            colorAtt.initialLayout = (key.colorLoadOps[i] == RhiLoadOp::Load)
                                         ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                                         : VK_IMAGE_LAYOUT_UNDEFINED;
            colorAtt.finalLayout   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
        attachments.push_back(colorAtt);

        colorRefs[i].attachment = i;
        colorRefs[i].layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    const bool hasDepth = (key.depthFormat != VK_FORMAT_UNDEFINED);
    VkAttachmentReference depthRef{};
    if (hasDepth) {
        const VkImageLayout depthLayout = key.depthReadOnly
                                              ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                              : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentDescription depthAtt{};
        depthAtt.format         = key.depthFormat;
        depthAtt.samples        = VK_SAMPLE_COUNT_1_BIT;
        depthAtt.loadOp         = rhi::vk::ToVkLoadOp(key.depthLoadOp);
        depthAtt.storeOp        = rhi::vk::ToVkStoreOp(key.depthStoreOp);
        depthAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depthAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAtt.initialLayout  = (key.depthLoadOp == RhiLoadOp::Load) ? depthLayout : VK_IMAGE_LAYOUT_UNDEFINED;
        depthAtt.finalLayout    = depthLayout;
        attachments.push_back(depthAtt);

        depthRef.attachment = key.colorAttachmentCount;
        depthRef.layout     = depthLayout;
    }

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount    = key.colorAttachmentCount;
    subpass.pColorAttachments       = (key.colorAttachmentCount > 0U) ? colorRefs.data() : nullptr;
    subpass.pDepthStencilAttachment = hasDepth ? &depthRef : nullptr;

    VkPipelineStageFlags stageMask  = 0;
    VkAccessFlags        accessMask = 0;
    if (key.colorAttachmentCount > 0U) {
        stageMask  |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        accessMask |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    }
    if (hasDepth) {
        stageMask  |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        accessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        if (!key.depthReadOnly) {
            accessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        }
    }

    VkSubpassDependency dependency{};
    dependency.srcSubpass    = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass    = 0;
    dependency.srcStageMask  = stageMask;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask  = stageMask;
    dependency.dstAccessMask = accessMask;

    VkRenderPassCreateInfo rpInfo{};
    rpInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpInfo.attachmentCount = static_cast<u32>(attachments.size());
    rpInfo.pAttachments    = attachments.data();
    rpInfo.subpassCount    = 1;
    rpInfo.pSubpasses      = &subpass;
    rpInfo.dependencyCount = 1;
    rpInfo.pDependencies   = &dependency;

    VkRenderPass renderPass = VK_NULL_HANDLE;
    const VkResult res = vkCreateRenderPass(m_device, &rpInfo, nullptr, &renderPass);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateRenderPass failed (VkResult=%d).", static_cast<int>(res));
        return VK_NULL_HANDLE;
    }

    m_renderPassCache.emplace_back(key, renderPass);
    return renderPass;
}

VkFramebuffer VulkanDevice::GetOrCreateOffscreenFramebuffer(VkRenderPass renderPass,
                                                            u32 width,
                                                            u32 height,
                                                            std::span<const VkImageView> attachments) noexcept {
    if (m_device == VK_NULL_HANDLE || renderPass == VK_NULL_HANDLE || width == 0U || height == 0U ||
        attachments.empty() || attachments.size() > (kMaxColorAttachments + 1U)) {
        return VK_NULL_HANDLE;
    }

    for (const auto& entry : m_offscreenFramebufferCache) {
        if (entry.renderPass == renderPass &&
            entry.width == width &&
            entry.height == height &&
            entry.attachmentCount == static_cast<u32>(attachments.size())) {
            bool same = true;
            for (u32 i = 0; i < entry.attachmentCount; ++i) {
                if (entry.attachments[i] != attachments[i]) {
                    same = false;
                    break;
                }
            }
            if (same) {
                return entry.framebuffer;
            }
        }
    }

    VkFramebufferCreateInfo fbInfo{};
    fbInfo.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbInfo.renderPass      = renderPass;
    fbInfo.attachmentCount = static_cast<u32>(attachments.size());
    fbInfo.pAttachments    = attachments.data();
    fbInfo.width           = width;
    fbInfo.height          = height;
    fbInfo.layers          = 1;

    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    const VkResult res = vkCreateFramebuffer(m_device, &fbInfo, nullptr, &framebuffer);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateFramebuffer (offscreen) failed (VkResult=%d).", static_cast<int>(res));
        return VK_NULL_HANDLE;
    }

    VulkanOffscreenFramebufferEntry entry{};
    entry.renderPass      = renderPass;
    entry.width           = width;
    entry.height          = height;
    entry.attachmentCount = static_cast<u32>(attachments.size());
    for (usize i = 0; i < attachments.size(); ++i) {
        entry.attachments[i] = attachments[i];
    }
    entry.framebuffer = framebuffer;
    m_offscreenFramebufferCache.push_back(entry);
    return framebuffer;
}

bool VulkanDevice::BuildPipelineLayout(std::span<const RhiDescriptorSetLayoutHandle> descriptorSetLayouts,
                                       std::span<const RhiPushConstantRange> pushConstantRanges,
                                       std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline>& outStoredLayouts,
                                       std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline>& outStoredPushRanges,
                                       VkPipelineLayout& outPipelineLayout) noexcept {
    outPipelineLayout = VK_NULL_HANDLE;
    if (descriptorSetLayouts.size() > kMaxDescriptorSetsPerPipeline ||
        pushConstantRanges.size() > kMaxPushConstantRangesPerPipeline) {
        return false;
    }

    std::array<VkDescriptorSetLayout, kMaxDescriptorSetsPerPipeline> vkSetLayouts{};
    for (usize i = 0; i < descriptorSetLayouts.size(); ++i) {
        const VulkanDescriptorSetLayoutEntry* layoutEntry = m_descriptorSetLayouts.Get(descriptorSetLayouts[i]);
        if (layoutEntry == nullptr || layoutEntry->layout == VK_NULL_HANDLE) {
            return false;
        }
        vkSetLayouts[i]     = layoutEntry->layout;
        outStoredLayouts[i] = descriptorSetLayouts[i];
    }

    std::array<VkPushConstantRange, kMaxPushConstantRangesPerPipeline> vkPushRanges{};
    for (usize i = 0; i < pushConstantRanges.size(); ++i) {
        const RhiPushConstantRange& range = pushConstantRanges[i];
        if (!rhi::vk::IsValidPushConstantRange(range.stages, range.offset, range.size)) {
            return false;
        }
        vkPushRanges[i].stageFlags = rhi::vk::ToVkShaderStageFlags(range.stages);
        vkPushRanges[i].offset     = range.offset;
        vkPushRanges[i].size       = range.size;
        outStoredPushRanges[i]     = range;
    }

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount         = static_cast<u32>(descriptorSetLayouts.size());
    layoutInfo.pSetLayouts            = descriptorSetLayouts.empty() ? nullptr : vkSetLayouts.data();
    layoutInfo.pushConstantRangeCount = static_cast<u32>(pushConstantRanges.size());
    layoutInfo.pPushConstantRanges    = pushConstantRanges.empty() ? nullptr : vkPushRanges.data();

    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &outPipelineLayout) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreatePipelineLayout failed.");
        return false;
    }
    return true;
}

RhiPipelineHandle VulkanDevice::CreateGraphicsPipeline(const RhiGraphicsPipelineDesc& desc) noexcept {
    if (!IsValid()) {
        return {};
    }

    const VulkanShaderEntry* vs = m_shaders.Get(desc.vertexShader);
    if (vs == nullptr || vs->stage != RhiShaderStage::Vertex) {
        return {};
    }

    if (desc.colorFormat == RhiFormat::Unknown && desc.depthFormat == RhiFormat::Unknown) {
        return {};
    }
    if (desc.colorFormat != RhiFormat::Unknown && rhi::vk::IsDepthFormat(desc.colorFormat)) {
        return {};
    }
    if (desc.depthFormat != RhiFormat::Unknown && !rhi::vk::IsDepthFormat(desc.depthFormat)) {
        return {};
    }

    const VulkanShaderEntry* fs = nullptr;
    if (desc.colorFormat != RhiFormat::Unknown) {
        fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            return {};
        }
    } else if (desc.fragmentShader.IsValid()) {
        fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            return {};
        }
    }

    if (desc.polygonMode == RhiPolygonMode::Line && !m_gpuCaps.supportsWireframe) {
        IX_LOG_WARN("Vulkan", "CreateGraphicsPipeline rejected RhiPolygonMode::Line: physical device does not support fillModeNonSolid.");
        return {};
    }

    const VkFormat colorFormat = rhi::vk::ToVkFormat(desc.colorFormat);
    const VkFormat depthFormat = rhi::vk::ToVkFormat(desc.depthFormat);
    const bool     hasColor    = (colorFormat != VK_FORMAT_UNDEFINED);
    const bool     hasDepth    = (depthFormat != VK_FORMAT_UNDEFINED);
    if (!hasColor && !hasDepth) {
        return {};
    }

    std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline> storedSetLayouts{};
    std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline>     storedPushRanges{};
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    if (!BuildPipelineLayout(desc.descriptorSetLayouts,
                             desc.pushConstantRanges,
                             storedSetLayouts,
                             storedPushRanges,
                             pipelineLayout)) {
        return {};
    }

    VkRenderPass compatiblePass = VK_NULL_HANDLE;
    if (hasColor) {
        compatiblePass = GetOrCreateRenderPass(
            colorFormat, depthFormat, RhiLoadOp::Clear, RhiStoreOp::Store, RhiLoadOp::Clear, RhiStoreOp::DontCare);
    } else {
        VulkanRenderPassKey depthKey{};
        depthKey.colorAttachmentCount = 0;
        depthKey.depthFormat          = depthFormat;
        depthKey.depthLoadOp          = RhiLoadOp::Clear;
        depthKey.depthStoreOp         = RhiStoreOp::Store;
        depthKey.depthReadOnly        = false;
        depthKey.isSwapchain          = false;
        compatiblePass                = GetOrCreateOffscreenRenderPass(depthKey);
    }
    if (compatiblePass == VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, pipelineLayout, nullptr);
        return {};
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    u32 stageCount = 1;
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs->module;
    stages[0].pName  = vs->entryPoint.c_str();

    if (fs != nullptr) {
        stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fs->module;
        stages[1].pName  = fs->entryPoint.c_str();
        stageCount       = 2;
    }

    std::vector<VkVertexInputBindingDescription> vkBindings{};
    vkBindings.reserve(desc.vertexBindings.size());
    for (const auto& b : desc.vertexBindings) {
        VkVertexInputBindingDescription vb{};
        vb.binding   = b.binding;
        vb.stride    = b.stride;
        vb.inputRate = b.perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
        vkBindings.push_back(vb);
    }

    std::vector<VkVertexInputAttributeDescription> vkAttributes{};
    vkAttributes.reserve(desc.vertexAttributes.size());
    for (const auto& a : desc.vertexAttributes) {
        VkVertexInputAttributeDescription va{};
        va.location = a.location;
        va.binding  = a.binding;
        va.format   = rhi::vk::ToVkFormat(a.format);
        va.offset   = a.offset;
        vkAttributes.push_back(va);
    }

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount   = static_cast<u32>(vkBindings.size());
    vertexInput.pVertexBindingDescriptions      = vkBindings.empty() ? nullptr : vkBindings.data();
    vertexInput.vertexAttributeDescriptionCount = static_cast<u32>(vkAttributes.size());
    vertexInput.pVertexAttributeDescriptions    = vkAttributes.empty() ? nullptr : vkAttributes.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology               = rhi::vk::ToVkTopology(desc.topology);
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount  = 1;

    VkDynamicState dynamicStates[3] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = desc.depthBiasEnable ? 3U : 2U;
    dynamicState.pDynamicStates    = dynamicStates;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable        = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode             = rhi::vk::ToVkPolygonMode(desc.polygonMode);
    rasterizer.lineWidth               = 1.0f;
    rasterizer.cullMode                = rhi::vk::ToVkCullMode(desc.cullMode);
    rasterizer.frontFace               = rhi::vk::ToVkFrontFace(desc.frontFace);
    rasterizer.depthBiasEnable         = desc.depthBiasEnable ? VK_TRUE : VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable  = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable       = desc.depthTestEnable ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable      = desc.depthWriteEnable ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp        = rhi::vk::ToVkCompareOp(desc.depthCompareOp);
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable     = VK_FALSE;
    depthStencil.minDepthBounds        = 0.0f;
    depthStencil.maxDepthBounds        = 1.0f;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                                          VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT |
                                          VK_COLOR_COMPONENT_A_BIT;
    if (desc.blendMode == RhiBlendMode::Alpha) {
        colorBlendAttachment.blendEnable         = VK_TRUE;
        colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachment.colorBlendOp        = VK_BLEND_OP_ADD;
        colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachment.alphaBlendOp        = VK_BLEND_OP_ADD;
    } else {
        colorBlendAttachment.blendEnable = VK_FALSE;
    }

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable   = VK_FALSE;
    colorBlending.attachmentCount = hasColor ? 1U : 0U;
    colorBlending.pAttachments    = hasColor ? &colorBlendAttachment : nullptr;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount          = stageCount;
    pipelineInfo.pStages             = stages;
    pipelineInfo.pVertexInputState   = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisampling;
    pipelineInfo.pDepthStencilState  = hasDepth ? &depthStencil : nullptr;
    pipelineInfo.pColorBlendState    = &colorBlending;
    pipelineInfo.pDynamicState       = &dynamicState;
    pipelineInfo.layout              = pipelineLayout;
    pipelineInfo.renderPass          = compatiblePass;
    pipelineInfo.subpass             = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult res = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
    if (res != VK_SUCCESS) {
        vkDestroyPipelineLayout(m_device, pipelineLayout, nullptr);
        IX_LOG_ERROR("Vulkan", "vkCreateGraphicsPipelines failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    VulkanPipelineEntry entry{};
    entry.bindPoint                = RhiPipelineBindPoint::Graphics;
    entry.pipeline                 = pipeline;
    entry.pipelineLayout           = pipelineLayout;
    entry.renderPass               = compatiblePass;
    entry.descriptorSetLayouts     = storedSetLayouts;
    entry.descriptorSetLayoutCount = static_cast<u32>(desc.descriptorSetLayouts.size());
    entry.pushConstantRanges       = storedPushRanges;
    entry.pushConstantRangeCount   = static_cast<u32>(desc.pushConstantRanges.size());
    return m_pipelines.Emplace(entry);
}

RhiPipelineHandle VulkanDevice::CreateMeshPipeline(const RhiMeshPipelineDesc& desc) noexcept {
#if !defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    (void)desc;
    IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected: VK_EXT_mesh_shader headers unavailable in this build.");
    return {};
#else
    if (!IsValid()) {
        return {};
    }

    if (!m_gpuCaps.supportsMeshShaders || m_vkCmdDrawMeshTasksEXT == nullptr) {
        IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected: physical device does not support VK_EXT_mesh_shader.");
        return {};
    }

    const VulkanShaderEntry* ms = m_shaders.Get(desc.meshShader);
    if (ms == nullptr || ms->stage != RhiShaderStage::Mesh) {
        IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected: missing or non-Mesh meshShader.");
        return {};
    }

    const VulkanShaderEntry* ts = nullptr;
    if (desc.taskShader.IsValid()) {
        ts = m_shaders.Get(desc.taskShader);
        if (ts == nullptr || ts->stage != RhiShaderStage::Task) {
            IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected: taskShader is invalid or not Task stage.");
            return {};
        }
    }

    if (desc.colorFormat == RhiFormat::Unknown && desc.depthFormat == RhiFormat::Unknown) {
        return {};
    }
    if (desc.colorFormat != RhiFormat::Unknown && rhi::vk::IsDepthFormat(desc.colorFormat)) {
        return {};
    }
    if (desc.depthFormat != RhiFormat::Unknown && !rhi::vk::IsDepthFormat(desc.depthFormat)) {
        return {};
    }

    const VulkanShaderEntry* fs = nullptr;
    if (desc.colorFormat != RhiFormat::Unknown) {
        fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected: missing or non-Fragment fragmentShader for color pass.");
            return {};
        }
    } else if (desc.fragmentShader.IsValid()) {
        fs = m_shaders.Get(desc.fragmentShader);
        if (fs == nullptr || fs->stage != RhiShaderStage::Fragment) {
            IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected: fragmentShader is not Fragment stage.");
            return {};
        }
    }

    if (desc.polygonMode == RhiPolygonMode::Line && !m_gpuCaps.supportsWireframe) {
        IX_LOG_WARN("Vulkan", "CreateMeshPipeline rejected RhiPolygonMode::Line: physical device does not support fillModeNonSolid.");
        return {};
    }

    const VkFormat colorFormat = rhi::vk::ToVkFormat(desc.colorFormat);
    const VkFormat depthFormat = rhi::vk::ToVkFormat(desc.depthFormat);
    const bool     hasColor    = (colorFormat != VK_FORMAT_UNDEFINED);
    const bool     hasDepth    = (depthFormat != VK_FORMAT_UNDEFINED);
    if (!hasColor && !hasDepth) {
        return {};
    }

    std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline> storedSetLayouts{};
    std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline>     storedPushRanges{};
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    if (!BuildPipelineLayout(desc.descriptorSetLayouts,
                             desc.pushConstantRanges,
                             storedSetLayouts,
                             storedPushRanges,
                             pipelineLayout)) {
        return {};
    }

    VkRenderPass compatiblePass = VK_NULL_HANDLE;
    if (hasColor) {
        compatiblePass = GetOrCreateRenderPass(
            colorFormat, depthFormat, RhiLoadOp::Clear, RhiStoreOp::Store, RhiLoadOp::Clear, RhiStoreOp::DontCare);
    } else {
        VulkanRenderPassKey depthKey{};
        depthKey.colorAttachmentCount = 0;
        depthKey.depthFormat          = depthFormat;
        depthKey.depthLoadOp          = RhiLoadOp::Clear;
        depthKey.depthStoreOp         = RhiStoreOp::Store;
        depthKey.depthReadOnly        = false;
        depthKey.isSwapchain          = false;
        compatiblePass                = GetOrCreateOffscreenRenderPass(depthKey);
    }
    if (compatiblePass == VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, pipelineLayout, nullptr);
        return {};
    }

    VkPipelineShaderStageCreateInfo stages[3]{};
    u32 stageCount = 0;
    if (ts != nullptr) {
        stages[stageCount].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[stageCount].stage  = VK_SHADER_STAGE_TASK_BIT_EXT;
        stages[stageCount].module = ts->module;
        stages[stageCount].pName  = ts->entryPoint.c_str();
        ++stageCount;
    }
    stages[stageCount].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[stageCount].stage  = VK_SHADER_STAGE_MESH_BIT_EXT;
    stages[stageCount].module = ms->module;
    stages[stageCount].pName  = ms->entryPoint.c_str();
    ++stageCount;
    if (fs != nullptr) {
        stages[stageCount].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[stageCount].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[stageCount].module = fs->module;
        stages[stageCount].pName  = fs->entryPoint.c_str();
        ++stageCount;
    }

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount  = 1;

    VkDynamicState dynamicStates[3] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = desc.depthBiasEnable ? 3U : 2U;
    dynamicState.pDynamicStates    = dynamicStates;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable        = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode             = rhi::vk::ToVkPolygonMode(desc.polygonMode);
    rasterizer.lineWidth               = 1.0f;
    rasterizer.cullMode                = rhi::vk::ToVkCullMode(desc.cullMode);
    rasterizer.frontFace               = rhi::vk::ToVkFrontFace(desc.frontFace);
    rasterizer.depthBiasEnable         = desc.depthBiasEnable ? VK_TRUE : VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable  = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable       = desc.depthTestEnable ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable      = desc.depthWriteEnable ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp        = rhi::vk::ToVkCompareOp(desc.depthCompareOp);
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable     = VK_FALSE;
    depthStencil.minDepthBounds        = 0.0f;
    depthStencil.maxDepthBounds        = 1.0f;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                                          VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT |
                                          VK_COLOR_COMPONENT_A_BIT;
    if (desc.blendMode == RhiBlendMode::Alpha) {
        colorBlendAttachment.blendEnable         = VK_TRUE;
        colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachment.colorBlendOp        = VK_BLEND_OP_ADD;
        colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlendAttachment.alphaBlendOp        = VK_BLEND_OP_ADD;
    } else {
        colorBlendAttachment.blendEnable = VK_FALSE;
    }

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable   = VK_FALSE;
    colorBlending.attachmentCount = hasColor ? 1U : 0U;
    colorBlending.pAttachments    = hasColor ? &colorBlendAttachment : nullptr;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount          = stageCount;
    pipelineInfo.pStages             = stages;
    pipelineInfo.pVertexInputState   = nullptr;
    pipelineInfo.pInputAssemblyState = nullptr;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisampling;
    pipelineInfo.pDepthStencilState  = hasDepth ? &depthStencil : nullptr;
    pipelineInfo.pColorBlendState    = &colorBlending;
    pipelineInfo.pDynamicState       = &dynamicState;
    pipelineInfo.layout              = pipelineLayout;
    pipelineInfo.renderPass          = compatiblePass;
    pipelineInfo.subpass             = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult res = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
    if (res != VK_SUCCESS) {
        vkDestroyPipelineLayout(m_device, pipelineLayout, nullptr);
        IX_LOG_ERROR("Vulkan", "vkCreateGraphicsPipelines (mesh) failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    VulkanPipelineEntry entry{};
    entry.bindPoint                = RhiPipelineBindPoint::Graphics;
    entry.isMeshPipeline           = true;
    entry.pipeline                 = pipeline;
    entry.pipelineLayout           = pipelineLayout;
    entry.renderPass               = compatiblePass;
    entry.descriptorSetLayouts     = storedSetLayouts;
    entry.descriptorSetLayoutCount = static_cast<u32>(desc.descriptorSetLayouts.size());
    entry.pushConstantRanges       = storedPushRanges;
    entry.pushConstantRangeCount   = static_cast<u32>(desc.pushConstantRanges.size());
    return m_pipelines.Emplace(entry);
#endif
}

void VulkanDevice::DestroyPipeline(RhiPipelineHandle handle) noexcept {
    VulkanPipelineEntry removed{};
    if (!m_pipelines.Remove(handle, &removed)) {
        return;
    }
    if (m_device != VK_NULL_HANDLE) {
        if (removed.pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(m_device, removed.pipeline, nullptr);
        }
        if (removed.pipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(m_device, removed.pipelineLayout, nullptr);
        }
    }
}

IRhiCommandList* VulkanDevice::BeginCommandList() noexcept {
    if (!IsValid() || !m_commandList->Begin()) {
        return nullptr;
    }
    return m_commandList.get();
}

bool VulkanDevice::SubmitCommandList(IRhiCommandList* cmdList,
                                     IRhiSwapchain* swapchain,
                                     u32 swapchainImageIndex) noexcept {
    if (!IsValid() || cmdList != m_commandList.get() || !m_commandList->IsReadyToSubmit()) {
        return false;
    }

    VkCommandBuffer cmd = m_commandList->GetActiveVkCommandBuffer();

    if (swapchain != nullptr) {
        auto* vkSwapchain = static_cast<VulkanSwapchain*>(swapchain);
        if (swapchainImageIndex >= vkSwapchain->GetImageCount()) {
            IX_LOG_ERROR("Vulkan", "SubmitCommandList: swapchainImageIndex out of range.");
            return false;
        }

        VkFence              inFlightFence = vkSwapchain->GetCurrentInFlightFence();
        VkSemaphore          waitSem       = vkSwapchain->GetCurrentImageAvailableSemaphore();
        VkSemaphore          signalSem     = vkSwapchain->GetRenderFinishedSemaphore(swapchainImageIndex);
        VkPipelineStageFlags waitStage     = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

        vkResetFences(m_device, 1, &inFlightFence);

        VkSubmitInfo submitInfo{};
        submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.waitSemaphoreCount   = 1;
        submitInfo.pWaitSemaphores      = &waitSem;
        submitInfo.pWaitDstStageMask    = &waitStage;
        submitInfo.commandBufferCount   = 1;
        submitInfo.pCommandBuffers      = &cmd;
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores    = &signalSem;

        const VkResult res = vkQueueSubmit(m_graphicsQueue, 1, &submitInfo, inFlightFence);
        if (res != VK_SUCCESS) {
            IX_LOG_ERROR("Vulkan", "vkQueueSubmit failed (VkResult=%d).", static_cast<int>(res));
            return false;
        }

        vkSwapchain->MarkExternalSubmit();
        m_commandList->MarkSubmitted(true);
        return true;
    }

    // Offscreen / swapchain-less submission
    VkFence fence = m_commandList->GetImmediateFence();
    vkResetFences(m_device, 1, &fence);

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &cmd;

    const VkResult res = vkQueueSubmit(m_graphicsQueue, 1, &submitInfo, fence);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "Offscreen vkQueueSubmit failed (VkResult=%d).", static_cast<int>(res));
        return false;
    }

    vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
    m_commandList->MarkSubmitted(false);
    return true;
}

void VulkanDevice::WaitIdle() noexcept {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }
}

bool VulkanDevice::ReadbackBufferData(RhiBufferHandle handle,
                                      void* outData,
                                      usize sizeBytes,
                                      usize offsetBytes) noexcept {
    if (!IsValid() || outData == nullptr || sizeBytes == 0U) {
        return false;
    }

    const VulkanBufferEntry* entry = m_buffers.Get(handle);
    if (entry == nullptr || entry->memoryUsage != RhiMemoryUsage::GpuToCpu ||
        entry->mappedData == nullptr || entry->allocation == VK_NULL_HANDLE) {
        return false;
    }
    if (offsetBytes > entry->sizeBytes || sizeBytes > (entry->sizeBytes - offsetBytes)) {
        return false;
    }

    if (vmaInvalidateAllocation(m_allocator,
                                entry->allocation,
                                static_cast<VkDeviceSize>(offsetBytes),
                                static_cast<VkDeviceSize>(sizeBytes)) != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vmaInvalidateAllocation failed during ReadbackBufferData.");
        return false;
    }

    const u8* src = static_cast<const u8*>(entry->mappedData) + offsetBytes;
    std::memcpy(outData, src, sizeBytes);
    return true;
}

RhiPipelineHandle VulkanDevice::CreateComputePipeline(const RhiComputePipelineDesc& desc) noexcept {
    if (!IsValid()) {
        return {};
    }

    const VulkanShaderEntry* cs = m_shaders.Get(desc.computeShader);
    if (cs == nullptr || cs->stage != RhiShaderStage::Compute || cs->module == VK_NULL_HANDLE) {
        return {};
    }

    std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline> storedSetLayouts{};
    std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline>     storedPushRanges{};
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    if (!BuildPipelineLayout(desc.descriptorSetLayouts,
                             desc.pushConstantRanges,
                             storedSetLayouts,
                             storedPushRanges,
                             pipelineLayout)) {
        return {};
    }

    VkPipelineShaderStageCreateInfo stageInfo{};
    stageInfo.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stageInfo.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    stageInfo.module = cs->module;
    stageInfo.pName  = cs->entryPoint.c_str();

    VkComputePipelineCreateInfo pipeInfo{};
    pipeInfo.sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeInfo.stage  = stageInfo;
    pipeInfo.layout = pipelineLayout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult res = vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &pipeline);
    if (res != VK_SUCCESS) {
        vkDestroyPipelineLayout(m_device, pipelineLayout, nullptr);
        IX_LOG_ERROR("Vulkan", "vkCreateComputePipelines failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    VulkanPipelineEntry entry{};
    entry.bindPoint                = RhiPipelineBindPoint::Compute;
    entry.pipeline                 = pipeline;
    entry.pipelineLayout           = pipelineLayout;
    entry.renderPass               = VK_NULL_HANDLE;
    entry.descriptorSetLayouts     = storedSetLayouts;
    entry.descriptorSetLayoutCount = static_cast<u32>(desc.descriptorSetLayouts.size());
    entry.pushConstantRanges       = storedPushRanges;
    entry.pushConstantRangeCount   = static_cast<u32>(desc.pushConstantRanges.size());
    return m_pipelines.Emplace(entry);
}

RhiQueryPoolHandle VulkanDevice::CreateTimestampQueryPool(const RhiQueryPoolDesc& desc) noexcept {
    if (!IsValid() || !m_gpuCaps.supportsTimestampQueries || desc.queryCount == 0U) {
        return {};
    }

    VkQueryPoolCreateInfo poolInfo{};
    poolInfo.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    poolInfo.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    poolInfo.queryCount = desc.queryCount;

    VkQueryPool vkPool = VK_NULL_HANDLE;
    const VkResult res = vkCreateQueryPool(m_device, &poolInfo, nullptr, &vkPool);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkCreateQueryPool failed (VkResult=%d).", static_cast<int>(res));
        return {};
    }

    return m_queryPools.Emplace(VulkanQueryPoolEntry{vkPool, desc.queryCount});
}

void VulkanDevice::DestroyQueryPool(RhiQueryPoolHandle handle) noexcept {
    VulkanQueryPoolEntry removed{};
    if (!m_queryPools.Remove(handle, &removed)) {
        return;
    }
    if (removed.pool != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
        vkDestroyQueryPool(m_device, removed.pool, nullptr);
    }
}

bool VulkanDevice::ResolveTimestampQueries(RhiQueryPoolHandle pool,
                                           u32 firstQuery,
                                           u32 queryCount,
                                           std::span<u64> outTimestamps) noexcept {
    if (!IsValid() || queryCount == 0U || outTimestamps.size() < queryCount) {
        return false;
    }
    const VulkanQueryPoolEntry* entry = m_queryPools.Get(pool);
    if (entry == nullptr || entry->pool == VK_NULL_HANDLE ||
        firstQuery >= entry->queryCount || queryCount > (entry->queryCount - firstQuery)) {
        return false;
    }

    const VkResult res = vkGetQueryPoolResults(m_device,
                                               entry->pool,
                                               firstQuery,
                                               queryCount,
                                               static_cast<usize>(queryCount) * sizeof(u64),
                                               outTimestamps.data(),
                                               sizeof(u64),
                                               VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (res != VK_SUCCESS) {
        IX_LOG_ERROR("Vulkan", "vkGetQueryPoolResults failed (VkResult=%d).", static_cast<int>(res));
        return false;
    }
    return true;
}

} // namespace ixion