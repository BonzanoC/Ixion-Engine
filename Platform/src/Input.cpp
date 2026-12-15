#include "ixion/platform/Input.h"

namespace ixion {

void InputState::BeginFrame() noexcept {
    m_keysPrevious  = m_keysCurrent;
    m_mousePrevious = m_mouseCurrent;
    m_mouseDeltaX   = 0.0f;
    m_mouseDeltaY   = 0.0f;
}

void InputState::Reset() noexcept {
    m_keysCurrent.fill(false);
    m_keysPrevious.fill(false);
    m_mouseCurrent.fill(false);
    m_mousePrevious.fill(false);
    m_mouseX      = 0.0f;
    m_mouseY      = 0.0f;
    m_mouseDeltaX = 0.0f;
    m_mouseDeltaY = 0.0f;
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