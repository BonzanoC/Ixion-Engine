#pragma once

#include "ixion/core/Types.h"

#ifndef IX_MIN_LOG_LEVEL
    #if defined(NDEBUG)
        #define IX_MIN_LOG_LEVEL 1
    #else
        #define IX_MIN_LOG_LEVEL 0
    #endif
#endif

namespace ixion {

enum class LogLevel : u8 {
    Debug = 0,
    Info  = 1,
    Warn  = 2,
    Error = 3,
    Off   = 4
};

class Log {
public:
    static void SetRuntimeLevel(LogLevel level) noexcept;
    static LogLevel GetRuntimeLevel() noexcept;
    static void Write(LogLevel level, const char* category, const char* fmt, ...) noexcept;
};

} // namespace ixion

#if IX_MIN_LOG_LEVEL <= 0
    #define IX_LOG_DEBUG(category, ...) ::ixion::Log::Write(::ixion::LogLevel::Debug, category, __VA_ARGS__)
#else
    #define IX_LOG_DEBUG(category, ...) ((void)0)
#endif

#if IX_MIN_LOG_LEVEL <= 1
    #define IX_LOG_INFO(category, ...) ::ixion::Log::Write(::ixion::LogLevel::Info, category, __VA_ARGS__)
#else
    #define IX_LOG_INFO(category, ...) ((void)0)
#endif

#if IX_MIN_LOG_LEVEL <= 2
    #define IX_LOG_WARN(category, ...) ::ixion::Log::Write(::ixion::LogLevel::Warn, category, __VA_ARGS__)
#else
    #define IX_LOG_WARN(category, ...) ((void)0)
#endif

#if IX_MIN_LOG_LEVEL <= 3
    #define IX_LOG_ERROR(category, ...) ::ixion::Log::Write(::ixion::LogLevel::Error, category, __VA_ARGS__)
#else
    #define IX_LOG_ERROR(category, ...) ((void)0)
#endif