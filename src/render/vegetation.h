#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace mr {

// Vertex layout shared with treegen's Vertex: position, normal, colour, uv,
// wind (x=height weight, y=phase, z=flex, w=span) and hang (x=free length / 4,
// y=per-branch phase), matching the original TreeGen wind shader contract.
struct VegetationVertex
{
    glm::vec3 position{ 0.0f };
    glm::vec3 normal{ 0.0f, 1.0f, 0.0f };
    glm::vec4 color{ 1.0f };
    glm::vec2 uv{ 0.0f };
    glm::vec4 wind{ 0.0f };
    glm::vec4 hang{ 0.0f };
};
static_assert(sizeof(VegetationVertex) == 80, "VegetationVertex drifted from 80 B");

struct VegetationDraw
{
    std::uint32_t indexOffset = 0; // offset in indices
    std::uint32_t indexCount = 0;
    bool isLeaf = false;
    bool useBark = false;
    bool useLeaf = false;
    bool useCut = false; // cut-end ring band (sawn / broken limb ends)
};

// A limb or root grid inside VegetationMesh::vertices: `rows` rings of `cols` quads from
// corner `vertexBase`. `level` is 0 trunk, 1 branch/root, 2 fork, 3 shoot (treegen-native).
struct VegetationGrid
{
    std::uint32_t vertexBase = 0;
    std::uint32_t rows = 0;
    std::uint32_t cols = 0;
    std::uint32_t level = 0;
};

// A single generated tree or herb, uploaded directly from memory (no glTF
// round trip) into the mr vegetation channel.
struct VegetationMesh
{
    std::vector<VegetationVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<VegetationDraw> draws;   // typically wood + foliage
    std::vector<VegetationGrid> grids;   // limb grids of the wood draw (LOD resampling)
    std::vector<std::uint8_t> barkTex;   // RGBA8, barkWidth * barkHeight * 4 (sRGB albedo)
    std::vector<std::uint8_t> barkAuxTex; // RGBA8, same size: r/g = normal map x/y, b = roughness, a = AO
    std::vector<std::uint8_t> barkHeightTex; // 1 byte per texel: POM height (original ORM alpha)
    std::uint32_t barkWidth = 0;
    std::uint32_t barkHeight = 0;
    std::vector<std::uint8_t> leafTex;   // RGBA8, 4-quadrant leaf atlas
    std::uint32_t leafWidth = 0;
    std::uint32_t leafHeight = 0;
    std::vector<std::uint8_t> cutTex;    // RGBA8, sawn / broken end ring atlas
    std::uint32_t cutWidth = 0;
    std::uint32_t cutHeight = 0;
    std::vector<std::uint8_t> impostorPigment; // 1024x1024 RGBA: 5x5 hemisphere albedo x coverage (204 px cells)
    std::vector<std::uint8_t> impostorDetails; // 1024x1024 RGBA: oct normal.xy, linear depth, roughness
    glm::vec4 underside{ 1.0f, 1.0f, 1.0f, 0.0f }; // rgb: underColour, a: undersideMix
    // x: leafOpacity, y: leafRoughness, z: transmission, w: barkPOM depth
    glm::vec4 material{ 1.0f, 0.57f, 1.26f, 0.88f };
    float height = 1.0f;
};

} // namespace mr
