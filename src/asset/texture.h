#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mr::asset {

struct TextureData
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

bool loadBmp(const std::string& path, TextureData& texture, std::string& error);

}
