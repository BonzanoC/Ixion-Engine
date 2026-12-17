#include "ixion/editor/ImGuiPlatformBridge.h"

#include <imgui.h>

#include <cstring>
#include <string_view>

namespace ixion {
namespace {

ImGuiKey TranslateKeyCode(KeyCode key) noexcept {
    switch (key) {
        case KeyCode::Escape:       return ImGuiKey_Escape;
        case KeyCode::Enter:        return ImGuiKey_Enter;
        case KeyCode::Space:        return ImGuiKey_Space;
        case KeyCode::LeftShift:    return ImGuiKey_LeftShift;
        case KeyCode::LeftCtrl:     return ImGuiKey_LeftCtrl;
        case KeyCode::LeftAlt:      return ImGuiKey_LeftAlt;
        case KeyCode::RightShift:   return ImGuiKey_RightShift;
        case KeyCode::RightCtrl:    return ImGuiKey_RightCtrl;
        case KeyCode::RightAlt:     return ImGuiKey_RightAlt;
        case KeyCode::Tab:          return ImGuiKey_Tab;
        case KeyCode::Backspace:    return ImGuiKey_Backspace;
        case KeyCode::Delete:       return ImGuiKey_Delete;
        case KeyCode::Home:         return ImGuiKey_Home;
        case KeyCode::End:          return ImGuiKey_End;
        case KeyCode::PageUp:       return ImGuiKey_PageUp;
        case KeyCode::PageDown:     return ImGuiKey_PageDown;
        case KeyCode::Up:           return ImGuiKey_UpArrow;
        case KeyCode::Down:         return ImGuiKey_DownArrow;
        case KeyCode::Left:         return ImGuiKey_LeftArrow;
        case KeyCode::Right:        return ImGuiKey_RightArrow;

        case KeyCode::A:            return ImGuiKey_A;
        case KeyCode::B:            return ImGuiKey_B;
        case KeyCode::C:            return ImGuiKey_C;
        case KeyCode::D:            return ImGuiKey_D;
        case KeyCode::E:            return ImGuiKey_E;
        case KeyCode::F:            return ImGuiKey_F;
        case KeyCode::G:            return ImGuiKey_G;
        case KeyCode::H:            return ImGuiKey_H;
        case KeyCode::I:            return ImGuiKey_I;
        case KeyCode::J:            return ImGuiKey_J;
        case KeyCode::K:            return ImGuiKey_K;
        case KeyCode::L:            return ImGuiKey_L;
        case KeyCode::M:            return ImGuiKey_M;
        case KeyCode::N:            return ImGuiKey_N;
        case KeyCode::O:            return ImGuiKey_O;
        case KeyCode::P:            return ImGuiKey_P;
        case KeyCode::Q:            return ImGuiKey_Q;
        case KeyCode::R:            return ImGuiKey_R;
        case KeyCode::S:            return ImGuiKey_S;
        case KeyCode::T:            return ImGuiKey_T;
        case KeyCode::U:            return ImGuiKey_U;
        case KeyCode::V:            return ImGuiKey_V;
        case KeyCode::W:            return ImGuiKey_W;
        case KeyCode::X:            return ImGuiKey_X;
        case KeyCode::Y:            return ImGuiKey_Y;
        case KeyCode::Z:            return ImGuiKey_Z;

        case KeyCode::Num0:         return ImGuiKey_0;
        case KeyCode::Num1:         return ImGuiKey_1;
        case KeyCode::Num2:         return ImGuiKey_2;
        case KeyCode::Num3:         return ImGuiKey_3;
        case KeyCode::Num4:         return ImGuiKey_4;
        case KeyCode::Num5:         return ImGuiKey_5;
        case KeyCode::Num6:         return ImGuiKey_6;
        case KeyCode::Num7:         return ImGuiKey_7;
        case KeyCode::Num8:         return ImGuiKey_8;
        case KeyCode::Num9:         return ImGuiKey_9;

        case KeyCode::F1:           return ImGuiKey_F1;
        case KeyCode::F2:           return ImGuiKey_F2;
        case KeyCode::F3:           return ImGuiKey_F3;
        case KeyCode::F4:           return ImGuiKey_F4;
        case KeyCode::F5:           return ImGuiKey_F5;
        case KeyCode::F6:           return ImGuiKey_F6;
        case KeyCode::F7:           return ImGuiKey_F7;
        case KeyCode::F8:           return ImGuiKey_F8;
        case KeyCode::F9:           return ImGuiKey_F9;
        case KeyCode::F10:          return ImGuiKey_F10;
        case KeyCode::F11:          return ImGuiKey_F11;
        case KeyCode::F12:          return ImGuiKey_F12;

        case KeyCode::Minus:        return ImGuiKey_Minus;
        case KeyCode::Equal:        return ImGuiKey_Equal;
        case KeyCode::Comma:        return ImGuiKey_Comma;
        case KeyCode::Period:       return ImGuiKey_Period;
        case KeyCode::Slash:        return ImGuiKey_Slash;
        case KeyCode::Backslash:    return ImGuiKey_Backslash;
        case KeyCode::Semicolon:    return ImGuiKey_Semicolon;
        case KeyCode::Apostrophe:   return ImGuiKey_Apostrophe;
        case KeyCode::LeftBracket:  return ImGuiKey_LeftBracket;
        case KeyCode::RightBracket: return ImGuiKey_RightBracket;
        case KeyCode::GraveAccent:  return ImGuiKey_GraveAccent;

        case KeyCode::Unknown:
        case KeyCode::Count:
        default:
            return ImGuiKey_None;
    }
}

} // namespace

void ImGuiPlatformBridge::ConfigureIo(ImGuiIO& io, bool enableDocking) noexcept {
    io.BackendPlatformName = "ixion_platform";
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (enableDocking) {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_DockingEnable;
    }
}

void ImGuiPlatformBridge::BeginFrame(IWindow& window,
                                     const InputState& input,
                                     f32 dtSeconds,
                                     u32 framebufferWidth,
                                     u32 framebufferHeight) noexcept {
    if (ImGui::GetCurrentContext() == nullptr) {
        return;
    }

    ImGuiIO& io = ImGui::GetIO();

    const u32 winW = window.GetWidth();
    const u32 winH = window.GetHeight();
    io.DisplaySize = ImVec2(static_cast<f32>(winW), static_cast<f32>(winH));

    const f32 contentScale = window.GetContentScale();
    m_contentScale = (contentScale > 0.0f) ? contentScale : 1.0f;

    if (framebufferWidth > 0U && framebufferHeight > 0U && winW > 0U && winH > 0U) {
        io.DisplayFramebufferScale = ImVec2(
            static_cast<f32>(framebufferWidth) / static_cast<f32>(winW),
            static_cast<f32>(framebufferHeight) / static_cast<f32>(winH));
    } else {
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    }

    io.DeltaTime = (dtSeconds > 0.0f) ? dtSeconds : (1.0f / 60.0f);

    // Mouse position, buttons, and wheel
    io.AddMousePosEvent(input.GetMouseX(), input.GetMouseY());

    for (usize i = 0; i < kMouseCount; ++i) {
        const auto btn = static_cast<MouseButton>(i);
        const bool isDown = input.IsMouseButtonDown(btn);
        if (isDown != m_prevMouse[i]) {
            io.AddMouseButtonEvent(static_cast<int>(i), isDown);
            m_prevMouse[i] = isDown;
        }
    }

    const f32 scrollX = input.GetMouseScrollX();
    const f32 scrollY = input.GetMouseScrollY();
    if (scrollX != 0.0f || scrollY != 0.0f) {
        io.AddMouseWheelEvent(scrollX, scrollY);
    }

    // Keyboard modifiers
    const bool modCtrl  = input.IsKeyDown(KeyCode::LeftCtrl) || input.IsKeyDown(KeyCode::RightCtrl);
    const bool modShift = input.IsKeyDown(KeyCode::LeftShift) || input.IsKeyDown(KeyCode::RightShift);
    const bool modAlt   = input.IsKeyDown(KeyCode::LeftAlt) || input.IsKeyDown(KeyCode::RightAlt);

    if (modCtrl != m_prevModCtrl) {
        io.AddKeyEvent(ImGuiMod_Ctrl, modCtrl);
        m_prevModCtrl = modCtrl;
    }
    if (modShift != m_prevModShift) {
        io.AddKeyEvent(ImGuiMod_Shift, modShift);
        m_prevModShift = modShift;
    }
    if (modAlt != m_prevModAlt) {
        io.AddKeyEvent(ImGuiMod_Alt, modAlt);
        m_prevModAlt = modAlt;
    }

    // Full KeyCode -> ImGuiKey mapping
    for (usize i = 1; i < kKeyCount; ++i) {
        const auto key = static_cast<KeyCode>(i);
        const bool isDown = input.IsKeyDown(key);
        if (isDown != m_prevKeys[i]) {
            const ImGuiKey imguiKey = TranslateKeyCode(key);
            if (imguiKey != ImGuiKey_None) {
                io.AddKeyEvent(imguiKey, isDown);
            }
            m_prevKeys[i] = isDown;
        }
    }

    // UTF-8 text input
    const std::string_view text = input.GetTextInput();
    if (!text.empty()) {
        std::array<char, InputState::kMaxTextInputBytes + 1U> utf8Buf{};
        const usize copyLen = (text.size() <= InputState::kMaxTextInputBytes)
                                  ? text.size()
                                  : InputState::kMaxTextInputBytes;
        std::memcpy(utf8Buf.data(), text.data(), copyLen);
        utf8Buf[copyLen] = '\0';
        io.AddInputCharactersUTF8(utf8Buf.data());
    }

    // Sync platform text input mode with Dear ImGui focus
    window.SetTextInputEnabled(io.WantTextInput);

    m_wantCaptureMouse    = io.WantCaptureMouse;
    m_wantCaptureKeyboard = io.WantCaptureKeyboard;
}

bool ImGuiPlatformBridge::WantCaptureMouse() const noexcept {
    if (ImGui::GetCurrentContext() != nullptr) {
        return ImGui::GetIO().WantCaptureMouse;
    }
    return m_wantCaptureMouse;
}

bool ImGuiPlatformBridge::WantCaptureKeyboard() const noexcept {
    if (ImGui::GetCurrentContext() != nullptr) {
        return ImGui::GetIO().WantCaptureKeyboard;
    }
    return m_wantCaptureKeyboard;
}

} // namespace ixion
