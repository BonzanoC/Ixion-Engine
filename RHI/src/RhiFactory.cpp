#include "ixion/rhi/IRhiDevice.h"
#include "ixion/core/Log.h"
#include "Null/NullRhiDevice.h"

#include <limits>

#if defined(IXION_HAS_VULKAN)
    #include "Vulkan/VulkanDevice.h"
#endif

namespace ixion {

const char* ToString(RhiBackend backend) noexcept {
    switch (backend) {
        case RhiBackend::Null:   return "Null";
        case RhiBackend::Vulkan: return "Vulkan";
        case RhiBackend::GLES31: return "GLES31";
    }
    return "Unknown";
}

const char* ToString(RhiResult result) noexcept {
    switch (result) {
        case RhiResult::Success:    return "Success";
        case RhiResult::Suboptimal: return "Suboptimal";
        case RhiResult::OutOfDate:  return "OutOfDate";
        case RhiResult::Minimized:  return "Minimized";
        case RhiResult::Error:      return "Error";
    }
    return "Unknown";
}

const char* ToString(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::BGRA8_SRGB:         return "BGRA8_SRGB";
        case RhiFormat::RGBA8_SRGB:         return "RGBA8_SRGB";
        case RhiFormat::RGBA8_UNORM:        return "RGBA8_UNORM";
        case RhiFormat::D32_FLOAT:          return "D32_FLOAT";
        case RhiFormat::D24_UNORM_S8_UINT:  return "D24_UNORM_S8_UINT";
        case RhiFormat::R32G32_FLOAT:       return "R32G32_FLOAT";
        case RhiFormat::R32G32B32_FLOAT:    return "R32G32B32_FLOAT";
        case RhiFormat::R32G32B32A32_FLOAT: return "R32G32B32A32_FLOAT";
        case RhiFormat::RGBA16_FLOAT:       return "RGBA16_FLOAT";
        case RhiFormat::R16G16_FLOAT:       return "R16G16_FLOAT";
        case RhiFormat::RGBA32_FLOAT:       return "RGBA32_FLOAT";
        case RhiFormat::R32_FLOAT:          return "R32_FLOAT";
        case RhiFormat::BC7_SRGB:           return "BC7_SRGB";
        case RhiFormat::BC7_UNORM:          return "BC7_UNORM";
        case RhiFormat::ASTC_4x4_SRGB:      return "ASTC_4x4_SRGB";
        case RhiFormat::ASTC_4x4_UNORM:     return "ASTC_4x4_UNORM";
        case RhiFormat::ASTC_6x6_SRGB:      return "ASTC_6x6_SRGB";
        case RhiFormat::ASTC_6x6_UNORM:     return "ASTC_6x6_UNORM";
        case RhiFormat::ASTC_8x8_SRGB:      return "ASTC_8x8_SRGB";
        case RhiFormat::ASTC_8x8_UNORM:     return "ASTC_8x8_UNORM";
        case RhiFormat::Unknown:            return "Unknown";
    }
    return "Unknown";
}

const char* ToString(RhiShaderStage stage) noexcept {
    switch (stage) {
        case RhiShaderStage::Vertex:   return "Vertex";
        case RhiShaderStage::Fragment: return "Fragment";
        case RhiShaderStage::Compute:  return "Compute";
        case RhiShaderStage::Task:     return "Task";
        case RhiShaderStage::Mesh:     return "Mesh";
    }
    return "Unknown";
}

bool IsBcCompressedFormat(RhiFormat format) noexcept {
    return format == RhiFormat::BC7_SRGB || format == RhiFormat::BC7_UNORM;
}

bool IsAstcCompressedFormat(RhiFormat format) noexcept {
    switch (format) {
        case RhiFormat::ASTC_4x4_SRGB:
        case RhiFormat::ASTC_4x4_UNORM:
        case RhiFormat::ASTC_6x6_SRGB:
        case RhiFormat::ASTC_6x6_UNORM:
        case RhiFormat::ASTC_8x8_SRGB:
        case RhiFormat::ASTC_8x8_UNORM:
            return true;
        default:
            return false;
    }
}

bool IsCompressedFormat(RhiFormat format) noexcept {
    return IsBcCompressedFormat(format) || IsAstcCompressedFormat(format);
}

usize ComputeTextureMipSizeBytes(RhiFormat format, u32 width, u32 height) noexcept {
    if (width == 0U || height == 0U || format == RhiFormat::Unknown) {
        return 0U;
    }

    u32 blockW = 0U;
    u32 blockH = 0U;
    usize bytesPerUnit = 0U;

    switch (format) {
        case RhiFormat::BGRA8_SRGB:
        case RhiFormat::RGBA8_SRGB:
        case RhiFormat::RGBA8_UNORM:
        case RhiFormat::D32_FLOAT:
        case RhiFormat::D24_UNORM_S8_UINT:
        case RhiFormat::R16G16_FLOAT:
        case RhiFormat::R32_FLOAT:
            bytesPerUnit = 4U;
            break;
        case RhiFormat::R32G32_FLOAT:
        case RhiFormat::RGBA16_FLOAT:
            bytesPerUnit = 8U;
            break;
        case RhiFormat::R32G32B32_FLOAT:
            bytesPerUnit = 12U;
            break;
        case RhiFormat::R32G32B32A32_FLOAT:
        case RhiFormat::RGBA32_FLOAT:
            bytesPerUnit = 16U;
            break;
        case RhiFormat::BC7_SRGB:
        case RhiFormat::BC7_UNORM:
        case RhiFormat::ASTC_4x4_SRGB:
        case RhiFormat::ASTC_4x4_UNORM:
            blockW       = 4U;
            blockH       = 4U;
            bytesPerUnit = 16U;
            break;
        case RhiFormat::ASTC_6x6_SRGB:
        case RhiFormat::ASTC_6x6_UNORM:
            blockW       = 6U;
            blockH       = 6U;
            bytesPerUnit = 16U;
            break;
        case RhiFormat::ASTC_8x8_SRGB:
        case RhiFormat::ASTC_8x8_UNORM:
            blockW       = 8U;
            blockH       = 8U;
            bytesPerUnit = 16U;
            break;
        case RhiFormat::Unknown:
            return 0U;
    }

    if (bytesPerUnit == 0U) {
        return 0U;
    }

    u64 unitsX = width;
    u64 unitsY = height;
    if (blockW > 0U && blockH > 0U) {
        unitsX = (static_cast<u64>(width) + static_cast<u64>(blockW) - 1ULL) / static_cast<u64>(blockW);
        unitsY = (static_cast<u64>(height) + static_cast<u64>(blockH) - 1ULL) / static_cast<u64>(blockH);
    }

    const u64 maxSize = static_cast<u64>(std::numeric_limits<usize>::max());
    if (unitsX > (maxSize / unitsY)) {
        return 0U;
    }
    const u64 totalUnits = unitsX * unitsY;
    if (totalUnits > (maxSize / static_cast<u64>(bytesPerUnit))) {
        return 0U;
    }
    return static_cast<usize>(totalUnits * static_cast<u64>(bytesPerUnit));
}

std::unique_ptr<IRhiDevice> CreateRhiDevice(const RhiDeviceDesc& desc) noexcept {
    if (desc.preferredBackend == RhiBackend::Null) {
        return std::make_unique<NullRhiDevice>(desc);
    }

#if defined(IXION_HAS_VULKAN)
    if (desc.preferredBackend == RhiBackend::Vulkan) {
        auto device = std::make_unique<VulkanDevice>(desc);
        if (device->IsValid()) {
            return device;
        }
        IX_LOG_ERROR("RHI", "VulkanDevice initialization failed.");
        return nullptr;
    }
#endif

    IX_LOG_WARN("RHI", "Requested backend '%s' is not available in this build; falling back to NullRHI.",
                ToString(desc.preferredBackend));
    return std::make_unique<NullRhiDevice>(desc);
}

} // namespace ixion