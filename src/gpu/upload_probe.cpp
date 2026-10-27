#include "gpu/upload_probe.h"

#include "core/log.h"
#include "gpu/device.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mr::gpu {
namespace {

constexpr int kBufferCount = 32;
constexpr int kTextureCount = 8;
constexpr int kMipCount = 4;
constexpr Uint32 kTextureSize = 64;
// 8 buffers are covered by two ranges each (40 buffer jobs), and each texture
// is uploaded as level 0 plus levels 1-3 (16 texture jobs).
constexpr int kExpectedJobs = 40 + kTextureCount * 2;

struct RangeJob
{
    int buffer = 0;
    Uint32 offset = 0;
    Uint32 size = 0;
};

struct TextureFixture
{
    Texture texture;
    std::array<std::vector<std::uint8_t>, kMipCount> levels;
};

std::uint8_t bufferByte(int buffer, std::size_t index)
{
    return static_cast<std::uint8_t>((buffer * 37 + index * 13 + 7) & 0xff);
}

std::uint8_t textureByte(int texture, int level, std::size_t index)
{
    return static_cast<std::uint8_t>((texture * 53 + level * 29 + index * 7 + 11) & 0xff);
}

bool compareBytes(
    const std::vector<std::uint8_t>& expected,
    const std::vector<std::uint8_t>& actual,
    const char* what,
    std::size_t& matched,
    std::string& error)
{
    if (expected.size() != actual.size()) {
        error = std::string(what) + " read back " + std::to_string(actual.size())
            + " byte(s), expected " + std::to_string(expected.size());
        return false;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
        if (expected[index] != actual[index]) {
            error = std::string(what) + " differs at byte " + std::to_string(index);
            return false;
        }
    }
    matched += expected.size();
    return true;
}

}

bool runUploadProbe(const Device& device, std::string& error)
{
    const int baseline = device.liveResourceCount();
    int jobCount = 0;
    std::size_t matchedBytes = 0;

    {
        std::vector<Buffer> buffers;
        std::vector<std::vector<std::uint8_t>> bufferReference;
        std::vector<RangeJob> ranges;
        std::vector<TextureFixture> textures;
        std::vector<PendingUpload> jobs;
        buffers.reserve(kBufferCount);
        bufferReference.reserve(kBufferCount);
        textures.reserve(kTextureCount);
        jobs.reserve(kExpectedJobs);

        for (int index = 0; index < kBufferCount; ++index) {
            Uint32 size = 0;
            if (index == 0) {
                size = 96 * 1024;
            } else if (index < 8) {
                size = 16 * 1024;
            } else {
                size = 1024u << (index % 4);
            }

            Buffer buffer;
            if (!device.createBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, size, buffer, error)) {
                return false;
            }
            buffers.push_back(std::move(buffer));

            std::vector<std::uint8_t> reference(size);
            for (Uint32 byte = 0; byte < size; ++byte) {
                reference[byte] = bufferByte(index, byte);
            }
            bufferReference.push_back(std::move(reference));
        }

        // Two destination ranges per buffer for the first 8 buffers; the
        // remainder is one full-range upload. The 96 KiB buffer is split at
        // 64 KiB so one job lands on a non-zero destination offset.
        for (int index = 0; index < 8; ++index) {
            const Uint32 size = static_cast<Uint32>(bufferReference[index].size());
            const Uint32 split = index == 0 ? 64 * 1024 : size / 2;
            ranges.push_back(RangeJob{ index, 0, split });
            ranges.push_back(RangeJob{ index, split, size - split });
        }
        for (int index = 8; index < kBufferCount; ++index) {
            ranges.push_back(RangeJob{
                index, 0, static_cast<Uint32>(bufferReference[index].size()) });
        }

        for (const RangeJob& range : ranges) {
            if (!device.uploadBufferRange(
                    buffers[range.buffer],
                    range.offset,
                    bufferReference[range.buffer].data() + range.offset,
                    range.size,
                    jobs.emplace_back(),
                    error)) {
                return false;
            }
            ++jobCount;
        }

        for (int index = 0; index < kTextureCount; ++index) {
            TextureFixture fixture;
            Uint32 width = kTextureSize;
            for (int level = 0; level < kMipCount; ++level) {
                const std::size_t bytes = static_cast<std::size_t>(width) * width * 4;
                std::vector<std::uint8_t>& pixels = fixture.levels[level];
                pixels.resize(bytes);
                for (std::size_t byte = 0; byte < bytes; ++byte) {
                    pixels[byte] = textureByte(index, level, byte);
                }
                width /= 2;
            }

            if (!device.createTextureWithMipLevels(
                    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                    SDL_GPU_TEXTUREUSAGE_SAMPLER,
                    kTextureSize,
                    kTextureSize,
                    kMipCount,
                    fixture.texture,
                    error)) {
                return false;
            }
            textures.push_back(std::move(fixture));
        }

        for (int index = 0; index < kTextureCount; ++index) {
            TextureFixture& fixture = textures[index];
            Device::TextureMipData levelZero{};
            levelZero.pixels = fixture.levels[0].data();
            levelZero.width = kTextureSize;
            levelZero.height = kTextureSize;
            if (!device.uploadTextureMipLevels(
                    fixture.texture, &levelZero, 0, 1, jobs.emplace_back(), error)) {
                return false;
            }
            ++jobCount;

            std::array<Device::TextureMipData, kMipCount - 1> tail{};
            Uint32 width = kTextureSize / 2;
            for (int level = 1; level < kMipCount; ++level) {
                tail[level - 1].pixels = fixture.levels[level].data();
                tail[level - 1].width = width;
                tail[level - 1].height = width;
                width /= 2;
            }
            if (!device.uploadTextureMipLevels(
                    fixture.texture, tail.data(), 1, kMipCount - 1, jobs.emplace_back(), error)) {
                return false;
            }
            ++jobCount;
        }

        if (jobCount != kExpectedJobs) {
            error = "Upload probe submitted " + std::to_string(jobCount) + " job(s), expected "
                + std::to_string(kExpectedJobs);
            return false;
        }

        int completedBeforeWait = 0;
        for (PendingUpload& job : jobs) {
            if (device.uploadComplete(job)) {
                ++completedBeforeWait;
            }
        }
        for (PendingUpload& job : jobs) {
            if (!device.releaseUpload(job, error)) {
                return false;
            }
        }
        logInfo(
            "Upload probe: %d job(s) submitted without waiting, %d complete before the first wait",
            jobCount,
            completedBeforeWait);

        for (int index = 0; index < kBufferCount; ++index) {
            std::vector<std::uint8_t> pixels;
            const Uint32 size = static_cast<Uint32>(bufferReference[index].size());
            if (!device.downloadBufferRange(buffers[index], 0, size, pixels, error)) {
                return false;
            }
            const std::string what = "Buffer " + std::to_string(index);
            if (!compareBytes(bufferReference[index], pixels, what.c_str(), matchedBytes, error)) {
                return false;
            }
        }

        for (int index = 0; index < kTextureCount; ++index) {
            TextureFixture& fixture = textures[index];
            Uint32 width = kTextureSize;
            for (int level = 0; level < kMipCount; ++level) {
                std::vector<std::uint8_t> pixels;
                if (!device.downloadTextureLevel(
                        fixture.texture, static_cast<Uint32>(level), width, width, pixels, error)) {
                    return false;
                }
                const std::string what = "Texture " + std::to_string(index) + " level "
                    + std::to_string(level);
                if (!compareBytes(
                        fixture.levels[level], pixels, what.c_str(), matchedBytes, error)) {
                    return false;
                }
                width /= 2;
            }
        }
    }

    if (device.liveResourceCount() != baseline) {
        error = "Upload probe left resources live: " + std::to_string(device.liveResourceCount())
            + " live, baseline " + std::to_string(baseline);
        return false;
    }

    logInfo(
        "Upload probe: %d buffer(s), %d texture(s), %d job(s), %zu bytes matched",
        kBufferCount,
        kTextureCount,
        jobCount,
        matchedBytes);
    return true;
}

}
