#pragma once

#include <cstddef>
#include <string_view>

namespace mr {

// What a GPU or driver error actually means for the run. SDL_gpu 3.4.14 has no
// device-lost signal of its own, so this is derived from the error text and the
// fallback is the conservative class rather than "keep going".
enum class FailureClass
{
    Transient,
    TerminalDevice,
    TerminalInternal,
    Configuration,
};

// Which stage of the frame the failing call belongs to.
enum class FailureStage
{
    Unknown,
    Window,
    DeviceCreate,
    SwapchainClaim,
    CommandBuffer,
    SwapchainAcquire,
    Present,
    Submit,
    FenceWait,
    ResourceCreate,
    Map,
    Import,
};

FailureClass classifyFailure(std::string_view message) noexcept;
FailureStage detectStage(std::string_view message) noexcept;

const char* failureClassName(FailureClass value) noexcept;
const char* failureStageName(FailureStage value) noexcept;
const char* failurePolicyName(FailureClass value) noexcept;
bool isTerminalFailure(FailureClass value) noexcept;

// Writes the single grep-able verdict line, for example
// "Failure class: TerminalDevice stage=submit policy=terminate".
void formatFailureVerdict(
    char* buffer,
    std::size_t capacity,
    FailureClass value,
    FailureStage stage) noexcept;

}
