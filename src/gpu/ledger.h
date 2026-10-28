#pragma once

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>

namespace mr::gpu {

// Only resources owned by a gpu::UniqueResource wrapper are counted. Raw
// handles released directly on an error path, SDL-internal objects (command
// buffers, swapchain textures) and driver allocations are out of scope.
enum class ResourceKind : int
{
    Buffer,
    Texture,
    Sampler,
    Shader,
    GraphicsPipeline,
    ComputePipeline,
    TransferBuffer,
    Fence,
    Count
};

constexpr int kResourceKindCount = static_cast<int>(ResourceKind::Count);

struct ResourceLedgerSnapshot
{
    std::array<int, kResourceKindCount> live{};
    int liveTotal = 0;
    std::uint64_t created = 0;
    std::uint64_t released = 0;
    std::uint64_t peak = 0;
};

void registerResource(SDL_GPUDevice* device, ResourceKind kind);
void unregisterResource(SDL_GPUDevice* device, ResourceKind kind);

ResourceLedgerSnapshot resourceLedgerSnapshot(SDL_GPUDevice* device);
int liveResourceCount(SDL_GPUDevice* device);

// Logs one summary line; live resources turn it into a warning.
void logResourceLedger(SDL_GPUDevice* device);

// The same line into caller storage, for the incident block. A crash handler
// may not block, so this takes the ledger with a try-lock and reports failure
// when the lock or the bucket is unavailable.
bool tryFormatResourceLedgerLine(SDL_GPUDevice* device, char* buffer, std::size_t capacity);

// Drops the bucket once the device is gone, so a reused address starts clean.
void forgetResourceLedger(SDL_GPUDevice* device);

}
