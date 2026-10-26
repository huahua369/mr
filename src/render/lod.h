#pragma once

#include "asset/gltf.h"
#include "render/camera.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mr::lod {

// LOD selection reference math shared with shaders/cull.slang. The copies below
// are what mr_render pins down value by value, so the compute evaluator and the
// draw list cannot drift more than the shape of the expressions themselves (the
// arrangement render/post.h uses for the bloom and FXAA constants).
inline constexpr std::size_t kMaxLevels = asset::kLodMaxLevels;
inline constexpr const float* kDefaultCoverage = asset::kLodDefaultCoverage;

// Half-angle tangent of the projection the viewer renders with. Both the auto
// framing distance and the coverage metric take the vertical angle, so a chain
// picks the same level at any window width.
inline float tanHalfFov(float degrees)
{
    return std::tan(glm::radians(degrees) * 0.5f);
}

inline float tanHalfFovY()
{
    return tanHalfFov(kCameraFovYDegrees);
}

struct Sphere
{
    glm::vec3 center{ 0.0f };
    float radius = 0.0f;
};

// Bounding sphere of a world AABB. The radius reaches the box corners, so the
// sphere always contains the geometry it was built from.
inline Sphere sphereFromBounds(const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    Sphere sphere;
    sphere.center = (boundsMin + boundsMax) * 0.5f;
    sphere.radius = 0.5f * glm::length(boundsMax - boundsMin);
    return sphere;
}

// Fraction of the viewport height the sphere spans once projected: the projected
// diameter over the viewport height would be 2 * radius / (distance * tan), and
// the factor of two is folded into the authored thresholds instead of the
// comparison. Distance and radius both use sqrt on the CPU and in the shader;
// rsqrt or length() would approximate the reciprocal root and flip decisions
// right where a chain changes level.
inline float screenCoverage(const Sphere& sphere, const glm::vec3& cameraPosition, float tanHalfAngle)
{
    const glm::vec3 offset = sphere.center - cameraPosition;
    const float distance = std::sqrt(glm::dot(offset, offset));
    const float extent = distance * tanHalfAngle;
    if (!(extent > 0.0f)) {
        // Camera at the centre of the sphere: as close as a chain can get, so
        // the highest quality level, whatever the authored thresholds say.
        return std::numeric_limits<float>::max();
    }
    return sphere.radius / extent;
}

// Level a chain draws at the given coverage, or -1 when the chain is too small
// to be worth drawing. `maxLevel` clamps which levels are candidates and moves
// the cull floor to that level's bound, which is why --lod-max-level 0 still
// drops a far chain instead of always drawing level 0. Thresholds are expected
// to descend with the level; the comparison is >= so a coverage exactly on a
// bound keeps the finer level.
inline int selectLevel(
    float coverage,
    const float* thresholds,
    std::uint32_t levelCount,
    std::uint32_t maxLevel)
{
    if (thresholds == nullptr || levelCount == 0) {
        return 0;
    }
    const std::uint32_t limit = levelCount - 1u < maxLevel ? levelCount : maxLevel + 1u;
    for (std::uint32_t level = 0; level < limit; ++level) {
        if (coverage >= thresholds[level]) {
            return static_cast<int>(level);
        }
    }
    return -1;
}

}
