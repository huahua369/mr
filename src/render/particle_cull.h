#pragma once

// M23 follow-up: conservative per-emitter world bounds for frustum culling.
// The shader expansion in shaders/particle.slang is the authority; these
// bounds must cover every emitted corner so a culled emitter can never
// contribute a pixel:
//   billboard: corner (+-0.5, +-0.5) * size rotated in the camera plane ->
//              offsets reach 0.5 * sqrt(2) * size around the particle position;
//   stretch:   side * (+-0.5 * size) + dir * (+-0.5 * stretch) with
//              stretch = size + speed * 0.03 and orthogonal side / dir ->
//              offsets reach 0.5 * sqrt(size^2 + stretch^2).
// A tiny margin covers the shader's +1e-5 side-vector guard and float rounding.
// Empty emitters and non-finite particles answer false ("do not cull").

#include "render/frustum.h"
#include "render/particle.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mr::particle {

inline bool emitterBounds(const Emitter& emitter, glm::vec3& boundsMin, glm::vec3& boundsMax)
{
    const std::vector<Particle>& items = emitter.particles;
    if (items.empty()) {
        return false;
    }
    const bool stretch = (emitter.desc.flags & kFlagStretch) != 0u;
    glm::vec3 low(std::numeric_limits<float>::infinity());
    glm::vec3 high(-std::numeric_limits<float>::infinity());
    for (const Particle& item : items) {
        const float t = glm::clamp(item.age / std::max(item.lifetime, 1.0e-5f), 0.0f, 1.0f);
        const float size = item.sizeStart + (item.sizeEnd - item.sizeStart) * t;
        float radius;
        if (stretch) {
            const float speed = glm::length(item.velocity);
            const float stretchLength = size + speed * 0.03f;
            radius = 0.5f * std::sqrt(size * size + stretchLength * stretchLength);
        } else {
            radius = 0.5f * std::sqrt(2.0f) * size;
        }
        radius = radius * 1.0001f + 1.0e-4f;
        if (!(radius >= 0.0f) || !std::isfinite(radius) ||
            !std::isfinite(item.position.x) || !std::isfinite(item.position.y) ||
            !std::isfinite(item.position.z)) {
            return false;
        }
        low = glm::min(low, item.position - glm::vec3(radius));
        high = glm::max(high, item.position + glm::vec3(radius));
    }
    if (!std::isfinite(low.x) || !std::isfinite(low.y) || !std::isfinite(low.z) ||
        !std::isfinite(high.x) || !std::isfinite(high.y) || !std::isfinite(high.z)) {
        return false;
    }
    boundsMin = low;
    boundsMax = high;
    return true;
}

// True when the emitter may draw: an empty or non-finite emitter is never
// culled, every other emitter is tested through its conservative AABB.
inline bool emitterVisible(const Emitter& emitter, const Frustum& frustum)
{
    glm::vec3 boundsMin;
    glm::vec3 boundsMax;
    if (!emitterBounds(emitter, boundsMin, boundsMax)) {
        return true;
    }
    return frustum.intersects(boundsMin, boundsMax);
}

} // namespace mr::particle
