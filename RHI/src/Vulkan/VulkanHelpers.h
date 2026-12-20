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
        case RhiFormat::RGBA16_FLOAT:       return VK_FORMAT_R16G16B16A16_SFLOAT;
        case RhiFormat::R16G16_FLOAT:       return VK_FORMAT_R16G16_SFLOAT;
        case RhiFormat::RGBA32_FLOAT:       return VK_FORMAT_R32G32B32A32_SFLOAT;
        case RhiFormat::R32_FLOAT:          return VK_FORMAT_R32_SFLOAT;
        case RhiFormat::BC7_SRGB:           return VK_FORMAT_BC7_SRGB_BLOCK;
        case RhiFormat::BC7_UNORM:          return VK_FORMAT_BC7_UNORM_BLOCK;
        case RhiFormat::ASTC_4x4_SRGB:      return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
        case RhiFormat::ASTC_4x4_UNORM:     return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
        case RhiFormat::ASTC_6x6_SRGB:      return VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
        case RhiFormat::ASTC_6x6_UNORM:     return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
        case RhiFormat::ASTC_8x8_SRGB:      return VK_FORMAT_ASTC_8x8_SRGB_BLOCK;
        case RhiFormat::ASTC_8x8_UNORM:     return VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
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

constexpr VkPolygonMode ToVkPolygonMode(RhiPolygonMode mode) noexcept {
    switch (mode) {
        case RhiPolygonMode::Fill: return VK_POLYGON_MODE_FILL;
        case RhiPolygonMode::Line: return VK_POLYGON_MODE_LINE;
    }
    return VK_POLYGON_MODE_FILL;
}

constexpr VkShaderStageFlagBits ToVkShaderStage(RhiShaderStage stage) noexcept {
    switch (stage) {
        case RhiShaderStage::Vertex:   return VK_SHADER_STAGE_VERTEX_BIT;
        case RhiShaderStage::Fragment: return VK_SHADER_STAGE_FRAGMENT_BIT;
        case RhiShaderStage::Compute:  return VK_SHADER_STAGE_COMPUTE_BIT;
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
        case RhiShaderStage::Task:     return VK_SHADER_STAGE_TASK_BIT_EXT;
        case RhiShaderStage::Mesh:     return VK_SHADER_STAGE_MESH_BIT_EXT;
#else
        case RhiShaderStage::Task:
        case RhiShaderStage::Mesh:     return VK_SHADER_STAGE_VERTEX_BIT;
#endif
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
    if (HasFlag(usage, RhiBufferUsage::Indirect))    flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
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
        case RhiDescriptorType::StorageImage:         return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
}

constexpr VkShaderStageFlags ToVkShaderStageFlags(RhiShaderStageFlags flags) noexcept {
    VkShaderStageFlags vkFlags = 0;
    if (HasFlag(flags, RhiShaderStageFlags::Vertex))   vkFlags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (HasFlag(flags, RhiShaderStageFlags::Fragment)) vkFlags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (HasFlag(flags, RhiShaderStageFlags::Compute))  vkFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    if (HasFlag(flags, RhiShaderStageFlags::Task))     vkFlags |= VK_SHADER_STAGE_TASK_BIT_EXT;
    if (HasFlag(flags, RhiShaderStageFlags::Mesh))     vkFlags |= VK_SHADER_STAGE_MESH_BIT_EXT;
#endif
    return vkFlags;
}

constexpr usize BytesPerPixel(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::BGRA8_SRGB:
        case RhiFormat::RGBA8_SRGB:
        case RhiFormat::RGBA8_UNORM:
        case RhiFormat::D32_FLOAT:
        case RhiFormat::D24_UNORM_S8_UINT:
        case RhiFormat::R16G16_FLOAT:
        case RhiFormat::R32_FLOAT:
            return 4;
        case RhiFormat::R32G32_FLOAT:
        case RhiFormat::RGBA16_FLOAT:
            return 8;
        case RhiFormat::R32G32B32_FLOAT:
            return 12;
        case RhiFormat::R32G32B32A32_FLOAT:
        case RhiFormat::RGBA32_FLOAT:
            return 16;
        case RhiFormat::BC7_SRGB:
        case RhiFormat::BC7_UNORM:
        case RhiFormat::ASTC_4x4_SRGB:
        case RhiFormat::ASTC_4x4_UNORM:
        case RhiFormat::ASTC_6x6_SRGB:
        case RhiFormat::ASTC_6x6_UNORM:
        case RhiFormat::ASTC_8x8_SRGB:
        case RhiFormat::ASTC_8x8_UNORM:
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

constexpr VkCompareOp ToVkCompareOp(RhiCompareOp op) noexcept {
    switch (op) {
        case RhiCompareOp::Never:          return VK_COMPARE_OP_NEVER;
        case RhiCompareOp::Less:           return VK_COMPARE_OP_LESS;
        case RhiCompareOp::Equal:          return VK_COMPARE_OP_EQUAL;
        case RhiCompareOp::LessOrEqual:    return VK_COMPARE_OP_LESS_OR_EQUAL;
        case RhiCompareOp::Greater:        return VK_COMPARE_OP_GREATER;
        case RhiCompareOp::NotEqual:       return VK_COMPARE_OP_NOT_EQUAL;
        case RhiCompareOp::GreaterOrEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case RhiCompareOp::Always:         return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_LESS;
}

constexpr VkImageLayout ToVkImageLayout(RhiTextureLayout layout) noexcept {
    switch (layout) {
        case RhiTextureLayout::Undefined:              return VK_IMAGE_LAYOUT_UNDEFINED;
        case RhiTextureLayout::General:                return VK_IMAGE_LAYOUT_GENERAL;
        case RhiTextureLayout::ColorAttachment:        return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        case RhiTextureLayout::DepthStencilAttachment: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        case RhiTextureLayout::DepthStencilReadOnly:   return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        case RhiTextureLayout::ShaderReadOnly:         return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case RhiTextureLayout::TransferSrc:            return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case RhiTextureLayout::TransferDst:            return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case RhiTextureLayout::PresentSrc:             return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return VK_IMAGE_LAYOUT_UNDEFINED;
}

constexpr VkPipelineStageFlags ToVkPipelineStageFlags(RhiPipelineStageFlags stages) noexcept {
    VkPipelineStageFlags vkStages = 0;
    if (HasFlag(stages, RhiPipelineStageFlags::TopOfPipe))             vkStages |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::DrawIndirect))          vkStages |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::VertexInput))           vkStages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::VertexShader))          vkStages |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::FragmentShader))        vkStages |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::EarlyFragmentTests))    vkStages |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::LateFragmentTests))     vkStages |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::ColorAttachmentOutput)) vkStages |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::ComputeShader))         vkStages |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::Transfer))              vkStages |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::BottomOfPipe))          vkStages |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::Host))                  vkStages |= VK_PIPELINE_STAGE_HOST_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::AllGraphics))           vkStages |= VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
    if (HasFlag(stages, RhiPipelineStageFlags::AllCommands))           vkStages |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
    if (HasFlag(stages, RhiPipelineStageFlags::TaskShader))            vkStages |= VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT;
    if (HasFlag(stages, RhiPipelineStageFlags::MeshShader))            vkStages |= VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT;
#endif
    return vkStages;
}

constexpr VkPipelineStageFlagBits ToVkSinglePipelineStage(RhiPipelineStageFlags stage) noexcept {
    const u32 bits = static_cast<u32>(stage);
    if (bits == 0U || (bits & (bits - 1U)) != 0U) {
        return VK_PIPELINE_STAGE_FLAG_BITS_MAX_ENUM;
    }
    switch (stage) {
        case RhiPipelineStageFlags::TopOfPipe:             return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        case RhiPipelineStageFlags::DrawIndirect:          return VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
        case RhiPipelineStageFlags::VertexInput:           return VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        case RhiPipelineStageFlags::VertexShader:          return VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
        case RhiPipelineStageFlags::FragmentShader:        return VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        case RhiPipelineStageFlags::EarlyFragmentTests:    return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        case RhiPipelineStageFlags::LateFragmentTests:     return VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        case RhiPipelineStageFlags::ColorAttachmentOutput: return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        case RhiPipelineStageFlags::ComputeShader:         return VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        case RhiPipelineStageFlags::Transfer:              return VK_PIPELINE_STAGE_TRANSFER_BIT;
        case RhiPipelineStageFlags::BottomOfPipe:          return VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        case RhiPipelineStageFlags::AllGraphics:           return VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
        case RhiPipelineStageFlags::AllCommands:           return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)
        case RhiPipelineStageFlags::TaskShader:            return VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT;
        case RhiPipelineStageFlags::MeshShader:            return VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT;
#endif
        case RhiPipelineStageFlags::Host:
        case RhiPipelineStageFlags::None:
        default:
            return VK_PIPELINE_STAGE_FLAG_BITS_MAX_ENUM;
    }
}

constexpr VkAccessFlags ToVkAccessFlags(RhiAccessFlags access) noexcept {
    VkAccessFlags vkAccess = 0;
    if (HasFlag(access, RhiAccessFlags::IndirectCommandRead))         vkAccess |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::VertexAttributeRead))         vkAccess |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::IndexRead))                   vkAccess |= VK_ACCESS_INDEX_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::UniformRead))                 vkAccess |= VK_ACCESS_UNIFORM_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::ShaderRead))                  vkAccess |= VK_ACCESS_SHADER_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::ShaderWrite))                 vkAccess |= VK_ACCESS_SHADER_WRITE_BIT;
    if (HasFlag(access, RhiAccessFlags::ColorAttachmentRead))         vkAccess |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::ColorAttachmentWrite))        vkAccess |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    if (HasFlag(access, RhiAccessFlags::DepthStencilAttachmentRead))  vkAccess |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::DepthStencilAttachmentWrite)) vkAccess |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (HasFlag(access, RhiAccessFlags::TransferRead))                vkAccess |= VK_ACCESS_TRANSFER_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::TransferWrite))               vkAccess |= VK_ACCESS_TRANSFER_WRITE_BIT;
    if (HasFlag(access, RhiAccessFlags::HostRead))                    vkAccess |= VK_ACCESS_HOST_READ_BIT;
    if (HasFlag(access, RhiAccessFlags::HostWrite))                   vkAccess |= VK_ACCESS_HOST_WRITE_BIT;
    return vkAccess;
}

constexpr VkImageAspectFlags ToVkImageAspectFlags(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::D32_FLOAT:
            return VK_IMAGE_ASPECT_DEPTH_BIT;
        case RhiFormat::D24_UNORM_S8_UINT:
            return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        default:
            return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

constexpr u32 MaxMipLevelsForExtent(u32 width, u32 height) noexcept {
    u32 dim  = (width > height) ? width : height;
    u32 mips = 1U;
    while (dim > 1U) {
        dim >>= 1U;
        ++mips;
    }
    return mips;
}

constexpr u32 MipDimension(u32 baseDim, u32 mipLevel) noexcept {
    if (mipLevel >= 32U) {
        return 1U;
    }
    const u32 shifted = baseDim >> mipLevel;
    return (shifted > 0U) ? shifted : 1U;
}

} // namespace ixion::rhi::vk