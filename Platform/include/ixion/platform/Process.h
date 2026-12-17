#pragma once

#include "ixion/core/Types.h"

#include <filesystem>
#include <span>
#include <string>

namespace ixion {

class PlatformProcess {
public:
    PlatformProcess() = default;
    ~PlatformProcess() noexcept;

    PlatformProcess(const PlatformProcess&)            = delete;
    PlatformProcess& operator=(const PlatformProcess&) = delete;

    PlatformProcess(PlatformProcess&& other) noexcept;
    PlatformProcess& operator=(PlatformProcess&& other) noexcept;

    bool Launch(const std::filesystem::path& executablePath,
                std::span<const std::string> args = {},
                const std::filesystem::path& workingDir = {}) noexcept;

    bool IsRunning() const noexcept;
    bool PollExitCode(i32& outExitCode) noexcept;
    bool WaitForExit(i32& outExitCode, u32 timeoutMs = 0U) noexcept;
    bool Terminate() noexcept;

private:
    void CloseNativeHandles() noexcept;

    void*        m_processHandle = nullptr;
    i64          m_pid           = -1;
    mutable bool m_running       = false;
    mutable bool m_hasExitCode   = false;
    mutable i32  m_exitCode      = 0;
};

// Synchronously runs an executable (supports PATH lookup when executablePath has no directory)
// and waits for completion (or up to timeoutMs if > 0).
bool RunProcessAndWait(const std::filesystem::path& executablePath,
                       std::span<const std::string> args,
                       i32& outExitCode,
                       const std::filesystem::path& workingDir = {},
                       u32 timeoutMs = 0U) noexcept;

std::filesystem::path GetCurrentExecutablePath() noexcept;
std::filesystem::path GetCurrentExecutableDirectory() noexcept;

} // namespace ixion
