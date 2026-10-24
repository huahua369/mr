#pragma once

#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>

namespace mr::shader {

struct SceneFrameVS
{
    glm::mat4 viewProjection;
};

struct SceneDrawVS
{
    glm::mat4 model;
    glm::mat4 normalMatrix;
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
};

struct SceneMaterialPS
{
    glm::vec4 baseColorFactor;
    glm::vec4 emissiveFactor;
    glm::vec4 factors;
    glm::vec4 textureParams;
};

struct SkyPSUniforms
{
    glm::mat4 inverseViewProjection;
    glm::vec4 cameraPosition;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyZenith;
    glm::vec4 skyHorizon;
    glm::vec4 groundColor;
};

struct TonemapPSUniforms
{
    float exposure;
    std::uint32_t outputSrgb;
    float padding[2];
};

struct ShadowDebugPSUniforms
{
    glm::vec4 params;
};

struct IblEnvPSUniforms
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

static_assert(sizeof(SceneFrameVS) == 64);
static_assert(sizeof(SceneDrawVS) == 128);
static_assert(offsetof(SceneDrawVS, normalMatrix) == 64);
static_assert(sizeof(SceneFramePS) == 192);
static_assert(offsetof(SceneFramePS, lightViewProjection) == 80);
static_assert(offsetof(SceneFramePS, shadowParams) == 144);
static_assert(offsetof(SceneFramePS, shadowTexel) == 160);
static_assert(offsetof(SceneFramePS, iblParams) == 176);
static_assert(sizeof(SceneMaterialPS) == 64);
static_assert(sizeof(SkyPSUniforms) == 160);
static_assert(sizeof(TonemapPSUniforms) == 16);
static_assert(sizeof(ShadowDebugPSUniforms) == 16);
static_assert(sizeof(IblEnvPSUniforms) == 96);
static_assert(sizeof(IblFilterPSUniforms) == 32);

}
