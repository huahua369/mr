#pragma once

#include "asset/gltf.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace mr::asset {

struct Ktx2DecodeStats
{
    bool usedBc7 = false;
    // BasisU chain was shorter than the glTF chain; level 0 was transcoded to
    // RGBA8 instead so the renderer can filter the missing levels.
    bool missingMips = false;
    std::uint32_t sourceLevels = 0;
    std::uint32_t requiredLevels = 0;
    std::size_t bc7Bytes = 0;
    // Size the same image would occupy as a full RGBA8 chain.
    std::size_t rgbaEquivalentBytes = 0;
    std::uint64_t elapsedNs = 0;
};

bool isKtx2(const std::uint8_t* bytes, std::size_t size);

// Decodes a KTX2 container from memory. BasisU (UASTC/ETC1S) is transcoded to
// BC7 when allowBc7 and the file carries a complete mip chain; otherwise it
// becomes RGBA8 level 0. Native BC7 and RGBA8 are accepted as they are.
bool decodeKtx2(
    const std::uint8_t* bytes,
    std::size_t size,
    bool allowBc7,
    ImageData& image,
    Ktx2DecodeStats& stats,
    std::string& error);

}
