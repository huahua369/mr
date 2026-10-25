#pragma once

#include "gltf.h"

#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>

namespace mr::asset {

// Policies frozen in docs/implementation-checklist.md (M3-03).
constexpr std::uint32_t kMaxMorphTargetsPerPrimitive = 16;
constexpr std::uint64_t kMaxMorphDeltaFloat4s = 2ull << 20;
constexpr std::uint32_t kNoMorphOffset = 0xffffffffu;

// glTF leaves weights > 1 to the renderer. Clamping each to [0, 1] and
// dividing the slice by its sum keeps the CPU reference and the shader in
// agreement, and never amplifies a target past its own shape.
void normalizeMorphWeights(const float* source, std::size_t count, float* destination);

// CPU reference for the vertex shader morph. `vertexIndex` is local to the
// geometry range (SV_VertexID - vertexBase on the GPU) and `weights` holds
// morph.targetCount entries. Morph is applied before skinning.
glm::vec3 applyMorphPosition(
    const Vertex& vertex,
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights);
glm::vec3 applyMorphNormal(
    const Vertex& vertex,
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights);
glm::vec4 applyMorphTangent(
    const Vertex& vertex,
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights);

// Weight-independent conservative AABB: the base box unioned with every target
// displaced to weight 1, so culling and shadow fitting never shrink mid-pose.
bool computeMorphBounds(
    const Vertex* vertices,
    const MorphGeometry& morph,
    glm::vec3& boundsMin,
    glm::vec3& boundsMax);

// AABB of the position deltas alone, used to expand the per-joint influence
// boxes of primitives that are both skinned and morphed.
void morphDeltaBounds(
    const MorphGeometry& morph,
    glm::vec3& deltaMin,
    glm::vec3& deltaMax);

}
