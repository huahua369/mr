#include "core/log.h"

#include <SDL3/SDL_log.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#if defined(_MSC_VER) && !defined(NDEBUG)
#include <crtdbg.h>
#endif

namespace mr {
namespace {

void logMessage(SDL_LogPriority priority, const char* format, std::va_list args)
{
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, priority, format, args);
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
    std::exit(EXIT_FAILURE);
}

void assertionFailed(
    const char* expression,
    const char* file,
    int line,
    const char* format,
    ...)
{
    if (format) {
        char message[512];
        std::va_list args;
        va_start(args, format);
        std::vsnprintf(message, sizeof(message), format, args);
        va_end(args);
        logError("Assertion failed: %s at %s:%d | %s", expression, file, line, message);
    } else {
        logError("Assertion failed: %s at %s:%d", expression, file, line);
    }
    std::fflush(stdout);
#if defined(_MSC_VER) && !defined(NDEBUG)
    // The debug CRT routes abort() through a "Debug Error!" message box, which
    // a headless gate run cannot dismiss, so the process never exits. Send the
    // report to stderr instead; the error line above already carries the text.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
    std::abort();
}

}
