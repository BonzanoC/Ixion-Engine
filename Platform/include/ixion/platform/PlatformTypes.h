#pragma once

#include "ixion/core/Types.h"

namespace ixion {

enum class PlatformOS : u8 {
    Unknown = 0,
    Windows,
    Linux,
    Android
};

enum class WsiBackend : u8 {
    Unknown = 0,
    Win32,
    Wayland,
    X11,
    Drm,
    Android,
    Headless
};

struct NativeWindowHandle {
    WsiBackend backend         = WsiBackend::Unknown;
    void*      primaryHandle   = nullptr; // Win32: HWND | Wayland: wl_surface* | X11: Display*
    void*      secondaryHandle = nullptr; // Win32: HINSTANCE | Wayland: wl_display*
    u64        numericHandle   = 0;       // X11: Window XID

    bool IsValid() const noexcept {
        if (backend == WsiBackend::Headless) {
            return true;
        }
        return primaryHandle != nullptr || numericHandle != 0;
    }
};

struct PlatformInfo {
    PlatformOS os          = PlatformOS::Unknown;
    WsiBackend detectedWsi = WsiBackend::Unknown;
    WsiBackend activeWsi   = WsiBackend::Unknown;
    bool       hasDisplay  = false;
};

const char* ToString(PlatformOS os) noexcept;
const char* ToString(WsiBackend backend) noexcept;

PlatformInfo DetectPlatformInfo(bool headlessRequested = false) noexcept;

} // namespace ixion