#include "asset/texture.h"

#include <SDL3/SDL_surface.h>

#include <cstring>

namespace mr::asset {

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
