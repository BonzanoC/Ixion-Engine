#include "ixion/platform/Window.h"
#include "NullWindow.h"

#if !defined(IXION_HEADLESS_ONLY)
    #include "SdlWindow.h"
#endif

namespace ixion {

std::unique_ptr<IWindow> CreatePlatformWindow(const WindowDesc& desc) noexcept {
#if defined(IXION_HEADLESS_ONLY)
    return std::make_unique<NullWindow>(desc);
#else
    if (desc.headless) {
        return std::make_unique<NullWindow>(desc);
    }

    auto window = std::make_unique<SdlWindow>(desc);
    if (!window->IsValid()) {
        return nullptr;
    }
    return window;
#endif
}

} // namespace ixion