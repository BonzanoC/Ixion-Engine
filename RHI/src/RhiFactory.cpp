#include "ixion/rhi/IRhiDevice.h"
#include "ixion/core/Log.h"
#include "Null/NullRhiDevice.h"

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
        case RhiFormat::Unknown:            return "Unknown";
    }
    return "Unknown";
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