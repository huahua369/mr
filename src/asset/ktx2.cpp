#include "asset/ktx2.h"

#include <chrono>
#include <cstring>
#include <memory>

#pragma warning(push, 0)
#include <ktx.h>
#pragma warning(pop)

namespace mr::asset {
namespace {

// The installed ktx.h does not pull in the Vulkan format enum; these are the
// stable VkFormat values the decoder needs to recognise and report.
namespace vk {
constexpr std::uint32_t Undefined = 0;
constexpr std::uint32_t R8Unorm = 9;
constexpr std::uint32_t R8G8B8A8Unorm = 37;
constexpr std::uint32_t R8G8B8A8Srgb = 43;
constexpr std::uint32_t Bc1RgbUnorm = 131;
constexpr std::uint32_t Bc1RgbSrgb = 132;
constexpr std::uint32_t Bc3Unorm = 137;
constexpr std::uint32_t Bc3Srgb = 138;
constexpr std::uint32_t Bc5Unorm = 141;
constexpr std::uint32_t Bc5Snorm = 142;
constexpr std::uint32_t Bc7Unorm = 145;
constexpr std::uint32_t Bc7Srgb = 146;
constexpr std::uint32_t Astc4x4Unorm = 157;
constexpr std::uint32_t Astc12x12Srgb = 184;
}

constexpr std::uint32_t kMaxDimension = 8192;

const std::uint8_t kMagic[12] = {
    0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n'
};

std::uint32_t requiredLevels(std::uint32_t width, std::uint32_t height)
{
    std::uint32_t levels = 1;
    while (width > 1 || height > 1) {
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
        ++levels;
    }
    return levels;
}

std::size_t bc7LevelBytes(std::uint32_t width, std::uint32_t height)
{
    return static_cast<std::size_t>((width + 3) / 4) * ((height + 3) / 4) * 16;
}

std::size_t rgba8ChainBytes(std::uint32_t width, std::uint32_t height)
{
    std::size_t bytes = 0;
    for (;;) {
        bytes += static_cast<std::size_t>(width) * height * 4;
        if (width == 1 && height == 1) {
            break;
        }
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
    }
    return bytes;
}

const char* formatName(std::uint32_t format)
{
    switch (format) {
    case vk::R8Unorm:
        return "VK_FORMAT_R8_UNORM";
    case vk::R8G8B8A8Unorm:
        return "VK_FORMAT_R8G8B8A8_UNORM";
    case vk::R8G8B8A8Srgb:
        return "VK_FORMAT_R8G8B8A8_SRGB";
    case vk::Bc1RgbUnorm:
        return "VK_FORMAT_BC1_RGB_UNORM_BLOCK";
    case vk::Bc1RgbSrgb:
        return "VK_FORMAT_BC1_RGB_SRGB_BLOCK";
    case vk::Bc3Unorm:
        return "VK_FORMAT_BC3_UNORM_BLOCK";
    case vk::Bc3Srgb:
        return "VK_FORMAT_BC3_SRGB_BLOCK";
    case vk::Bc5Unorm:
        return "VK_FORMAT_BC5_UNORM_BLOCK";
    case vk::Bc5Snorm:
        return "VK_FORMAT_BC5_SNORM_BLOCK";
    case vk::Bc7Unorm:
        return "VK_FORMAT_BC7_UNORM_BLOCK";
    case vk::Bc7Srgb:
        return "VK_FORMAT_BC7_SRGB_BLOCK";
    default:
        if (format >= vk::Astc4x4Unorm && format <= vk::Astc12x12Srgb) {
            return "an ASTC block format";
        }
        return "an unsupported VkFormat";
    }
}

struct TextureDeleter
{
    void operator()(ktxTexture2* texture) const
    {
        if (texture) {
            ktxTexture2_Destroy(texture);
        }
    }
};

bool copyBc7Chain(
    ktxTexture2* texture,
    std::uint32_t levels,
    ImageData& image,
    std::string& error)
{
    image.format = ImageFormat::Bc7;
    image.mips.clear();
    image.mips.resize(levels);

    std::uint32_t width = image.width;
    std::uint32_t height = image.height;
    for (std::uint32_t level = 0; level < levels; ++level) {
        ktx_size_t offset = 0;
        const KTX_error_code result = ktxTexture_GetImageOffset(
            ktxTexture(texture), level, 0, 0, &offset);
        if (result != KTX_SUCCESS) {
            error = "KTX2 level " + std::to_string(level) + " has no image data: " +
                ktxErrorString(result);
            return false;
        }

        const std::size_t expected = bc7LevelBytes(width, height);
        const ktx_size_t stored = ktxTexture_GetImageSize(ktxTexture(texture), level);
        if (stored < expected || offset + expected > texture->dataSize) {
            error = "KTX2 BC7 level " + std::to_string(level) +
                " is truncated or mis-sized.";
            return false;
        }

        ImageMip& mip = image.mips[level];
        mip.width = width;
        mip.height = height;
        mip.bytes.assign(texture->pData + offset, texture->pData + offset + expected);

        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
    }
    return true;
}

bool copyRgba8LevelZero(
    ktxTexture2* texture,
    ImageData& image,
    std::string& error)
{
    ktx_size_t offset = 0;
    const KTX_error_code result = ktxTexture_GetImageOffset(
        ktxTexture(texture), 0, 0, 0, &offset);
    if (result != KTX_SUCCESS) {
        error = "KTX2 level 0 has no image data: " + std::string(ktxErrorString(result));
        return false;
    }

    const std::size_t expected =
        static_cast<std::size_t>(image.width) * image.height * 4u;
    const ktx_size_t stored = ktxTexture_GetImageSize(ktxTexture(texture), 0);
    if (stored < expected || offset + expected > texture->dataSize) {
        error = "KTX2 RGBA8 level 0 is truncated or mis-sized.";
        return false;
    }

    image.format = ImageFormat::Rgba8;
    image.mips.clear();
    image.rgba.assign(texture->pData + offset, texture->pData + offset + expected);
    return true;
}

}

bool isKtx2(const std::uint8_t* bytes, std::size_t size)
{
    return bytes && size >= sizeof(kMagic) && std::memcmp(bytes, kMagic, sizeof(kMagic)) == 0;
}

bool decodeKtx2(
    const std::uint8_t* bytes,
    std::size_t size,
    bool allowBc7,
    ImageData& image,
    Ktx2DecodeStats& stats,
    std::string& error)
{
    image = ImageData{};
    stats = Ktx2DecodeStats{};

    if (!isKtx2(bytes, size)) {
        error = "not a KTX2 file.";
        return false;
    }

    const auto start = std::chrono::steady_clock::now();
    ktxTexture2* raw = nullptr;
    const KTX_error_code created = ktxTexture2_CreateFromMemory(
        bytes, size, KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
    if (created != KTX_SUCCESS || !raw) {
        error = "KTX2 container could not be read: " + std::string(ktxErrorString(created));
        return false;
    }
    std::unique_ptr<ktxTexture2, TextureDeleter> texture(raw);

    if (raw->classId != ktxTexture2_c ||
        raw->numDimensions != 2 ||
        raw->isArray ||
        raw->isCubemap ||
        raw->numLayers != 1 ||
        raw->numFaces != 1) {
        error = "KTX2 image must be a single-layer 2D texture (no cube maps or arrays).";
        return false;
    }
    if (raw->baseWidth == 0 || raw->baseHeight == 0 ||
        raw->baseWidth > kMaxDimension || raw->baseHeight > kMaxDimension) {
        error = "KTX2 dimensions " + std::to_string(raw->baseWidth) + "x" +
            std::to_string(raw->baseHeight) + " are outside the supported 1.." +
            std::to_string(kMaxDimension) + " range.";
        return false;
    }
    if (raw->numLevels == 0) {
        error = "KTX2 image has no mip levels.";
        return false;
    }

    image.width = raw->baseWidth;
    image.height = raw->baseHeight;
    stats.requiredLevels = requiredLevels(image.width, image.height);
    stats.sourceLevels = raw->numLevels;
    stats.rgbaEquivalentBytes = rgba8ChainBytes(image.width, image.height);

    const bool needsTranscode = ktxTexture2_NeedsTranscoding(raw) != KTX_FALSE;
    const bool completeChain = raw->numLevels >= stats.requiredLevels;

    if (needsTranscode) {
        if (allowBc7 && completeChain) {
            const KTX_error_code result =
                ktxTexture2_TranscodeBasis(raw, KTX_TTF_BC7_RGBA, 0);
            if (result != KTX_SUCCESS) {
                error = "KTX2 transcode to BC7 failed: " + std::string(ktxErrorString(result));
                return false;
            }
            if (raw->vkFormat != vk::Bc7Unorm && raw->vkFormat != vk::Bc7Srgb) {
                error = "KTX2 transcode produced " + std::string(formatName(raw->vkFormat)) +
                    " instead of BC7.";
                return false;
            }
            if (!copyBc7Chain(raw, stats.requiredLevels, image, error)) {
                return false;
            }
            stats.usedBc7 = true;
            stats.bc7Bytes = image.byteSize();
        } else {
            const KTX_error_code result =
                ktxTexture2_TranscodeBasis(raw, KTX_TTF_RGBA32, 0);
            if (result != KTX_SUCCESS) {
                error = "KTX2 transcode to RGBA8 failed: " + std::string(ktxErrorString(result));
                return false;
            }
            if (raw->vkFormat != vk::R8G8B8A8Unorm && raw->vkFormat != vk::R8G8B8A8Srgb) {
                error = "KTX2 RGBA8 transcode produced " +
                    std::string(formatName(raw->vkFormat)) + ".";
                return false;
            }
            if (!copyRgba8LevelZero(raw, image, error)) {
                return false;
            }
            stats.missingMips = allowBc7 && !completeChain;
        }
    } else {
        switch (raw->vkFormat) {
        case vk::R8G8B8A8Unorm:
        case vk::R8G8B8A8Srgb:
            if (!copyRgba8LevelZero(raw, image, error)) {
                return false;
            }
            break;
        case vk::Bc7Unorm:
        case vk::Bc7Srgb:
            if (!allowBc7) {
                error = "native BC7 KTX2 cannot be decoded as RGBA8 for --no-ktx2.";
                return false;
            }
            if (!completeChain) {
                error = "native BC7 KTX2 has " + std::to_string(raw->numLevels) +
                    " of " + std::to_string(stats.requiredLevels) +
                    " mip levels and cannot be re-filtered.";
                return false;
            }
            if (!copyBc7Chain(raw, stats.requiredLevels, image, error)) {
                return false;
            }
            stats.usedBc7 = true;
            stats.bc7Bytes = image.byteSize();
            break;
        default:
            error = "KTX2 format " + std::string(formatName(raw->vkFormat)) +
                " is not supported; use BasisU or BC7/RGBA8.";
            return false;
        }
    }

    stats.elapsedNs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start)
            .count());
    return true;
}

}
