#pragma once

#include "ixion/core/Types.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/PlatformTypes.h"
#include <memory>

namespace ixion {

struct WindowDesc {
    const char* title     = "Ixion Engine";
    u32         width     = 1280;
    u32         height    = 720;
    bool        resizable = true;
    bool        headless  = false;
};

class IWindow {
public:
    virtual ~IWindow() = default;

    virtual bool               IsOpen() const noexcept = 0;
    virtual void               RequestClose() noexcept = 0;
    virtual void               PollEvents(InputState& input) noexcept = 0;

    virtual u32                GetWidth() const noexcept = 0;
    virtual u32                GetHeight() const noexcept = 0;
    virtual bool               IsMinimized() const noexcept = 0;
    virtual bool               ConsumeResizedFlag() noexcept = 0;

    virtual WsiBackend         GetBackend() const noexcept = 0;
    virtual NativeWindowHandle GetNativeHandle() const noexcept = 0;

    virtual void               SetTextInputEnabled(bool enabled) noexcept { (void)enabled; }
    virtual f32                GetContentScale() const noexcept { return 1.0f; }
};

std::unique_ptr<IWindow> CreatePlatformWindow(const WindowDesc& desc) noexcept;

} // namespace ixion