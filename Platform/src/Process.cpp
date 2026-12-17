#include "ixion/platform/Process.h"

#include <chrono>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <csignal>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

namespace ixion {

namespace {

#if defined(_WIN32)
std::string QuoteWindowsArg(const std::string& arg) {
    if (arg.empty()) {
        return "\"\"";
    }
    const bool needsQuotes = arg.find_first_of(" \t\n\v\"") != std::string::npos;
    if (!needsQuotes) {
        return arg;
    }

    std::string out;
    out.push_back('"');
    usize backslashes = 0;
    for (const char ch : arg) {
        if (ch == '\\') {
            ++backslashes;
        } else if (ch == '"') {
            out.append(backslashes * 2U + 1U, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                out.append(backslashes, '\\');
                backslashes = 0;
            }
            out.push_back(ch);
        }
    }
    if (backslashes > 0) {
        out.append(backslashes * 2U, '\\');
    }
    out.push_back('"');
    return out;
}

BOOL CALLBACK PostCloseToProcessWindows(HWND hwnd, LPARAM lParam) {
    DWORD windowPid = 0;
    ::GetWindowThreadProcessId(hwnd, &windowPid);
    if (windowPid == static_cast<DWORD>(lParam)) {
        ::PostMessageA(hwnd, WM_CLOSE, 0, 0);
    }
    return TRUE;
}
#endif

} // namespace

PlatformProcess::~PlatformProcess() noexcept {
    (void)Terminate();
    CloseNativeHandles();
}

PlatformProcess::PlatformProcess(PlatformProcess&& other) noexcept
    : m_processHandle(std::exchange(other.m_processHandle, nullptr))
    , m_pid(std::exchange(other.m_pid, -1))
    , m_running(std::exchange(other.m_running, false))
    , m_hasExitCode(std::exchange(other.m_hasExitCode, false))
    , m_exitCode(std::exchange(other.m_exitCode, 0)) {}

PlatformProcess& PlatformProcess::operator=(PlatformProcess&& other) noexcept {
    if (this != &other) {
        (void)Terminate();
        CloseNativeHandles();
        m_processHandle = std::exchange(other.m_processHandle, nullptr);
        m_pid           = std::exchange(other.m_pid, -1);
        m_running       = std::exchange(other.m_running, false);
        m_hasExitCode   = std::exchange(other.m_hasExitCode, false);
        m_exitCode      = std::exchange(other.m_exitCode, 0);
    }
    return *this;
}

void PlatformProcess::CloseNativeHandles() noexcept {
#if defined(_WIN32)
    if (m_processHandle != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(m_processHandle));
        m_processHandle = nullptr;
    }
#endif
    m_pid = -1;
}

bool PlatformProcess::Launch(const std::filesystem::path& executablePath,
                             std::span<const std::string> args,
                             const std::filesystem::path& workingDir) noexcept {
    try {
        if (IsRunning()) {
            return false;
        }
        CloseNativeHandles();
        m_running     = false;
        m_hasExitCode = false;
        m_exitCode    = 0;

        if (executablePath.empty()) {
            return false;
        }

        std::error_code ec;
        if (!std::filesystem::exists(executablePath, ec) || std::filesystem::is_directory(executablePath, ec)) {
            return false;
        }

        const std::string exeStr = executablePath.string();

#if defined(_WIN32)
        std::string cmdLine = QuoteWindowsArg(exeStr);
        for (const std::string& arg : args) {
            cmdLine.push_back(' ');
            cmdLine += QuoteWindowsArg(arg);
        }

        std::vector<char> mutableCmdLine(cmdLine.begin(), cmdLine.end());
        mutableCmdLine.push_back('\0');

        std::string workDirStr;
        const char* workDirPtr = nullptr;
        if (!workingDir.empty()) {
            workDirStr = workingDir.string();
            workDirPtr = workDirStr.c_str();
        }

        STARTUPINFOA        si{};
        PROCESS_INFORMATION pi{};
        si.cb = sizeof(si);

        const BOOL ok = ::CreateProcessA(
            exeStr.c_str(),
            mutableCmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            0,
            nullptr,
            workDirPtr,
            &si,
            &pi);

        if (!ok) {
            return false;
        }

        if (pi.hThread != nullptr) {
            ::CloseHandle(pi.hThread);
        }

        m_processHandle = static_cast<void*>(pi.hProcess);
        m_pid           = static_cast<i64>(pi.dwProcessId);
        m_running       = true;
        return true;
#else
        std::string workDirStr;
        if (!workingDir.empty()) {
            workDirStr = workingDir.string();
        }

        std::vector<std::string> storage;
        storage.reserve(args.size() + 1U);
        storage.push_back(exeStr);
        for (const std::string& arg : args) {
            storage.push_back(arg);
        }

        std::vector<char*> argv;
        argv.reserve(storage.size() + 1U);
        for (std::string& s : storage) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);

        const pid_t pid = ::fork();
        if (pid < 0) {
            return false;
        }

        if (pid == 0) {
            if (!workDirStr.empty()) {
                if (::chdir(workDirStr.c_str()) != 0) {
                    ::_exit(126);
                }
            }
            ::execv(exeStr.c_str(), argv.data());
            ::_exit(127);
        }

        m_pid     = static_cast<i64>(pid);
        m_running = true;
        return true;
#endif
    } catch (...) {
        return false;
    }
}

bool PlatformProcess::IsRunning() const noexcept {
    if (!m_running) {
        return false;
    }

#if defined(_WIN32)
    if (m_processHandle == nullptr) {
        m_running = false;
        return false;
    }
    const DWORD waitRes = ::WaitForSingleObject(static_cast<HANDLE>(m_processHandle), 0);
    if (waitRes == WAIT_TIMEOUT) {
        return true;
    }
    DWORD code = 0;
    if (::GetExitCodeProcess(static_cast<HANDLE>(m_processHandle), &code)) {
        m_exitCode    = static_cast<i32>(code);
        m_hasExitCode = true;
    }
    m_running = false;
    return false;
#else
    if (m_pid <= 0) {
        m_running = false;
        return false;
    }
    int status = 0;
    const pid_t res = ::waitpid(static_cast<pid_t>(m_pid), &status, WNOHANG);
    if (res == 0) {
        return true;
    }
    if (res == static_cast<pid_t>(m_pid)) {
        if (WIFEXITED(status)) {
            m_exitCode = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            m_exitCode = 128 + WTERMSIG(status);
        }
        m_hasExitCode = true;
    }
    m_running = false;
    return false;
#endif
}

bool PlatformProcess::PollExitCode(i32& outExitCode) noexcept {
    if (IsRunning()) {
        return false;
    }
    if (!m_hasExitCode) {
        return false;
    }
    outExitCode = m_exitCode;
    return true;
}

bool PlatformProcess::WaitForExit(i32& outExitCode, u32 timeoutMs) noexcept {
    if (!m_running) {
        if (m_hasExitCode) {
            outExitCode = m_exitCode;
            return true;
        }
        return false;
    }

#if defined(_WIN32)
    if (m_processHandle == nullptr) {
        m_running = false;
        return false;
    }
    const DWORD waitDuration = (timeoutMs == 0U) ? INFINITE : static_cast<DWORD>(timeoutMs);
    const DWORD waitRes      = ::WaitForSingleObject(static_cast<HANDLE>(m_processHandle), waitDuration);
    if (waitRes != WAIT_OBJECT_0) {
        return false;
    }
    DWORD code = 0;
    if (::GetExitCodeProcess(static_cast<HANDLE>(m_processHandle), &code)) {
        m_exitCode    = static_cast<i32>(code);
        m_hasExitCode = true;
    }
    m_running = false;
    CloseNativeHandles();
    outExitCode = m_exitCode;
    return m_hasExitCode;
#else
    if (m_pid <= 0) {
        m_running = false;
        return false;
    }
    if (timeoutMs == 0U) {
        int status = 0;
        const pid_t res = ::waitpid(static_cast<pid_t>(m_pid), &status, 0);
        if (res != static_cast<pid_t>(m_pid)) {
            return false;
        }
        if (WIFEXITED(status)) {
            m_exitCode = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            m_exitCode = 128 + WTERMSIG(status);
        }
        m_hasExitCode = true;
        m_running     = false;
        m_pid         = -1;
        outExitCode   = m_exitCode;
        return true;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (IsRunning()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!m_hasExitCode) {
        return false;
    }
    outExitCode = m_exitCode;
    return true;
#endif
}

bool PlatformProcess::Terminate() noexcept {
#if defined(_WIN32)
    if (m_processHandle == nullptr) {
        m_running = false;
        return true;
    }

    if (IsRunning()) {
        // Attempt graceful window close first so Vulkan child cleans up without leaks.
        if (m_pid > 0) {
            ::EnumWindows(PostCloseToProcessWindows, static_cast<LPARAM>(m_pid));
        }

        const DWORD gracefulWait = ::WaitForSingleObject(static_cast<HANDLE>(m_processHandle), 1500);
        if (gracefulWait == WAIT_TIMEOUT) {
            (void)::TerminateProcess(static_cast<HANDLE>(m_processHandle), 1);
            (void)::WaitForSingleObject(static_cast<HANDLE>(m_processHandle), 1000);
        }

        DWORD code = 0;
        if (::GetExitCodeProcess(static_cast<HANDLE>(m_processHandle), &code)) {
            m_exitCode    = static_cast<i32>(code);
            m_hasExitCode = true;
        }
    }

    m_running = false;
    CloseNativeHandles();
    return true;
#else
    if (m_pid <= 0) {
        m_running = false;
        return true;
    }

    if (IsRunning()) {
        (void)::kill(static_cast<pid_t>(m_pid), SIGTERM);
        for (i32 i = 0; i < 30; ++i) {
            if (!IsRunning()) {
                break;
            }
            ::usleep(50000);
        }
        if (IsRunning()) {
            (void)::kill(static_cast<pid_t>(m_pid), SIGKILL);
            int status = 0;
            (void)::waitpid(static_cast<pid_t>(m_pid), &status, 0);
            if (WIFEXITED(status)) {
                m_exitCode    = WEXITSTATUS(status);
                m_hasExitCode = true;
            }
        }
    }

    m_running = false;
    m_pid     = -1;
    return true;
#endif
}

bool RunProcessAndWait(const std::filesystem::path& executablePath,
                       std::span<const std::string> args,
                       i32& outExitCode,
                       const std::filesystem::path& workingDir,
                       u32 timeoutMs) noexcept {
    try {
        outExitCode = -1;
        if (executablePath.empty()) {
            return false;
        }

        const bool hasDir = executablePath.has_parent_path();
        if (hasDir) {
            std::error_code ec{};
            if (!std::filesystem::exists(executablePath, ec) || std::filesystem::is_directory(executablePath, ec)) {
                return false;
            }
        }

        const std::string exeStr = executablePath.string();

#if defined(_WIN32)
        std::string cmdLine = QuoteWindowsArg(exeStr);
        for (const std::string& arg : args) {
            cmdLine.push_back(' ');
            cmdLine += QuoteWindowsArg(arg);
        }

        std::vector<char> mutableCmdLine(cmdLine.begin(), cmdLine.end());
        mutableCmdLine.push_back('\0');

        std::string workDirStr;
        const char* workDirPtr = nullptr;
        if (!workingDir.empty()) {
            workDirStr = workingDir.string();
            workDirPtr = workDirStr.c_str();
        }

        STARTUPINFOA        si{};
        PROCESS_INFORMATION pi{};
        si.cb = sizeof(si);

        // When executablePath has no directory, pass lpApplicationName=nullptr so Windows searches PATH (e.g. "docker").
        const char* appName = hasDir ? exeStr.c_str() : nullptr;
        const BOOL ok = ::CreateProcessA(
            appName,
            mutableCmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            workDirPtr,
            &si,
            &pi);

        if (!ok) {
            return false;
        }

        if (pi.hThread != nullptr) {
            ::CloseHandle(pi.hThread);
        }

        const DWORD waitDuration = (timeoutMs == 0U) ? INFINITE : static_cast<DWORD>(timeoutMs);
        const DWORD waitRes      = ::WaitForSingleObject(pi.hProcess, waitDuration);
        if (waitRes != WAIT_OBJECT_0) {
            (void)::TerminateProcess(pi.hProcess, 1);
            (void)::WaitForSingleObject(pi.hProcess, 1000);
            ::CloseHandle(pi.hProcess);
            return false;
        }

        DWORD code = 0;
        const BOOL gotCode = ::GetExitCodeProcess(pi.hProcess, &code);
        ::CloseHandle(pi.hProcess);
        if (!gotCode) {
            return false;
        }
        outExitCode = static_cast<i32>(code);
        return true;
#else
        std::string workDirStr;
        if (!workingDir.empty()) {
            workDirStr = workingDir.string();
        }

        std::vector<std::string> storage;
        storage.reserve(args.size() + 1U);
        storage.push_back(exeStr);
        for (const std::string& arg : args) {
            storage.push_back(arg);
        }

        std::vector<char*> argv;
        argv.reserve(storage.size() + 1U);
        for (std::string& s : storage) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);

        const pid_t pid = ::fork();
        if (pid < 0) {
            return false;
        }
        if (pid == 0) {
            if (!workDirStr.empty()) {
                if (::chdir(workDirStr.c_str()) != 0) {
                    ::_exit(126);
                }
            }
            ::execvp(exeStr.c_str(), argv.data());
            ::_exit(127);
        }

        int status = 0;
        if (timeoutMs == 0U) {
            if (::waitpid(pid, &status, 0) != pid) {
                return false;
            }
        } else {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
            while (true) {
                const pid_t res = ::waitpid(pid, &status, WNOHANG);
                if (res == pid) {
                    break;
                }
                if (res < 0) {
                    return false;
                }
                if (std::chrono::steady_clock::now() >= deadline) {
                    (void)::kill(pid, SIGKILL);
                    (void)::waitpid(pid, &status, 0);
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        if (WIFEXITED(status)) {
            outExitCode = WEXITSTATUS(status);
            // execvp exits with 127 when executable is not found in PATH
            return outExitCode != 127;
        }
        if (WIFSIGNALED(status)) {
            outExitCode = 128 + WTERMSIG(status);
            return true;
        }
        return false;
#endif
    } catch (...) {
        return false;
    }
}

std::filesystem::path GetCurrentExecutablePath() noexcept {
    try {
#if defined(_WIN32)
        std::vector<wchar_t> buffer(512U, L'\0');
        while (true) {
            const DWORD copied = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (copied == 0U) {
                return {};
            }
            if (copied < buffer.size() - 1U) {
                return std::filesystem::path(std::wstring(buffer.data(), copied));
            }
            if (buffer.size() >= 32768U) {
                return {};
            }
            buffer.resize(buffer.size() * 2U, L'\0');
        }
#else
        std::vector<char> buffer(1024U, '\0');
        while (true) {
            const ssize_t len = ::readlink("/proc/self/exe", buffer.data(), buffer.size() - 1U);
            if (len < 0) {
                return {};
            }
            if (static_cast<usize>(len) < buffer.size() - 1U) {
                return std::filesystem::path(std::string(buffer.data(), static_cast<usize>(len)));
            }
            if (buffer.size() >= 32768U) {
                return {};
            }
            buffer.resize(buffer.size() * 2U, '\0');
        }
#endif
    } catch (...) {
        return {};
    }
}

std::filesystem::path GetCurrentExecutableDirectory() noexcept {
    try {
        const std::filesystem::path exePath = GetCurrentExecutablePath();
        return exePath.empty() ? std::filesystem::path{} : exePath.parent_path();
    } catch (...) {
        return {};
    }
}

} // namespace ixion
