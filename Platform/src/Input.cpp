#include "ixion/platform/Input.h"

namespace ixion {

void InputState::BeginFrame() noexcept {
    m_keysPrevious    = m_keysCurrent;
    m_mousePrevious   = m_mouseCurrent;
    m_mouseDeltaX     = 0.0f;
    m_mouseDeltaY     = 0.0f;
    m_mouseScrollX    = 0.0f;
    m_mouseScrollY    = 0.0f;
    m_textInputLength = 0;
    m_textInput[0]    = '\0';
}

void InputState::Reset() noexcept {
    m_keysCurrent.fill(false);
    m_keysPrevious.fill(false);
    m_mouseCurrent.fill(false);
    m_mousePrevious.fill(false);
    m_mouseX          = 0.0f;
    m_mouseY          = 0.0f;
    m_mouseDeltaX     = 0.0f;
    m_mouseDeltaY     = 0.0f;
    m_mouseScrollX    = 0.0f;
    m_mouseScrollY    = 0.0f;
    m_textInputLength = 0;
    m_textInput[0]    = '\0';
}

void InputState::SetKeyState(KeyCode key, bool isDown) noexcept {
    const usize idx = static_cast<usize>(key);
    if (idx < kKeyCount) {
        m_keysCurrent[idx] = isDown;
    }
}

void InputState::SetMouseButtonState(MouseButton button, bool isDown) noexcept {
    const usize idx = static_cast<usize>(button);
    if (idx < kMouseCount) {
        m_mouseCurrent[idx] = isDown;
    }
}

void InputState::SetMousePosition(f32 x, f32 y, f32 deltaX, f32 deltaY) noexcept {
    m_mouseX      = x;
    m_mouseY      = y;
    m_mouseDeltaX += deltaX;
    m_mouseDeltaY += deltaY;
}

void InputState::AddMouseScroll(f32 deltaX, f32 deltaY) noexcept {
    m_mouseScrollX += deltaX;
    m_mouseScrollY += deltaY;
}

void InputState::AppendTextInput(const char* utf8Text) noexcept {
    if (utf8Text == nullptr || utf8Text[0] == '\0') {
        return;
    }

    const char* p = utf8Text;
    while (*p != '\0') {
        const u8 lead = static_cast<u8>(*p);
        usize seqLen = 1U;
        if ((lead & 0x80U) == 0U) {
            seqLen = 1U;
        } else if ((lead & 0xE0U) == 0xC0U) {
            seqLen = 2U;
        } else if ((lead & 0xF0U) == 0xE0U) {
            seqLen = 3U;
        } else if ((lead & 0xF8U) == 0xF0U) {
            seqLen = 4U;
        }

        usize actualLen = 0U;
        while (actualLen < seqLen && p[actualLen] != '\0') {
            ++actualLen;
        }

        if (m_textInputLength + actualLen > kMaxTextInputBytes) {
            break;
        }

        for (usize i = 0; i < actualLen; ++i) {
            m_textInput[m_textInputLength++] = p[i];
        }
        p += actualLen;
    }

    m_textInput[m_textInputLength] = '\0';
}

bool InputState::IsKeyDown(KeyCode key) const noexcept {
    const usize idx = static_cast<usize>(key);
    return idx < kKeyCount && m_keysCurrent[idx];
}

bool InputState::IsKeyPressed(KeyCode key) const noexcept {
    const usize idx = static_cast<usize>(key);
    return idx < kKeyCount && m_keysCurrent[idx] && !m_keysPrevious[idx];
}

bool InputState::IsKeyReleased(KeyCode key) const noexcept {
    const usize idx = static_cast<usize>(key);
    return idx < kKeyCount && !m_keysCurrent[idx] && m_keysPrevious[idx];
}

bool InputState::IsMouseButtonDown(MouseButton button) const noexcept {
    const usize idx = static_cast<usize>(button);
    return idx < kMouseCount && m_mouseCurrent[idx];
}

bool InputState::IsMouseButtonPressed(MouseButton button) const noexcept {
    const usize idx = static_cast<usize>(button);
    return idx < kMouseCount && m_mouseCurrent[idx] && !m_mousePrevious[idx];
}

bool InputState::IsMouseButtonReleased(MouseButton button) const noexcept {
    const usize idx = static_cast<usize>(button);
    return idx < kMouseCount && !m_mouseCurrent[idx] && m_mousePrevious[idx];
}

} // namespace ixion