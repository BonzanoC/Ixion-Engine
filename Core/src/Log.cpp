#include "ixion/core/Log.h"

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace ixion {
namespace {

std::atomic<u8> g_runtimeLevel{static_cast<u8>(LogLevel::Debug)};
std::mutex g_logMutex;
const auto g_startTime = std::chrono::steady_clock::now();

const char* LevelToTag(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Off:   return "OFF  ";
    }
    return "?????";
}

} // namespace

void Log::SetRuntimeLevel(LogLevel level) noexcept {
    g_runtimeLevel.store(static_cast<u8>(level), std::memory_order_relaxed);
}

LogLevel Log::GetRuntimeLevel() noexcept {
    return static_cast<LogLevel>(g_runtimeLevel.load(std::memory_order_relaxed));
}

void Log::Write(LogLevel level, const char* category, const char* fmt, ...) noexcept {
    if (static_cast<u8>(level) < g_runtimeLevel.load(std::memory_order_relaxed) || level == LogLevel::Off) {
        return;
    }

    char messageBuffer[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(messageBuffer, sizeof(messageBuffer), fmt, args);
    va_end(args);

    const auto now = std::chrono::steady_clock::now();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_startTime).count();

    FILE* stream = (level >= LogLevel::Warn) ? stderr : stdout;

    std::lock_guard<std::mutex> lock(g_logMutex);
    std::fprintf(stream, "[%08lld ms] [%s] [%s] %s\n",
                 static_cast<long long>(elapsedMs),
                 LevelToTag(level),
                 category ? category : "Core",
                 messageBuffer);
    std::fflush(stream);
}

} // namespace ixion