#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "texture_transform.h"

namespace mr::asset {

struct ImageData
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

struct TextureRef
{
    int image = -1;
    int sampler = -1;
    int texCoord = 0;
    TextureTransform transform;
    bool hasTransform = false;

    explicit operator bool() const { return image >= 0; }
};

enum class AlphaMode : std::uint8_t
{
    Opaque,
    Mask,
    Blend
};

enum class LightType : std::uint8_t
{
    Directional,
    Point,
    Spot
};

// One KHR_lights_punctual node instance in world space. Direction follows the
// glTF convention: the node's world -Z axis, normalized. Cone cosines are stored
// instead of radians because both the selector and the shader consume them.
struct PunctualLight
{
    LightType type = LightType::Point;
    glm::vec3 color{ 1.0f };
    glm::vec3 position{ 0.0f };
    glm::vec3 direction{ 0.0f, 0.0f, -1.0f };
    float intensity = 1.0f;
    float range = 0.0f;
    float innerConeCos = 1.0f;
    float outerConeCos = 0.0f;
};

struct Material
{
    glm::vec4 baseColorFactor{ 1.0f };
    glm::vec3 emissiveFactor{ 0.0f };
    float emissiveStrength = 1.0f;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float alphaCutoff = 0.5f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;

    TextureRef baseColorTexture;
    TextureRef metallicRoughnessTexture;
    TextureRef normalTexture;
    TextureRef occlusionTexture;
    TextureRef emissiveTexture;
};

struct Vertex
{
    glm::vec3 position{ 0.0f };
    glm::vec3 normal{ 0.0f };
    glm::vec2 uv{ 0.0f };
    glm::vec4 tangent{ 0.0f };
    glm::vec4 color{ 1.0f };
};

struct Primitive
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t material = 0;

    glm::mat4 worldTransform{ 1.0f };
    glm::mat4 normalTransform{ 1.0f };
    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };

    bool mirrored = false;
    bool doubleSided = false;
    AlphaMode alphaMode = AlphaMode::Opaque;
};

struct SamplerDesc
{
    int minFilter = -1;
    int magFilter = -1;
    int wrapS = 10497;
    int wrapT = 10497;

    bool operator==(const SamplerDesc&) const = default;
};

struct Scene
{
    std::string path;
    std::string name;

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Primitive> primitives;
    std::vector<Material> materials;
    std::vector<ImageData> images;
    std::vector<SamplerDesc> samplers;
    std::vector<PunctualLight> lights;

    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };
};

bool loadGltf(
    const std::string& path,
    int requestedScene,
    Scene& scene,
    std::string& error);

}
