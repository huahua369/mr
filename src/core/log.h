#pragma once

namespace mr {

void logInfo(const char* format, ...);
void logWarn(const char* format, ...);
void logError(const char* format, ...);
[[noreturn]] void fatal(const char* format, ...);

// Logs the assertion and aborts. Scripts depend on the exit code, so this
// never opens an interactive breakpoint.
[[noreturn]] void assertionFailed(
    const char* expression,
    const char* file,
    int line,
    const char* format = nullptr,
    ...);

}

// Debug: evaluate the condition, report and abort on failure.
// Release: MR_ASSERT/MR_ASSERT_MSG compile out entirely; MR_VERIFY still
// evaluates and terminates through fatal().
#ifndef NDEBUG
#define MR_ASSERT(condition) \
    do { \
        if (!(condition)) { \
            ::mr::assertionFailed(#condition, __FILE__, __LINE__); \
        } \
    } while (false)
#define MR_ASSERT_MSG(condition, ...) \
    do { \
        if (!(condition)) { \
            ::mr::assertionFailed(#condition, __FILE__, __LINE__, __VA_ARGS__); \
        } \
    } while (false)
#define MR_VERIFY(condition) MR_ASSERT(condition)
#else
#define MR_ASSERT(condition) ((void)0)
#define MR_ASSERT_MSG(condition, ...) ((void)0)
#define MR_VERIFY(condition) \
    do { \
        if (!(condition)) { \
            ::mr::fatal("Verification failed: %s at %s:%d", #condition, __FILE__, __LINE__); \
        } \
    } while (false)
#endif
