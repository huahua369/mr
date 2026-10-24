#include "core/log.h"

#include <SDL3/SDL_log.h>

#include <cstdarg>
#include <cstdlib>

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

}
