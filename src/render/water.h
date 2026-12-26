#pragma once

// M27 water: CPU descriptor/params/sample types, validation/clamping and the
// analytic long-wave field shared verbatim with shaders/water.slang. Nothing
// here talks to SDL, so the pure functions are unit-testable without a GPU.

#include <cstdint>
#include <string>

#include <glm/glm.hpp>

namespace mr::water {

inline constexpr std::uint32_t kMaxBodies = 8u;
inline constexpr float kMaxCoordinate = 1.0e5f;
inline constexpr float kMaxWaveHeight = 4.0f;
inline constexpr float kMaxFlow = 50.0f;
inline constexpr float kMaxAbsorption = 20.0f;

inline constexpr std::uint32_t kFlagWaves = 1u << 0;
inline constexpr std::uint32_t kFlagFlow = 1u << 1;
inline constexpr std::uint32_t kFlagFoam = 1u << 2;
inline constexpr std::uint32_t kFlagRefraction = 1u << 3;
inline constexpr std::uint32_t kFlagReflection = 1u << 4;
inline constexpr std::uint32_t kFlagReceiveShadows = 1u << 5;
inline constexpr std::uint32_t kAllFlags =
    kFlagWaves | kFlagFlow | kFlagFoam | kFlagRefraction |
    kFlagReflection | kFlagReceiveShadows;

struct Desc
{
    std::uint32_t flags = 0;
    float minX = 0.0f;
    float minZ = 0.0f;
    float maxX = 0.0f;
    float maxZ = 0.0f;
    float level = 0.0f;
    float bedHeight = 0.0f;
    float flowX = 0.0f;
    float flowZ = 0.0f;
    float waveHeight = 0.0f;
    float waveLength = 8.0f;
    float waveSpeed = 2.0f;
    glm::vec3 shallowColor{ 0.18f, 0.55f, 0.48f };
    glm::vec3 deepColor{ 0.01f, 0.09f, 0.19f };
    float absorption = 0.35f;
    float roughness = 0.12f;
    float refraction = 0.35f;
    float foamWidth = 1.2f;
    float foamIntensity = 0.6f;
    std::uint32_t reserved = 0;
};

struct Params
{
    std::uint32_t visible = 1u;
    float level = 0.0f;
    float flowX = 0.0f;
    float flowZ = 0.0f;
    float waveHeight = 0.0f;
    float waveSpeed = 2.0f;
    float foamIntensity = 0.6f;
    float roughness = 0.12f;
};

struct Sample
{
    std::uint32_t inside = 0u;
    float surfaceY = 0.0f;
    float depth = 0.0f;
    glm::vec3 normal{ 0.0f };
};

// Validates the full group before any clamping; returns false on non-finite
// values, unknown flags, inverted bounds or a non-zero reserved field.
bool validateDesc(const Desc& desc, std::string& error);
Desc clampDesc(const Desc& desc);
bool validateParams(const Params& params, std::string& error);
Params clampParams(const Params& params);

Params initialParams(const Desc& desc);

// Shared analytic long-wave field: height and upward normal at (x, z).
// The shader in shaders/water.slang evaluates the same equations in the same
// order so CPU queries and GPU vertices/faces stay phase-aligned.
float waveHeightAt(const Desc& desc, const Params& params, float x, float z,
    float time, glm::vec2 wind);
glm::vec3 waveNormalAt(const Desc& desc, const Params& params, float x, float z,
    float time, glm::vec2 wind);

// Computes the water sample against a bed height (already resolved from the
// terrain or bed_height), with the same inside predicate as the ABI.
Sample sampleAt(const Desc& desc, const Params& params, float x, float z,
    float bed, float time, glm::vec2 wind);

} // namespace mr::water
