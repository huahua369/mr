#pragma once

#include <cstddef>
#include <string>

namespace mr {

void logInfo(const char* format, ...);
void logWarn(const char* format, ...);
void logError(const char* format, ...);
[[noreturn]] void fatal(const char* format, ...);

// Routes the debug CRT's assert/error reports to stderr. Without this an
// abort() pops a modal "Debug Error!" box that a headless gate run cannot
// dismiss, so the process never exits.
void disableInteractiveFaultDialogs();

// Logs the assertion and aborts. Scripts depend on the exit code, so this
// never opens an interactive breakpoint.
[[noreturn]] void assertionFailed(
    const char* expression,
    const char* file,
    int line,
    const char* format = nullptr,
    ...);

// M4-07: optional file sink. The sink is chained in front of whatever output
// function SDL already has, so stderr keeps its exact shape and the file gets
// timestamps, levels and a session banner. Nothing is installed until
// openLogFile() succeeds, which keeps the default run byte-identical.
bool openLogFile(const char* path, int argc, char** argv, std::string& error);
void closeLogFile(int exitCode);
bool logFileEnabled();
void flushLog();

// File-sink line shape, kept out of SDL so it can be unit tested. A negative
// categoryTag prints "[clock][LEVEL] message"; a non-negative one appends
// "[c<tag>]" for the categories SDL itself logs under.
enum class LogLevel { Trace, Verbose, Debug, Info, Warn, Error, Critical };
LogLevel logLevelFromPriority(int priority) noexcept;
const char* logLevelName(LogLevel level) noexcept;
bool formatLogFileLine(
    char* buffer,
    std::size_t capacity,
    const char* clock,
    LogLevel level,
    int categoryTag,
    const char* message) noexcept;

// Fixed-capacity ring of the most recent formatted lines. The snapshot copies
// into caller storage so a crash handler can read it without allocating.
constexpr std::size_t kRecentLogCapacity = 64;
constexpr std::size_t kRecentLogLineSize = 256;
bool snapshotRecentLog(char* buffer, std::size_t capacity, std::size_t* written);

// Appends raw bytes to the log file, for a block that must not go through the
// formatter (the incident block). Tries the lock and gives up instead of
// waiting, because the handler may be running where the writer died.
void appendLogFile(const char* data, std::size_t size);

// Registered by the program that wants crash context. Test binaries leave it
// unset, so assertionFailed keeps the exact stderr shape the M0 gate pinned.
using IncidentHook = void (*)(const char* reason, const char* detail);
void setIncidentHook(IncidentHook hook) noexcept;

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
