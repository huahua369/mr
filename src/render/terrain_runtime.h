#pragma once

// Runtime state for the one M22 terrain: CPU data, GPU maps and buffers, and
// the worker state for asynchronous layer texture decode.

#include "asset/gltf.h"
#include "gpu/resources.h"
#include "render/mip.h"
#include "render/terrain.h"

#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace mr {

struct TerrainDecodeState
{
    // Filled by the worker: full CPU mip chains ready to upload, and the
    // reason a layer fell back to its neutral texture.
    std::array<std::vector<MipLevel>, 4> albedoMips;
    std::array<std::vector<MipLevel>, 4> normalMips;
    std::array<std::string, 4> albedoError;
    std::array<std::string, 4> normalError;
    std::array<bool, 4> albedoRequested{};
    std::array<bool, 4> normalRequested{};
    std::thread thread;
    std::atomic<bool> done{ false };
    bool started = false;
};

struct TerrainRuntime
{
    std::uint32_t id = 0;
    terrain::Data data;
    std::uint32_t visible = 1;
    std::uint32_t castShadows = 1;
    float lodBias = 0.0f;

    gpu::Texture heightTexture;
    gpu::Texture splatTexture;
    std::array<gpu::Texture, terrain::kMaxLayers> albedoTextures;
    std::array<gpu::Texture, terrain::kMaxLayers> normalTextures;
    std::array<bool, terrain::kMaxLayers> hasNormal{};
    std::array<bool, terrain::kMaxLayers> albedoDecoded{};
    std::array<bool, terrain::kMaxLayers> normalDecoded{};

    gpu::Buffer vertexBuffer;
    gpu::Buffer indexBuffer;
    std::uint32_t indexCount = 0;

    // Resident GPU bytes (height, splat, decoded layers, geometry) for the
    // resident-memory line. Grows as asynchronous layer textures arrive.
    std::size_t residentBytes = 0;
    std::size_t geometryBytes = 0;

    std::unique_ptr<TerrainDecodeState> decode;
};

} // namespace mr
