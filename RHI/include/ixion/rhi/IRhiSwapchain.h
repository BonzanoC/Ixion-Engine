#pragma once

#include "ixion/rhi/RhiTypes.h"

namespace ixion {

class IRhiSwapchain {
public:
    virtual ~IRhiSwapchain() = default;

    virtual u32       GetWidth() const noexcept = 0;
    virtual u32       GetHeight() const noexcept = 0;
    virtual RhiFormat GetFormat() const noexcept = 0;
    virtual RhiFormat GetDepthFormat() const noexcept = 0;
    virtual bool      HasDepthBuffer() const noexcept = 0;
    virtual u32       GetImageCount() const noexcept = 0;
    virtual u32       GetCurrentFrameIndex() const noexcept = 0;
    virtual u32       GetMaxFramesInFlight() const noexcept = 0;

    virtual RhiResult AcquireNextImage(u32& outImageIndex) noexcept = 0;
    virtual RhiResult Present(u32 imageIndex) noexcept = 0;
    virtual RhiResult Resize(u32 newWidth, u32 newHeight) noexcept = 0;
};

} // namespace ixion