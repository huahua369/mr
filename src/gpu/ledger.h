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

// Drops the bucket once the device is gone, so a reused address starts clean.
void forgetResourceLedger(SDL_GPUDevice* device);

}
