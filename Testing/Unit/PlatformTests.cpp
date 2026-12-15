#include "ixion/core/Log.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/PlatformTypes.h"
#include "ixion/platform/Window.h"

#include <cstdio>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

void TestPlatformDetection() {
    const PlatformInfo headlessInfo = DetectPlatformInfo(true);
    IX_TEST_CHECK(headlessInfo.os != PlatformOS::Unknown);
    IX_TEST_CHECK(headlessInfo.activeWsi == WsiBackend::Headless);
    IX_TEST_CHECK(!headlessInfo.hasDisplay);

#if defined(_WIN32)
    IX_TEST_CHECK(headlessInfo.os == PlatformOS::Windows);
    IX_TEST_CHECK(headlessInfo.detectedWsi == WsiBackend::Win32);
#elif defined(__linux__) && !defined(__ANDROID__)
    IX_TEST_CHECK(headlessInfo.os == PlatformOS::Linux);
#endif
}

void TestInputTransitions() {
    InputState input{};

    // Frame 1: Press W
    input.BeginFrame();
    input.SetKeyState(KeyCode::W, true);
    input.SetMouseButtonState(MouseButton::Left, true);
    input.SetMousePosition(100.0f, 50.0f, 12.0f, -4.0f);

    IX_TEST_CHECK(input.IsKeyDown(KeyCode::W));
    IX_TEST_CHECK(input.IsKeyPressed(KeyCode::W));
    IX_TEST_CHECK(!input.IsKeyReleased(KeyCode::W));
    IX_TEST_CHECK(input.IsMouseButtonPressed(MouseButton::Left));
    IX_TEST_CHECK(input.GetMouseDeltaX() == 12.0f);

    // Frame 2: Hold W -> no longer Pressed, mouse delta resets
    input.BeginFrame();
    IX_TEST_CHECK(input.IsKeyDown(KeyCode::W));
    IX_TEST_CHECK(!input.IsKeyPressed(KeyCode::W));
    IX_TEST_CHECK(!input.IsKeyReleased(KeyCode::W));
    IX_TEST_CHECK(input.GetMouseDeltaX() == 0.0f);

    // Frame 3: Release W
    input.BeginFrame();
    input.SetKeyState(KeyCode::W, false);
    IX_TEST_CHECK(!input.IsKeyDown(KeyCode::W));
    IX_TEST_CHECK(!input.IsKeyPressed(KeyCode::W));
    IX_TEST_CHECK(input.IsKeyReleased(KeyCode::W));
}

void TestHeadlessWindow() {
    WindowDesc desc{};
    desc.title    = "Ixion Headless Test";
    desc.width    = 800;
    desc.height   = 600;
    desc.headless = true;

    auto window = CreatePlatformWindow(desc);
    IX_TEST_CHECK(window != nullptr);
    IX_TEST_CHECK(window->IsOpen());
    IX_TEST_CHECK(window->GetWidth() == 800);
    IX_TEST_CHECK(window->GetHeight() == 600);
    IX_TEST_CHECK(window->GetBackend() == WsiBackend::Headless);
    IX_TEST_CHECK(window->GetNativeHandle().IsValid());

    InputState input{};
    window->PollEvents(input);
    window->RequestClose();
    IX_TEST_CHECK(!window->IsOpen());
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Platform WSI/HAL & Input test suite...");

    TestPlatformDetection();
    TestInputTransitions();
    TestHeadlessWindow();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL PLATFORM TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "PLATFORM TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}