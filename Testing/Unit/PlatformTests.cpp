#include "ixion/core/Log.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/PlatformTypes.h"
#include "ixion/platform/Process.h"
#include "ixion/platform/Window.h"

#include <cstdio>
#include <string>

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
    IX_TEST_CHECK(window->GetContentScale() == 1.0f);
    window->SetTextInputEnabled(true);
    window->SetTextInputEnabled(false);
    window->RequestClose();
    IX_TEST_CHECK(!window->IsOpen());
}

void TestEditorKeyboardScrollAndTextInput() {
    InputState input{};
    input.BeginFrame();

    // Extended keyboard keys (modifiers, navigation, digits, function keys, punctuation)
    const KeyCode sampleKeys[] = {
        KeyCode::Tab,
        KeyCode::Backspace,
        KeyCode::Delete,
        KeyCode::Home,
        KeyCode::End,
        KeyCode::PageUp,
        KeyCode::PageDown,
        KeyCode::LeftAlt,
        KeyCode::RightShift,
        KeyCode::RightCtrl,
        KeyCode::RightAlt,
        KeyCode::B,
        KeyCode::Z,
        KeyCode::Num0,
        KeyCode::Num9,
        KeyCode::F1,
        KeyCode::F12,
        KeyCode::Minus,
        KeyCode::GraveAccent
    };
    for (const KeyCode k : sampleKeys) {
        input.SetKeyState(k, true);
        IX_TEST_CHECK(input.IsKeyDown(k));
        IX_TEST_CHECK(input.IsKeyPressed(k));
    }

    // Mouse scroll accumulation and per-frame reset
    input.AddMouseScroll(1.5f, -2.0f);
    input.AddMouseScroll(-0.5f, 3.0f);
    IX_TEST_CHECK(input.GetMouseScrollX() == 1.0f);
    IX_TEST_CHECK(input.GetMouseScrollY() == 1.0f);

    // UTF-8 text input accumulation and safe null handling
    input.AppendTextInput(nullptr);
    input.AppendTextInput("");
    input.AppendTextInput("Ixion ");
    input.AppendTextInput("M6-\xC3\xB1\xE2\x82\xAC"); // "M6-ñ€" (UTF-8 2-byte + 3-byte)
    IX_TEST_CHECK(input.GetTextInput() == std::string_view("Ixion M6-\xC3\xB1\xE2\x82\xAC"));

    // BeginFrame resets scroll and text input while preserving held keys
    input.BeginFrame();
    IX_TEST_CHECK(input.GetMouseScrollX() == 0.0f);
    IX_TEST_CHECK(input.GetMouseScrollY() == 0.0f);
    IX_TEST_CHECK(input.GetTextInput().empty());
    IX_TEST_CHECK(input.IsKeyDown(KeyCode::F12));
    IX_TEST_CHECK(!input.IsKeyPressed(KeyCode::F12));

    // Truncation safety at kMaxTextInputBytes (128) without splitting multibyte UTF-8
    std::string fill127(InputState::kMaxTextInputBytes - 1U, 'A');
    input.AppendTextInput(fill127.c_str());
    IX_TEST_CHECK(input.GetTextInput().size() == InputState::kMaxTextInputBytes - 1U);
    // 2-byte UTF-8 sequence must not be split when only 1 byte remains
    input.AppendTextInput("\xC3\xB1");
    IX_TEST_CHECK(input.GetTextInput().size() == InputState::kMaxTextInputBytes - 1U);
    // 1-byte ASCII fits cleanly at byte 128
    input.AppendTextInput("Z");
    IX_TEST_CHECK(input.GetTextInput().size() == InputState::kMaxTextInputBytes);
    IX_TEST_CHECK(input.GetTextInput().back() == 'Z');
    // Further appends are ignored cleanly
    input.AppendTextInput("overflow");
    IX_TEST_CHECK(input.GetTextInput().size() == InputState::kMaxTextInputBytes);

    // Reset clears everything including scroll and text input
    input.AddMouseScroll(2.0f, 4.0f);
    input.Reset();
    IX_TEST_CHECK(input.GetMouseScrollX() == 0.0f);
    IX_TEST_CHECK(input.GetMouseScrollY() == 0.0f);
    IX_TEST_CHECK(input.GetTextInput().empty());
    IX_TEST_CHECK(!input.IsKeyDown(KeyCode::F12));
}

void TestPlatformProcessBasics() {
    PlatformProcess proc{};
    IX_TEST_CHECK(!proc.IsRunning());

    i32 exitCode = 123;
    IX_TEST_CHECK(!proc.PollExitCode(exitCode));
    IX_TEST_CHECK(exitCode == 123);

    const std::string dummyArg = "--version";
    const std::string args[]   = {dummyArg};
    IX_TEST_CHECK(!proc.Launch("", args));
    IX_TEST_CHECK(!proc.Launch("C:/Ixion_NonExistent_Binary_Dir/missing_runtime_9999.exe", args));
    IX_TEST_CHECK(!proc.IsRunning());
    IX_TEST_CHECK(proc.Terminate());

    // M6-5: Synchronous RunProcessAndWait rejection + executable path discovery
    i32 runExit = 42;
    IX_TEST_CHECK(!RunProcessAndWait("C:/Ixion_NonExistent_Binary_Dir/missing_tool_9999.exe", args, runExit, {}, 1000U));
    IX_TEST_CHECK(!RunProcessAndWait("", args, runExit, {}, 1000U));

    const std::filesystem::path exePath = GetCurrentExecutablePath();
    const std::filesystem::path exeDir  = GetCurrentExecutableDirectory();
    std::error_code ec{};
    IX_TEST_CHECK(!exePath.empty());
    IX_TEST_CHECK(std::filesystem::is_regular_file(exePath, ec));
    IX_TEST_CHECK(!exeDir.empty());
    IX_TEST_CHECK(std::filesystem::is_directory(exeDir, ec));
    IX_TEST_CHECK(exeDir == exePath.parent_path());
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Platform WSI/HAL & Input test suite...");

    TestPlatformDetection();
    TestInputTransitions();
    TestHeadlessWindow();
    TestEditorKeyboardScrollAndTextInput();
    TestPlatformProcessBasics();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL PLATFORM TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "PLATFORM TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}