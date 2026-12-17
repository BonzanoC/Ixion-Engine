#pragma once

#include "ixion/platform/Window.h"

struct SDL_Window;

namespace ixion {

class SdlWindow final : public IWindow {
public:
    explicit SdlWindow(const WindowDesc& desc) noexcept;
    ~SdlWindow() override;

    SdlWindow(const SdlWindow&) = delete;
    SdlWindow& operator=(const SdlWindow&) = delete;

    bool               IsValid() const noexcept { return m_window != nullptr; }
    bool               IsOpen() const noexcept override { return m_open; }
    void               RequestClose() noexcept override { m_open = false; }
    void               PollEvents(InputState& input) noexcept override;

    u32                GetWidth() const noexcept override { return m_width; }
    u32                GetHeight() const noexcept override { return m_height; }
    bool               IsMinimized() const noexcept override { return m_minimized; }
    bool               ConsumeResizedFlag() noexcept override;

    WsiBackend         GetBackend() const noexcept override { return m_backend; }
    NativeWindowHandle GetNativeHandle() const noexcept override { return m_nativeHandle; }

    void               SetTextInputEnabled(bool enabled) noexcept override;
    f32                GetContentScale() const noexcept override;

private:
    SDL_Window*        m_window          = nullptr;
    u32                m_width           = 0;
    u32                m_height          = 0;
    bool               m_open            = false;
    bool               m_minimized       = false;
    bool               m_resized         = false;
    bool               m_textInputActive = false;
    WsiBackend         m_backend         = WsiBackend::Unknown;
    NativeWindowHandle m_nativeHandle{};
};

} // namespace ixion