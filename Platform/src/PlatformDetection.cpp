#include "ixion/platform/PlatformTypes.h"

#if defined(__linux__) && !defined(__ANDROID__)
    #include <cstdio>
    #include <cstdlib>
#endif

namespace ixion {

const char* ToString(PlatformOS os) noexcept {
    switch (os) {
        case PlatformOS::Windows: return "Windows";
        case PlatformOS::Linux:   return "Linux";
        case PlatformOS::Android: return "Android";
        case PlatformOS::Unknown: return "Unknown";
    }
    return "Unknown";
}

const char* ToString(WsiBackend backend) noexcept {
    switch (backend) {
        case WsiBackend::Win32:    return "Win32";
        case WsiBackend::Wayland:  return "Wayland";
        case WsiBackend::X11:      return "X11";
        case WsiBackend::Drm:      return "DRM/KMS";
        case WsiBackend::Android:  return "Android";
        case WsiBackend::Headless: return "Headless";
        case WsiBackend::Unknown:  return "Unknown";
    }
    return "Unknown";
}

PlatformInfo DetectPlatformInfo(bool headlessRequested) noexcept {
    PlatformInfo info{};

#if defined(_WIN32)
    info.os          = PlatformOS::Windows;
    info.detectedWsi = WsiBackend::Win32;
#elif defined(__ANDROID__)
    info.os          = PlatformOS::Android;
    info.detectedWsi = WsiBackend::Android;
#elif defined(__linux__)
    info.os = PlatformOS::Linux;
    if (std::getenv("WAYLAND_DISPLAY") != nullptr) {
        info.detectedWsi = WsiBackend::Wayland;
    } else if (std::getenv("DISPLAY") != nullptr) {
        info.detectedWsi = WsiBackend::X11;
    } else if (std::FILE* drm = std::fopen("/dev/dri/card0", "r")) {
        std::fclose(drm);
        info.detectedWsi = WsiBackend::Drm;
    } else {
        info.detectedWsi = WsiBackend::Headless;
    }
#else
    info.os          = PlatformOS::Unknown;
    info.detectedWsi = WsiBackend::Headless;
#endif

#if defined(IXION_HEADLESS_ONLY)
    (void)headlessRequested;
    info.activeWsi  = WsiBackend::Headless;
    info.hasDisplay = false;
#else
    if (headlessRequested || info.detectedWsi == WsiBackend::Headless) {
        info.activeWsi  = WsiBackend::Headless;
        info.hasDisplay = false;
    } else {
        info.activeWsi  = info.detectedWsi;
        info.hasDisplay = true;
    }
#endif

    return info;
}

} // namespace ixion