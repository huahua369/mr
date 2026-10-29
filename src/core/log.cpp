#include "core/log.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_log.h>

#include <array>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>

#if defined(_MSC_VER) && !defined(NDEBUG)
#include <crtdbg.h>
#endif

namespace mr {

LogLevel logLevelFromPriority(int priority) noexcept
{
    switch (priority) {
    case SDL_LOG_PRIORITY_TRACE: return LogLevel::Trace;
    case SDL_LOG_PRIORITY_VERBOSE: return LogLevel::Verbose;
    case SDL_LOG_PRIORITY_DEBUG: return LogLevel::Debug;
    case SDL_LOG_PRIORITY_INFO: return LogLevel::Info;
    case SDL_LOG_PRIORITY_WARN: return LogLevel::Warn;
    case SDL_LOG_PRIORITY_ERROR: return LogLevel::Error;
    case SDL_LOG_PRIORITY_CRITICAL: return LogLevel::Critical;
    default: return LogLevel::Info;
    }
}

const char* logLevelName(LogLevel level) noexcept
{
    switch (level) {
    case LogLevel::Trace: return "TRACE";
    case LogLevel::Verbose: return "VERBOSE";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Error: return "ERROR";
    case LogLevel::Critical: return "CRITICAL";
    }
    return "INFO";
}

bool formatLogFileLine(
    char* buffer,
    std::size_t capacity,
    const char* clock,
    LogLevel level,
    int categoryTag,
    const char* message) noexcept
{
    if (!buffer || capacity == 0) {
        return false;
    }
    buffer[0] = '\0';
    const int size = categoryTag < 0
        ? std::snprintf(
              buffer,
              capacity,
              "[%s][%s] %s",
              clock,
              logLevelName(level),
              message)
        : std::snprintf(
              buffer,
              capacity,
              "[%s][%s][c%d] %s",
              clock,
              logLevelName(level),
              categoryTag,
              message);
    return size > 0 && static_cast<std::size_t>(size) < capacity;
}

namespace {

void logMessage(SDL_LogPriority priority, const char* format, std::va_list args)
{
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, priority, format, args);
}

// Wall clock with milliseconds. Only the file sink calls this, so a run
// without --log-file never pays for it.
void formatClock(char* buffer, std::size_t capacity)
{
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();
    const std::time_t seconds = static_cast<std::time_t>(ms / 1000);
    std::tm parts{};
#if defined(_MSC_VER)
    localtime_s(&parts, &seconds);
#else
    localtime_r(&seconds, &parts);
#endif
    (void)std::snprintf(
        buffer,
        capacity,
        "%04d-%02d-%02d %02d:%02d:%02d.%03d",
        parts.tm_year + 1900,
        parts.tm_mon + 1,
        parts.tm_mday,
        parts.tm_hour,
        parts.tm_min,
        parts.tm_sec,
        static_cast<int>(ms % 1000));
}

std::mutex gLogMutex;
SDL_LogOutputFunction gPreviousOutput = nullptr;
void* gPreviousUserdata = nullptr;
SDL_IOStream* gLogFile = nullptr;
IncidentHook gIncidentHook = nullptr;

// Fixed ring of formatted lines, sized so the crash path can read it without
// allocating. Only filled while the file sink is installed.
std::array<std::array<char, kRecentLogLineSize>, kRecentLogCapacity> gRecent{};
std::size_t gRecentFilled = 0;
std::size_t gRecentNext = 0;

void writeRawLocked(const char* data, std::size_t size)
{
    if (gLogFile && size) {
        SDL_WriteIO(gLogFile, data, size);
    }
}

void flushLocked()
{
    if (gLogFile) {
        SDL_FlushIO(gLogFile);
    }
}

void rememberLineLocked(const char* line, std::size_t size)
{
    auto& slot = gRecent[gRecentNext];
    const int copy = size + 1 < static_cast<std::size_t>(kRecentLogLineSize)
        ? static_cast<int>(size)
        : static_cast<int>(kRecentLogLineSize - 1);
    (void)std::snprintf(slot.data(), slot.size(), "%.*s", copy, line);
    gRecentNext = (gRecentNext + 1) % kRecentLogCapacity;
    if (gRecentFilled < kRecentLogCapacity) {
        ++gRecentFilled;
    }
}

void logOutput(void* userdata, int category, SDL_LogPriority priority, const char* message)
{
    (void)userdata;
    char clock[80];
    formatClock(clock, sizeof(clock));
    char line[kRecentLogLineSize] = {};
    const bool application = category == SDL_LOG_CATEGORY_APPLICATION;
    (void)formatLogFileLine(
        line,
        sizeof(line),
        clock,
        logLevelFromPriority(priority),
        application ? -1 : category,
        message);
    // A line that did not fit is still the clamped prefix snprintf wrote.
    const std::size_t length = std::strlen(line);
    if (length == 0) {
        return;
    }

    {
        const std::lock_guard<std::mutex> lock(gLogMutex);
        rememberLineLocked(line, length);
        writeRawLocked(line, length);
        writeRawLocked("\n", 1);
        if (priority >= SDL_LOG_PRIORITY_ERROR) {
            flushLocked();
        }
    }

    // Chain first: stderr keeps exactly the shape it had before the sink.
    if (gPreviousOutput) {
        gPreviousOutput(gPreviousUserdata, category, priority, message);
    }
}

void writeBannerLocked(const char* format, const char* argument)
{
    char line[kRecentLogLineSize];
    const int size = std::snprintf(line, sizeof(line), format, argument);
    if (size > 0) {
        writeRawLocked(line, static_cast<std::size_t>(size) < sizeof(line) - 1
            ? static_cast<std::size_t>(size)
            : sizeof(line) - 1);
    }
}

}

void logInfo(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    logMessage(SDL_LOG_PRIORITY_INFO, format, args);
    va_end(args);
}

void logWarn(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    logMessage(SDL_LOG_PRIORITY_WARN, format, args);
    va_end(args);
}

void logError(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    logMessage(SDL_LOG_PRIORITY_ERROR, format, args);
    va_end(args);
}

void fatal(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    logMessage(SDL_LOG_PRIORITY_CRITICAL, format, args);
    va_end(args);
    flushLog();
    std::exit(EXIT_FAILURE);
}

void disableInteractiveFaultDialogs()
{
#if defined(_MSC_VER) && !defined(NDEBUG)
    // The debug CRT routes abort() through a "Debug Error!" message box, which
    // a headless gate run cannot dismiss, so the process never exits. Send the
    // report to stderr instead; the error line above already carries the text.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
}

void assertionFailed(
    const char* expression,
    const char* file,
    int line,
    const char* format,
    ...)
{
    char message[512] = {};
    if (format) {
        std::va_list args;
        va_start(args, format);
        std::vsnprintf(message, sizeof(message), format, args);
        va_end(args);
        logError("Assertion failed: %s at %s:%d | %s", expression, file, line, message);
    } else {
        logError("Assertion failed: %s at %s:%d", expression, file, line);
    }
    std::fflush(stdout);
    flushLog();
    if (gIncidentHook) {
        char detail[768];
        if (message[0]) {
            std::snprintf(
                detail,
                sizeof(detail),
                "assert: %s at %s:%d | %s",
                expression,
                file,
                line,
                message);
        } else {
            std::snprintf(detail, sizeof(detail), "assert: %s at %s:%d", expression, file, line);
        }
        // Installed only by the main program, so the test binaries keep the
        // exact two-line shape the M0 gate pinned for this path.
        gIncidentHook("assert", detail);
    }
    disableInteractiveFaultDialogs();
    std::abort();
}

bool openLogFile(const char* path, int argc, char** argv, std::string& error)
{
    if (gLogFile) {
        error = "The log file is already open.";
        return false;
    }
    SDL_IOStream* stream = SDL_IOFromFile(path, "ab");
    if (!stream) {
        error = std::string("Could not open the log file '") + path + "': " + SDL_GetError();
        return false;
    }

    SDL_GetLogOutputFunction(&gPreviousOutput, &gPreviousUserdata);
    {
        const std::lock_guard<std::mutex> lock(gLogMutex);
        gLogFile = stream;
        gRecentFilled = 0;
        gRecentNext = 0;
        char clock[80];
        formatClock(clock, sizeof(clock));
        writeBannerLocked("=== mr session begin | %s ===\n", clock);
        for (int i = 0; i < argc; ++i) {
            writeBannerLocked("[argv] %s\n", argv[i] ? argv[i] : "");
        }
        writeBannerLocked("[log file] %s\n", path);
        flushLocked();
    }
    SDL_SetLogOutputFunction(logOutput, nullptr);
    return true;
}

void closeLogFile(int exitCode)
{
    if (!gLogFile) {
        return;
    }
    SDL_SetLogOutputFunction(gPreviousOutput, gPreviousUserdata);
    {
        const std::lock_guard<std::mutex> lock(gLogMutex);
        char line[kRecentLogLineSize];
        const int size = std::snprintf(
            line,
            sizeof(line),
            "=== mr session end exit=%d ===\n",
            exitCode);
        if (size > 0) {
            writeRawLocked(line, static_cast<std::size_t>(size));
        }
        flushLocked();
        SDL_IOStream* stream = gLogFile;
        gLogFile = nullptr;
        gPreviousOutput = nullptr;
        gPreviousUserdata = nullptr;
        SDL_CloseIO(stream);
    }
}

bool logFileEnabled()
{
    return gLogFile != nullptr;
}

void flushLog()
{
    const std::lock_guard<std::mutex> lock(gLogMutex);
    flushLocked();
}

void appendLogFile(const char* data, std::size_t size)
{
    if (!data || size == 0) {
        return;
    }
    std::unique_lock<std::mutex> lock(gLogMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        return;
    }
    writeRawLocked(data, size);
    flushLocked();
}

void setIncidentHook(IncidentHook hook) noexcept
{
    gIncidentHook = hook;
}

bool snapshotRecentLog(char* buffer, std::size_t capacity, std::size_t* written)
{
    if (written) {
        *written = 0;
    }
    if (!buffer || capacity < 2) {
        return false;
    }
    buffer[0] = '\0';
    // Called from crash handlers, which may be running on a thread that died
    // while holding the log lock: try it, never wait for it.
    std::unique_lock<std::mutex> lock(gLogMutex, std::try_to_lock);
    if (!lock.owns_lock() || !gLogFile) {
        return false;
    }
    std::size_t used = 0;
    for (std::size_t i = 0; i < gRecentFilled; ++i) {
        const std::size_t remaining = capacity - used;
        if (remaining < 4) {
            break;
        }
        const std::size_t index =
            (gRecentNext + kRecentLogCapacity - gRecentFilled + i) % kRecentLogCapacity;
        const int size = std::snprintf(
            buffer + used,
            remaining,
            "%s\n",
            gRecent[index].data());
        if (size <= 0) {
            break;
        }
        used += static_cast<std::size_t>(size) < remaining
            ? static_cast<std::size_t>(size)
            : remaining - 1;
        if (used + 1 >= capacity) {
            break;
        }
    }
    if (written) {
        *written = used;
    }
    return used > 0;
}

}
