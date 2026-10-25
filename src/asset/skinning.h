#pragma once

#include "gltf.h"

#include <cstddef>
#include <vector>

#include <glm/glm.hpp>

namespace mr::asset {

constexpr std::size_t kMaxSkinJoints = 1024;
constexpr std::size_t kMaxPaletteMatrices = 65536;

// Builds M_j = world(joint_j) * inverseBind_j for one skin. Returns false when
// the skin index, node transforms or joint indices cannot be used.
bool computeSkinPalette(
    const Scene& scene,
    const std::vector<glm::mat4>& nodeWorld,
    int skinIndex,
    std::vector<glm::mat4>& palette);

// Conservative world AABB of one skinned primitive: every joint's influenced
// local AABB transformed by its palette matrix and unioned.
bool computeSkinnedBounds(
    const Primitive& primitive,
    const std::vector<glm::mat4>& palette,
    glm::vec3& boundsMin,
    glm::vec3& boundsMax);
bool computeSkinnedBounds(
    const Primitive& primitive,
    const glm::mat4* palette,
    std::size_t paletteSize,
    glm::vec3& boundsMin,
    glm::vec3& boundsMax);

// CPU reference of the linear blend skinning performed by the vertex shader.
glm::vec3 skinPosition(const Vertex& vertex, const std::vector<glm::mat4>& palette);
glm::vec3 skinNormal(const Vertex& vertex, const std::vector<glm::mat4>& palette);
glm::vec4 skinTangent(const Vertex& vertex, const std::vector<glm::mat4>& palette);

}
