#pragma once

#include "ixion/core/Types.h"
#include <array>

namespace ixion {

enum class KeyCode : u16 {
    Unknown = 0,
    Escape,
    Enter,
    Space,
    LeftShift,
    LeftCtrl,
    W,
    A,
    S,
    D,
    Up,
    Down,
    Left,
    Right,
    Count
};

enum class MouseButton : u8 {
    Left = 0,
    Right,
    Middle,
    Count
};

class InputState {
public:
    void BeginFrame() noexcept;
    void Reset() noexcept;

    void SetKeyState(KeyCode key, bool isDown) noexcept;
    void SetMouseButtonState(MouseButton button, bool isDown) noexcept;
    void SetMousePosition(f32 x, f32 y, f32 deltaX, f32 deltaY) noexcept;

    bool IsKeyDown(KeyCode key) const noexcept;
    bool IsKeyPressed(KeyCode key) const noexcept;
    bool IsKeyReleased(KeyCode key) const noexcept;

    bool IsMouseButtonDown(MouseButton button) const noexcept;
    bool IsMouseButtonPressed(MouseButton button) const noexcept;
    bool IsMouseButtonReleased(MouseButton button) const noexcept;

    f32 GetMouseX() const noexcept { return m_mouseX; }
    f32 GetMouseY() const noexcept { return m_mouseY; }
    f32 GetMouseDeltaX() const noexcept { return m_mouseDeltaX; }
    f32 GetMouseDeltaY() const noexcept { return m_mouseDeltaY; }

private:
    static constexpr usize kKeyCount   = static_cast<usize>(KeyCode::Count);
    static constexpr usize kMouseCount = static_cast<usize>(MouseButton::Count);

    std::array<bool, kKeyCount>   m_keysCurrent{};
    std::array<bool, kKeyCount>   m_keysPrevious{};
    std::array<bool, kMouseCount> m_mouseCurrent{};
    std::array<bool, kMouseCount> m_mousePrevious{};

    f32 m_mouseX      = 0.0f;
    f32 m_mouseY      = 0.0f;
    f32 m_mouseDeltaX = 0.0f;
    f32 m_mouseDeltaY = 0.0f;
};

} // namespace ixion