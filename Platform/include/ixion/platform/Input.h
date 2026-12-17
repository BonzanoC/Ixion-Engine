#pragma once

#include "ixion/core/Types.h"
#include <array>
#include <string_view>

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

    // Editor navigation, editing, and modifiers
    Tab,
    Backspace,
    Delete,
    Home,
    End,
    PageUp,
    PageDown,
    LeftAlt,
    RightShift,
    RightCtrl,
    RightAlt,

    // Remaining letters
    B,
    C,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    T,
    U,
    V,
    X,
    Y,
    Z,

    // Digits
    Num0,
    Num1,
    Num2,
    Num3,
    Num4,
    Num5,
    Num6,
    Num7,
    Num8,
    Num9,

    // Function keys
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,

    // Basic punctuation
    Minus,
    Equal,
    Comma,
    Period,
    Slash,
    Backslash,
    Semicolon,
    Apostrophe,
    LeftBracket,
    RightBracket,
    GraveAccent,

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
    static constexpr usize kMaxTextInputBytes = 128;

    void BeginFrame() noexcept;
    void Reset() noexcept;

    void SetKeyState(KeyCode key, bool isDown) noexcept;
    void SetMouseButtonState(MouseButton button, bool isDown) noexcept;
    void SetMousePosition(f32 x, f32 y, f32 deltaX, f32 deltaY) noexcept;
    void AddMouseScroll(f32 deltaX, f32 deltaY) noexcept;
    void AppendTextInput(const char* utf8Text) noexcept;

    bool IsKeyDown(KeyCode key) const noexcept;
    bool IsKeyPressed(KeyCode key) const noexcept;
    bool IsKeyReleased(KeyCode key) const noexcept;

    bool IsMouseButtonDown(MouseButton button) const noexcept;
    bool IsMouseButtonPressed(MouseButton button) const noexcept;
    bool IsMouseButtonReleased(MouseButton button) const noexcept;

    f32              GetMouseX() const noexcept { return m_mouseX; }
    f32              GetMouseY() const noexcept { return m_mouseY; }
    f32              GetMouseDeltaX() const noexcept { return m_mouseDeltaX; }
    f32              GetMouseDeltaY() const noexcept { return m_mouseDeltaY; }
    f32              GetMouseScrollX() const noexcept { return m_mouseScrollX; }
    f32              GetMouseScrollY() const noexcept { return m_mouseScrollY; }
    std::string_view GetTextInput() const noexcept { return std::string_view(m_textInput.data(), m_textInputLength); }

private:
    static constexpr usize kKeyCount   = static_cast<usize>(KeyCode::Count);
    static constexpr usize kMouseCount = static_cast<usize>(MouseButton::Count);

    std::array<bool, kKeyCount>   m_keysCurrent{};
    std::array<bool, kKeyCount>   m_keysPrevious{};
    std::array<bool, kMouseCount> m_mouseCurrent{};
    std::array<bool, kMouseCount> m_mousePrevious{};

    f32 m_mouseX       = 0.0f;
    f32 m_mouseY       = 0.0f;
    f32 m_mouseDeltaX  = 0.0f;
    f32 m_mouseDeltaY  = 0.0f;
    f32 m_mouseScrollX = 0.0f;
    f32 m_mouseScrollY = 0.0f;

    std::array<char, kMaxTextInputBytes + 1U> m_textInput{};
    usize                                     m_textInputLength = 0;
};

} // namespace ixion