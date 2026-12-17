#include "SdlWindow.h"
#include "ixion/core/Log.h"

#if defined(_MSC_VER)
    #pragma warning(push, 0)
#endif
#include <SDL3/SDL.h>
#if defined(_MSC_VER)
    #pragma warning(pop)
#endif

#include <cstring>

namespace ixion {
namespace {

u32 g_sdlVideoRefCount = 0;

KeyCode TranslateScancode(SDL_Scancode scancode) noexcept {
    switch (scancode) {
        case SDL_SCANCODE_ESCAPE:       return KeyCode::Escape;
        case SDL_SCANCODE_RETURN:       return KeyCode::Enter;
        case SDL_SCANCODE_KP_ENTER:     return KeyCode::Enter;
        case SDL_SCANCODE_SPACE:        return KeyCode::Space;
        case SDL_SCANCODE_LSHIFT:       return KeyCode::LeftShift;
        case SDL_SCANCODE_LCTRL:        return KeyCode::LeftCtrl;
        case SDL_SCANCODE_LALT:         return KeyCode::LeftAlt;
        case SDL_SCANCODE_RSHIFT:       return KeyCode::RightShift;
        case SDL_SCANCODE_RCTRL:        return KeyCode::RightCtrl;
        case SDL_SCANCODE_RALT:         return KeyCode::RightAlt;
        case SDL_SCANCODE_TAB:          return KeyCode::Tab;
        case SDL_SCANCODE_BACKSPACE:    return KeyCode::Backspace;
        case SDL_SCANCODE_DELETE:       return KeyCode::Delete;
        case SDL_SCANCODE_HOME:         return KeyCode::Home;
        case SDL_SCANCODE_END:          return KeyCode::End;
        case SDL_SCANCODE_PAGEUP:       return KeyCode::PageUp;
        case SDL_SCANCODE_PAGEDOWN:     return KeyCode::PageDown;
        case SDL_SCANCODE_UP:           return KeyCode::Up;
        case SDL_SCANCODE_DOWN:         return KeyCode::Down;
        case SDL_SCANCODE_LEFT:         return KeyCode::Left;
        case SDL_SCANCODE_RIGHT:        return KeyCode::Right;

        case SDL_SCANCODE_A:            return KeyCode::A;
        case SDL_SCANCODE_B:            return KeyCode::B;
        case SDL_SCANCODE_C:            return KeyCode::C;
        case SDL_SCANCODE_D:            return KeyCode::D;
        case SDL_SCANCODE_E:            return KeyCode::E;
        case SDL_SCANCODE_F:            return KeyCode::F;
        case SDL_SCANCODE_G:            return KeyCode::G;
        case SDL_SCANCODE_H:            return KeyCode::H;
        case SDL_SCANCODE_I:            return KeyCode::I;
        case SDL_SCANCODE_J:            return KeyCode::J;
        case SDL_SCANCODE_K:            return KeyCode::K;
        case SDL_SCANCODE_L:            return KeyCode::L;
        case SDL_SCANCODE_M:            return KeyCode::M;
        case SDL_SCANCODE_N:            return KeyCode::N;
        case SDL_SCANCODE_O:            return KeyCode::O;
        case SDL_SCANCODE_P:            return KeyCode::P;
        case SDL_SCANCODE_Q:            return KeyCode::Q;
        case SDL_SCANCODE_R:            return KeyCode::R;
        case SDL_SCANCODE_S:            return KeyCode::S;
        case SDL_SCANCODE_T:            return KeyCode::T;
        case SDL_SCANCODE_U:            return KeyCode::U;
        case SDL_SCANCODE_V:            return KeyCode::V;
        case SDL_SCANCODE_W:            return KeyCode::W;
        case SDL_SCANCODE_X:            return KeyCode::X;
        case SDL_SCANCODE_Y:            return KeyCode::Y;
        case SDL_SCANCODE_Z:            return KeyCode::Z;

        case SDL_SCANCODE_0:            return KeyCode::Num0;
        case SDL_SCANCODE_1:            return KeyCode::Num1;
        case SDL_SCANCODE_2:            return KeyCode::Num2;
        case SDL_SCANCODE_3:            return KeyCode::Num3;
        case SDL_SCANCODE_4:            return KeyCode::Num4;
        case SDL_SCANCODE_5:            return KeyCode::Num5;
        case SDL_SCANCODE_6:            return KeyCode::Num6;
        case SDL_SCANCODE_7:            return KeyCode::Num7;
        case SDL_SCANCODE_8:            return KeyCode::Num8;
        case SDL_SCANCODE_9:            return KeyCode::Num9;

        case SDL_SCANCODE_F1:           return KeyCode::F1;
        case SDL_SCANCODE_F2:           return KeyCode::F2;
        case SDL_SCANCODE_F3:           return KeyCode::F3;
        case SDL_SCANCODE_F4:           return KeyCode::F4;
        case SDL_SCANCODE_F5:           return KeyCode::F5;
        case SDL_SCANCODE_F6:           return KeyCode::F6;
        case SDL_SCANCODE_F7:           return KeyCode::F7;
        case SDL_SCANCODE_F8:           return KeyCode::F8;
        case SDL_SCANCODE_F9:           return KeyCode::F9;
        case SDL_SCANCODE_F10:          return KeyCode::F10;
        case SDL_SCANCODE_F11:          return KeyCode::F11;
        case SDL_SCANCODE_F12:          return KeyCode::F12;

        case SDL_SCANCODE_MINUS:        return KeyCode::Minus;
        case SDL_SCANCODE_EQUALS:       return KeyCode::Equal;
        case SDL_SCANCODE_COMMA:        return KeyCode::Comma;
        case SDL_SCANCODE_PERIOD:       return KeyCode::Period;
        case SDL_SCANCODE_SLASH:        return KeyCode::Slash;
        case SDL_SCANCODE_BACKSLASH:    return KeyCode::Backslash;
        case SDL_SCANCODE_SEMICOLON:    return KeyCode::Semicolon;
        case SDL_SCANCODE_APOSTROPHE:   return KeyCode::Apostrophe;
        case SDL_SCANCODE_LEFTBRACKET:  return KeyCode::LeftBracket;
        case SDL_SCANCODE_RIGHTBRACKET: return KeyCode::RightBracket;
        case SDL_SCANCODE_GRAVE:        return KeyCode::GraveAccent;

        default:                        return KeyCode::Unknown;
    }
}

MouseButton TranslateMouseButton(Uint8 button) noexcept {
    switch (button) {
        case SDL_BUTTON_LEFT:   return MouseButton::Left;
        case SDL_BUTTON_RIGHT:  return MouseButton::Right;
        case SDL_BUTTON_MIDDLE: return MouseButton::Middle;
        default:                return MouseButton::Count;
    }
}

WsiBackend MapVideoDriver(const char* driver) noexcept {
    if (driver == nullptr) {
        return WsiBackend::Unknown;
    }
    if (std::strcmp(driver, "windows") == 0) {
        return WsiBackend::Win32;
    }
    if (std::strcmp(driver, "wayland") == 0) {
        return WsiBackend::Wayland;
    }
    if (std::strcmp(driver, "x11") == 0) {
        return WsiBackend::X11;
    }
    if (std::strcmp(driver, "kmsdrm") == 0) {
        return WsiBackend::Drm;
    }
    if (std::strcmp(driver, "android") == 0) {
        return WsiBackend::Android;
    }
    return WsiBackend::Unknown;
}

NativeWindowHandle ExtractNativeHandle(SDL_Window* window, WsiBackend backend) noexcept {
    NativeWindowHandle handle{};
    handle.backend = backend;

    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    if (props == 0) {
        return handle;
    }

#if defined(_WIN32)
    handle.primaryHandle   = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    handle.secondaryHandle = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
#elif defined(__linux__) && !defined(__ANDROID__)
    if (backend == WsiBackend::Wayland) {
        handle.primaryHandle   = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        handle.secondaryHandle = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    } else if (backend == WsiBackend::X11) {
        handle.primaryHandle = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        handle.numericHandle = static_cast<u64>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    }
#endif

    return handle;
}

} // namespace

SdlWindow::SdlWindow(const WindowDesc& desc) noexcept
    : m_width(desc.width)
    , m_height(desc.height)
{
    if (g_sdlVideoRefCount == 0) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            IX_LOG_ERROR("Platform", "SDL_Init(SDL_INIT_VIDEO) failed: %s", SDL_GetError());
            return;
        }
    }
    ++g_sdlVideoRefCount;

    SDL_WindowFlags flags = SDL_WINDOW_VULKAN;
    if (desc.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }

    const char* title = (desc.title != nullptr) ? desc.title : "Ixion Engine";
    m_window = SDL_CreateWindow(title, static_cast<int>(desc.width), static_cast<int>(desc.height), flags);
    if (m_window == nullptr) {
        IX_LOG_ERROR("Platform", "SDL_CreateWindow failed: %s", SDL_GetError());
        --g_sdlVideoRefCount;
        if (g_sdlVideoRefCount == 0) {
            SDL_Quit();
        }
        return;
    }

    int actualW = 0;
    int actualH = 0;
    if (SDL_GetWindowSize(m_window, &actualW, &actualH)) {
        m_width  = static_cast<u32>(actualW);
        m_height = static_cast<u32>(actualH);
    }

    const char* driver = SDL_GetCurrentVideoDriver();
    m_backend          = MapVideoDriver(driver);
    m_nativeHandle     = ExtractNativeHandle(m_window, m_backend);
    m_open             = true;

    IX_LOG_INFO("Platform", "SDL3 Window created (%ux%u, driver='%s', WSI=%s, nativeHandle=%s)",
                m_width,
                m_height,
                driver ? driver : "none",
                ToString(m_backend),
                m_nativeHandle.IsValid() ? "valid" : "invalid");
}

SdlWindow::~SdlWindow() {
    if (m_window != nullptr) {
        if (m_textInputActive) {
            SDL_StopTextInput(m_window);
            m_textInputActive = false;
        }
        SDL_DestroyWindow(m_window);
        m_window = nullptr;

        if (g_sdlVideoRefCount > 0) {
            --g_sdlVideoRefCount;
            if (g_sdlVideoRefCount == 0) {
                SDL_Quit();
            }
        }
    }
}

void SdlWindow::PollEvents(InputState& input) noexcept {
    input.BeginFrame();

    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                m_open = false;
                break;

            case SDL_EVENT_WINDOW_RESIZED:
                if (event.window.data1 > 0 && event.window.data2 > 0) {
                    m_width   = static_cast<u32>(event.window.data1);
                    m_height  = static_cast<u32>(event.window.data2);
                    m_resized = true;
                }
                break;

            case SDL_EVENT_WINDOW_MINIMIZED:
                m_minimized = true;
                break;

            case SDL_EVENT_WINDOW_RESTORED:
                m_minimized = false;
                break;

            case SDL_EVENT_KEY_DOWN:
                if (!event.key.repeat) {
                    input.SetKeyState(TranslateScancode(event.key.scancode), true);
                }
                break;

            case SDL_EVENT_KEY_UP:
                input.SetKeyState(TranslateScancode(event.key.scancode), false);
                break;

            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                input.SetMouseButtonState(TranslateMouseButton(event.button.button), true);
                break;

            case SDL_EVENT_MOUSE_BUTTON_UP:
                input.SetMouseButtonState(TranslateMouseButton(event.button.button), false);
                break;

            case SDL_EVENT_MOUSE_MOTION:
                input.SetMousePosition(event.motion.x, event.motion.y, event.motion.xrel, event.motion.yrel);
                break;

            case SDL_EVENT_MOUSE_WHEEL:
                input.AddMouseScroll(event.wheel.x, event.wheel.y);
                break;

            case SDL_EVENT_TEXT_INPUT:
                input.AppendTextInput(event.text.text);
                break;

            default:
                break;
        }
    }
}

bool SdlWindow::ConsumeResizedFlag() noexcept {
    const bool flag = m_resized;
    m_resized = false;
    return flag;
}

void SdlWindow::SetTextInputEnabled(bool enabled) noexcept {
    if (m_window == nullptr || enabled == m_textInputActive) {
        return;
    }
    if (enabled) {
        if (SDL_StartTextInput(m_window)) {
            m_textInputActive = true;
        }
    } else {
        if (SDL_StopTextInput(m_window)) {
            m_textInputActive = false;
        }
    }
}

f32 SdlWindow::GetContentScale() const noexcept {
    if (m_window == nullptr) {
        return 1.0f;
    }
    const f32 scale = SDL_GetWindowDisplayScale(m_window);
    return (scale > 0.0f) ? scale : 1.0f;
}

} // namespace ixion