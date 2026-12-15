#pragma once

#include "ixion/core/Log.h"
#include <cstdlib>

namespace ixion::detail {

[[noreturn]] inline void HandleAssertFailure(
    const char* expr,
    const char* file,
    int line,
    const char* msg) noexcept
{
    Log::Write(LogLevel::Error, "Assert", "Assertion failed: (%s) at %s:%d - %s", expr, file, line, msg);
    std::abort();
}

} // namespace ixion::detail

#if !defined(NDEBUG)
    #define IX_ASSERT(expr, msg) \
        do { \
            if (!(expr)) { \
                ::ixion::detail::HandleAssertFailure(#expr, __FILE__, __LINE__, msg); \
            } \
        } while (false)
#else
    #define IX_ASSERT(expr, msg) ((void)0)
#endif

#define IX_VERIFY(expr, msg) \
    do { \
        if (!(expr)) { \
            ::ixion::detail::HandleAssertFailure(#expr, __FILE__, __LINE__, msg); \
        } \
    } while (false)