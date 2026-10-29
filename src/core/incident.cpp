#include "core/incident.h"

#include "core/failure.h"
#include "core/log.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace mr {
namespace {

constexpr int kMaxStackFrames = 24;
constexpr std::size_t kBuildCapacity = 256;
constexpr std::size_t kArgvCapacity = 1024;
constexpr std::size_t kGpuCapacity = 512;
constexpr std::size_t kLedgerCapacity = 512;
constexpr std::size_t kFailureCapacity = 1024;
constexpr std::size_t kExceptionCapacity = 160;
constexpr std::size_t kStackCapacity = 24 * 96;
constexpr std::size_t kLastLogCapacity =
    kRecentLogCapacity * (kRecentLogLineSize + 1) + 1;
constexpr std::size_t kBlockCapacity = 32768;

// File scope on purpose: a handler may be running on an exhausted stack, and
// none of these may allocate.
char gBuild[kBuildCapacity] = {};
char gArgv[kArgvCapacity] = {};
char gGpu[kGpuCapacity] = {};
char gBlock[kBlockCapacity] = {};
bool gInstalled = false;
int gPresentedFrames = 0;
int gSkippedFrames = 0;
IncidentLedgerFormatter gLedgerFormatter = nullptr;

void appendTo(char* buffer, std::size_t capacity, std::size_t* used, const char* text)
{
    if (!text) {
        return;
    }
    const std::size_t remaining = *used < capacity ? capacity - *used : 0;
    if (remaining <= 1) {
        return;
    }
    const std::size_t size = std::strlen(text);
    const std::size_t copy = size < remaining - 1 ? size : remaining - 1;
    std::memcpy(buffer + *used, text, copy);
    *used += copy;
    buffer[*used] = '\0';
}

// The build identity is fixed at link time, so the handler only formats text.
void buildBuildLine(char* buffer, std::size_t capacity)
{
#ifdef NDEBUG
    const char* const configuration = "Release";
#else
    const char* const configuration = "Debug";
#endif
#if defined(_M_X64) || defined(__x86_64__)
    const char* const architecture = "x64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    const char* const architecture = "arm64";
#elif defined(_M_IX86)
    const char* const architecture = "x86";
#else
    const char* const architecture = "unknown";
#endif
#if defined(_MSC_VER)
    (void)std::snprintf(
        buffer,
        capacity,
        "%s | _MSC_VER %d | %s | __cplusplus %ld",
        configuration,
        _MSC_VER,
        architecture,
        static_cast<long>(__cplusplus));
#else
    (void)std::snprintf(
        buffer,
        capacity,
        "%s | %s | %s | __cplusplus %ld",
        configuration,
        __VERSION__,
        architecture,
        static_cast<long>(__cplusplus));
#endif
}

void buildArgvLine(int argc, char** argv, char* buffer, std::size_t capacity)
{
    std::size_t used = 0;
    buffer[0] = '\0';
    for (int index = 0; index < argc && argv; ++index) {
        appendTo(buffer, capacity, &used, index == 0 ? "" : " ");
        appendTo(buffer, capacity, &used, argv[index] ? argv[index] : "");
    }
    if (used == 0) {
        appendTo(buffer, capacity, &used, "-");
    }
}

#if defined(_WIN32)
// kernel32 only: module name plus offset, resolved offline through mr.map.
// dbghelp would give function names here, at the cost of loading a symbol
// engine inside a faulting process.
void formatFrame(void* address, char* buffer, std::size_t capacity)
{
    HMODULE module = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            static_cast<LPCWSTR>(address),
            &module)
        && module) {
        wchar_t path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
        if (length > 0 && length < MAX_PATH) {
            DWORD last = length;
            while (last > 0 && path[last - 1] != L'\\' && path[last - 1] != L'/') {
                --last;
            }
            char name[128] = {};
            if (WideCharToMultiByte(
                    CP_UTF8,
                    0,
                    path + last,
                    -1,
                    name,
                    static_cast<int>(sizeof(name)),
                    nullptr,
                    nullptr)
                > 0) {
                const auto offset = static_cast<unsigned long long>(
                    static_cast<const unsigned char*>(address)
                    - reinterpret_cast<const unsigned char*>(module));
                (void)std::snprintf(
                    buffer,
                    capacity,
                    "%s+0x%llX",
                    name,
                    offset);
                return;
            }
        }
    }
    (void)std::snprintf(
        buffer,
        capacity,
        "<unresolved>+0x%llX",
        static_cast<unsigned long long>(
            reinterpret_cast<std::uintptr_t>(address)));
}
#endif

// The skipped leading frames are this function and its caller, which carry no
// information about the fault.
void captureStack(char* buffer, std::size_t capacity, int skip)
{
    buffer[0] = '\0';
    std::size_t used = 0;
#if defined(_WIN32)
    void* frames[kMaxStackFrames] = {};
    const USHORT captured = CaptureStackBackTrace(
        static_cast<ULONG>(skip),
        kMaxStackFrames,
        frames,
        nullptr);
    char line[128];
    for (USHORT index = 0; index < captured; ++index) {
        formatFrame(frames[index], line, sizeof(line));
        // Separators go between frames, never after the last one.
        appendTo(buffer, capacity, &used, index == 0 ? "" : "\n");
        appendTo(buffer, capacity, &used, line);
    }
#else
    (void)skip;
#endif
    if (used == 0) {
        appendTo(buffer, capacity, &used, "-");
    }
}

void ledgerLine(char* buffer, std::size_t capacity)
{
    buffer[0] = '\0';
    if (capacity < 2) {
        return;
    }
    if (gLedgerFormatter && gLedgerFormatter(buffer, capacity) && buffer[0]) {
        return;
    }
    buffer[0] = '-';
    buffer[1] = '\0';
}

// The ring only fills while the file sink is installed, so a run without
// --log-file says so instead of pretending the tail was empty.
void lastLogLine(char* buffer, std::size_t capacity)
{
    std::size_t written = 0;
    if (snapshotRecentLog(buffer, capacity, &written) && written > 0) {
        if (buffer[written - 1] == '\n') {
            buffer[written - 1] = '\0';
        }
        return;
    }
    (void)std::snprintf(
        buffer,
        capacity,
        "- (no log file: run with --log-file to keep the last %u lines)",
        static_cast<unsigned>(kRecentLogCapacity));
}

void fillCommon(
    IncidentFields& fields,
    char* ledger,
    std::size_t ledgerCapacity,
    const char* stack,
    const char* lastLog)
{
    fields.build = gBuild;
    fields.argv = gArgv;
    fields.gpu = gGpu[0] ? gGpu : "-";
    // exception: is left alone here. The SEH filter sets it before calling
    // this helper; every other path keeps the struct's own "-".
    fields.presentedFrames = gPresentedFrames;
    fields.skippedFrames = gSkippedFrames;
    fields.stack = stack;
    fields.lastLog = lastLog;
    ledgerLine(ledger, ledgerCapacity);
    fields.ledger = ledger;
}

void emit(const IncidentFields& fields)
{
    (void)formatIncidentBlock(gBlock, kBlockCapacity, fields);
    const std::size_t size = std::strlen(gBlock);
    if (size == 0) {
        return;
    }
    std::fwrite(gBlock, 1, size, stderr);
    std::fflush(stderr);
    appendLogFile(gBlock, size);
}

void incidentHook(const char* reason, const char* detail)
{
    static char stack[kStackCapacity];
    static char lastLog[kLastLogCapacity];
    static char ledger[kLedgerCapacity];

    captureStack(stack, sizeof(stack), 2);
    lastLogLine(lastLog, sizeof(lastLog));

    IncidentFields fields;
    fields.reason = reason;
    fields.failure = detail ? detail : "-";
    fields.teardown = "not reached";
    fillCommon(fields, ledger, sizeof(ledger), stack, lastLog);
    emit(fields);
}

#if defined(_WIN32)
LONG WINAPI incidentExceptionFilter(EXCEPTION_POINTERS* info)
{
    static char stack[kStackCapacity];
    static char lastLog[kLastLogCapacity];
    static char ledger[kLedgerCapacity];
    char exception[kExceptionCapacity] = "-";

    if (info && info->ExceptionRecord) {
        (void)std::snprintf(
            exception,
            sizeof(exception),
            "code=0x%08X address=%p",
            static_cast<unsigned>(info->ExceptionRecord->ExceptionCode),
            info->ExceptionRecord->ExceptionAddress);
    }

    captureStack(stack, sizeof(stack), 1);
    lastLogLine(lastLog, sizeof(lastLog));

    IncidentFields fields;
    fields.reason = "unhandled exception";
    fields.failure = "-";
    fields.exception = exception;
    fields.teardown = "not reached";
    fillCommon(fields, ledger, sizeof(ledger), stack, lastLog);
    emit(fields);

    disableInteractiveFaultDialogs();
    std::abort();
}
#endif

void terminateHandler()
{
    incidentHook("std::terminate", "-");
    disableInteractiveFaultDialogs();
    std::abort();
}

#if defined(_WIN32)
// The read has to survive /O2, so the pointer is volatile and the function has
// nothing to unwind.
__declspec(noinline) int readThroughNullPointer()
{
    volatile const int* probe = nullptr;
    return *probe;
}
#endif

}

bool formatIncidentBlock(
    char* buffer,
    std::size_t capacity,
    const IncidentFields& fields) noexcept
{
    if (!buffer || capacity == 0) {
        return false;
    }
    buffer[0] = '\0';
    std::size_t used = 0;

    appendTo(buffer, capacity, &used, "=== mr incident begin ===\n");
    char count[64];
    (void)std::snprintf(
        count,
        sizeof(count),
        "%d presented, %d skipped",
        fields.presentedFrames,
        fields.skippedFrames);

    struct Line
    {
        const char* prefix;
        const char* value;
    };

    const Line lines[] = {
        { "reason: ", fields.reason },
        { "build: ", fields.build },
        { "argv: ", fields.argv },
        { "frames: ", count },
        { "failure: ", fields.failure },
        { "gpu: ", fields.gpu },
        { "ledger: ", fields.ledger },
        { "exception: ", fields.exception },
        { "teardown: ", fields.teardown },
    };
    for (const Line& line : lines) {
        appendTo(buffer, capacity, &used, line.prefix);
        appendTo(buffer, capacity, &used, line.value ? line.value : "-");
        appendTo(buffer, capacity, &used, "\n");
    }
    appendTo(buffer, capacity, &used, "stack:\n");
    appendTo(buffer, capacity, &used, fields.stack ? fields.stack : "-");
    appendTo(buffer, capacity, &used, "\n");
    appendTo(buffer, capacity, &used, "last log:\n");
    appendTo(buffer, capacity, &used, fields.lastLog ? fields.lastLog : "-");
    appendTo(buffer, capacity, &used, "\n");
    appendTo(buffer, capacity, &used, "=== mr incident end ===\n");
    appendTo(buffer, capacity, &used, "Incident written.\n");

    return used < capacity - 1;
}

void installIncidentHandlers(int argc, char** argv)
{
    if (gInstalled) {
        return;
    }
    buildBuildLine(gBuild, sizeof(gBuild));
    buildArgvLine(argc, argv, gArgv, sizeof(gArgv));
    disableInteractiveFaultDialogs();
    setIncidentHook(incidentHook);
    std::set_terminate(terminateHandler);
#if defined(_WIN32)
    ::SetUnhandledExceptionFilter(incidentExceptionFilter);
#endif
    gInstalled = true;
}

bool incidentHandlersInstalled() noexcept
{
    return gInstalled;
}

void setIncidentGpuText(const char* text) noexcept
{
    if (!text) {
        gGpu[0] = '\0';
        return;
    }
    const std::size_t size = std::strlen(text);
    const std::size_t copy = size < kGpuCapacity - 1 ? size : kGpuCapacity - 1;
    std::memcpy(gGpu, text, copy);
    gGpu[copy] = '\0';
}

void setIncidentLedgerFormatter(IncidentLedgerFormatter formatter) noexcept
{
    gLedgerFormatter = formatter;
}

void setIncidentFrameCounters(int presentedFrames, int skippedFrames) noexcept
{
    gPresentedFrames = presentedFrames;
    gSkippedFrames = skippedFrames;
}

void writeGpuFailureIncident(
    const char* rawMessage,
    int presentedFrames,
    int skippedFrames) noexcept
{
    if (!gInstalled) {
        return;
    }
    static char failure[kFailureCapacity];
    static char stack[kStackCapacity];
    static char lastLog[kLastLogCapacity];
    static char ledger[kLedgerCapacity];

    const char* raw = rawMessage && rawMessage[0] ? rawMessage : "-";
    const FailureClass value = classifyFailure(raw);
    const FailureStage stage = detectStage(raw);
    (void)std::snprintf(
        failure,
        sizeof(failure),
        "class=%s stage=%s policy=%s raw=%s",
        failureClassName(value),
        failureStageName(stage),
        failurePolicyName(value),
        raw);

    captureStack(stack, sizeof(stack), 1);
    lastLogLine(lastLog, sizeof(lastLog));

    IncidentFields fields;
    fields.reason = "gpu failure terminal";
    fields.presentedFrames = presentedFrames;
    fields.skippedFrames = skippedFrames;
    fields.failure = failure;
    fields.teardown = "waits ignored";
    fillCommon(fields, ledger, sizeof(ledger), stack, lastLog);
    emit(fields);
}

void runIncidentArm(const char* kind) noexcept
{
#if defined(_WIN32)
    if (kind && std::strcmp(kind, "access") == 0) {
        const int value = readThroughNullPointer();
        // Unreachable: the read faults. Kept so the call cannot fold.
        std::fprintf(stderr, "arm read %d\n", value);
        return;
    }
#endif
    if (kind && std::strcmp(kind, "terminate") == 0) {
        std::terminate();
    }
}

}
