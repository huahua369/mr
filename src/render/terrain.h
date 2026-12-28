#pragma once

// CPU terrain data (M22): height field sampling, splat weights, ray casts and
// the fixed ring clipmap geometry the terrain vertex shaders displace. The
// renderer owns the GPU copies; nothing here talks to SDL.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace mr::terrain {

inline constexpr std::uint32_t kMaxHeight = 2048u;
inline constexpr std::uint32_t kMaxSplat = 1024u;
inline constexpr std::uint32_t kMaxLayers = 4u;
inline constexpr std::uint32_t kMaxCount = 1u;
inline constexpr std::uint32_t kClipmapLevels = 5u;
inline constexpr std::uint32_t kRingCells = 16u;
inline constexpr std::uint32_t kBlockCells = 8u;

struct Desc
{
    std::uint32_t heightWidth = 0;
    std::uint32_t heightHeight = 0;
    std::uint32_t splatWidth = 0;
    std::uint32_t splatHeight = 0;
    std::uint32_t layerCount = 0;
    float spacing = 1.0f;
    float originX = 0.0f;
    float originZ = 0.0f;
    std::vector<float> heights;
    std::vector<std::uint8_t> splat;
    std::array<std::string, kMaxLayers> albedoPaths;
    std::array<std::string, kMaxLayers> normalPaths;
    std::array<float, kMaxLayers> tiling{ 1.0f, 1.0f, 1.0f, 1.0f };
    std::array<float, kMaxLayers> roughness{ 1.0f, 1.0f, 1.0f, 1.0f };
};

// One clipmap grid vertex in level-cell coordinates relative to the snapped
// frame centre. cellSize and outerCells travel with the vertex so a single
// draw pass can mix all ring levels; outerCells is zero on the last level,
// which has no coarser neighbour to morph toward.
struct Vertex
{
    float cellX = 0.0f;
    float cellZ = 0.0f;
    float cellSize = 1.0f;
    float outerCells = 0.0f;
};

struct Block
{
    std::uint32_t level = 0;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    // Cell rectangle relative to the snapped frame centre, inclusive edges.
    float x0 = 0.0f;
    float z0 = 0.0f;
    float x1 = 0.0f;
    float z1 = 0.0f;
    float cellSize = 1.0f;
};

struct Geometry
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Block> blocks;
};

struct Result
{
    float t = 0.0f;
    glm::vec3 position{ 0.0f };
    glm::vec3 normal{ 0.0f, 1.0f, 0.0f };
    glm::vec2 uv{ 0.0f };
};

struct Data
{
    Desc desc;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
    Geometry geometry;

    float extentX() const
    {
        return static_cast<float>(desc.heightWidth - 1u) * desc.spacing;
    }
    float extentZ() const
    {
        return static_cast<float>(desc.heightHeight - 1u) * desc.spacing;
    }

    // Bilinear height at a world XZ strictly inside the terrain extent. False
    // when x/z fall outside; outHeight is untouched then.
    bool sampleHeight(float x, float z, float& outHeight) const;
    // Same lookup clamped to the border, for derivative and normal helpers.
    float sampleHeightClamped(float x, float z) const;
    glm::vec3 normalAt(float x, float z) const;

    bool raycast(const glm::vec3& origin, const glm::vec3& normalizedDirection,
        Result& out) const;
};

void buildGeometry(const Desc& desc, Geometry& geometry);

// Parses one MTR1 terrain payload (the .tbin fixture stream: a 72-byte header
// with dimensions, spacing, origin, layer count, tiling and roughness, then
// the row-major height grid and RGBA8 splat weights). Layer paths and the
// vector storage are not touched on failure; out is overwritten only when the
// whole payload validates. Refuses a bad magic, a shape outside the terrain
// limits, non-finite values and a payload whose size is not exactly the one
// the header implies.
bool parseTbin(const std::uint8_t* data, std::size_t size, Desc& out,
    std::string& error);

} // namespace mr::terrain
