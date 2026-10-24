#pragma once

namespace mr {

void logInfo(const char* format, ...);
void logWarn(const char* format, ...);
void logError(const char* format, ...);
[[noreturn]] void fatal(const char* format, ...);

}
