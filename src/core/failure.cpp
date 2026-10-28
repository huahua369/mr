#include "core/failure.h"

#include <cstdio>

namespace mr {
namespace {

constexpr char toLower(char value)
{
    return value >= 'A' && value <= 'Z'
        ? static_cast<char>(value - 'A' + 'a')
        : value;
}

// Literal, case-insensitive substring match over views only: no allocation, so
// the classifier stays callable from a failure path that may already be hurt.
bool contains(std::string_view haystack, const char* needle)
{
    const std::string_view probe(needle);
    if (probe.size() > haystack.size()) {
        return false;
    }
    for (std::size_t start = 0; start + probe.size() <= haystack.size(); ++start) {
        std::size_t hit = 0;
        while (hit < probe.size()
            && toLower(haystack[start + hit]) == toLower(probe[hit])) {
            ++hit;
        }
        if (hit == probe.size()) {
            return true;
        }
    }
    return false;
}

struct ClassRule
{
    const char* needle;
    FailureClass value;
};

// Ordered: most specific first, catch-all last. Each needle is text this
// project or SDL really emits; the source of that text is on the row.
constexpr ClassRule kClassRules[] = {
    // Device-loss family. SDL_gpu 3.4.14 never spells a lost GPU device in its
    // own public API, so these are the driver- and debug-layer wordings.
    { "device lost", FailureClass::TerminalDevice }, // "Present failed, device lost"
    { "device removed", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_REMOVED
    { "device reset", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_RESET
    { "device hang", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_HUNG prose
    { "device hung", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_HUNG prose
    { "dxgi_error_device", FailureClass::TerminalDevice }, // debug-layer symbol names
    { "dxgi_error_driver_internal_error", FailureClass::TerminalDevice },
    { "0x887a0005", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_HUNG
    { "0x887a0006", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_REMOVED
    { "0x887a0007", FailureClass::TerminalDevice }, // DXGI_ERROR_DEVICE_RESET
    { "0x887a000a", FailureClass::TerminalDevice }, // DXGI_ERROR_DRIVER_INTERNAL_ERROR

    // Bring-up and capability family: nothing about the running device can
    // change between frames, so retrying is pointless.
    { "device creation failed", FailureClass::Configuration }, // src/gpu/device.cpp:79/85/88
    { "could not create a gpu device", FailureClass::Configuration }, // src/gpu/device.cpp:107
    { "sdl_creategpudevice", FailureClass::Configuration }, // src/gpu/device.cpp:77/83/86
    { "shader model", FailureClass::Configuration }, // D3D12 requirement text
    { "usable shader format", FailureClass::Configuration }, // src/render/renderer.cpp:2306/2392
    { "does not support", FailureClass::Configuration }, // src/gpu/device.cpp:121
    { "not supported", FailureClass::Configuration }, // src/gpu/device.cpp:137
    { "adapter", FailureClass::Configuration }, // D3D12/Vulkan enumeration text

    // Conditions that are true for this frame only; the next one may be fine.
    { "no drawable pixels", FailureClass::Transient }, // src/render/renderer.cpp:7193
    { "size 0", FailureClass::Transient }, // swapchain/window extent reported as 0
    { "minimized", FailureClass::Transient }, // occluded or minimized window text
    { "0x887a0008", FailureClass::Transient }, // DXGI_ERROR_WAIT_TIMEOUT
    { "timed out", FailureClass::Transient }, // fence wait timeout text
};

struct StageRule
{
    const char* needle;
    FailureStage value;
};

// Ordered by how specific the call name is. SDL_SubmitGPUCommandBufferAndAcquireFence
// contains "submit", "acquire" and "fence", so Submit is tested before the wait
// and AcquireGPUCommandBuffer is matched by its full call name.
constexpr StageRule kStageRules[] = {
    { "SDL_AcquireGPUCommandBuffer", FailureStage::CommandBuffer },
    { "SDL_AcquireGPUSwapchainTexture", FailureStage::SwapchainAcquire },
    { "SDL_SubmitGPUCommandBuffer", FailureStage::Submit },
    { "SDL_WaitForGPUSwapchain", FailureStage::Present },
    { "present", FailureStage::Present },
    { "SDL_WaitForGPUFences", FailureStage::FenceWait },
    { "fence", FailureStage::FenceWait },
    { "SDL_ClaimWindowForGPUDevice", FailureStage::SwapchainClaim },
    { "SDL_CreateGPUDevice", FailureStage::DeviceCreate },
    { "device creation failed", FailureStage::DeviceCreate },
    { "could not create a gpu device", FailureStage::DeviceCreate },
    { "SDL_CreateWindow", FailureStage::Window },
    { "SDL_MapGPUTransferBuffer", FailureStage::Map },
    { "SDL_CreateGPUShader", FailureStage::Import },
    { "shader", FailureStage::Import },
    { "SDL_CreateGPUTexture", FailureStage::ResourceCreate },
    { "SDL_CreateGPUBuffer", FailureStage::ResourceCreate },
    { "SDL_CreateGPUTransferBuffer", FailureStage::ResourceCreate },
    { "SDL_CreateGPUSampler", FailureStage::ResourceCreate },
    { "SDL_CreateGPUGraphicsPipeline", FailureStage::ResourceCreate },
};

}

FailureClass classifyFailure(std::string_view message) noexcept
{
    for (const ClassRule& rule : kClassRules) {
        if (contains(message, rule.needle)) {
            return rule.value;
        }
    }
    return FailureClass::TerminalInternal;
}

FailureStage detectStage(std::string_view message) noexcept
{
    for (const StageRule& rule : kStageRules) {
        if (contains(message, rule.needle)) {
            return rule.value;
        }
    }
    return FailureStage::Unknown;
}

const char* failureClassName(FailureClass value) noexcept
{
    switch (value) {
    case FailureClass::Transient: return "Transient";
    case FailureClass::TerminalDevice: return "TerminalDevice";
    case FailureClass::TerminalInternal: return "TerminalInternal";
    case FailureClass::Configuration: return "Configuration";
    }
    return "TerminalInternal";
}

const char* failureStageName(FailureStage value) noexcept
{
    switch (value) {
    case FailureStage::Unknown: return "unknown";
    case FailureStage::Window: return "window";
    case FailureStage::DeviceCreate: return "device_create";
    case FailureStage::SwapchainClaim: return "swapchain_claim";
    case FailureStage::CommandBuffer: return "command_buffer";
    case FailureStage::SwapchainAcquire: return "swapchain_acquire";
    case FailureStage::Present: return "present";
    case FailureStage::Submit: return "submit";
    case FailureStage::FenceWait: return "fence_wait";
    case FailureStage::ResourceCreate: return "resource_create";
    case FailureStage::Map: return "map";
    case FailureStage::Import: return "import";
    }
    return "unknown";
}

const char* failurePolicyName(FailureClass value) noexcept
{
    return isTerminalFailure(value) ? "terminate" : "retry";
}

bool isTerminalFailure(FailureClass value) noexcept
{
    return value != FailureClass::Transient;
}

void formatFailureVerdict(
    char* buffer,
    std::size_t capacity,
    FailureClass value,
    FailureStage stage) noexcept
{
    if (!buffer || capacity == 0) {
        return;
    }
    buffer[0] = '\0';
    std::snprintf(
        buffer,
        capacity,
        "Failure class: %s stage=%s policy=%s",
        failureClassName(value),
        failureStageName(stage),
        failurePolicyName(value));
}

}
