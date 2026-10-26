#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mr {

// Post-processing constants shared with the shaders. The CPU copies below are
// the reference the unit tests pin down, so shaders/*.slang and this header
// cannot drift more than the shape of the expressions themselves (the same
// arrangement render/oit.h uses for the OIT weight).
inline constexpr std::uint32_t kBloomLevelCount = 6;
// Knee as a fraction of the threshold, matching bloom_prefilter.slang.
inline constexpr float kBloomKneeScale = 0.6f;
// Relative and absolute contrast thresholds from the FXAA early-out.
inline constexpr float kFxaaEdgeThreshold = 1.0f / 6.0f;
inline constexpr float kFxaaEdgeThresholdMin = 1.0f / 12.0f;
// Maximum step along the edge direction, in source texels.
inline constexpr float kFxaaSpanMax = 8.0f;

namespace bloom {

// Level 0 is half the source resolution and every further level halves again.
// Both dimensions clamp to one texel so small windows still build the chain.
inline std::uint32_t levelSize(std::uint32_t size, std::uint32_t level)
{
    return std::max<std::uint32_t>(1u, size >> (1u + level));
}

inline float kneeFor(float threshold)
{
    return threshold * kBloomKneeScale;
}

// Reference copy of the soft-knee threshold in bloom_prefilter.slang: nothing
// below threshold - knee, a quadratic ramp inside the knee, linear at full
// weight above threshold + knee, returned as a multiplier on the colour.
inline float contribution(float luma, float threshold, float knee)
{
    const float clampedKnee = std::max(knee, 1.0e-6f);
    const float soft = std::clamp(luma - threshold + clampedKnee, 0.0f, 2.0f * clampedKnee);
    const float softSquared = soft * soft / (4.0f * clampedKnee);
    return std::max(softSquared, luma - threshold) / std::max(luma, 1.0e-6f);
}

}

namespace fxaa {

inline float luma(const glm::vec3& rgb)
{
    return 0.299f * rgb.r + 0.587f * rgb.g + 0.114f * rgb.b;
}

// Reference copy of the direction math in fxaa.slang: the corner-luma cross
// gives the edge direction and the reduction term keeps near-flat diagonals
// from producing huge steps. The result is in source texels, span-clamped and
// not yet divided by the target size.
inline glm::vec2 direction(float lumaNW, float lumaNE, float lumaSW, float lumaSE)
{
    glm::vec2 dir(
        -((lumaNW + lumaNE) - (lumaSW + lumaSE)),
        (lumaNW + lumaSW) - (lumaNE + lumaSE));
    const float reduce =
        std::max((lumaNW + lumaNE + lumaSW + lumaSE) * (1.0f / 32.0f), 1.0f / 128.0f);
    const float rcpMin = 1.0f / (std::min(std::abs(dir.x), std::abs(dir.y)) + reduce);
    dir = dir * rcpMin;
    dir.x = std::clamp(dir.x, -kFxaaSpanMax, kFxaaSpanMax);
    dir.y = std::clamp(dir.y, -kFxaaSpanMax, kFxaaSpanMax);
    return dir;
}

// Relative contrast below which the shader writes the centre sample unchanged.
inline bool belowThreshold(float lumaMin, float lumaMax)
{
    return lumaMax - lumaMin < std::max(kFxaaEdgeThresholdMin, lumaMax * kFxaaEdgeThreshold);
}

}

}