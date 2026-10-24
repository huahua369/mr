#pragma once

#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>

namespace mr::shader {

struct SceneVSUniforms
{
    glm::mat4 modelViewProjection;
    glm::mat4 model;
};

struct ScenePSUniforms
{
    glm::vec4 baseColorFactor;
    glm::vec4 cameraPositionExposure;
    glm::vec4 lightDirectionIntensity;
};

struct TonemapPSUniforms
{
    float exposure;
    std::uint32_t outputSrgb;
    float padding[2];
};

static_assert(sizeof(SceneVSUniforms) == 128);
static_assert(offsetof(SceneVSUniforms, model) == 64);
static_assert(sizeof(ScenePSUniforms) == 48);
static_assert(sizeof(TonemapPSUniforms) == 16);

}
