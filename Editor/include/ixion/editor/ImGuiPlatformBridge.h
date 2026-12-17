#pragma once

#include "ixion/core/Types.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/Window.h"

#include <array>

struct ImGuiIO;

namespace ixion {

class ImGuiPlatformBridge {
public:
    void ConfigureIo(ImGuiIO& io, bool enableDocking = true) noexcept;

    void BeginFrame(IWindow& window,
                    const InputState& input,
                    f32 dtSeconds,
                    u32 framebufferWidth = 0U,
                    u32 framebufferHeight = 0U) noexcept;

    bool WantCaptureMouse() const noexcept;
    bool WantCaptureKeyboard() const noexcept;
    f32  GetContentScale() const noexcept { return m_contentScale; }

private:
    static constexpr usize kKeyCount   = static_cast<usize>(KeyCode::Count);
    static constexpr usize kMouseCount = static_cast<usize>(MouseButton::Count);

    std::array<bool, kKeyCount>   m_prevKeys{};
    std::array<bool, kMouseCount> m_prevMouse{};
    bool                          m_prevModCtrl         = false;
    bool                          m_prevModShift        = false;
    bool                          m_prevModAlt          = false;
    bool                          m_wantCaptureMouse    = false;
    bool                          m_wantCaptureKeyboard = false;
    f32                           m_contentScale        = 1.0f;
};

} // namespace ixion
