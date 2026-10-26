// Offline fixture encoder: raw RGBA8 -> KTX2 (RGBA8, UASTC or ETC1S).
// Only asset generation uses this tool; the runtime links the read side.

#include <ktx.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct Level
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

struct Options
{
    std::filesystem::path input;
    std::filesystem::path output;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string format = "rgba8";
    std::uint32_t quality = 128;
    bool srgb = false;
    bool mips = true;
    bool normal = false;
};

void usage()
{
    std::fprintf(stderr,
        "usage: mr_ktx2_encode --input <raw.rgba> --width W --height H --output <file.ktx2>\n"
        "                      [--format rgba8|uastc|etc1s|r8] [--srgb] [--no-mips]\n"
        "                      [--normal] [--quality N]\n");
}

bool parseUint(const char* text, std::uint32_t& value)
{
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(text, &end, 10);
    if (!end || *end != '\0' || parsed > 0xfffffffful) {
        return false;
    }
    value = static_cast<std::uint32_t>(parsed);
    return true;
}

bool parseOptions(int argc, char** argv, Options& options)
{
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        const bool hasValue = index + 1 < argc;
        if (argument == "--input" && hasValue) {
            options.input = argv[++index];
        } else if (argument == "--output" && hasValue) {
            options.output = argv[++index];
        } else if (argument == "--width" && hasValue && parseUint(argv[++index], options.width)) {
        } else if (argument == "--height" && hasValue && parseUint(argv[++index], options.height)) {
        } else if (argument == "--format" && hasValue) {
            options.format = argv[++index];
        } else if (argument == "--quality" && hasValue && parseUint(argv[++index], options.quality)) {
        } else if (argument == "--srgb") {
            options.srgb = true;
        } else if (argument == "--no-mips") {
            options.mips = false;
        } else if (argument == "--normal") {
            options.normal = true;
        } else {
            std::fprintf(stderr, "unknown or malformed option '%s'\n", argument.c_str());
            usage();
            return false;
        }
    }
    if (options.input.empty() || options.output.empty() ||
        options.width == 0 || options.height == 0) {
        usage();
        return false;
    }
    return true;
}

std::vector<Level> buildChain(
    const std::vector<std::uint8_t>& rgba,
    std::uint32_t width,
    std::uint32_t height,
    bool mips)
{
    std::vector<Level> chain;
    chain.push_back(Level{width, height, rgba});
    while (mips && (width > 1 || height > 1)) {
        const Level& source = chain.back();
        const std::uint32_t nextWidth = width > 1 ? width / 2 : 1;
        const std::uint32_t nextHeight = height > 1 ? height / 2 : 1;
        Level level;
        level.width = nextWidth;
        level.height = nextHeight;
        level.rgba.resize(static_cast<std::size_t>(nextWidth) * nextHeight * 4u);
        for (std::uint32_t y = 0; y < nextHeight; ++y) {
            for (std::uint32_t x = 0; x < nextWidth; ++x) {
                const std::uint32_t x0 = std::min(x * 2, source.width - 1);
                const std::uint32_t y0 = std::min(y * 2, source.height - 1);
                const std::uint32_t x1 = std::min(x * 2 + 1, source.width - 1);
                const std::uint32_t y1 = std::min(y * 2 + 1, source.height - 1);
                const std::size_t destination = (static_cast<std::size_t>(y) * nextWidth + x) * 4u;
                for (std::size_t channel = 0; channel < 4; ++channel) {
                    const auto at = [&](std::uint32_t sx, std::uint32_t sy) {
                        return source.rgba[(static_cast<std::size_t>(sy) * source.width + sx) * 4u + channel];
                    };
                    const unsigned sum = at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1);
                    level.rgba[destination + channel] = static_cast<std::uint8_t>((sum + 2u) / 4u);
                }
            }
        }
        chain.push_back(std::move(level));
        width = nextWidth;
        height = nextHeight;
    }
    return chain;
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

const char* formatError(KTX_error_code code)
{
    return ktxErrorString(code);
}

} // namespace

int main(int argc, char** argv)
{
    Options options;
    if (!parseOptions(argc, argv, options)) {
        return 1;
    }

    const bool uastc = options.format == "uastc";
    const bool etc1s = options.format == "etc1s";
    const bool r8 = options.format == "r8";
    if (!uastc && !etc1s && !r8 && options.format != "rgba8") {
        std::fprintf(stderr, "unknown format '%s'\n", options.format.c_str());
        return 1;
    }
    if (options.width < 4 || options.height < 4) {
        std::fprintf(stderr, "KTX2 fixtures use at least 4x4 textures\n");
        return 1;
    }

    std::ifstream input(options.input, std::ios::binary);
    if (!input) {
        std::fprintf(stderr, "cannot open '%s'\n", options.input.string().c_str());
        return 1;
    }
    const std::size_t baseBytes =
        static_cast<std::size_t>(options.width) * options.height * 4u;
    std::vector<std::uint8_t> rgba(baseBytes);
    input.read(reinterpret_cast<char*>(rgba.data()), static_cast<std::streamsize>(baseBytes));
    if (!input || static_cast<std::size_t>(input.gcount()) != baseBytes) {
        std::fprintf(stderr, "'%s' does not hold %ux%u RGBA8 pixels\n",
            options.input.string().c_str(), options.width, options.height);
        return 1;
    }

    const std::vector<Level> chain = buildChain(rgba, options.width, options.height, options.mips);

    ktxTextureCreateInfo info{};
    info.vkFormat = r8 ? 9u : (options.srgb ? 43u : 37u);
    info.baseWidth = options.width;
    info.baseHeight = options.height;
    info.baseDepth = 1;
    info.numDimensions = 2;
    info.numLevels = static_cast<ktx_uint32_t>(chain.size());
    info.numLayers = 1;
    info.numFaces = 1;
    info.isArray = KTX_FALSE;
    info.generateMipmaps = KTX_FALSE;

    ktxTexture2* raw = nullptr;
    KTX_error_code result =
        ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &raw);
    if (result != KTX_SUCCESS || !raw) {
        std::fprintf(stderr, "ktxTexture2_Create failed: %s\n", formatError(result));
        return 1;
    }
    std::unique_ptr<ktxTexture2, TextureDeleter> texture(raw);

    for (std::uint32_t level = 0; level < chain.size(); ++level) {
        const Level& source = chain[level];
        std::vector<std::uint8_t> pixels;
        if (r8) {
            pixels.resize(static_cast<std::size_t>(source.width) * source.height);
            for (std::size_t index = 0; index < pixels.size(); ++index) {
                pixels[index] = source.rgba[index * 4u];
            }
        } else {
            pixels = source.rgba;
        }
        result = ktxTexture_SetImageFromMemory(ktxTexture(texture.get()), level, 0, 0,
            pixels.data(), static_cast<ktx_size_t>(pixels.size()));
        if (result != KTX_SUCCESS) {
            std::fprintf(stderr, "level %u upload failed: %s\n", level, formatError(result));
            return 1;
        }
    }

    if (uastc || etc1s) {
        ktxBasisParams params{};
        params.structSize = sizeof(params);
        params.uastc = uastc ? KTX_TRUE : KTX_FALSE;
        params.threadCount = 1;
        params.compressionLevel = 2;
        params.qualityLevel = std::clamp<std::uint32_t>(options.quality, 1u, 255u);
        params.normalMap = options.normal ? KTX_TRUE : KTX_FALSE;
        result = ktxTexture2_CompressBasisEx(texture.get(), &params);
        if (result != KTX_SUCCESS) {
            std::fprintf(stderr, "BasisU encoding failed: %s\n", formatError(result));
            return 1;
        }
    }

    result = ktxTexture_WriteToNamedFile(ktxTexture(texture.get()), options.output.string().c_str());
    if (result != KTX_SUCCESS) {
        std::fprintf(stderr, "writing '%s' failed: %s\n",
            options.output.string().c_str(), formatError(result));
        return 1;
    }
    return 0;
}
