#pragma once

#include "ixion/rhi/RhiTypes.h"
#include <vulkan/vulkan.h>

namespace ixion::rhi::vk {

constexpr VkFormat ToVkFormat(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::BGRA8_SRGB:         return VK_FORMAT_B8G8R8A8_SRGB;
        case RhiFormat::RGBA8_SRGB:         return VK_FORMAT_R8G8B8A8_SRGB;
        case RhiFormat::RGBA8_UNORM:        return VK_FORMAT_R8G8B8A8_UNORM;
        case RhiFormat::D32_FLOAT:          return VK_FORMAT_D32_SFLOAT;
        case RhiFormat::D24_UNORM_S8_UINT:  return VK_FORMAT_D24_UNORM_S8_UINT;
        case RhiFormat::R32G32_FLOAT:       return VK_FORMAT_R32G32_SFLOAT;
        case RhiFormat::R32G32B32_FLOAT:    return VK_FORMAT_R32G32B32_SFLOAT;
        case RhiFormat::R32G32B32A32_FLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case RhiFormat::Unknown:            return VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}

constexpr bool IsDepthFormat(RhiFormat format) noexcept {
    return format == RhiFormat::D32_FLOAT || format == RhiFormat::D24_UNORM_S8_UINT;
}

constexpr VkAttachmentLoadOp ToVkLoadOp(RhiLoadOp op) noexcept {
    switch (op) {
        case RhiLoadOp::Load:     return VK_ATTACHMENT_LOAD_OP_LOAD;
        case RhiLoadOp::Clear:    return VK_ATTACHMENT_LOAD_OP_CLEAR;
        case RhiLoadOp::DontCare: return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_LOAD_OP_CLEAR;
}

constexpr VkAttachmentStoreOp ToVkStoreOp(RhiStoreOp op) noexcept {
    switch (op) {
        case RhiStoreOp::Store:    return VK_ATTACHMENT_STORE_OP_STORE;
        case RhiStoreOp::DontCare: return VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_STORE_OP_STORE;
}

constexpr VkPrimitiveTopology ToVkTopology(RhiPrimitiveTopology topology) noexcept {
    switch (topology) {
        case RhiPrimitiveTopology::TriangleList: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case RhiPrimitiveTopology::LineList:     return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

constexpr VkCullModeFlags ToVkCullMode(RhiCullMode mode) noexcept {
    switch (mode) {
        case RhiCullMode::None:  return VK_CULL_MODE_NONE;
        case RhiCullMode::Front: return VK_CULL_MODE_FRONT_BIT;
        case RhiCullMode::Back:  return VK_CULL_MODE_BACK_BIT;
    }
    return VK_CULL_MODE_BACK_BIT;
}

constexpr VkFrontFace ToVkFrontFace(RhiFrontFace face) noexcept {
    switch (face) {
        case RhiFrontFace::CounterClockwise: return VK_FRONT_FACE_COUNTER_CLOCKWISE;
        case RhiFrontFace::Clockwise:        return VK_FRONT_FACE_CLOCKWISE;
    }
    return VK_FRONT_FACE_COUNTER_CLOCKWISE;
}

constexpr VkShaderStageFlagBits ToVkShaderStage(RhiShaderStage stage) noexcept {
    switch (stage) {
        case RhiShaderStage::Vertex:   return VK_SHADER_STAGE_VERTEX_BIT;
        case RhiShaderStage::Fragment: return VK_SHADER_STAGE_FRAGMENT_BIT;
        case RhiShaderStage::Compute:  return VK_SHADER_STAGE_COMPUTE_BIT;
    }
    return VK_SHADER_STAGE_VERTEX_BIT;
}

constexpr VkBufferUsageFlags ToVkBufferUsage(RhiBufferUsage usage) noexcept {
    VkBufferUsageFlags flags = 0;
    if (HasFlag(usage, RhiBufferUsage::Vertex))      flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (HasFlag(usage, RhiBufferUsage::Index))       flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (HasFlag(usage, RhiBufferUsage::Uniform))     flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (HasFlag(usage, RhiBufferUsage::Storage))     flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (HasFlag(usage, RhiBufferUsage::TransferSrc)) flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (HasFlag(usage, RhiBufferUsage::TransferDst)) flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    return flags;
}

constexpr VkImageUsageFlags ToVkImageUsage(RhiTextureUsage usage) noexcept {
    VkImageUsageFlags flags = 0;
    if (HasFlag(usage, RhiTextureUsage::Sampled))         flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (HasFlag(usage, RhiTextureUsage::ColorAttachment)) flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (HasFlag(usage, RhiTextureUsage::DepthStencil))    flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (HasFlag(usage, RhiTextureUsage::Storage))         flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (HasFlag(usage, RhiTextureUsage::TransferSrc))     flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (HasFlag(usage, RhiTextureUsage::TransferDst))     flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return flags;
}

constexpr VkFilter ToVkFilter(RhiFilterMode mode) noexcept {
    switch (mode) {
        case RhiFilterMode::Nearest: return VK_FILTER_NEAREST;
        case RhiFilterMode::Linear:  return VK_FILTER_LINEAR;
    }
    return VK_FILTER_LINEAR;
}

constexpr VkSamplerAddressMode ToVkSamplerAddressMode(RhiAddressMode mode) noexcept {
    switch (mode) {
        case RhiAddressMode::Repeat:      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case RhiAddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

constexpr VkDescriptorType ToVkDescriptorType(RhiDescriptorType type) noexcept {
    switch (type) {
        case RhiDescriptorType::UniformBuffer:        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case RhiDescriptorType::StorageBuffer:        return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case RhiDescriptorType::CombinedImageSampler: return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
}

constexpr VkShaderStageFlags ToVkShaderStageFlags(RhiShaderStageFlags flags) noexcept {
    VkShaderStageFlags vkFlags = 0;
    if (HasFlag(flags, RhiShaderStageFlags::Vertex))   vkFlags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (HasFlag(flags, RhiShaderStageFlags::Fragment)) vkFlags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (HasFlag(flags, RhiShaderStageFlags::Compute))  vkFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
    return vkFlags;
}

constexpr usize BytesPerPixel(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::BGRA8_SRGB:
        case RhiFormat::RGBA8_SRGB:
        case RhiFormat::RGBA8_UNORM:
        case RhiFormat::D32_FLOAT:
        case RhiFormat::D24_UNORM_S8_UINT:
            return 4;
        case RhiFormat::R32G32_FLOAT:
            return 8;
        case RhiFormat::R32G32B32_FLOAT:
            return 12;
        case RhiFormat::R32G32B32A32_FLOAT:
            return 16;
        case RhiFormat::Unknown:
            return 0;
    }
    return 0;
}

constexpr bool IsValidPushConstantRange(RhiShaderStageFlags stages, u32 offset, u32 size) noexcept {
    if (stages == RhiShaderStageFlags::None || size == 0U) {
        return false;
    }
    if ((offset % kPushConstantAlignmentBytes) != 0U || (size % kPushConstantAlignmentBytes) != 0U) {
        return false;
    }
    if (offset > kMaxPushConstantSizeBytes || size > (kMaxPushConstantSizeBytes - offset)) {
        return false;
    }
    return true;
}

} // namespace ixion::rhi::vk