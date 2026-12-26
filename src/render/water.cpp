#include "render/water.h"

#include <algorithm>
#include <cmath>

namespace mr::water {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

bool finite3(const glm::vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float clampCoord(float v)
{
    return std::clamp(v, -kMaxCoordinate, kMaxCoordinate);
}

glm::vec2 clampFlow(float x, float z)
{
    const float length = std::sqrt(x * x + z * z);
    if (!std::isfinite(length) || length <= kMaxFlow) {
        return glm::vec2(x, z);
    }
    return glm::vec2(x, z) * (kMaxFlow / length);
}

struct WavePhase
{
    float amp = 0.0f;
    float k = 0.0f;
    float advect = 0.0f;
    glm::vec2 dir{ 1.0f, 0.0f };
    glm::vec2 perp{ 0.0f, 1.0f };
};

WavePhase makeWavePhase(const Desc& desc, const Params& params, glm::vec2 wind)
{
    WavePhase phase;
    if ((desc.flags & kFlagWaves) == 0u || params.waveHeight <= 0.0f) {
        return phase;
    }
    phase.amp = params.waveHeight;
    phase.k = kTwoPi / desc.waveLength;
    const glm::vec2 flow = clampFlow(params.flowX, params.flowZ);
    const glm::vec2 advection = flow + 0.25f * wind;
    const float length = std::sqrt(advection.x * advection.x +
        advection.y * advection.y);
    if (length > 1.0e-5f) {
        phase.dir = advection / length;
    }
    phase.perp = glm::vec2(-phase.dir.y, phase.dir.x);
    // wave_speed == 0 freezes the analytic phase regardless of flow / wind.
    phase.advect = params.waveSpeed > 0.0f
        ? params.waveSpeed + ((desc.flags & kFlagFlow) != 0u
            ? glm::dot(flow, phase.dir) : 0.0f) +
            0.25f * glm::dot(wind, phase.dir)
        : 0.0f;
    return phase;
}

} // namespace

bool validateDesc(const Desc& desc, std::string& error)
{
    if (desc.reserved != 0u) {
        error = "reserved must be zero";
        return false;
    }
    if ((desc.flags & ~kAllFlags) != 0u) {
        error = "unknown water flags";
        return false;
    }
    const float bounds[4] = { desc.minX, desc.minZ, desc.maxX, desc.maxZ };
    for (float value : bounds) {
        if (!std::isfinite(value)) {
            error = "XZ bounds must be finite";
            return false;
        }
    }
    const float minX = clampCoord(desc.minX);
    const float minZ = clampCoord(desc.minZ);
    const float maxX = clampCoord(desc.maxX);
    const float maxZ = clampCoord(desc.maxZ);
    if (!(maxX > minX) || !(maxZ > minZ)) {
        error = "max_x > min_x and max_z > min_z are required after clamping";
        return false;
    }
    if (!std::isfinite(desc.level) || !std::isfinite(desc.bedHeight)) {
        error = "level and bed_height must be finite";
        return false;
    }
    if (!std::isfinite(desc.flowX) || !std::isfinite(desc.flowZ) ||
        !std::isfinite(desc.waveHeight) || !std::isfinite(desc.waveLength) ||
        !std::isfinite(desc.waveSpeed) || !std::isfinite(desc.absorption) ||
        !std::isfinite(desc.roughness) || !std::isfinite(desc.refraction) ||
        !std::isfinite(desc.foamWidth) || !std::isfinite(desc.foamIntensity) ||
        !finite3(desc.shallowColor) || !finite3(desc.deepColor)) {
        error = "water descriptor scalars and colours must be finite";
        return false;
    }
    if (desc.waveLength < 0.5f || desc.waveLength > 1000.0f) {
        error = "wave_length must be within [0.5, 1000]";
        return false;
    }
    return true;
}

Desc clampDesc(const Desc& desc)
{
    Desc result = desc;
    result.minX = clampCoord(desc.minX);
    result.minZ = clampCoord(desc.minZ);
    result.maxX = clampCoord(desc.maxX);
    result.maxZ = clampCoord(desc.maxZ);
    result.level = clampCoord(desc.level);
    result.bedHeight = clampCoord(desc.bedHeight);
    const glm::vec2 flow = clampFlow(desc.flowX, desc.flowZ);
    result.flowX = flow.x;
    result.flowZ = flow.y;
    result.waveHeight = std::clamp(desc.waveHeight, 0.0f, kMaxWaveHeight);
    result.waveLength = std::clamp(desc.waveLength, 0.5f, 1000.0f);
    result.waveSpeed = std::clamp(desc.waveSpeed, 0.0f, kMaxFlow);
    result.shallowColor = glm::max(desc.shallowColor, glm::vec3(0.0f));
    result.deepColor = glm::max(desc.deepColor, glm::vec3(0.0f));
    result.absorption = std::clamp(desc.absorption, 0.0f, kMaxAbsorption);
    result.roughness = std::clamp(desc.roughness, 0.0f, 1.0f);
    result.refraction = std::clamp(desc.refraction, 0.0f, 1.0f);
    result.foamWidth = std::clamp(desc.foamWidth, 0.0f, 20.0f);
    result.foamIntensity = std::clamp(desc.foamIntensity, 0.0f, 1.0f);
    return result;
}

bool validateParams(const Params& params, std::string& error)
{
    const float scalars[7] = {
        params.level, params.flowX, params.flowZ, params.waveHeight,
        params.waveSpeed, params.foamIntensity, params.roughness
    };
    for (float value : scalars) {
        if (!std::isfinite(value)) {
            error = "water parameters must be finite";
            return false;
        }
    }
    return true;
}

Params clampParams(const Params& params)
{
    Params result = params;
    result.level = clampCoord(params.level);
    const glm::vec2 flow = clampFlow(params.flowX, params.flowZ);
    result.flowX = flow.x;
    result.flowZ = flow.y;
    result.waveHeight = std::clamp(params.waveHeight, 0.0f, kMaxWaveHeight);
    result.waveSpeed = std::clamp(params.waveSpeed, 0.0f, kMaxFlow);
    result.foamIntensity = std::clamp(params.foamIntensity, 0.0f, 1.0f);
    result.roughness = std::clamp(params.roughness, 0.0f, 1.0f);
    return result;
}

Params initialParams(const Desc& desc)
{
    Params params;
    params.visible = 1u;
    params.level = desc.level;
    params.flowX = desc.flowX;
    params.flowZ = desc.flowZ;
    params.waveHeight = desc.waveHeight;
    params.waveSpeed = desc.waveSpeed;
    params.foamIntensity = desc.foamIntensity;
    params.roughness = desc.roughness;
    return clampParams(params);
}

float waveHeightAt(const Desc& desc, const Params& params, float x, float z,
    float time, glm::vec2 wind)
{
    const WavePhase phase = makeWavePhase(desc, params, wind);
    if (phase.amp <= 0.0f) {
        return 0.0f;
    }
    const glm::vec2 p(x, z);
    const float theta1 = glm::dot(p, phase.dir) * phase.k -
        time * phase.advect * phase.k;
    const float theta2 = glm::dot(p, phase.perp) * (phase.k * 1.7f) -
        time * phase.advect * phase.k * 0.63f;
    return phase.amp * (0.7f * std::sin(theta1) + 0.3f * std::sin(theta2));
}

glm::vec3 waveNormalAt(const Desc& desc, const Params& params, float x, float z,
    float time, glm::vec2 wind)
{
    const WavePhase phase = makeWavePhase(desc, params, wind);
    if (phase.amp <= 0.0f) {
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }
    const glm::vec2 p(x, z);
    const float theta1 = glm::dot(p, phase.dir) * phase.k -
        time * phase.advect * phase.k;
    const float theta2 = glm::dot(p, phase.perp) * (phase.k * 1.7f) -
        time * phase.advect * phase.k * 0.63f;
    const float d1 = phase.amp * 0.7f * phase.k * std::cos(theta1);
    const float d2 = phase.amp * 0.3f * (phase.k * 1.7f) * std::cos(theta2);
    const float dhdx = d1 * phase.dir.x + d2 * phase.perp.x;
    const float dhdz = d1 * phase.dir.y + d2 * phase.perp.y;
    return glm::normalize(glm::vec3(-dhdx, 1.0f, -dhdz));
}

Sample sampleAt(const Desc& desc, const Params& params, float x, float z,
    float bed, float time, glm::vec2 wind)
{
    Sample result;
    if (params.visible == 0u || x < desc.minX || x > desc.maxX ||
        z < desc.minZ || z > desc.maxZ) {
        return result;
    }
    const float surfaceY = params.level +
        waveHeightAt(desc, params, x, z, time, wind);
    if (!(surfaceY > bed)) {
        return result;
    }
    result.inside = 1u;
    result.surfaceY = surfaceY;
    result.depth = surfaceY - bed;
    result.normal = waveNormalAt(desc, params, x, z, time, wind);
    return result;
}

} // namespace mr::water
