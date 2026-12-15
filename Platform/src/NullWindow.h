#pragma once

#include "ixion/platform/Window.h"

namespace ixion {

class NullWindow final : public IWindow {
public:
    explicit NullWindow(const WindowDesc& desc) noexcept;

    bool               IsOpen() const noexcept override { return m_open; }
    void               RequestClose() noexcept override { m_open = false; }
    void               PollEvents(InputState& input) noexcept override;

    u32                GetWidth() const noexcept override { return m_width; }
    u32                GetHeight() const noexcept override { return m_height; }
    bool               IsMinimized() const noexcept override { return false; }
    bool               ConsumeResizedFlag() noexcept override;

    WsiBackend         GetBackend() const noexcept override { return WsiBackend::Headless; }
    NativeWindowHandle GetNativeHandle() const noexcept override;

private:
    u32  m_width   = 0;
    u32  m_height  = 0;
    bool m_open    = true;
    bool m_resized = false;
};

} // namespace ixion