#pragma once

#include "render/punctual_light.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <glm/glm.hpp>

namespace mr::shader {

struct SceneFrameVS
{
    glm::mat4 viewProjection;
};

// Per-instance payload for the M2-05 instancing path. It is uploaded as an
// instance-rate vertex buffer, not a constant buffer: the shaders read it as
// eight float4 attributes (model columns, then normal columns), so the byte
// layout is pinned by the pipeline vertex-attribute table in renderer.cpp and
// by the checks below rather than by a shared struct in mr_shared.slang.
// The trailing skinOffset is only read by the skinned pipelines, which index
// the palette storage buffer with it; static pipelines leave it unused.
// morphOffset indexes the morph state buffer in float4 units and is read by
// the morph pipelines as the .y of the same uint2 attribute that carries
// skinOffset; 0xffffffff means "draw the base geometry".
struct SceneDrawVS
{
    glm::mat4 model;
    glm::mat4 normalMatrix;
    std::uint32_t skinOffset = 0;
    std::uint32_t morphOffset = 0xffffffffu;
    std::uint32_t padding[2]{};
};

struct SceneFramePS
{
    glm::vec4 cameraPosition;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyAmbient;
    glm::vec4 groundAmbient;
    glm::mat4 lightViewProjection;
    glm::vec4 shadowParams;
    glm::vec4 shadowTexel;
    glm::vec4 iblParams;
    glm::vec4 oitParams;
    // x: 0 off, 1 normals, 2 material. Line debug views leave it zero so the
    // scene shader takes the untouched lighting path.
    glm::vec4 debugParams;
};

// Texture slots follow the bind order in scene_shade.slang: baseColor,
// metallicRoughness, normal, occlusion, emissive, specular, specularColor.
// uvTransformA holds (m00, m01, m10, m11) and uvTransformB holds
// (offset.x, offset.y). Identity transforms are written explicitly so the
// shader never branches on presence.
inline constexpr std::size_t kMaterialTextureSlots = 7;

// extensionParams.z bit set. The shader reads it once and keeps the original
// lighting path for materials that do not opt into an extension.
inline constexpr std::uint32_t kMaterialFlagUnlit = 1u << 0;
inline constexpr std::uint32_t kMaterialFlagIor = 1u << 1;
inline constexpr std::uint32_t kMaterialFlagSpecular = 1u << 2;

struct SceneMaterialPS
{
    glm::vec4 baseColorFactor;
    glm::vec4 emissiveFactor;
    glm::vec4 factors;
    glm::vec4 textureParams;
    // rgb: KHR_materials_specular color factor, a unused.
    glm::vec4 specularColorFactor;
    // x: KHR_materials_ior, y: KHR_materials_specular factor, z: kMaterialFlag* bits.
    glm::vec4 extensionParams;
    glm::vec4 uvTransformA[kMaterialTextureSlots];
    glm::vec4 uvTransformB[kMaterialTextureSlots];
};

// Mirrors SceneLightPS/SceneLightsPS in mr_shared.slang. type: 0 directional,
// 1 point, 2 spot; cone is (inner cosine, outer cosine) for spots.
struct SceneLightPS
{
    glm::vec4 positionRange;
    glm::vec4 directionType;
    glm::vec4 colorIntensity;
    glm::vec4 cone;
};

struct SceneLightsPS
{
    glm::vec4 counts;
    SceneLightPS lights[light::kMaxPunctualLights];
};

struct SkyPSUniforms
{
    glm::mat4 inverseViewProjection;
};

struct TonemapPSUniforms
{
    float exposure;
    std::uint32_t outputSrgb;
    std::uint32_t oitEnabled;
    std::uint32_t bloomEnabled;
    float bloomIntensity;
    std::uint32_t debugView;
    float padding[2];
};

// Shared by the three bloom passes; z of thresholdKnee carries the exposure so
// the prefilter thresholds display-referred values.
struct BloomPSUniforms
{
    glm::vec4 thresholdKnee;
    glm::vec4 texelSize;
};

struct FxaaPSUniforms
{
    glm::vec2 rcpFrame;
    float targetSrgb;
    float padding;
};

struct ShadowDebugPSUniforms
{
    glm::vec4 params;
};

struct SkyCubePSUniforms
{
    glm::vec4 face;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyZenith;
    glm::vec4 skyHorizon;
    glm::vec4 groundColor;
};

struct IblFilterPSUniforms
{
    glm::vec4 faceParams;
    glm::vec4 sourceParams;
};

// Layout checks live here, next to the structs, so every translation unit that
// includes this header validates them at compile time. A runtime copy in the
// test binary can be skipped (stale build) and silently drift.
static_assert(std::is_trivially_copyable_v<SceneFrameVS>);
static_assert(std::is_trivially_copyable_v<SceneDrawVS>);
static_assert(std::is_trivially_copyable_v<SceneFramePS>);
static_assert(std::is_trivially_copyable_v<SceneMaterialPS>);
static_assert(std::is_trivially_copyable_v<SceneLightsPS>);
static_assert(std::is_trivially_copyable_v<SkyPSUniforms>);
static_assert(std::is_trivially_copyable_v<TonemapPSUniforms>);
static_assert(std::is_trivially_copyable_v<BloomPSUniforms>);
static_assert(std::is_trivially_copyable_v<FxaaPSUniforms>);
static_assert(std::is_trivially_copyable_v<ShadowDebugPSUniforms>);
static_assert(std::is_trivially_copyable_v<SkyCubePSUniforms>);
static_assert(std::is_trivially_copyable_v<IblFilterPSUniforms>);

static_assert(sizeof(SceneFrameVS) == 64);
static_assert(sizeof(SceneDrawVS) == 144);
static_assert(offsetof(SceneDrawVS, model) == 0);
static_assert(offsetof(SceneDrawVS, normalMatrix) == 64);
static_assert(offsetof(SceneDrawVS, skinOffset) == 128);
static_assert(offsetof(SceneDrawVS, morphOffset) == 132);
static_assert(sizeof(SceneFramePS) == 224);
static_assert(offsetof(SceneFramePS, lightViewProjection) == 80);
static_assert(offsetof(SceneFramePS, shadowParams) == 144);
static_assert(offsetof(SceneFramePS, shadowTexel) == 160);
static_assert(offsetof(SceneFramePS, iblParams) == 176);
static_assert(offsetof(SceneFramePS, oitParams) == 192);
static_assert(offsetof(SceneFramePS, debugParams) == 208);
static_assert(sizeof(SceneMaterialPS) == 320);
static_assert(offsetof(SceneMaterialPS, specularColorFactor) == 64);
static_assert(offsetof(SceneMaterialPS, extensionParams) == 80);
static_assert(offsetof(SceneMaterialPS, uvTransformA) == 96);
static_assert(offsetof(SceneMaterialPS, uvTransformB) == 208);
static_assert(sizeof(SceneLightPS) == 64);
static_assert(sizeof(SceneLightsPS) == 16 + 64 * light::kMaxPunctualLights);
static_assert(offsetof(SceneLightsPS, lights) == 16);
static_assert(sizeof(SkyPSUniforms) == 64);
static_assert(sizeof(TonemapPSUniforms) == 32);
static_assert(offsetof(TonemapPSUniforms, bloomEnabled) == 12);
static_assert(offsetof(TonemapPSUniforms, bloomIntensity) == 16);
static_assert(offsetof(TonemapPSUniforms, debugView) == 20);
static_assert(sizeof(BloomPSUniforms) == 32);
static_assert(sizeof(FxaaPSUniforms) == 16);
static_assert(sizeof(ShadowDebugPSUniforms) == 16);
static_assert(sizeof(SkyCubePSUniforms) == 96);
static_assert(sizeof(IblFilterPSUniforms) == 32);

}
