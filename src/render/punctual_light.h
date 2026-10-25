#pragma once

#include "asset/gltf.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace mr::light {

// SceneLightsPS holds exactly this many lights; see shader_types.h. The limit
// is a render-policy decision, not an importer one: the loader keeps every
// instance so tests and logs can explain what the selection dropped.
inline constexpr std::size_t kMaxPunctualLights = 8;
// Guard for the 1/d^2 singularity and the importance denominator.
inline constexpr float kMinLightDistance = 0.5f;
inline constexpr float kMinLightDistanceSquared = 1.0e-6f;

struct Selection
{
    std::vector<asset::PunctualLight> lights;
    // Candidate index of each entry in lights, for mapping back to the scene.
    std::vector<std::size_t> indices;
    std::size_t total = 0;
    std::size_t droppedByRange = 0;
    std::size_t droppedByLimit = 0;
};

// Reference copy of punctualDistanceAttenuation() in
// shaders/include/scene_shade.slang. Point/spot intensities are candela, so the
// receiver irradiance is intensity / distance^2; a positive range applies the
// UE4 window and reaches exactly zero at the range.
inline float distanceAttenuation(float distance, float range)
{
    const float distanceSquared = std::max(distance * distance, kMinLightDistanceSquared);
    float attenuation = 1.0f / distanceSquared;
    if (range > 0.0f) {
        const float window = std::clamp(1.0f - std::pow(distance / range, 4.0f), 0.0f, 1.0f);
        attenuation *= window * window;
    }
    return attenuation;
}

// Reference copy of punctualSpotAttenuation(). Smoothstep is spelled out so
// the shader cannot hit an undefined edge when both cosines are equal.
inline float spotAttenuation(float cosAngle, float innerConeCos, float outerConeCos)
{
    const float span = std::max(innerConeCos - outerConeCos, 1.0e-4f);
    const float t = std::clamp((cosAngle - outerConeCos) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Rank by the peak irradiance the light can deliver to the framed geometry.
// Directional lights have no position, so they take the 0.5 m floor and are
// ranked by intensity. Lights whose range cannot reach the scene bounds are
// worth nothing and get score 0.
inline float importance(
    const asset::PunctualLight& light,
    const glm::vec3& boundsMin,
    const glm::vec3& boundsMax)
{
    float nearDistance = 0.0f;
    if (light.type != asset::LightType::Directional) {
        const glm::vec3 closest = glm::clamp(light.position, boundsMin, boundsMax);
        nearDistance = glm::length(light.position - closest);
        if (light.range > 0.0f && nearDistance > light.range) {
            return 0.0f;
        }
    }
    const float distance = std::max(nearDistance, kMinLightDistance);
    return light.intensity / (distance * distance);
}

inline Selection selectPunctualLights(
    const std::vector<asset::PunctualLight>& candidates,
    const glm::vec3& boundsMin,
    const glm::vec3& boundsMax,
    std::size_t maxLights)
{
    Selection selection;
    selection.total = candidates.size();

    struct Scored
    {
        float score;
        std::size_t index;
    };
    std::vector<Scored> scored;
    scored.reserve(candidates.size());
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        const float score = importance(candidates[index], boundsMin, boundsMax);
        if (!(score > 0.0f) || !std::isfinite(score)) {
            ++selection.droppedByRange;
            continue;
        }
        scored.push_back(Scored{ score, index });
    }

    // Ties keep import order so the selected set is deterministic across runs.
    std::stable_sort(scored.begin(), scored.end(), [](const Scored& left, const Scored& right) {
        return left.score > right.score;
    });

    const std::size_t keep = std::min(maxLights, scored.size());
    selection.lights.reserve(keep);
    selection.indices.reserve(keep);
    for (std::size_t index = 0; index < keep; ++index) {
        selection.lights.push_back(candidates[scored[index].index]);
        selection.indices.push_back(scored[index].index);
    }
    selection.droppedByLimit = scored.size() - keep;
    return selection;
}

}
