#include "ixion/core/Log.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/PlatformTypes.h"
#include "ixion/platform/Window.h"

#include <cstring>

using namespace ixion;

int main(int argc, char** argv) {
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless") == 0) {
            headless = true;
        }
    }

    const PlatformInfo info = DetectPlatformInfo(headless);
    IX_LOG_INFO("Sandbox", "OS=%s | Detected WSI=%s | Active WSI=%s",
                ToString(info.os), ToString(info.detectedWsi), ToString(info.activeWsi));

    WindowDesc desc{};
    desc.title     = "Ixion Engine - Platform Sandbox (ESC to exit)";
    desc.width     = 960;
    desc.height    = 540;
    desc.resizable = true;
    desc.headless  = headless;

    auto window = CreatePlatformWindow(desc);
    if (!window) {
        IX_LOG_ERROR("Sandbox", "Failed to create platform window.");
        return 1;
    }

    const NativeWindowHandle native = window->GetNativeHandle();
    IX_LOG_INFO("Sandbox", "Window ready: backend=%s, nativeHandle=%s",
                ToString(window->GetBackend()),
                native.IsValid() ? "VALID" : "INVALID");

    InputState input{};
    u64 frameCount = 0;

    while (window->IsOpen()) {
        window->PollEvents(input);
        ++frameCount;

        if (window->ConsumeResizedFlag()) {
            IX_LOG_INFO("Sandbox", "Window resized to %ux%u", window->GetWidth(), window->GetHeight());
        }

        if (input.IsKeyPressed(KeyCode::Space)) {
            IX_LOG_INFO("Sandbox", "SPACE pressed (mouse: %.1f, %.1f)", input.GetMouseX(), input.GetMouseY());
        }
        if (input.IsMouseButtonPressed(MouseButton::Left)) {
            IX_LOG_INFO("Sandbox", "Left Mouse clicked at (%.1f, %.1f)", input.GetMouseX(), input.GetMouseY());
        }
        if (input.IsKeyPressed(KeyCode::Escape)) {
            IX_LOG_INFO("Sandbox", "ESC pressed — closing cleanly.");
            window->RequestClose();
        }

        if (headless && frameCount >= 5) {
            IX_LOG_INFO("Sandbox", "Headless smoke run completed (%llu frames).",
                        static_cast<unsigned long long>(frameCount));
            window->RequestClose();
        }
    }

    return 0;
}