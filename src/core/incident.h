#pragma once

#include <cstddef>

namespace mr {

// The fields of the incident block, in the order the block prints them. Every
// value is plain text chosen by the caller, which keeps the formatter free of
// SDL, of the allocator and of anything that can block: a crash handler cannot
// afford any of the three.
struct IncidentFields
{
    const char* reason = "-"; // gpu failure terminal | unhandled exception | std::terminate | assert
    const char* build = "-";
    const char* argv = "-";
    int presentedFrames = 0;
    int skippedFrames = 0;
    const char* failure = "-"; // class/stage/policy plus the raw SDL text
    const char* gpu = "-";
    const char* ledger = "-";
    const char* exception = "-"; // code and address, "-" when not an SEH path
    const char* teardown = "-";  // waits ignored | not reached
    const char* stack = "-";
    const char* lastLog = "-";
};

// Builds the block into caller storage. Returns false when it did not fit; the
// truncated prefix is still written and terminated, because a partial block is
// worth more than none.
bool formatIncidentBlock(
    char* buffer,
    std::size_t capacity,
    const IncidentFields& fields) noexcept;

using IncidentLedgerFormatter = bool (*)(char* buffer, std::size_t capacity);

// Arms the three crash paths and remembers argv for the block. Only the main
// program calls this; test binaries leave it uninstalled and then stderr keeps
// exactly the bytes the historical gates expect.
void installIncidentHandlers(int argc, char** argv);
bool incidentHandlersInstalled() noexcept;

// Cached once the device exists, and once per frame: reading GPU properties or
// the SDL log state from a handler would take locks the dead thread may hold.
void setIncidentGpuText(const char* text) noexcept;
void setIncidentLedgerFormatter(IncidentLedgerFormatter formatter) noexcept;
void setIncidentFrameCounters(int presentedFrames, int skippedFrames) noexcept;

// Writes the block for a terminal GPU failure and returns; the caller then
// exits with the code it already used.
void writeGpuFailureIncident(
    const char* rawMessage,
    int presentedFrames,
    int skippedFrames) noexcept;

// --incident-arm: deliberately dies so the gate can read the block a real
// crash would leave. Both arms abort and never come back; any other kind,
// including the default "none", does nothing.
void runIncidentArm(const char* kind) noexcept;

}
