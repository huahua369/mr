#include "gpu/ledger.h"

#include "core/log.h"

#include <cstdio>
#include <mutex>
#include <unordered_map>

namespace mr::gpu {
namespace {

struct Bucket
{
    std::array<int, kResourceKindCount> live{};
    std::uint64_t created = 0;
    std::uint64_t released = 0;
    std::uint64_t peak = 0;
};

struct Ledger
{
    std::mutex mutex;
    std::unordered_map<SDL_GPUDevice*, Bucket> buckets;
};

Ledger& ledger()
{
    static Ledger instance;
    return instance;
}

int totalLive(const Bucket& bucket)
{
    int total = 0;
    for (int count : bucket.live) {
        total += count;
    }
    return total;
}

const char* kindName(ResourceKind kind)
{
    switch (kind) {
    case ResourceKind::Buffer: return "buffer";
    case ResourceKind::Texture: return "texture";
    case ResourceKind::Sampler: return "sampler";
    case ResourceKind::Shader: return "shader";
    case ResourceKind::GraphicsPipeline: return "graphics pipeline";
    case ResourceKind::ComputePipeline: return "compute pipeline";
    case ResourceKind::TransferBuffer: return "transfer buffer";
    case ResourceKind::Fence: return "fence";
    default: return "unknown";
    }
}

// One source of truth for the summary line shape: the log line and the incident
// block print the same text, and the historical gates keep matching on it.
void formatLedgerLine(const ResourceLedgerSnapshot& snapshot, char* buffer, std::size_t capacity)
{
    (void)std::snprintf(
        buffer,
        capacity,
        "GPU resource ledger: %d live (buffer %d, texture %d, sampler %d, shader %d, "
        "graphics pipeline %d, compute pipeline %d, transfer buffer %d, fence %d) | "
        "created %llu, released %llu, peak %llu",
        snapshot.liveTotal,
        snapshot.live[static_cast<int>(ResourceKind::Buffer)],
        snapshot.live[static_cast<int>(ResourceKind::Texture)],
        snapshot.live[static_cast<int>(ResourceKind::Sampler)],
        snapshot.live[static_cast<int>(ResourceKind::Shader)],
        snapshot.live[static_cast<int>(ResourceKind::GraphicsPipeline)],
        snapshot.live[static_cast<int>(ResourceKind::ComputePipeline)],
        snapshot.live[static_cast<int>(ResourceKind::TransferBuffer)],
        snapshot.live[static_cast<int>(ResourceKind::Fence)],
        static_cast<unsigned long long>(snapshot.created),
        static_cast<unsigned long long>(snapshot.released),
        static_cast<unsigned long long>(snapshot.peak));
}

}

void registerResource(SDL_GPUDevice* device, ResourceKind kind)
{
    if (!device) {
        return;
    }
    Ledger& state = ledger();
    const std::lock_guard<std::mutex> lock(state.mutex);
    Bucket& bucket = state.buckets[device];
    ++bucket.live[static_cast<int>(kind)];
    ++bucket.created;
    const std::uint64_t live = static_cast<std::uint64_t>(totalLive(bucket));
    if (live > bucket.peak) {
        bucket.peak = live;
    }
}

void unregisterResource(SDL_GPUDevice* device, ResourceKind kind)
{
    if (!device) {
        return;
    }
    Ledger& state = ledger();
    const std::lock_guard<std::mutex> lock(state.mutex);
    const auto entry = state.buckets.find(device);
    if (entry == state.buckets.end()) {
        return;
    }
    Bucket& bucket = entry->second;
    int& count = bucket.live[static_cast<int>(kind)];
    if (count > 0) {
        --count;
    }
    ++bucket.released;
}

ResourceLedgerSnapshot resourceLedgerSnapshot(SDL_GPUDevice* device)
{
    ResourceLedgerSnapshot snapshot;
    if (!device) {
        return snapshot;
    }
    Ledger& state = ledger();
    const std::lock_guard<std::mutex> lock(state.mutex);
    const auto entry = state.buckets.find(device);
    if (entry == state.buckets.end()) {
        return snapshot;
    }
    const Bucket& bucket = entry->second;
    snapshot.live = bucket.live;
    snapshot.liveTotal = totalLive(bucket);
    snapshot.created = bucket.created;
    snapshot.released = bucket.released;
    snapshot.peak = bucket.peak;
    return snapshot;
}

int liveResourceCount(SDL_GPUDevice* device)
{
    return resourceLedgerSnapshot(device).liveTotal;
}

void logResourceLedger(SDL_GPUDevice* device)
{
    const ResourceLedgerSnapshot snapshot = resourceLedgerSnapshot(device);
    char line[512];
    formatLedgerLine(snapshot, line, sizeof(line));
    if (snapshot.liveTotal == 0) {
        logInfo("%s", line);
        return;
    }
    logWarn("%s", line);
}

bool tryFormatResourceLedgerLine(SDL_GPUDevice* device, char* buffer, std::size_t capacity)
{
    if (!device || !buffer || capacity == 0) {
        return false;
    }
    buffer[0] = '\0';
    Ledger& state = ledger();
    // A crash handler must not wait for a lock another thread may have owned
    // when it died, so this reads the bucket only if it is free right now.
    std::unique_lock<std::mutex> lock(state.mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        return false;
    }
    const auto entry = state.buckets.find(device);
    if (entry == state.buckets.end()) {
        return false;
    }
    ResourceLedgerSnapshot snapshot;
    snapshot.live = entry->second.live;
    snapshot.liveTotal = totalLive(entry->second);
    snapshot.created = entry->second.created;
    snapshot.released = entry->second.released;
    snapshot.peak = entry->second.peak;
    formatLedgerLine(snapshot, buffer, capacity);
    return true;
}

void forgetResourceLedger(SDL_GPUDevice* device)
{
    if (!device) {
        return;
    }
    Ledger& state = ledger();
    const std::lock_guard<std::mutex> lock(state.mutex);
    state.buckets.erase(device);
}

}
