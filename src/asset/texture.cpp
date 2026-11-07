#include "asset/texture.h"

#include "asset/gltf.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>

#include <stb_image.h>

#include <cstdint>
#include <cstring>

namespace mr::asset {

namespace {

constexpr std::uint32_t kMaxImageDimension = 8192;

}

bool loadImageFile(const std::string& path, ImageData& image, std::string& error)
{
    std::size_t byteCount = 0;
    void* bytes = SDL_LoadFile(path.c_str(), &byteCount);
    if (!bytes || byteCount == 0) {
        SDL_free(bytes);
        error = "could not be read";
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    if (!stbi_info_from_memory(
            static_cast<const unsigned char*>(bytes),
            static_cast<int>(byteCount),
            &width,
            &height,
            &channels)) {
        // stb_image's BMP reader does not accept every BMP variant the assets
        // use (the checker fixture is one of them). SDL's BMP loader covers the
        // remaining palette and header shapes, so a BMP gets a second chance
        // before the file is declared unsupported.
        SDL_Surface* surface = SDL_LoadBMP(path.c_str());
        if (surface) {
            SDL_Surface* rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
            SDL_DestroySurface(surface);
            if (rgba) {
                image = ImageData{};
                image.width = static_cast<std::uint32_t>(rgba->w);
                image.height = static_cast<std::uint32_t>(rgba->h);
                image.rgba.resize(
                    static_cast<std::size_t>(image.width) * image.height * 4u);
                const auto* pixels = static_cast<const std::uint8_t*>(rgba->pixels);
                for (std::uint32_t row = 0; row < image.height; ++row) {
                    std::memcpy(
                        image.rgba.data() + static_cast<std::size_t>(row) *
                            image.width * 4u,
                        pixels + static_cast<std::size_t>(row) * rgba->pitch,
                        static_cast<std::size_t>(image.width) * 4u);
                }
                image.format = ImageFormat::Rgba8;
                SDL_DestroySurface(rgba);
                SDL_free(bytes);
                return true;
            }
            SDL_DestroySurface(rgba);
        }
        SDL_free(bytes);
        error = "not a supported PNG/JPEG/BMP image";
        return false;
    }
    if (width <= 0 || height <= 0 ||
        static_cast<std::uint64_t>(width) > kMaxImageDimension ||
        static_cast<std::uint64_t>(height) > kMaxImageDimension) {
        SDL_free(bytes);
        error = "unsupported dimensions " + std::to_string(width) + "x" +
            std::to_string(height) + " (limit 8192)";
        return false;
    }

    unsigned char* pixels = stbi_load_from_memory(
        static_cast<const unsigned char*>(bytes),
        static_cast<int>(byteCount),
        &width,
        &height,
        &channels,
        4);
    if (!pixels) {
        error = "could not be decoded: " +
            std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown error");
        SDL_free(bytes);
        return false;
    }

    image = ImageData{};
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.rgba.assign(
        pixels,
        pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
    image.format = ImageFormat::Rgba8;
    stbi_image_free(pixels);
    SDL_free(bytes);
    return true;
}

bool loadBmp(const std::string& path, TextureData& texture, std::string& error)
{
    SDL_Surface* surface = SDL_LoadBMP(path.c_str());
    if (!surface) {
        error = "SDL_LoadBMP failed for " + path + ": " + SDL_GetError();
        return false;
    }

    SDL_Surface* rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(surface);
    if (!rgba) {
        error = "SDL_ConvertSurface failed for " + path + ": " + SDL_GetError();
        return false;
    }

    texture.width = static_cast<std::uint32_t>(rgba->w);
    texture.height = static_cast<std::uint32_t>(rgba->h);
    texture.rgba.resize(static_cast<size_t>(texture.width) * texture.height * 4);

    const auto* source = static_cast<const std::uint8_t*>(rgba->pixels);
    for (std::uint32_t y = 0; y < texture.height; ++y) {
        std::memcpy(
            texture.rgba.data() + static_cast<size_t>(y) * texture.width * 4,
            source + static_cast<size_t>(y) * rgba->pitch,
            static_cast<size_t>(texture.width) * 4);
    }

    SDL_DestroySurface(rgba);
    return true;
}

}
