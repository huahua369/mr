#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace mr {

// Weight bounds and the depth scale both live here so the C++ reference copy
// and shaders/include/scene_shade.slang::oitWeight() cannot drift by more than
// the shape of the expression itself.
inline constexpr float kOitWeightMin = 2.0e-4f;
inline constexpr float kOitWeightMax = 1.0f;
// Floor for scenes whose bounds collapse to a point.
inline constexpr float kOitDepthRangeMin = 1.0f;

namespace oit {

struct Layer
{
    glm::vec3 color;
    float alpha;
    float viewDistance;
};

// The weight must discriminate between layers inside the visible span, so the
// scale is derived from the framed camera rather than fixed in world units: the
// camera sits cameraDistance away from a scene of sceneRadius, which puts every
// drawn surface inside [D-R, D+R].
inline float depthRange(float cameraDistance, float sceneRadius)
{
    return std::max(kOitDepthRangeMin, cameraDistance + sceneRadius);
}

// Reference copy of oitWeight() in shaders/include/scene_shade.slang.
inline float weight(float alpha, float viewDistance, float depthRange)
{
    const float zb = std::clamp(viewDistance / std::max(depthRange, 1.0e-3f), 0.0f, 1.0f);
    const float alphaTerm = std::pow(std::clamp(alpha, 0.0f, 1.0f) * 0.9f + 0.1f, 3.0f);
    const float depthTerm = 1.0f / (0.1f + zb * zb);
    return std::clamp(alphaTerm * depthTerm * 0.1f, kOitWeightMin, kOitWeightMax);
}

// The two additive render targets: rgba = (color * alpha * w, alpha * w) and
// rg = (w, ln(1 - alpha)).
struct Accumulation
{
    glm::vec3 colorSum{ 0.0f };
    float alphaSum = 0.0f;
    float weightSum = 0.0f;
    float logRevealage = 0.0f;

    void add(const Layer& layer, float depthRange)
    {
        const float alpha = std::clamp(layer.alpha, 0.0f, 1.0f);
        const float w = weight(alpha, layer.viewDistance, depthRange);
        colorSum += layer.color * (alpha * w);
        alphaSum += alpha * w;
        weightSum += w;
        logRevealage += std::log(1.0f - std::min(alpha, 0.999f));
    }

    // Exact sorted-blending coverage: the product of (1 - alpha) turns into a
    // sum under the logarithm, so it survives additive accumulation.
    [[nodiscard]] float coverage() const
    {
        return 1.0f - std::exp(std::max(logRevealage, -30.0f));
    }

    // Over an already-drawn background. The colour is a weight-averaged
    // premultiplied value rescaled to the exact coverage, which makes a single
    // layer equal to SRC_ALPHA blending and an equal-coloured stack equal to
    // sorted blending. The pixel test checks both properties.
    [[nodiscard]] glm::vec3 resolve(const glm::vec3& background) const
    {
        if (weightSum <= 0.0f || alphaSum <= 0.0f) {
            return background;
        }
        const float alphaEstimate = std::max(alphaSum / weightSum, 1.0e-6f);
        const float coverageValue = coverage();
        return (colorSum / weightSum) * (coverageValue / alphaEstimate) +
            background * (1.0f - coverageValue);
    }
};

}
}
