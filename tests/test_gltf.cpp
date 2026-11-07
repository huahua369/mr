#include "asset/gltf.h"
#include "asset/merge.h"
#include "asset/morph.h"
#include "asset/path.h"
#include "asset/registry.h"
#include "asset/skinning.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

bool load(const std::string& path, mr::asset::Scene& scene, std::string& error)
{
    if (!mr::asset::loadGltf(path, -1, scene, error)) {
        std::fprintf(stderr, "load failed for %s: %s\n", path.c_str(), error.c_str());
        return false;
    }
    return true;
}

bool loadVariant(
    const std::string& path,
    const char* variant,
    mr::asset::Scene& scene,
    std::string& error)
{
    mr::asset::LoadOptions options;
    options.variant = variant;
    return mr::asset::loadGltf(path, -1, scene, error, options);
}

bool unitLength(const glm::vec3& value)
{
    return std::abs(glm::length(value) - 1.0f) < 1.0e-3f;
}

bool nearly(float actual, float expected, float epsilon = 1.0e-4f)
{
    return std::abs(actual - expected) <= epsilon;
}

bool vecNearly(const glm::vec3& actual, const glm::vec3& expected, float epsilon = 1.0e-4f)
{
    return nearly(actual.x, expected.x, epsilon) &&
        nearly(actual.y, expected.y, epsilon) &&
        nearly(actual.z, expected.z, epsilon);
}

bool matNearly(const glm::mat4& actual, const glm::mat4& expected, float epsilon = 1.0e-4f)
{
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!nearly(actual[column][row], expected[column][row], epsilon)) {
                return false;
            }
        }
    }
    return true;
}

int findNode(const mr::asset::Scene& scene, const char* name)
{
    for (std::size_t index = 0; index < scene.nodes.size(); ++index) {
        if (scene.nodes[index].name == name) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

const mr::asset::Primitive* primitiveFor(
    const mr::asset::Scene& scene,
    const char* nodeName,
    std::size_t occurrence = 0)
{
    const int node = findNode(scene, nodeName);
    if (node < 0) {
        return nullptr;
    }
    std::size_t seen = 0;
    for (const mr::asset::Primitive& primitive : scene.primitives) {
        if (primitive.node != node) {
            continue;
        }
        if (seen++ == occurrence) {
            return &primitive;
        }
    }
    return nullptr;
}

const mr::asset::MorphGeometry* morphFor(const mr::asset::Scene& scene, const mr::asset::Primitive* primitive)
{
    if (primitive == nullptr || primitive->morph < 0 ||
        static_cast<std::size_t>(primitive->morph) >= scene.morphs.size()) {
        return nullptr;
    }
    return &scene.morphs[static_cast<std::size_t>(primitive->morph)];
}

// Mirrors the packed layout the vertex shader indexes.
glm::vec4 storedDelta(
    const mr::asset::MorphGeometry& morph,
    std::uint32_t vertex,
    std::uint32_t target,
    std::uint32_t slot)
{
    const std::size_t stride = morph.strideInFloat4();
    const std::size_t entry =
        (static_cast<std::size_t>(vertex) * morph.targetCount + target) * stride + slot;
    return entry < morph.deltas.size() ? morph.deltas[entry] : glm::vec4(0.0f);
}

bool deltasNearly(
    const mr::asset::MorphGeometry& morph,
    std::uint32_t vertex,
    std::uint32_t target,
    std::uint32_t slot,
    const glm::vec3& expected)
{
    return vecNearly(glm::vec3(storedDelta(morph, vertex, target, slot)), expected);
}

const mr::asset::Animation* findAnimation(const mr::asset::Scene& scene, const char* name)
{
    for (const mr::asset::Animation& animation : scene.animations) {
        if (animation.name == name) {
            return &animation;
        }
    }
    return nullptr;
}

const mr::asset::MorphWeightRange* weightRangeFor(
    const mr::asset::Scene& scene,
    const char* nodeName)
{
    const int node = findNode(scene, nodeName);
    if (node < 0 || static_cast<std::size_t>(node) >= scene.nodeMorphWeights.size()) {
        return nullptr;
    }
    const mr::asset::MorphWeightRange& range = scene.nodeMorphWeights[static_cast<std::size_t>(node)];
    if (!range.valid() ||
        static_cast<std::size_t>(range.offset) + range.count > scene.morphWeightDefaults.size()) {
        return nullptr;
    }
    return &range;
}

bool sliceNearly(
    const mr::asset::Scene& scene,
    const mr::asset::MorphWeightRange* range,
    std::size_t index,
    float expected)
{
    return range != nullptr && index < range->count &&
        nearly(scene.morphWeightDefaults[range->offset + index], expected);
}

bool poseSliceNearly(
    const std::vector<float>& weights,
    const mr::asset::MorphWeightRange* range,
    std::size_t index,
    float expected)
{
    return range != nullptr && index < range->count &&
        static_cast<std::size_t>(range->offset) + index < weights.size() &&
        nearly(weights[range->offset + index], expected);
}

std::size_t inSceneNodeCount(const mr::asset::Scene& scene)
{
    std::size_t count = 0;
    for (const mr::asset::SceneNode& node : scene.nodes) {
        count += node.inScene ? 1 : 0;
    }
    return count;
}

bool parentOrderIsTopological(const mr::asset::Scene& scene)
{
    std::vector<int> position(scene.nodes.size(), -1);
    for (std::size_t index = 0; index < scene.nodeOrder.size(); ++index) {
        const int node = scene.nodeOrder[index];
        if (node < 0 || static_cast<std::size_t>(node) >= scene.nodes.size()) {
            return false;
        }
        position[static_cast<std::size_t>(node)] = static_cast<int>(index);
    }
    for (std::size_t index = 0; index < scene.nodes.size(); ++index) {
        const mr::asset::SceneNode& node = scene.nodes[index];
        if (node.inScene && node.parent >= 0) {
            if (position[static_cast<std::size_t>(node.parent)] >= static_cast<int>(index) ||
                position[static_cast<std::size_t>(node.parent)] >= position[index]) {
                return false;
            }
        }
    }
    return true;
}

void testMinimalCube()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_ASSET_DIR) + "/models/minimal_cube.glb", scene, error), "minimal cube loads");
    check(scene.primitives.size() == 1, "minimal cube has one primitive");
    check(scene.materials.size() == 1, "minimal cube has one material");
    check(scene.images.empty(), "minimal cube has no images");
    check(scene.vertices.size() == 24, "minimal cube has 24 vertices");
    check(scene.indices.size() == 36, "minimal cube has 36 indices");
    check(scene.boundsMin.x < scene.boundsMax.x, "minimal cube bounds are valid");
    if (!scene.primitives.empty()) {
        check(scene.primitives[0].indexCount == 36, "minimal cube primitive covers all indices");
    }
}

void testShowcase()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_ASSET_DIR) + "/models/pbr_showcase.glb", scene, error), "showcase loads");
    check(scene.primitives.size() == 10, "showcase has ten primitives");
    check(scene.materials.size() == 10, "showcase has ten materials");
    check(scene.images.size() == 6, "showcase has six images");

    bool hasMask = false;
    bool hasBlend = false;
    bool hasDoubleSided = false;
    bool hasMirrored = false;
    std::uint32_t previousMaxIndex = 0;
    for (std::size_t primitiveIndex = 0; primitiveIndex < scene.primitives.size(); ++primitiveIndex) {
        const mr::asset::Primitive& primitive = scene.primitives[primitiveIndex];
        hasMask = hasMask || primitive.alphaMode == mr::asset::AlphaMode::Mask;
        hasBlend = hasBlend || primitive.alphaMode == mr::asset::AlphaMode::Blend;
        hasDoubleSided = hasDoubleSided || primitive.doubleSided;
        hasMirrored = hasMirrored || primitive.mirrored;
        check(primitive.material < scene.materials.size(), "showcase primitive material index is valid");
        check(primitive.indexCount % 3 == 0, "showcase primitive index count is a triangle multiple");
        check(primitive.boundsMin.x <= primitive.boundsMax.x, "showcase primitive bounds are valid");

        std::uint32_t minIndex = UINT32_MAX;
        std::uint32_t maxIndex = 0;
        for (std::uint32_t i = 0; i < primitive.indexCount; ++i) {
            const std::uint32_t index = scene.indices[primitive.firstIndex + i];
            minIndex = std::min(minIndex, index);
            maxIndex = std::max(maxIndex, index);
        }
        check(maxIndex < scene.vertices.size(), "showcase primitive indices are in range");
        if (primitiveIndex > 0) {
            check(minIndex > previousMaxIndex, "showcase primitives reference their own vertex range");
        }
        previousMaxIndex = maxIndex;
    }
    check(hasMask, "showcase includes an alpha mask material");
    check(hasBlend, "showcase includes an alpha blend material");
    check(hasDoubleSided, "showcase includes a double-sided material");
    check(hasMirrored, "showcase includes a mirrored node");

    for (const mr::asset::Material& material : scene.materials) {
        const mr::asset::TextureRef refs[] = {
            material.baseColorTexture,
            material.metallicRoughnessTexture,
            material.normalTexture,
            material.occlusionTexture,
            material.emissiveTexture,
        };
        for (const mr::asset::TextureRef& ref : refs) {
            check(!ref || ref.image < static_cast<int>(scene.images.size()),
                "showcase texture image index is valid");
        }
    }

    for (const mr::asset::ImageData& image : scene.images) {
        check(image.width > 0 && image.height > 0, "showcase image has a size");
        check(image.rgba.size() == static_cast<size_t>(image.width) * image.height * 4,
            "showcase image pixels are RGBA8");
    }

    for (const mr::asset::Vertex& vertex : scene.vertices) {
        check(unitLength(vertex.normal), "showcase normals are unit length");
        if (vertex.tangent.w != 0.0f) {
            check(unitLength(glm::vec3(vertex.tangent)), "showcase tangents are unit length");
            check(vertex.tangent.w == 1.0f || vertex.tangent.w == -1.0f, "showcase tangent handedness is valid");
        }
    }
}

void testExternalScene()
{
    mr::asset::Scene scene;
    std::string error;
    const std::string path = std::string(MR_ASSET_DIR) + "/models/外部 资产/外部场景.gltf";
    check(load(path, scene, error), "external scene loads from a path with spaces and non-ASCII characters");
    check(scene.primitives.size() == 1, "external scene has one primitive");
    check(scene.images.size() == 1, "external scene has one image");
    if (!scene.images.empty()) {
        check(scene.images[0].width > 0, "external image decodes");
    }
}

void testSparseAccessor()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/sparse.gltf", scene, error), "sparse accessor loads");
    check(scene.vertices.size() == 3, "sparse accessor has three vertices");

    bool hasLeft = false;
    bool hasRight = false;
    bool hasTop = false;
    for (const mr::asset::Vertex& vertex : scene.vertices) {
        hasLeft = hasLeft || (vertex.position.x == -1.0f && vertex.position.y == 0.0f);
        hasRight = hasRight || (vertex.position.x == 1.0f && vertex.position.y == 0.0f);
        hasTop = hasTop || (vertex.position.x == 0.0f && vertex.position.y == 1.0f);
    }
    check(hasLeft && hasRight && hasTop, "sparse accessor overrides every position");
}

void testMissingNormals()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/missing_normals.gltf", scene, error), "geometry without normals loads");
    check(!scene.vertices.empty(), "generated normal geometry has vertices");
    for (const mr::asset::Vertex& vertex : scene.vertices) {
        check(unitLength(vertex.normal), "missing normals are generated unit length");
    }
}

void testInterleavedNormalizedAttributes()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/interleaved_normalized.gltf", scene, error),
        "interleaved normalized attributes load");
    check(scene.vertices.size() == 3, "interleaved fixture has three vertices");
    check(scene.indices.size() == 3, "interleaved fixture has three indices");
    if (scene.vertices.size() != 3 || scene.indices.size() != 3) {
        return;
    }

    check(scene.indices[0] == 0 && scene.indices[1] == 1 && scene.indices[2] == 2,
        "uint8 indices decode in order");

    const mr::asset::Vertex& left = scene.vertices[0];
    const mr::asset::Vertex& right = scene.vertices[1];
    const mr::asset::Vertex& top = scene.vertices[2];

    check(left.position.x == -1.0f && left.position.y == 0.0f, "strided positions decode from offset 0");
    check(right.position.x == 1.0f && right.position.y == 0.0f, "strided positions honor byteStride");
    check(top.position.x == 0.0f && top.position.y == 1.0f, "strided third position is correct");
    check(unitLength(right.normal) && right.normal.z > 0.99f, "strided normals decode correctly");

    check(std::abs(right.uv.x - 1.0f) < 1.0e-6f && right.uv.y == 0.0f,
        "normalized uint16 UV decodes to 1.0");
    check(top.uv.x == 0.0f && std::abs(top.uv.y - 1.0f) < 1.0e-6f,
        "normalized uint16 UV decodes the V axis");

    check(std::abs(right.color.r - 1.0f) < 1.0e-6f, "uint8 color red normalizes to 1.0");
    check(std::abs(right.color.g - 128.0f / 255.0f) < 1.0e-6f, "uint8 color green normalizes to 128/255");
    check(right.color.b == 0.0f && right.color.a == 1.0f, "uint8 color blue and alpha are correct");
    check(std::abs(top.color.a - 128.0f / 255.0f) < 1.0e-6f, "uint8 color alpha normalizes");
}

void testPunctualLights()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/lights_punctual.gltf", scene, error),
        "KHR_lights_punctual fixture loads");
    check(scene.lights.size() == 3, "every light node becomes one instance");
    if (scene.lights.size() != 3) {
        return;
    }

    // Traversal order: the point light is a child of a rotated parent, then the
    // directional and spot nodes follow as siblings.
    const mr::asset::PunctualLight& point = scene.lights[0];
    check(point.type == mr::asset::LightType::Point, "first instance is the point light");
    check(std::abs(point.position.x - 1.0f) < 1.0e-4f &&
            std::abs(point.position.y - 2.0f) < 1.0e-4f &&
            std::abs(point.position.z) < 1.0e-4f,
        "point light position comes from the parent transform");
    check(std::abs(point.intensity - 25.0f) < 1.0e-4f, "point light intensity is imported");
    check(std::abs(point.range - 12.0f) < 1.0e-4f, "point light range is imported");
    check(std::abs(point.color.r - 0.8f) < 1.0e-4f &&
            std::abs(point.color.g - 0.9f) < 1.0e-4f &&
            std::abs(point.color.b - 1.0f) < 1.0e-4f,
        "point light colour is imported");

    const mr::asset::PunctualLight& directional = scene.lights[1];
    check(directional.type == mr::asset::LightType::Directional, "second instance is directional");
    check(std::abs(directional.direction.x + 1.0f) < 1.0e-4f &&
            std::abs(directional.direction.y) < 1.0e-4f &&
            std::abs(directional.direction.z) < 1.0e-4f,
        "directional light aims along the rotated world -Z axis");
    check(std::abs(directional.intensity - 3.0f) < 1.0e-4f, "directional intensity is imported");

    const mr::asset::PunctualLight& spot = scene.lights[2];
    check(spot.type == mr::asset::LightType::Spot, "third instance is spot");
    check(std::abs(spot.innerConeCos - std::cos(0.3f)) < 1.0e-4f, "spot inner cone converts to cosine");
    check(std::abs(spot.outerConeCos - std::cos(0.5f)) < 1.0e-4f, "spot outer cone converts to cosine");
    check(std::abs(spot.direction.z + 1.0f) < 1.0e-4f, "unrotated spot aims at world -Z");
    check(std::abs(spot.color.r - 1.0f) < 1.0e-4f && std::abs(spot.intensity - 40.0f) < 1.0e-4f,
        "spot defaults and intensity are imported");

    mr::asset::Scene unlit;
    check(load(std::string(MR_ASSET_DIR) + "/models/pbr_showcase.glb", unlit, error),
        "asset without punctual lights loads");
    check(unlit.lights.empty(), "assets without KHR_lights_punctual have no lights");
}

void testAnimationShowcase()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_ASSET_DIR) + "/models/animation_showcase.glb", scene, error),
        "animation showcase loads");
    check(scene.animations.size() == 2, "animation showcase has two clips");
    if (scene.animations.size() != 2) {
        return;
    }

    const mr::asset::Animation& showcase = scene.animations[0];
    const mr::asset::Animation& idle = scene.animations[1];
    check(showcase.name == "showcase" && idle.name == "idle",
        "animation showcase clips keep their names");
    check(nearly(showcase.duration, 6.0f), "showcase clip duration is six seconds");
    check(nearly(idle.duration, 3.0f), "idle clip duration is three seconds");
    check(showcase.channels.size() == 5, "showcase clip imports all five tracks");
    check(idle.channels.size() == 3, "idle clip imports all three tracks");
    check(scene.lights.size() == 2, "animation showcase has two punctual lights");

    check(scene.nodeOrder.size() == inSceneNodeCount(scene),
        "every in-scene node appears once in the traversal order");
    check(scene.nodeOrder.size() == scene.nodes.size(),
        "animation showcase has no orphan nodes");
    check(parentOrderIsTopological(scene), "parents precede children in the traversal order");

    mr::asset::AnimationPose pose;
    bool t0MatchesDefaults = true;
    for (const mr::asset::Animation* clip : { &showcase, &idle }) {
        mr::asset::evaluateAnimationPose(scene, *clip, 0.0f, pose);
        for (std::size_t index = 0; index < scene.nodes.size(); ++index) {
            if (scene.nodes[index].inScene) {
                t0MatchesDefaults = t0MatchesDefaults &&
                    matNearly(pose.world[index], scene.nodes[index].worldTransform);
            }
        }
    }
    check(t0MatchesDefaults, "both clips start at the node default pose");

    const int bounce = findNode(scene, "Bounce sphere");
    const int orbit = findNode(scene, "Orbit pivot");
    const int orbitCube = findNode(scene, "Orbit cube");
    check(bounce >= 0 && orbit >= 0 && orbitCube >= 0, "animation showcase nodes are named");
    check(scene.nodes[orbitCube].parent == orbit, "orbit cube is a child of the orbit pivot");

    mr::asset::evaluateAnimationPose(scene, showcase, 1.5f, pose);
    if (bounce >= 0) {
        check(nearly(pose.world[static_cast<std::size_t>(bounce)][3].y, 2.3f, 1.0e-3f),
            "cubic bounce reaches its peak at 1.5 s");
    }
    if (orbit >= 0 && orbitCube >= 0) {
        const glm::vec3 cubeWorld(pose.world[static_cast<std::size_t>(orbitCube)][3]);
        check(nearly(cubeWorld.y, 0.5f), "orbit child keeps the pivot height");
        check(nearly(glm::length(glm::vec2(cubeWorld.x, cubeWorld.z)), 1.8f, 1.0e-3f),
            "orbit child keeps its radius around the pivot");
        check(nearly(std::abs(pose.rotations[static_cast<std::size_t>(orbit)].w), std::cos(glm::radians(45.0f))),
            "orbit pivot turns a quarter at 1.5 s");
    }

    for (const mr::asset::PunctualLight& light : scene.lights) {
        check(light.node >= 0 && static_cast<std::size_t>(light.node) < scene.nodes.size(),
            "every light points at an imported node");
    }
}

void testAnimationSampling()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/animation_sampling.glb", scene, error),
        "animation sampling fixture loads");
    check(scene.animations.size() == 2, "sampling fixture keeps two clips");
    if (scene.animations.size() != 2) {
        return;
    }

    const mr::asset::Animation& sampling = scene.animations[0];
    const mr::asset::Animation& held = scene.animations[1];
    check(sampling.name == "sampling" && held.name == "static",
        "sampling clip names are imported");
    check(nearly(sampling.duration, 2.0f),
        "invalid channels do not extend the clip duration");
    check(sampling.channels.size() == 5, "invalid and duplicate channels are skipped");
    check(nearly(held.duration, 1.0f) && held.channels.size() == 1,
        "second clip keeps its single channel");

    std::size_t stepChannels = 0;
    std::size_t cubicChannels = 0;
    std::size_t linearChannels = 0;
    for (const mr::asset::AnimationChannel& channel : sampling.channels) {
        stepChannels += channel.sampler.interpolation == mr::asset::AnimationInterpolation::Step ? 1 : 0;
        cubicChannels += channel.sampler.interpolation == mr::asset::AnimationInterpolation::CubicSpline ? 1 : 0;
        linearChannels += channel.sampler.interpolation == mr::asset::AnimationInterpolation::Linear ? 1 : 0;
    }
    check(stepChannels == 1 && cubicChannels == 1 && linearChannels == 3,
        "sampling clip preserves the three interpolation modes");

    bool foundRotationChannel = false;
    bool rotationKeysNormalized = true;
    for (const mr::asset::AnimationChannel& channel : sampling.channels) {
        if (channel.path != mr::asset::AnimationPath::Rotation) {
            continue;
        }
        foundRotationChannel = true;
        for (const glm::vec4& value : channel.sampler.values) {
            rotationKeysNormalized = rotationKeysNormalized &&
                nearly(glm::length(value), 1.0f);
        }
    }
    check(foundRotationChannel && rotationKeysNormalized,
        "rotation keys are normalized during import");

    const int root = findNode(scene, "Root");
    const int child = findNode(scene, "Child");
    const int stepNode = findNode(scene, "Step node");
    const int cubicNode = findNode(scene, "Cubic node");
    const int matrixNode = findNode(scene, "Matrix node");
    int orphan = -1;
    for (std::size_t index = 0; index < scene.nodes.size(); ++index) {
        if (!scene.nodes[index].inScene) {
            orphan = static_cast<int>(index);
            break;
        }
    }
    check(root >= 0 && child >= 0 && stepNode >= 0 && cubicNode >= 0 &&
        matrixNode >= 0 && orphan >= 0, "sampling fixture nodes are imported");
    if (root < 0 || child < 0 || stepNode < 0 || cubicNode < 0 ||
        matrixNode < 0 || orphan < 0) {
        return;
    }
    check(scene.nodes[static_cast<std::size_t>(child)].parent == root,
        "child node is parented to the root");
    check(!scene.nodes[static_cast<std::size_t>(orphan)].inScene,
        "orphan node is outside the selected scene");
    check(scene.nodes[static_cast<std::size_t>(matrixNode)].hasMatrix,
        "matrix node keeps its matrix transform");
    check(scene.nodeOrder.size() == inSceneNodeCount(scene),
        "sampling traversal covers exactly the in-scene nodes");
    check(parentOrderIsTopological(scene), "sampling traversal orders parents first");

    mr::asset::AnimationPose pose;
    bool t0MatchesDefaults = true;
    mr::asset::evaluateAnimationPose(scene, sampling, 0.0f, pose);
    for (std::size_t index = 0; index < scene.nodes.size(); ++index) {
        if (scene.nodes[index].inScene) {
            t0MatchesDefaults = t0MatchesDefaults &&
                matNearly(pose.world[index], scene.nodes[index].worldTransform);
        }
    }
    check(t0MatchesDefaults, "sampling clip t=0 matches the default transforms");

    mr::asset::evaluateAnimationPose(scene, sampling, 0.5f, pose);
    check(vecNearly(pose.translations[static_cast<std::size_t>(root)], glm::vec3(3.0f)),
        "linear translation reaches the midpoint of its segment at 0.5 s");
    check(vecNearly(pose.translations[static_cast<std::size_t>(stepNode)], glm::vec3(0.0f)),
        "STEP keeps the left key before the next time");
    check(nearly(pose.translations[static_cast<std::size_t>(cubicNode)].x, 2.5f, 1.0e-3f),
        "CUBICSPLINE Hermite evaluation matches the reference value");
    check(vecNearly(pose.scales[static_cast<std::size_t>(child)], glm::vec3(1.75f)),
        "linear scale interpolation uses the midpoint value");

    const glm::quat childRotation = pose.rotations[static_cast<std::size_t>(child)];
    check(nearly(childRotation.w, 0.766044f, 1.0e-3f) &&
        nearly(childRotation.y, -0.642788f, 1.0e-3f),
        "rotation takes the shortest path to the 200 degree key");
    check(nearly(glm::length(childRotation), 1.0f), "sampled rotation stays normalized");

    const glm::vec4 childWorld = pose.world[static_cast<std::size_t>(child)][3];
    check(vecNearly(glm::vec3(childWorld), glm::vec3(3.0f, 4.0f, 3.0f), 1.0e-3f),
        "child world transform composes parent translation and local offset");
    check(nearly(glm::length(glm::vec3(pose.world[static_cast<std::size_t>(child)][0])), 1.75f, 1.0e-3f),
        "child world basis inherits the sampled scale");
    check(vecNearly(glm::vec3(pose.world[static_cast<std::size_t>(matrixNode)][3]),
        glm::vec3(0.0f, 0.0f, 4.0f)),
        "matrix nodes ignore TRS animation channels");

    mr::asset::evaluateAnimationPose(scene, sampling, 1.5f, pose);
    check(vecNearly(pose.translations[static_cast<std::size_t>(stepNode)], glm::vec3(3.0f, 0.0f, 0.0f)),
        "STEP switches to the right key after the key time");
    check(nearly(pose.translations[static_cast<std::size_t>(cubicNode)].x, 2.0f),
        "cubic curve ends on its final key");

    mr::asset::evaluateAnimationPose(scene, sampling, -1.0f, pose);
    check(vecNearly(pose.translations[static_cast<std::size_t>(root)], glm::vec3(1.0f, 2.0f, 3.0f)) &&
        nearly(pose.translations[static_cast<std::size_t>(cubicNode)].x, 0.0f),
        "times before the first key clamp to the first key");
    mr::asset::evaluateAnimationPose(scene, sampling, 10.0f, pose);
    check(vecNearly(pose.translations[static_cast<std::size_t>(root)], glm::vec3(5.0f, 4.0f, 3.0f)) &&
        nearly(pose.translations[static_cast<std::size_t>(cubicNode)].x, 2.0f) &&
        vecNearly(pose.translations[static_cast<std::size_t>(stepNode)], glm::vec3(0.0f)),
        "times past the last key clamp to the last key");
}

void testSkinning()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/skinning_sampling.glb", scene, error),
        "skinning fixture loads");
    check(scene.skins.size() == 3, "skinning fixture imports three skins");
    check(scene.primitives.size() == 5, "skinning fixture imports five primitives");
    check(scene.vertices.size() == 15, "skinning fixture imports five vertex copies");
    if (scene.skins.size() != 3 || scene.primitives.size() != 5 ||
        scene.vertices.size() != 15) {
        return;
    }

    const mr::asset::Skin& skin0 = scene.skins[0];
    const mr::asset::Skin& skin1 = scene.skins[1];
    check(skin0.valid && skin0.joints.size() == 2,
        "two-joint skin is valid");
    check(skin1.valid && skin1.joints.size() == 1,
        "skin without inverse bind matrices is valid");
    if (skin0.joints.size() != 2 || skin1.joints.size() != 1) {
        return;
    }
    check(matNearly(skin0.inverseBindMatrices[0], glm::mat4(1.0f)),
        "identity inverse bind matrix is imported");
    check(matNearly(skin0.inverseBindMatrices[1], glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, 0.0f))),
        "joint inverse bind matrix keeps its translation");
    check(matNearly(skin1.inverseBindMatrices[0], glm::mat4(1.0f)),
        "missing inverse bind matrices default to identity");

    check(scene.primitives[0].skin == 0, "skinned node keeps its skin");
    check(scene.primitives[1].skin == 1, "second skinned node keeps its skin");
    check(scene.primitives[2].skin == -1, "node with an out-of-scene joint falls back to static");
    check(scene.primitives[3].skin == -1, "out-of-range skin index falls back to static");
    check(scene.primitives[4].skin == -1, "mesh without skin attributes falls back to static");

    const mr::asset::Vertex& rigid = scene.vertices[0];
    const mr::asset::Vertex& blended = scene.vertices[1];
    const mr::asset::Vertex& zero = scene.vertices[2];
    check(rigid.joints == glm::uvec4(0u) && rigid.weights == glm::vec4(1.0f, 0.0f, 0.0f, 0.0f),
        "single-influence vertex is imported as a unit weight");
    check(blended.joints.x == 0u && blended.joints.y == 1u &&
            blended.joints.z == 0u && blended.joints.w == 0u,
        "invalid joint influences are dropped");
    check(nearly(blended.weights.x, 128.0f / 228.0f) &&
            nearly(blended.weights.y, 100.0f / 228.0f) &&
            blended.weights.z == 0.0f && blended.weights.w == 0.0f,
        "pruned weights are renormalized");
    check(zero.joints == glm::uvec4(0u) && zero.weights == glm::vec4(1.0f, 0.0f, 0.0f, 0.0f),
        "all-zero weights fall back to joint zero");

    const mr::asset::Vertex& oneJointBlend = scene.vertices[4];
    check(oneJointBlend.joints == glm::uvec4(0u) &&
            oneJointBlend.weights == glm::vec4(1.0f, 0.0f, 0.0f, 0.0f),
        "influences beyond a skin's joint count are dropped");
    for (std::size_t index = 9; index < 15; ++index) {
        check(scene.vertices[index].weights == glm::vec4(0.0f),
            "static fallback primitives keep zero skin weights");
    }

    check(vecNearly(scene.primitives[0].boundsMin, glm::vec3(-1.0f, 0.0f, 0.0f)) &&
            vecNearly(scene.primitives[0].boundsMax, glm::vec3(1.0f, 1.0f, 0.0f)),
        "skinned bounds ignore the skinned mesh node transform");
    check(vecNearly(scene.primitives[1].boundsMin, glm::vec3(-1.0f, 0.0f, 0.0f)) &&
            vecNearly(scene.primitives[1].boundsMax, glm::vec3(1.0f, 1.0f, 0.0f)),
        "skins without inverse bind matrices keep the bind pose");
    check(vecNearly(scene.primitives[2].boundsMin, glm::vec3(-1.0f, 0.0f, 5.0f)) &&
            vecNearly(scene.primitives[2].boundsMax, glm::vec3(1.0f, 1.0f, 5.0f)),
        "joint-out-of-scene fallback uses the node transform");
    check(vecNearly(scene.primitives[3].boundsMin, glm::vec3(-1.0f, -5.0f, 0.0f)) &&
            vecNearly(scene.primitives[3].boundsMax, glm::vec3(1.0f, -4.0f, 0.0f)),
        "invalid skin fallback uses the node transform");
    check(vecNearly(scene.primitives[4].boundsMin, glm::vec3(-1.0f, 0.0f, -5.0f)) &&
            vecNearly(scene.primitives[4].boundsMax, glm::vec3(1.0f, 1.0f, -5.0f)),
        "static mesh under a skin uses the node transform");
    check(vecNearly(scene.boundsMin, glm::vec3(-1.0f, -5.0f, -5.0f)) &&
            vecNearly(scene.boundsMax, glm::vec3(1.0f, 1.0f, 5.0f)),
        "scene bounds union skinned and fallback primitives");

    check(scene.primitives[0].jointBoundsMin.size() == 2 &&
            scene.primitives[0].jointBoundsMax.size() == 2,
        "per-joint influenced bounds cover every joint");
    if (scene.primitives[0].jointBoundsMin.size() == 2) {
        check(vecNearly(scene.primitives[0].jointBoundsMin[0], glm::vec3(-1.0f, 0.0f, 0.0f)) &&
                vecNearly(scene.primitives[0].jointBoundsMax[0], glm::vec3(1.0f, 1.0f, 0.0f)),
            "first joint bound covers all vertices it influences");
        check(vecNearly(scene.primitives[0].jointBoundsMin[1], glm::vec3(1.0f, 0.0f, 0.0f)) &&
                vecNearly(scene.primitives[0].jointBoundsMax[1], glm::vec3(1.0f, 0.0f, 0.0f)),
            "second joint bound covers only the blended vertex");
    }

    std::vector<glm::mat4> nodeWorld;
    nodeWorld.reserve(scene.nodes.size());
    for (const mr::asset::SceneNode& node : scene.nodes) {
        nodeWorld.push_back(node.worldTransform);
    }

    std::vector<glm::mat4> palette;
    check(mr::asset::computeSkinPalette(scene, nodeWorld, 0, palette) && palette.size() == 2,
        "palette builds for the two-joint skin");
    if (palette.size() != 2) {
        return;
    }
    check(matNearly(palette[0], glm::mat4(1.0f)) && matNearly(palette[1], glm::mat4(1.0f)),
        "bind pose palette is identity");
    check(vecNearly(mr::asset::skinPosition(blended, palette), glm::vec3(1.0f, 0.0f, 0.0f)),
        "bind pose skinning leaves vertices in place");

    const int jointNode = findNode(scene, "Joint 1");
    check(jointNode >= 0, "joint node is imported");
    if (jointNode < 0) {
        return;
    }
    nodeWorld[static_cast<std::size_t>(jointNode)] =
        glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    check(mr::asset::computeSkinPalette(scene, nodeWorld, 0, palette),
        "palette rebuilds from a posed joint");
    const glm::vec3 posed = mr::asset::skinPosition(blended, palette);
    const glm::vec3 expected =
        (128.0f / 228.0f) * glm::vec3(1.0f, 0.0f, 0.0f) +
        (100.0f / 228.0f) * glm::vec3(1.0f, 2.0f, 0.0f);
    check(vecNearly(posed, expected, 1.0e-4f),
        "linear blend skinning matches the reference position");

    glm::vec3 posedMin;
    glm::vec3 posedMax;
    check(mr::asset::computeSkinnedBounds(scene.primitives[0], palette, posedMin, posedMax),
        "skinned bounds rebuild from the posed palette");
    check(vecNearly(posedMin, glm::vec3(-1.0f, 0.0f, 0.0f)) &&
            vecNearly(posedMax, glm::vec3(1.0f, 2.0f, 0.0f)),
        "posed bounds union every joint's influenced AABB");

    nodeWorld[static_cast<std::size_t>(jointNode)] =
        glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    check(mr::asset::computeSkinPalette(scene, nodeWorld, 0, palette),
        "palette rebuilds for a rotated joint");
    const glm::vec3 expectedNormal = glm::normalize(
        (128.0f / 228.0f) * glm::vec3(0.0f, 0.0f, 1.0f) +
        (100.0f / 228.0f) * glm::vec3(0.0f, -1.0f, 0.0f));
    check(vecNearly(mr::asset::skinNormal(blended, palette), expectedNormal, 1.0e-4f),
        "blended normals follow the joint rotation and stay unit length");
}

void testMorph()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/morph_sampling.glb", scene, error),
        "morph fixture loads");
    check(scene.primitives.size() == 18, "morph fixture imports eighteen draws");
    check(scene.vertices.size() == 48, "morph fixture imports sixteen geometry blocks");
    check(scene.morphs.size() == 15, "morph fixture imports fifteen morph blocks");
    check(scene.morphWeightDefaults.size() == 39, "morph fixture imports thirty-nine weights");
    check(scene.nodeMorphWeights.size() == scene.nodes.size(),
        "every node has a morph weight slice entry");
    if (scene.primitives.size() != 18 || scene.morphs.size() != 15 ||
        scene.morphWeightDefaults.size() != 39) {
        return;
    }

    for (const mr::asset::Primitive& primitive : scene.primitives) {
        if (const mr::asset::MorphGeometry* morph = morphFor(scene, &primitive)) {
            check(morph->vertexBase == primitive.baseVertex &&
                    morph->vertexCount == primitive.vertexCount,
                "morph block covers exactly its primitive's vertex range");
            check(morph->deltas.size() == static_cast<std::size_t>(primitive.vertexCount) *
                    morph->targetCount * morph->strideInFloat4(),
                "morph block stores one entry per vertex, target and attribute");
            check(primitive.morphWeightCount == morph->declaredTargetCount,
                "the weight slice counts declared targets, not the stored ones");
        }
    }

    // 48 byte layout: POSITION + NORMAL + TANGENT for two targets.
    const mr::asset::Primitive* full = primitiveFor(scene, "Morph full node");
    const mr::asset::MorphGeometry* fullMorph = morphFor(scene, full);
    check(full != nullptr && fullMorph != nullptr, "the full morph primitive imports morph geometry");
    if (fullMorph == nullptr) {
        return;
    }
    check(fullMorph->layout == mr::asset::MorphLayout::PositionNormalTangent &&
            fullMorph->strideInFloat4() == 3u &&
            fullMorph->targetCount == 2u &&
            fullMorph->declaredTargetCount == 2u,
        "POSITION+NORMAL+TANGENT targets pack three float4 slots per vertex and target");
    check(deltasNearly(*fullMorph, 0, 0, 0, glm::vec3(1.0f, 0.0f, 0.0f)) &&
            deltasNearly(*fullMorph, 1, 0, 0, glm::vec3(0.0f, 2.0f, 0.0f)) &&
            deltasNearly(*fullMorph, 2, 0, 0, glm::vec3(0.0f, 0.0f, 4.0f)),
        "first target position deltas are packed per vertex");
    check(deltasNearly(*fullMorph, 2, 1, 0, glm::vec3(-2.0f, 0.0f, 0.0f)) &&
            deltasNearly(*fullMorph, 1, 1, 1, glm::vec3(0.0f, 0.0f, 3.0f)) &&
            deltasNearly(*fullMorph, 2, 1, 2, glm::vec3(0.0f, 4.0f, 0.0f)),
        "second target keeps its own slots in the same block");
    check(storedDelta(*fullMorph, 1, 1, 0).w == 0.0f && storedDelta(*fullMorph, 0, 0, 2).w == 0.0f,
        "packed deltas always carry a zero fourth component");

    const std::uint32_t baseVertex = full->baseVertex;
    const mr::asset::Vertex& first = scene.vertices[baseVertex];
    const mr::asset::Vertex& second = scene.vertices[baseVertex + 1];
    const mr::asset::Vertex& third = scene.vertices[baseVertex + 2];
    check(first.position == glm::vec3(-1.0f, 0.0f, 0.0f) &&
            second.normal == glm::vec3(0.0f, 1.0f, 0.0f) &&
            third.tangent == glm::vec4(0.0f, 0.0f, 1.0f, 1.0f),
        "morph geometry keeps the base vertex attributes");

    const float targetOnly[2] = { 1.0f, 0.0f };
    const float secondOnly[2] = { 0.0f, 1.0f };
    const float mixed[2] = { 0.5f, 0.25f };
    const float none[2] = { 0.0f, 0.0f };
    const float negative[2] = { -1.0f, 1.0f };
    check(vecNearly(mr::asset::applyMorphPosition(first, *fullMorph, 0, targetOnly),
            glm::vec3(0.0f, 0.0f, 0.0f)),
        "position morph adds the weighted target delta");
    check(vecNearly(mr::asset::applyMorphPosition(third, *fullMorph, 2, targetOnly),
            glm::vec3(0.0f, 2.0f, 4.0f)),
        "position morph indexes the vertex locally, not by global id");
    check(vecNearly(mr::asset::applyMorphPosition(second, *fullMorph, 1, secondOnly),
            glm::vec3(2.0f, 1.0f, 1.0f)),
        "second target morphs on its own");
    check(vecNearly(mr::asset::applyMorphPosition(second, *fullMorph, 1, mixed),
            glm::vec3(1.25f, 1.25f, 0.25f)),
        "weights blend both targets additively");
    check(mr::asset::applyMorphPosition(second, *fullMorph, 1, none) == second.position &&
            mr::asset::applyMorphNormal(second, *fullMorph, 1, none) == second.normal &&
            mr::asset::applyMorphTangent(second, *fullMorph, 1, none) == second.tangent,
        "all-zero weights leave the base vertex untouched");
    check(vecNearly(mr::asset::applyMorphPosition(second, *fullMorph, 1, negative),
            mr::asset::applyMorphPosition(second, *fullMorph, 1, secondOnly)),
        "negative weights are ignored");

    const glm::vec3 expectedNormal =
        glm::normalize(first.normal + glm::vec3(0.0f, 1.0f, 0.0f));
    check(vecNearly(mr::asset::applyMorphNormal(first, *fullMorph, 0, targetOnly), expectedNormal) &&
            unitLength(mr::asset::applyMorphNormal(first, *fullMorph, 0, targetOnly)),
        "normal morph deltas are added and renormalized");
    const float half[2] = { 0.5f, 0.0f };
    check(vecNearly(mr::asset::applyMorphNormal(second, *fullMorph, 1, half), second.normal),
        "a normal cancelled by its delta falls back to the base normal");
    const glm::vec3 expectedTangent =
        glm::normalize(glm::vec3(third.tangent) + glm::vec3(0.0f, 4.0f, 0.0f));
    const glm::vec4 morphedTangent = mr::asset::applyMorphTangent(third, *fullMorph, 2, secondOnly);
    check(vecNearly(glm::vec3(morphedTangent), expectedTangent) &&
            nearly(morphedTangent.w, third.tangent.w),
        "tangent morph keeps the bitangent sign in w");
    check(mr::asset::applyMorphTangent(second, *fullMorph, 1, targetOnly).w == -1.0f,
        "a zero tangent delta preserves the negative handedness");

    check(vecNearly(full->localBoundsMin, glm::vec3(-2.0f, 0.0f, 0.0f)) &&
            vecNearly(full->localBoundsMax, glm::vec3(2.0f, 2.0f, 4.0f)),
        "morphed bounds union the base box with every target at full weight");
    glm::vec3 morphMin;
    glm::vec3 morphMax;
    check(mr::asset::computeMorphBounds(scene.vertices.data(), *fullMorph, morphMin, morphMax) &&
            vecNearly(morphMin, glm::vec3(-2.0f, 0.0f, 0.0f)) &&
            vecNearly(morphMax, glm::vec3(2.0f, 2.0f, 4.0f)),
        "the CPU bound helper matches the imported bounds");
    glm::vec3 deltaMin;
    glm::vec3 deltaMax;
    mr::asset::morphDeltaBounds(*fullMorph, deltaMin, deltaMax);
    check(vecNearly(deltaMin, glm::vec3(-2.0f, 0.0f, 0.0f)) &&
            vecNearly(deltaMax, glm::vec3(1.0f, 2.0f, 4.0f)),
        "delta bounds span the origin and the extreme position deltas");
    check(vecNearly(full->boundsMin, glm::vec3(-2.0f, 0.0f, 0.0f)) &&
            vecNearly(full->boundsMax, glm::vec3(2.0f, 2.0f, 4.0f)),
        "an untransformed morph node keeps the union box");

    const mr::asset::Primitive* shared = primitiveFor(scene, "Morph shared node");
    check(shared != nullptr && shared->morph == full->morph &&
            shared->baseVertex == full->baseVertex &&
            nearly(shared->boundsMin.z, 8.0f) && nearly(shared->boundsMax.z, 12.0f),
        "a second node reuses the morph block and transforms its bounds");
    check(weightRangeFor(scene, "Morph shared node") != weightRangeFor(scene, "Morph full node"),
        "nodes sharing a mesh own independent weight slices");

    const mr::asset::Primitive* duplicate = primitiveFor(scene, "Duplicate node");
    const mr::asset::MorphGeometry* duplicateMorph = morphFor(scene, duplicate);
    check(duplicateMorph != nullptr && duplicateMorph != fullMorph &&
            duplicate->baseVertex != full->baseVertex,
        "a duplicate mesh gets its own block at a different vertex base");
    if (duplicateMorph != nullptr) {
        check(duplicateMorph->deltas == fullMorph->deltas,
            "identical content packs identical deltas");
        const std::size_t offset = duplicate->baseVertex - full->baseVertex;
        bool baseIndependent = true;
        for (std::uint32_t vertex = 0; vertex < 3; ++vertex) {
            const mr::asset::Vertex& shifted = scene.vertices[duplicate->baseVertex + vertex];
            baseIndependent = baseIndependent &&
                mr::asset::applyMorphPosition(shifted, *duplicateMorph, vertex, mixed) ==
                mr::asset::applyMorphPosition(
                    scene.vertices[full->baseVertex + vertex], *fullMorph, vertex, mixed) &&
                mr::asset::applyMorphNormal(shifted, *duplicateMorph, vertex, mixed) ==
                mr::asset::applyMorphNormal(
                    scene.vertices[full->baseVertex + vertex], *fullMorph, vertex, mixed) &&
                mr::asset::applyMorphTangent(shifted, *duplicateMorph, vertex, secondOnly) ==
                mr::asset::applyMorphTangent(
                    scene.vertices[full->baseVertex + vertex], *fullMorph, vertex, secondOnly);
        }
        check(baseIndependent, "morph results are addressed locally, so the base offset is irrelevant");
        check(vecNearly(duplicate->localBoundsMin, full->localBoundsMin) &&
                vecNearly(duplicate->localBoundsMax, full->localBoundsMax) &&
                nearly(duplicate->boundsMin.y, 3.0f),
            "duplicate mesh bounds match and follow the node transform");
        check(offset > 0, "the duplicate block really is at another vertex base");
    }

    // 16 byte layout.
    const mr::asset::Primitive* position = primitiveFor(scene, "Position only node");
    const mr::asset::MorphGeometry* positionMorph = morphFor(scene, position);
    check(positionMorph != nullptr &&
            positionMorph->layout == mr::asset::MorphLayout::Position &&
            positionMorph->strideInFloat4() == 1u && positionMorph->deltas.size() == 3u,
        "position-only targets pack one float4 per vertex and target");
    if (positionMorph != nullptr) {
        check(deltasNearly(*positionMorph, 2, 0, 0, glm::vec3(0.0f, 0.0f, 3.0f)),
            "position-only delta is readable");
        check(vecNearly(position->localBoundsMin, glm::vec3(0.0f, -2.0f, 0.0f)) &&
                vecNearly(position->localBoundsMax, glm::vec3(2.0f, 0.0f, 3.0f)),
            "position-only bounds include the displaced vertices");
    }

    // 32 byte layout.
    const mr::asset::Primitive* normal = primitiveFor(scene, "Position normal node");
    const mr::asset::MorphGeometry* normalMorph = morphFor(scene, normal);
    check(normalMorph != nullptr &&
            normalMorph->layout == mr::asset::MorphLayout::PositionNormal &&
            normalMorph->strideInFloat4() == 2u && normalMorph->deltas.size() == 6u,
        "position+normal targets pack two float4 slots per vertex and target");
    check(normal->morphWeightCount == 1u && normal->morphWeightBase == 0u &&
            sliceNearly(scene, weightRangeFor(scene, "Position normal node"), 0, 0.0f),
        "a zero default weight is imported");

    const mr::asset::Primitive* matrixPrimitive = primitiveFor(scene, "Matrix morph node");
    check(matrixPrimitive != nullptr && matrixPrimitive->morph == normal->morph,
        "a matrix node sharing a mesh reuses the morph block");

    const mr::asset::Primitive* capped = primitiveFor(scene, "Capped node");
    const mr::asset::MorphGeometry* cappedMorph = morphFor(scene, capped);
    check(cappedMorph != nullptr && cappedMorph->targetCount == 16u &&
            cappedMorph->declaredTargetCount == 17u && cappedMorph->deltas.size() == 48u,
        "seventeen declared targets store the first sixteen");
    if (cappedMorph != nullptr) {
        bool targetsAscending = true;
        for (std::uint32_t target = 0; target < 16; ++target) {
            targetsAscending = targetsAscending &&
                nearly(storedDelta(*cappedMorph, 0, target, 0).x, static_cast<float>(target));
        }
        check(targetsAscending, "stored targets keep their glTF order");
        check(capped->morphWeightCount == 17u, "the weight slice still covers all seventeen targets");
        float weights[17];
        for (int index = 0; index < 17; ++index) {
            weights[index] = index == 16 ? 1.0f : 0.0f;
        }
        check(vecNearly(mr::asset::applyMorphPosition(
                  scene.vertices[capped->baseVertex], *cappedMorph, 0, weights),
                glm::vec3(4.0f, 0.0f, 0.0f)),
            "the seventeenth weight addresses no stored target");
        const mr::asset::MorphWeightRange* range = weightRangeFor(scene, "Capped node");
        check(sliceNearly(scene, range, 0, 1.0f) && sliceNearly(scene, range, 1, 0.0f) &&
                sliceNearly(scene, range, 2, 0.5f) && sliceNearly(scene, range, 3, 0.25f) &&
                sliceNearly(scene, range, 16, 0.0f),
            "default weights clamp to [0, 1] and missing entries stay zero");
        check(vecNearly(capped->localBoundsMin, glm::vec3(4.0f, 0.0f, 0.0f)) &&
                vecNearly(capped->localBoundsMax, glm::vec3(20.0f, 1.0f, 0.0f)),
            "bounds use every stored target at full weight regardless of defaults");
    }

    // Fallback paths.
    const mr::asset::Primitive* badPosition = primitiveFor(scene, "Bad position node");
    const mr::asset::MorphGeometry* badPositionMorph = morphFor(scene, badPosition);
    check(badPositionMorph != nullptr && badPositionMorph->targetCount == 2u &&
            badPositionMorph->layout == mr::asset::MorphLayout::PositionNormal,
        "a target with an invalid POSITION keeps its weight slot");
    if (badPositionMorph != nullptr) {
        bool firstTargetEmpty = true;
        for (std::uint32_t vertex = 0; vertex < 3; ++vertex) {
            firstTargetEmpty = firstTargetEmpty &&
                storedDelta(*badPositionMorph, vertex, 0, 0) == glm::vec4(0.0f) &&
                storedDelta(*badPositionMorph, vertex, 0, 1) == glm::vec4(0.0f);
        }
        check(firstTargetEmpty, "dropped target deltas stay zero");
        check(deltasNearly(*badPositionMorph, 2, 1, 0, glm::vec3(1.0f, 1.0f, 1.0f)) &&
                deltasNearly(*badPositionMorph, 0, 1, 1, glm::vec3(2.0f, 0.0f, 0.0f)),
            "the surviving target is still imported");
        check(vecNearly(mr::asset::applyMorphPosition(
                  scene.vertices[badPosition->baseVertex], *badPositionMorph, 0, targetOnly),
                glm::vec3(0.0f, 0.0f, 4.0f)),
            "a zero-delta target cannot move the vertex");
        check(vecNearly(badPosition->localBoundsMin, glm::vec3(0.0f, 0.0f, 4.0f)) &&
                vecNearly(badPosition->localBoundsMax, glm::vec3(1.0f, 2.0f, 6.0f)),
            "bounds ignore the dropped target");
    }
    check(sliceNearly(scene, weightRangeFor(scene, "Bad position node"), 0, 0.0f) &&
            weightRangeFor(scene, "Bad position node") != nullptr &&
            weightRangeFor(scene, "Bad position node")->count == 2u,
        "a mesh without weights defaults every declared target to zero");

    const mr::asset::Primitive* badNormal = primitiveFor(scene, "Bad normal node");
    const mr::asset::MorphGeometry* badNormalMorph = morphFor(scene, badNormal);
    check(badNormalMorph != nullptr && badNormalMorph->targetCount == 2u &&
            badNormalMorph->layout == mr::asset::MorphLayout::PositionNormal &&
            deltasNearly(*badNormalMorph, 0, 0, 0, glm::vec3(1.0f, 1.0f, 1.0f)) &&
            storedDelta(*badNormalMorph, 0, 0, 1) == glm::vec4(0.0f) &&
            deltasNearly(*badNormalMorph, 0, 1, 1, glm::vec3(0.0f, 0.0f, 2.0f)),
        "a normalized integer NORMAL delta is skipped but keeps the POSITION delta");

    const mr::asset::Primitive* absolute = primitiveFor(scene, "Absolute target node");
    const mr::asset::MorphGeometry* absoluteMorph = morphFor(scene, absolute);
    check(absoluteMorph != nullptr && absoluteMorph->targetCount == 1u &&
            absoluteMorph->layout == mr::asset::MorphLayout::PositionNormal &&
            storedDelta(*absoluteMorph, 0, 0, 0) == glm::vec4(0.0f) &&
            deltasNearly(*absoluteMorph, 0, 0, 1, glm::vec3(0.0f, 0.0f, 2.0f)),
        "absolute POSITION targets are ignored, not applied");
    if (absoluteMorph != nullptr) {
        check(vecNearly(mr::asset::applyMorphPosition(
                  scene.vertices[absolute->baseVertex], *absoluteMorph, 0, targetOnly),
                glm::vec3(2.0f, 0.0f, 4.0f)),
            "an absolute-only target leaves positions at the base geometry");
        check(vecNearly(absolute->localBoundsMin, glm::vec3(2.0f, 0.0f, 4.0f)) &&
                vecNearly(absolute->localBoundsMax, glm::vec3(3.0f, 1.0f, 4.0f)),
            "bounds of an ignored POSITION target stay the base box");
    }

    const mr::asset::Primitive* unknown = primitiveFor(scene, "Unknown attribute node");
    const mr::asset::MorphGeometry* unknownMorph = morphFor(scene, unknown);
    check(unknownMorph != nullptr && unknownMorph->targetCount == 1u &&
            unknownMorph->layout == mr::asset::MorphLayout::Position &&
            deltasNearly(*unknownMorph, 1, 0, 0, glm::vec3(0.0f, 1.0f, 0.0f)),
        "morph attributes outside POSITION/NORMAL/TANGENT are ignored");

    const mr::asset::Primitive* nonFinite = primitiveFor(scene, "Non-finite node");
    const mr::asset::MorphGeometry* nonFiniteMorph = morphFor(scene, nonFinite);
    check(nonFiniteMorph != nullptr &&
            deltasNearly(*nonFiniteMorph, 0, 0, 0, glm::vec3(1.0f, 0.0f, 0.0f)) &&
            storedDelta(*nonFiniteMorph, 1, 0, 0) == glm::vec4(0.0f) &&
            deltasNearly(*nonFiniteMorph, 2, 0, 0, glm::vec3(0.0f, 0.0f, 2.0f)),
        "non-finite delta components are replaced with zero");

    const mr::asset::Primitive* normalOnly = primitiveFor(scene, "Normal only node");
    const mr::asset::MorphGeometry* normalOnlyMorph = morphFor(scene, normalOnly);
    check(normalOnlyMorph != nullptr &&
            normalOnlyMorph->layout == mr::asset::MorphLayout::PositionNormal &&
            storedDelta(*normalOnlyMorph, 0, 0, 0) == glm::vec4(0.0f) &&
            deltasNearly(*normalOnlyMorph, 0, 0, 1, glm::vec3(0.0f, 2.0f, 0.0f)),
        "a target without POSITION still stores its normal deltas");
    if (normalOnlyMorph != nullptr) {
        const mr::asset::Vertex& vertex = scene.vertices[normalOnly->baseVertex];
        check(mr::asset::applyMorphPosition(vertex, *normalOnlyMorph, 0, targetOnly) ==
                vertex.position,
            "normal-only deltas never move positions");
        check(vecNearly(mr::asset::applyMorphNormal(vertex, *normalOnlyMorph, 0, targetOnly),
                glm::normalize(glm::vec3(1.0f, 2.0f, 0.0f)), 1.0e-3f),
            "normal-only deltas rotate the shading normal");
        check(vecNearly(normalOnly->localBoundsMin, glm::vec3(-4.0f, 0.0f, 0.0f)) &&
                vecNearly(normalOnly->localBoundsMax, glm::vec3(-3.0f, 1.0f, 0.0f)),
            "normal-only bounds stay on the base geometry");
    }

    const mr::asset::Primitive* tangentOnly = primitiveFor(scene, "Tangent only node");
    const mr::asset::MorphGeometry* tangentOnlyMorph = morphFor(scene, tangentOnly);
    check(tangentOnlyMorph != nullptr &&
            tangentOnlyMorph->layout == mr::asset::MorphLayout::PositionNormalTangent &&
            storedDelta(*tangentOnlyMorph, 0, 0, 0) == glm::vec4(0.0f) &&
            storedDelta(*tangentOnlyMorph, 0, 0, 1) == glm::vec4(0.0f) &&
            deltasNearly(*tangentOnlyMorph, 0, 0, 2, glm::vec3(0.0f, 3.0f, 0.0f)),
        "a target with only TANGENT stores zeros in the earlier slots");
    if (tangentOnlyMorph != nullptr) {
        const glm::vec4 result = mr::asset::applyMorphTangent(
            scene.vertices[tangentOnly->baseVertex], *tangentOnlyMorph, 0, targetOnly);
        check(vecNearly(glm::vec3(result),
                glm::normalize(glm::vec3(1.0f, 3.0f, 0.0f)), 1.0e-3f) && nearly(result.w, 1.0f),
            "tangent-only deltas rotate the tangent and keep w");
    }

    // One mesh, two primitives sharing the mesh weight vector.
    const mr::asset::Primitive* splitFirst = primitiveFor(scene, "Split primitive node", 0);
    const mr::asset::Primitive* splitSecond = primitiveFor(scene, "Split primitive node", 1);
    check(splitFirst != nullptr && splitSecond != nullptr &&
            splitFirst->morph != splitSecond->morph,
        "the two primitives of one mesh get their own morph blocks");
    if (splitFirst != nullptr && splitSecond != nullptr) {
        const mr::asset::MorphGeometry* firstMorph = morphFor(scene, splitFirst);
        const mr::asset::MorphGeometry* secondMorph = morphFor(scene, splitSecond);
        check(firstMorph != nullptr && firstMorph->targetCount == 1u &&
                splitFirst->morphWeightBase == 0u && splitFirst->morphWeightCount == 1u,
            "the first primitive owns the head of the mesh weight vector");
        check(secondMorph != nullptr && secondMorph->targetCount == 2u &&
                secondMorph->layout == mr::asset::MorphLayout::Position &&
                splitSecond->morphWeightBase == 1u && splitSecond->morphWeightCount == 2u,
            "the second primitive reads the remaining two weights");
        const mr::asset::MorphWeightRange* range = weightRangeFor(scene, "Split primitive node");
        check(sliceNearly(scene, range, 0, 0.5f) && sliceNearly(scene, range, 1, 0.25f) &&
                sliceNearly(scene, range, 2, 1.0f),
            "mesh weights concatenate in primitive order");
        if (secondMorph != nullptr) {
            const float weights[2] = { 0.25f, 1.0f };
            check(vecNearly(mr::asset::applyMorphPosition(
                      scene.vertices[splitSecond->baseVertex], *secondMorph, 0, weights),
                    glm::vec3(2.25f, -3.0f, 0.0f)),
                "the second primitive slices its own weights out of the mesh vector");
        }
    }

    // Morph combined with skinning.
    const mr::asset::Primitive* skinned = primitiveFor(scene, "Skin morph node");
    const mr::asset::MorphGeometry* skinnedMorph = morphFor(scene, skinned);
    check(skinned != nullptr && skinned->skin >= 0 && skinnedMorph != nullptr &&
            skinnedMorph->targetCount == 1u,
        "a skinned primitive keeps its morph geometry");
    if (skinned != nullptr && skinned->jointBoundsMin.size() == 2) {
        check(vecNearly(skinned->jointBoundsMin[0], glm::vec3(-1.0f, 0.0f, 0.0f)) &&
                vecNearly(skinned->jointBoundsMax[0], glm::vec3(1.0f, 3.0f, 0.0f)),
            "the first joint box is expanded by the delta box");
        check(vecNearly(skinned->jointBoundsMin[1], glm::vec3(0.0f, 0.0f, 0.0f)) &&
                vecNearly(skinned->jointBoundsMax[1], glm::vec3(1.0f, 5.0f, 0.0f)),
            "the second joint box covers the morphed reach");
        const std::vector<glm::mat4> palette(2, glm::mat4(1.0f));
        glm::vec3 skinnedMin;
        glm::vec3 skinnedMax;
        check(mr::asset::computeSkinnedBounds(*skinned, palette, skinnedMin, skinnedMax) &&
                vecNearly(skinnedMin, glm::vec3(-1.0f, 0.0f, 0.0f)) &&
                vecNearly(skinnedMax, glm::vec3(1.0f, 5.0f, 0.0f)),
            "bind pose bounds still contain the fully morphed geometry");
    }

    const mr::asset::Primitive* staticPrimitive = primitiveFor(scene, "Static node");
    check(staticPrimitive != nullptr && staticPrimitive->morph == -1 &&
            staticPrimitive->morphWeightCount == 0u &&
            weightRangeFor(scene, "Static node") == nullptr,
        "a mesh without targets stays static");

    // Weight normalization policy.
    {
        float destination[2] = { 0.0f, 0.0f };
        const float over[2] = { 0.5f, 0.9f };
        mr::asset::normalizeMorphWeights(over, 2, destination);
        check(nearly(destination[0], 0.5f / 1.4f) && nearly(destination[1], 0.9f / 1.4f),
            "weights summing above one are scaled down together");
        const float outOfRange[2] = { -1.0f, 2.0f };
        mr::asset::normalizeMorphWeights(outOfRange, 2, destination);
        check(destination[0] == 0.0f && destination[1] == 1.0f,
            "weights clamp to [0, 1] before any renormalization");
        const float notOne[3] = { 1.0f, 0.0f, 0.0f };
        float three[3] = { 0.0f, 0.0f, 0.0f };
        mr::asset::normalizeMorphWeights(notOne, 3, three);
        check(three[0] == 1.0f && three[1] == 0.0f && three[2] == 0.0f,
            "weights summing to exactly one are left alone");
        const float nan = std::numeric_limits<float>::quiet_NaN();
        mr::asset::normalizeMorphWeights(&nan, 1, destination);
        check(destination[0] == 0.0f, "a non-finite weight becomes zero");
    }

    // Weights animation.
    check(scene.animations.size() == 6,
        "a weights channel on a node without morph targets drops its clip");
    const mr::asset::MorphWeightRange* fullRange = weightRangeFor(scene, "Morph full node");
    const mr::asset::Animation* linear = findAnimation(scene, "weights_linear");
    if (linear != nullptr) {
        check(linear->channels.size() == 1 && linear->duration == 1.0f &&
                linear->channels[0].sampler.targetCount == 2u &&
                linear->channels[0].sampler.scalars.size() == 4u,
            "a weights sampler keeps one scalar per target per key");
        mr::asset::AnimationPose pose;
        mr::asset::evaluateAnimationPose(scene, *linear, 0.5f, pose);
        check(pose.weights.size() == scene.morphWeightDefaults.size(),
            "the pose weight vector matches the scene defaults");
        check(poseSliceNearly(pose.weights, fullRange, 0, 0.5f) &&
                poseSliceNearly(pose.weights, fullRange, 1, 0.25f),
            "weights interpolate linearly between keys");
        check(poseSliceNearly(pose.weights, weightRangeFor(scene, "Duplicate node"), 0, 0.5f),
            "unanimated nodes keep their default weights");
        mr::asset::evaluateAnimationPose(scene, *linear, 0.0f, pose);
        check(poseSliceNearly(pose.weights, fullRange, 0, 0.0f) &&
                poseSliceNearly(pose.weights, fullRange, 1, 0.0f),
            "the first key overrides the imported default weights");
        mr::asset::evaluateAnimationPose(scene, *linear, 3.0f, pose);
        check(poseSliceNearly(pose.weights, fullRange, 0, 1.0f) &&
                poseSliceNearly(pose.weights, fullRange, 1, 0.5f),
            "times past the last key clamp to it");
        float sampled[2] = { 0.0f, 0.0f };
        mr::asset::sampleAnimationWeightsChannel(linear->channels[0], 0.25f, sampled);
        check(nearly(sampled[0], 0.25f) && nearly(sampled[1], 0.125f),
            "channel sampling matches the pose evaluation");
    } else {
        check(false, "weights_linear clip is imported");
    }

    const mr::asset::Animation* step = findAnimation(scene, "weights_step");
    const mr::asset::MorphWeightRange* positionRange = weightRangeFor(scene, "Position only node");
    if (step != nullptr) {
        mr::asset::AnimationPose pose;
        bool steps = true;
        const float times[3] = { 0.5f, 1.5f, 3.0f };
        const float expected[3] = { 0.2f, 0.8f, 0.4f };
        for (int index = 0; index < 3; ++index) {
            mr::asset::evaluateAnimationPose(scene, *step, times[index], pose);
            steps = steps && poseSliceNearly(pose.weights, positionRange, 0, expected[index]);
        }
        check(steps, "STEP weights hold until the next key");
    } else {
        check(false, "weights_step clip is imported");
    }

    const mr::asset::Animation* cubic = findAnimation(scene, "weights_cubic");
    if (cubic != nullptr) {
        mr::asset::AnimationPose pose;
        mr::asset::evaluateAnimationPose(scene, *cubic, 1.0f, pose);
        check(poseSliceNearly(pose.weights, weightRangeFor(scene, "Position normal node"), 0, 1.25f),
            "CUBICSPLINE weights follow the hermite tangents");
        mr::asset::evaluateAnimationPose(scene, *cubic, 2.0f, pose);
        check(poseSliceNearly(pose.weights, weightRangeFor(scene, "Position normal node"), 0, 1.0f),
            "CUBICSPLINE weights end on the last key value");
    } else {
        check(false, "weights_cubic clip is imported");
    }

    const mr::asset::Animation* matrix = findAnimation(scene, "weights_matrix");
    if (matrix != nullptr) {
        mr::asset::AnimationPose pose;
        mr::asset::evaluateAnimationPose(scene, *matrix, 1.0f, pose);
        check(poseSliceNearly(pose.weights, weightRangeFor(scene, "Matrix morph node"), 0, 1.0f),
            "weights channels are accepted on nodes with a matrix transform");
    } else {
        check(false, "weights_matrix clip is imported");
    }

    const mr::asset::Animation* cappedClip = findAnimation(scene, "weights_capped");
    if (cappedClip != nullptr) {
        mr::asset::AnimationPose pose;
        mr::asset::evaluateAnimationPose(scene, *cappedClip, 0.5f, pose);
        bool everyTarget = true;
        const mr::asset::MorphWeightRange* range = weightRangeFor(scene, "Capped node");
        for (std::size_t target = 0; target < 17; ++target) {
            everyTarget = everyTarget &&
                poseSliceNearly(pose.weights, range, target, static_cast<float>(target) / 20.0f);
        }
        check(everyTarget && range != nullptr && range->count == 17u,
            "a seventeen-target weights channel samples every slice entry");
    } else {
        check(false, "weights_capped clip is imported");
    }

    const mr::asset::Animation* mixedClip = findAnimation(scene, "weights_mixed");
    check(mixedClip != nullptr && mixedClip->channels.size() == 1 && mixedClip->duration == 1.0f,
        "a weights channel with the wrong value count is skipped without extending the clip");
}

void testMorphShowcase()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_ASSET_DIR) + "/models/morph_showcase.glb", scene, error),
        "morph showcase loads");
    check(scene.morphs.size() == 6, "morph showcase has six morph blocks");
    check(scene.primitives.size() == 9, "morph showcase draws nine primitives");
    check(scene.lights.size() == 2, "morph showcase has two punctual lights");
    check(scene.skins.size() == 1, "morph showcase has one skin");
    if (scene.morphs.size() != 6 || scene.primitives.size() != 9) {
        return;
    }

    std::size_t targetTotal = 0;
    std::size_t deltaFloat4s = 0;
    for (const mr::asset::MorphGeometry& morph : scene.morphs) {
        targetTotal += morph.targetCount;
        deltaFloat4s += morph.deltas.size();
    }
    check(targetTotal == 15, "the showcase stores fifteen morph targets");
    check(deltaFloat4s == 13264, "packed deltas match the documented 212224 bytes");
    check(scene.morphWeightDefaults.size() == 15 &&
            std::all_of(scene.morphWeightDefaults.begin(), scene.morphWeightDefaults.end(),
                [](float weight) { return weight == 0.0f; }),
        "every default weight is zero, so the t=0 pose is the base geometry");

    struct Expectation
    {
        const char* node;
        mr::asset::MorphLayout layout;
        std::uint32_t targets;
    };
    const Expectation expectations[] = {
        { "Squash node", mr::asset::MorphLayout::Position, 2 },
        { "Bulge node", mr::asset::MorphLayout::PositionNormal, 2 },
        { "Lobe node", mr::asset::MorphLayout::PositionNormalTangent, 4 },
        { "Blend node", mr::asset::MorphLayout::PositionNormal, 4 },
        { "Dropped target node", mr::asset::MorphLayout::PositionNormal, 2 },
        { "Morphing column mesh", mr::asset::MorphLayout::PositionNormal, 1 },
    };
    for (const Expectation& expectation : expectations) {
        const mr::asset::Primitive* primitive = primitiveFor(scene, expectation.node);
        const mr::asset::MorphGeometry* morph = morphFor(scene, primitive);
        check(primitive != nullptr && morph != nullptr &&
                morph->layout == expectation.layout &&
                morph->targetCount == expectation.targets &&
                morph->declaredTargetCount == expectation.targets,
            "each showcase object imports its declared delta layout");
    }

    // The malformed first target keeps its slot: driving weights[0] must not
    // move the mesh, which is what the pixel regression relies on.
    const mr::asset::MorphGeometry* dropped =
        morphFor(scene, primitiveFor(scene, "Dropped target node"));
    if (dropped != nullptr) {
        bool slotStaysZero = true;
        bool secondTargetMoves = false;
        for (std::uint32_t vertex = 0; vertex < dropped->vertexCount; ++vertex) {
            for (std::uint32_t slot = 0; slot < dropped->strideInFloat4(); ++slot) {
                slotStaysZero =
                    slotStaysZero && storedDelta(*dropped, vertex, 0, slot) == glm::vec4(0.0f);
            }
            secondTargetMoves = secondTargetMoves ||
                storedDelta(*dropped, vertex, 1, 0) != glm::vec4(0.0f);
        }
        check(slotStaysZero, "the dropped showcase target stores zero deltas in its slot");
        check(secondTargetMoves, "the surviving showcase target keeps its own slot");
    }

    const mr::asset::Primitive* squash = primitiveFor(scene, "Squash node");
    check(squash != nullptr &&
            vecNearly(squash->localBoundsMin, glm::vec3(-0.7975f, -0.9625f, -0.7975f), 1.0e-3f) &&
            vecNearly(squash->localBoundsMax, glm::vec3(0.7975f, 0.9625f, 0.7975f), 1.0e-3f),
        "morph bounds are the weight-independent union of every full target");
    check(squash != nullptr && squash->morphWeightCount == 2 &&
            squash->morphWeightBase == 0,
        "the squash slice addresses its own two weights");

    const mr::asset::Animation* clip = findAnimation(scene, "showcase");
    check(clip != nullptr && clip->channels.size() == 8,
        "the showcase clip carries six weights channels and two joint tracks");
    if (clip == nullptr) {
        return;
    }
    check(nearly(clip->duration, 3.0f), "the showcase clip runs three seconds");

    mr::asset::AnimationPose pose;
    mr::asset::evaluateAnimationPose(scene, *clip, 0.0f, pose);
    check(pose.weights.size() == 15 &&
            std::all_of(pose.weights.begin(), pose.weights.end(),
                [](float weight) { return weight == 0.0f; }),
        "the clip leaves every weight at zero at t=0");
    bool bindPose = true;
    for (std::size_t node = 0; node < scene.nodes.size(); ++node) {
        if (scene.nodes[node].inScene) {
            bindPose = bindPose && matNearly(pose.world[node], scene.nodes[node].worldTransform);
        }
    }
    check(bindPose, "the joint tracks start at the bind pose");

    mr::asset::evaluateAnimationPose(scene, *clip, 1.5f, pose);
    const mr::asset::MorphWeightRange* blend = weightRangeFor(scene, "Blend node");
    bool singleTarget = blend != nullptr && pose.weights.size() == 15 &&
        nearly(pose.weights[blend->offset], 1.0f) &&
        std::count(pose.weights.begin(), pose.weights.end(), 0.0f) == 14;
    check(singleTarget, "t=1.5 drives exactly one target to full weight");

    mr::asset::evaluateAnimationPose(scene, *clip, 2.25f, pose);
    const mr::asset::MorphWeightRange* droppedRange =
        weightRangeFor(scene, "Dropped target node");
    const mr::asset::MorphWeightRange* columnRange =
        weightRangeFor(scene, "Morphing column mesh");
    check(blend != nullptr && droppedRange != nullptr && columnRange != nullptr &&
            poseSliceNearly(pose.weights, blend, 0, 0.3f) &&
            poseSliceNearly(pose.weights, blend, 1, 0.7f) &&
            poseSliceNearly(pose.weights, blend, 2, 0.4f) &&
            poseSliceNearly(pose.weights, blend, 3, 0.5f) &&
            poseSliceNearly(pose.weights, droppedRange, 0, 1.0f) &&
            poseSliceNearly(pose.weights, droppedRange, 1, 0.0f) &&
            poseSliceNearly(pose.weights, columnRange, 0, 0.5f),
        "t=2.25 blends several targets per node and drives only the dropped slot");

    float normalized[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    mr::asset::normalizeMorphWeights(pose.weights.data() + blend->offset, 4, normalized);
    float sum = 0.0f;
    for (float weight : normalized) {
        sum += weight;
    }
    check(nearly(sum, 1.0f) && nearly(normalized[1], 0.7f / 1.9f),
        "the multi-target slice normalizes to unit sum before it reaches the shader");
}

bool imagePixelEquals(
    const mr::asset::ImageData& image,
    std::uint32_t x,
    std::uint32_t y,
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b,
    std::uint8_t a)
{
    if (image.format != mr::asset::ImageFormat::Rgba8 ||
        x >= image.width || y >= image.height) {
        return false;
    }
    const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * 4u;
    return offset + 3 < image.rgba.size() &&
        image.rgba[offset] == r && image.rgba[offset + 1] == g &&
        image.rgba[offset + 2] == b && image.rgba[offset + 3] == a;
}

void testKtx2Textures()
{
    const std::string fixture = std::string(MR_FIXTURE_DIR);

    // UASTC -> BC7; the texture's core PNG fallback must lose to the extension.
    mr::asset::Scene uastc;
    std::string error;
    check(load(fixture + "/ktx2_uastc.gltf", uastc, error), "UASTC KTX2 fixture loads");
    check(uastc.images.size() == 2, "UASTC fixture keeps the KTX2 image and the PNG fallback");
    check(uastc.materials.size() == 1, "UASTC fixture has one material");
    if (uastc.images.size() != 2 || uastc.materials.size() != 1) {
        return;
    }
    const mr::asset::ImageData& bc7 = uastc.images[0];
    check(bc7.format == mr::asset::ImageFormat::Bc7, "UASTC transcodes to BC7");
    check(bc7.width == 64 && bc7.height == 64, "UASTC keeps its base dimensions");
    check(bc7.rgba.empty(), "BC7 images do not store RGBA8 pixels");
    check(bc7.mips.size() == 7, "UASTC BC7 keeps the full 64x64 mip chain");
    check(bc7.valid(), "UASTC BC7 chain sizes are consistent");
    if (bc7.mips.size() == 7) {
        check(bc7.mips.front().bytes.size() == 16u * 16u * 16u,
            "BC7 level 0 stores one 16-byte block per 4x4 texel block");
        check(bc7.mips.back().width == 1 && bc7.mips.back().height == 1 &&
                bc7.mips.back().bytes.size() == 16,
            "BC7 chain ends at a padded 1x1 block");
        check(bc7.byteSize() == 5488u, "BC7 resident size matches the block chain");
    }
    check(uastc.images[1].format == mr::asset::ImageFormat::Rgba8 &&
            uastc.images[1].valid(),
        "the core PNG fallback is still decoded");
    check(uastc.materials[0].baseColorTexture.image == 0,
        "KHR_texture_basisu source is preferred over the core PNG");

    mr::asset::Scene noKtx2;
    check(mr::asset::loadGltf(fixture + "/ktx2_uastc.gltf", -1, noKtx2, error,
              mr::asset::LoadOptions{ false }),
        "UASTC KTX2 loads with KTX2 disabled");
    if (noKtx2.images.size() == 2) {
        const mr::asset::ImageData& rgba = noKtx2.images[0];
        check(rgba.format == mr::asset::ImageFormat::Rgba8,
            "--no-ktx2 transcodes UASTC to RGBA8");
        check(rgba.width == 64 && rgba.height == 64 && rgba.mips.empty() &&
                rgba.valid(),
            "--no-ktx2 keeps level 0 RGBA8 and leaves the mip chain to the renderer");
        check(noKtx2.materials[0].baseColorTexture.image == 0,
            "--no-ktx2 still prefers the basisu source");
    } else {
        check(false, "--no-ktx2 fixture keeps both images");
    }

    // ETC1S -> BC7 through the linear slots.
    mr::asset::Scene etc1s;
    check(load(fixture + "/ktx2_etc1s.gltf", etc1s, error), "ETC1S KTX2 fixture loads");
    check(etc1s.images.size() == 2 && etc1s.materials.size() == 1,
        "ETC1S fixture has two images and one material");
    if (etc1s.images.size() == 2 && etc1s.materials.size() == 1) {
        check(etc1s.images[0].format == mr::asset::ImageFormat::Bc7 &&
                etc1s.images[0].width == 32 && etc1s.images[0].height == 32 &&
                etc1s.images[0].mips.size() == 6 && etc1s.images[0].valid(),
            "ETC1S transcodes to a complete BC7 chain");
        check(etc1s.materials[0].metallicRoughnessTexture.image == 0 &&
                etc1s.materials[0].occlusionTexture.image == 0,
            "the ETC1S source feeds both linear material slots");
    }

    // Native RGBA8 KTX2 is copied verbatim.
    mr::asset::Scene rgba8;
    check(load(fixture + "/ktx2_rgba8.gltf", rgba8, error), "RGBA8 KTX2 fixture loads");
    check(rgba8.images.size() == 1, "RGBA8 fixture has one image");
    if (rgba8.images.size() == 1) {
        const mr::asset::ImageData& image = rgba8.images[0];
        check(image.format == mr::asset::ImageFormat::Rgba8 &&
                image.width == 16 && image.height == 16 &&
                image.mips.empty() && image.valid(),
            "native RGBA8 KTX2 keeps level 0 RGBA8");
        check(imagePixelEquals(image, 0, 0, 0, 0, 128, 255) &&
                imagePixelEquals(image, 5, 7, 85, 119, 128, 255) &&
                imagePixelEquals(image, 15, 15, 255, 255, 128, 255),
            "native RGBA8 KTX2 pixels are copied without conversion");
    }

    // A BasisU file without a complete mip chain falls back to RGBA8 + regen.
    mr::asset::Scene missingMips;
    check(load(fixture + "/ktx2_missing_mips.gltf", missingMips, error),
        "BasisU KTX2 with a single level loads");
    check(missingMips.images.size() == 1, "missing-mip fixture has one image");
    if (missingMips.images.size() == 1) {
        const mr::asset::ImageData& image = missingMips.images[0];
        check(image.format == mr::asset::ImageFormat::Rgba8,
            "incomplete BasisU falls back to RGBA8");
        check(image.width == 64 && image.height == 64 && image.mips.empty() &&
                image.valid(),
            "incomplete BasisU keeps level 0 for mip regeneration");
    }

    // An unusable basisu source falls back to the core PNG.
    mr::asset::Scene fallback;
    check(load(fixture + "/ktx2_core_fallback.gltf", fallback, error),
        "unusable KHR_texture_basisu source falls back to the core image");
    check(fallback.images.size() == 2 && fallback.materials.size() == 1,
        "core fallback fixture keeps both images");
    if (fallback.images.size() == 2 && fallback.materials.size() == 1) {
        check(!fallback.images[0].valid(), "the unsupported KTX2 source is not usable");
        check(fallback.images[1].valid() &&
                fallback.images[1].format == mr::asset::ImageFormat::Rgba8,
            "the core PNG fallback decoded");
        check(fallback.materials[0].baseColorTexture.image == 1,
            "the material uses the core PNG when the basisu source fails");
    }
}

void testMaterialExtensions()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_extensions.glb", scene, error),
        "material extension fixture loads");
    check(scene.materials.size() == 3, "material extension fixture has three materials");
    if (scene.materials.size() != 3) {
        return;
    }

    const mr::asset::Material& plain = scene.materials[0];
    check(!plain.baseColorTexture.hasTransform, "material without the extension has no transform");
    check(mr::asset::isIdentity(plain.baseColorTexture.transform), "absent transform is identity");
    check(plain.emissiveStrength == 1.0f, "emissiveStrength defaults to one");
    check(plain.emissiveFactor == glm::vec3(0.0f), "emissive factor defaults to zero");

    const mr::asset::Material& extended = scene.materials[1];
    const mr::asset::TextureRef& baseColor = extended.baseColorTexture;
    check(baseColor.hasTransform, "baseColorTexture records KHR_texture_transform");
    check(std::abs(baseColor.transform.offset.x - 0.25f) < 1.0e-6f &&
            std::abs(baseColor.transform.offset.y + 0.5f) < 1.0e-6f,
        "baseColor offset is imported");
    check(std::abs(baseColor.transform.rotation - 0.5f) < 1.0e-6f,
        "baseColor rotation is imported");
    check(std::abs(baseColor.transform.scale.x - 2.0f) < 1.0e-6f &&
            std::abs(baseColor.transform.scale.y - 3.0f) < 1.0e-6f,
        "baseColor scale is imported");

    const mr::asset::TextureRef& metallicRoughness = extended.metallicRoughnessTexture;
    check(metallicRoughness.hasTransform &&
            std::abs(metallicRoughness.transform.offset.x + 0.125f) < 1.0e-6f &&
            std::abs(metallicRoughness.transform.offset.y - 0.75f) < 1.0e-6f &&
            metallicRoughness.transform.rotation == 0.0f &&
            std::abs(metallicRoughness.transform.scale.x - 0.5f) < 1.0e-6f &&
            std::abs(metallicRoughness.transform.scale.y - 1.5f) < 1.0e-6f,
        "metallicRoughness transform imports offset and scale only");

    check(extended.normalTexture.hasTransform &&
            extended.normalTexture.transform.offset == glm::vec2(0.0f) &&
            std::abs(extended.normalTexture.transform.rotation + 0.25f) < 1.0e-6f &&
            std::abs(extended.normalTexture.transform.scale.y - 2.0f) < 1.0e-6f,
        "normalTexture transform imports rotation and scale");

    check(extended.occlusionTexture.hasTransform &&
            std::abs(extended.occlusionTexture.transform.offset.x - 0.5f) < 1.0e-6f &&
            std::abs(extended.occlusionTexture.transform.offset.y - 0.5f) < 1.0e-6f &&
            std::abs(extended.occlusionTexture.transform.scale.x - 2.0f) < 1.0e-6f,
        "occlusionTexture transform imports");

    check(extended.emissiveTexture.hasTransform &&
            std::abs(extended.emissiveTexture.transform.rotation - 1.0f) < 1.0e-6f &&
            std::abs(extended.emissiveTexture.transform.offset.x + 0.25f) < 1.0e-6f &&
            std::abs(extended.emissiveTexture.transform.scale.y - 0.75f) < 1.0e-6f,
        "emissiveTexture transform imports");

    check(std::abs(extended.emissiveStrength - 4.0f) < 1.0e-6f,
        "emissiveStrength is imported");
    check(std::abs(extended.emissiveFactor.r - 1.0f) < 1.0e-6f &&
            std::abs(extended.emissiveFactor.g - 2.0f) < 1.0e-6f &&
            std::abs(extended.emissiveFactor.b - 3.0f) < 1.0e-6f,
        "emissiveStrength multiplies the emissive factor on import");

    // uv = 0 must map to the offset: KHR_texture_transform applies it last.
    const glm::vec2 origin = mr::asset::applyTextureTransform(baseColor.transform, glm::vec2(0.0f));
    check(std::abs(origin.x - 0.25f) < 1.0e-5f && std::abs(origin.y + 0.5f) < 1.0e-5f,
        "transform maps the UV origin to the offset");
    const glm::vec2 unitU = mr::asset::applyTextureTransform(baseColor.transform, glm::vec2(1.0f, 0.0f)) - origin;
    const float cosine = std::cos(0.5f);
    const float sine = std::sin(0.5f);
    check(std::abs(unitU.x - cosine * 2.0f) < 1.0e-5f &&
            std::abs(unitU.y - sine * 2.0f) < 1.0e-5f,
        "transform applies scale then rotation on the U axis");
    const glm::vec2 unitV = mr::asset::applyTextureTransform(baseColor.transform, glm::vec2(0.0f, 1.0f)) - origin;
    check(std::abs(unitV.x + sine * 3.0f) < 1.0e-5f &&
            std::abs(unitV.y - cosine * 3.0f) < 1.0e-5f,
        "transform applies scale then rotation on the V axis");

    const mr::asset::Material& defaultStrength = scene.materials[2];
    check(defaultStrength.emissiveStrength == 1.0f,
        "an empty KHR_materials_emissive_strength keeps the default strength");
    check(defaultStrength.emissiveFactor == glm::vec3(0.5f, 0.25f, 0.125f),
        "an empty emissive strength extension leaves the factor unchanged");

    mr::asset::Scene overrideScene;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_texcoord_override.glb", overrideScene, error),
        "texture transform with a texCoord override loads");
    check(overrideScene.materials.size() == 1, "texCoord override fixture has one material");
    if (overrideScene.materials.size() == 1) {
        const mr::asset::TextureRef& ref = overrideScene.materials[0].baseColorTexture;
        check(ref.hasTransform, "texCoord override keeps the transform");
        check(ref.texCoord == 0, "a non-zero texCoord override falls back to UV0");
        check(std::abs(ref.transform.offset.x - 0.1f) < 1.0e-6f &&
                std::abs(ref.transform.offset.y - 0.2f) < 1.0e-6f,
            "texCoord override leaves the UV transform intact");
    }
}

void expectFailure(const char* file, const char* message, const char* reason = nullptr)
{
    mr::asset::Scene scene;
    std::string error;
    const std::string path = std::string(MR_FIXTURE_DIR) + "/" + file;
    check(!mr::asset::loadGltf(path, -1, scene, error), message);
    check(!error.empty(), "failure reports an error message");
    if (reason != nullptr) {
        if (error.find(reason) == std::string::npos) {
            std::fprintf(stderr, "FAIL[%s]: %s\n", file, error.c_str());
        }
        check(error.find(reason) != std::string::npos, "failure names its reason");
    }
}

void testMaterialShadingExtensions()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_shading_extensions.glb",
              scene, error),
        "material shading extension fixture loads");
    check(scene.materials.size() == 7, "material shading fixture has seven materials");
    if (scene.materials.size() != 7) {
        return;
    }

    const mr::asset::Material& plain = scene.materials[0];
    check(!plain.unlit && !plain.hasIor && !plain.hasSpecular,
        "a plain material opts into no shading extension");
    check(plain.ior == 1.5f, "ior defaults to 1.5");
    check(plain.specularFactor == 1.0f, "specularFactor defaults to one");
    check(plain.specularColorFactor == glm::vec3(1.0f),
        "specularColorFactor defaults to white");
    check(!plain.specularTexture && !plain.specularColorTexture,
        "a plain material binds no specular textures");

    const mr::asset::Material& unlit = scene.materials[1];
    check(unlit.unlit, "KHR_materials_unlit is imported");
    check(unlit.baseColorFactor == glm::vec4(0.8f, 0.5f, 0.2f, 1.0f),
        "an unlit material keeps its base color factor");
    check(unlit.baseColorTexture.hasTransform &&
            std::abs(unlit.baseColorTexture.transform.offset.x - 0.1f) < 1.0e-6f &&
            std::abs(unlit.baseColorTexture.transform.offset.y - 0.2f) < 1.0e-6f,
        "an unlit material keeps its base color UV transform");
    check(unlit.metallicFactor == 1.0f && unlit.roughnessFactor == 0.1f,
        "an unlit material still imports the PBR factors it ignores");
    check(unlit.emissiveFactor == glm::vec3(1.0f, 0.0f, 0.0f),
        "an unlit material still imports the emissive factor it ignores");

    const mr::asset::Material& water = scene.materials[2];
    check(water.hasIor && std::abs(water.ior - 1.33f) < 1.0e-6f,
        "KHR_materials_ior imports the index of refraction");
    check(!water.unlit && !water.hasSpecular,
        "an ior-only material leaves the other extension flags clear");

    const mr::asset::Material& glass = scene.materials[3];
    check(glass.hasIor && glass.ior == 1.5f,
        "an empty KHR_materials_ior keeps the default 1.5");

    const mr::asset::Material& legacy = scene.materials[4];
    check(legacy.hasIor && legacy.ior == 0.0f,
        "ior zero is kept as the legacy specular-glossiness mode");

    const mr::asset::Material& tinted = scene.materials[5];
    check(tinted.hasSpecular, "KHR_materials_specular is imported");
    check(std::abs(tinted.specularFactor - 0.25f) < 1.0e-6f,
        "specularFactor is imported");
    check(tinted.specularColorFactor == glm::vec3(0.5f, 1.5f, 2.0f),
        "specularColorFactor above one is kept for the shader to clamp");
    check(tinted.specularTexture && tinted.specularTexture.image >= 0,
        "specularTexture resolves to an image");
    check(tinted.specularTexture.hasTransform &&
            std::abs(tinted.specularTexture.transform.offset.x - 0.3f) < 1.0e-6f &&
            std::abs(tinted.specularTexture.transform.offset.y + 0.2f) < 1.0e-6f &&
            std::abs(tinted.specularTexture.transform.rotation - 0.4f) < 1.0e-6f &&
            std::abs(tinted.specularTexture.transform.scale.x - 1.5f) < 1.0e-6f &&
            std::abs(tinted.specularTexture.transform.scale.y - 2.0f) < 1.0e-6f,
        "specularTexture keeps its KHR_texture_transform");
    check(tinted.specularColorTexture && tinted.specularColorTexture.hasTransform &&
            std::abs(tinted.specularColorTexture.transform.offset.x + 0.15f) < 1.0e-6f &&
            std::abs(tinted.specularColorTexture.transform.offset.y - 0.45f) < 1.0e-6f &&
            tinted.specularColorTexture.transform.rotation == 0.0f &&
            std::abs(tinted.specularColorTexture.transform.scale.x - 0.75f) < 1.0e-6f &&
            std::abs(tinted.specularColorTexture.transform.scale.y - 1.25f) < 1.0e-6f,
        "specularColorTexture keeps its KHR_texture_transform");
    check(tinted.specularTexture.image != tinted.specularColorTexture.image,
        "the two specular slots keep distinct images");

    const mr::asset::Material& combined = scene.materials[6];
    check(combined.hasIor && std::abs(combined.ior - 1.8f) < 1.0e-6f,
        "ior and specular can be combined on one material");
    check(combined.hasSpecular && std::abs(combined.specularFactor - 0.75f) < 1.0e-6f,
        "a combined material keeps its specular factor");
    check(combined.specularColorFactor == glm::vec3(1.0f),
        "an absent specularColorFactor stays white next to an ior");

    // These three extensions are in the fixture's extensionsRequired list.
    check(scene.materials[1].unlit && scene.materials[2].hasIor &&
            scene.materials[5].hasSpecular,
        "unlit, ior and specular are accepted as required extensions");

    expectFailure("material_bad_ior_value.glb",
        "an ior below one is rejected", "either 0 or at least 1.");
    expectFailure("material_bad_ior_type.glb",
        "a non-numeric ior is rejected", "KHR_materials_ior.ior must be a number.");
    expectFailure("material_bad_specular_factor.glb",
        "a specularFactor above one is rejected", "finite and in [0, 1].");
    expectFailure("material_bad_specular_color.glb",
        "a short specularColorFactor is rejected", "array of three numbers.");
    expectFailure("material_bad_specular_texture.glb",
        "an out-of-range specular texture is rejected", "specularTexture references texture");
    expectFailure("material_bad_specular_transform.glb",
        "a malformed specular UV transform is rejected",
        "KHR_texture_transform.offset must be an array of two numbers.");
}

void testMaterialLayers()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_layers_extensions.glb",
              scene, error),
        "material layers fixture loads");
    check(scene.materials.size() == 8, "material layers fixture has eight materials");
    if (scene.materials.size() != 8) {
        return;
    }

    const mr::asset::Material& plain = scene.materials[0];
    check(!plain.hasClearcoat && !plain.hasSheen && !plain.hasAnisotropy &&
            !plain.hasIridescence,
        "a plain material opts into no layer extension");
    check(plain.clearcoatFactor == 0.0f && plain.sheenColorFactor == glm::vec3(0.0f) &&
            plain.anisotropyStrength == 0.0f && plain.iridescenceFactor == 0.0f,
        "a plain material keeps zero layer factors");
    check(!plain.clearcoatTexture && !plain.sheenColorTexture &&
            !plain.anisotropyTexture && !plain.iridescenceThicknessTexture,
        "a plain material binds no layer textures");

    const mr::asset::Material& clearcoat = scene.materials[1];
    check(clearcoat.hasClearcoat, "KHR_materials_clearcoat is imported");
    check(std::abs(clearcoat.clearcoatFactor - 0.8f) < 1.0e-6f,
        "clearcoatFactor is imported");
    check(std::abs(clearcoat.clearcoatRoughnessFactor - 0.25f) < 1.0e-6f,
        "clearcoatRoughnessFactor is imported");
    check(std::abs(clearcoat.clearcoatNormalScale - 0.5f) < 1.0e-6f,
        "clearcoatNormalTexture.scale is imported");
    check(clearcoat.clearcoatTexture && clearcoat.clearcoatTexture.hasTransform &&
            std::abs(clearcoat.clearcoatTexture.transform.offset.x - 0.1f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatTexture.transform.offset.y - 0.2f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatTexture.transform.rotation - 0.3f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatTexture.transform.scale.x - 1.5f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatTexture.transform.scale.y - 2.0f) < 1.0e-6f,
        "clearcoatTexture keeps its KHR_texture_transform");
    check(clearcoat.clearcoatRoughnessTexture &&
            clearcoat.clearcoatRoughnessTexture.hasTransform &&
            std::abs(clearcoat.clearcoatRoughnessTexture.transform.offset.x + 0.2f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatRoughnessTexture.transform.scale.x - 0.5f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatRoughnessTexture.transform.scale.y - 1.5f) < 1.0e-6f,
        "the unbound clearcoatRoughnessTexture is still parsed with its transform");
    check(clearcoat.clearcoatNormalTexture &&
            clearcoat.clearcoatNormalTexture.hasTransform &&
            std::abs(clearcoat.clearcoatNormalTexture.transform.rotation + 0.15f) < 1.0e-6f &&
            std::abs(clearcoat.clearcoatNormalTexture.transform.scale.y - 1.5f) < 1.0e-6f,
        "clearcoatNormalTexture keeps its transform next to the scale");
    check(!clearcoat.hasSheen && !clearcoat.hasAnisotropy && !clearcoat.hasIridescence,
        "a clearcoat-only material leaves the other layer flags clear");

    const mr::asset::Material& sheen = scene.materials[2];
    check(sheen.hasSheen, "KHR_materials_sheen is imported");
    check(sheen.sheenColorFactor == glm::vec3(0.9f, 0.4f, 0.2f),
        "sheenColorFactor is imported");
    check(std::abs(sheen.sheenRoughnessFactor - 0.35f) < 1.0e-6f,
        "sheenRoughnessFactor is imported");
    check(sheen.sheenColorTexture && sheen.sheenColorTexture.hasTransform &&
            std::abs(sheen.sheenColorTexture.transform.offset.x - 0.3f) < 1.0e-6f &&
            std::abs(sheen.sheenColorTexture.transform.offset.y + 0.2f) < 1.0e-6f &&
            std::abs(sheen.sheenColorTexture.transform.scale.x - 2.0f) < 1.0e-6f &&
            std::abs(sheen.sheenColorTexture.transform.scale.y - 1.5f) < 1.0e-6f,
        "sheenColorTexture keeps its KHR_texture_transform");
    check(sheen.sheenRoughnessTexture && sheen.sheenRoughnessTexture.hasTransform &&
            std::abs(sheen.sheenRoughnessTexture.transform.offset.x - 0.05f) < 1.0e-6f &&
            std::abs(sheen.sheenRoughnessTexture.transform.rotation - 0.1f) < 1.0e-6f,
        "the unbound sheenRoughnessTexture is still parsed with its transform");
    check(!sheen.hasClearcoat && !sheen.hasAnisotropy && !sheen.hasIridescence,
        "a sheen-only material leaves the other layer flags clear");

    const mr::asset::Material& anisotropy = scene.materials[3];
    check(anisotropy.hasAnisotropy, "KHR_materials_anisotropy is imported");
    check(std::abs(anisotropy.anisotropyStrength - 0.7f) < 1.0e-6f,
        "anisotropyStrength is imported");
    check(std::abs(anisotropy.anisotropyRotation - 0.9f) < 1.0e-6f,
        "anisotropyRotation is imported");
    check(anisotropy.anisotropyTexture && anisotropy.anisotropyTexture.hasTransform &&
            std::abs(anisotropy.anisotropyTexture.transform.offset.x - 0.4f) < 1.0e-6f &&
            std::abs(anisotropy.anisotropyTexture.transform.offset.y - 0.1f) < 1.0e-6f &&
            std::abs(anisotropy.anisotropyTexture.transform.rotation - 0.2f) < 1.0e-6f &&
            std::abs(anisotropy.anisotropyTexture.transform.scale.x - 1.5f) < 1.0e-6f,
        "anisotropyTexture keeps its KHR_texture_transform");
    check(!anisotropy.hasClearcoat && !anisotropy.hasSheen && !anisotropy.hasIridescence,
        "an anisotropy-only material leaves the other layer flags clear");

    const mr::asset::Material& iridescence = scene.materials[4];
    check(iridescence.hasIridescence, "KHR_materials_iridescence is imported");
    check(std::abs(iridescence.iridescenceFactor - 0.6f) < 1.0e-6f,
        "iridescenceFactor is imported");
    check(std::abs(iridescence.iridescenceIor - 1.4f) < 1.0e-6f,
        "iridescenceIor is imported");
    check(std::abs(iridescence.iridescenceThicknessMinimum - 200.0f) < 1.0e-4f &&
            std::abs(iridescence.iridescenceThicknessMaximum - 500.0f) < 1.0e-4f,
        "iridescence thickness bounds are imported");
    check(iridescence.iridescenceTexture && iridescence.iridescenceTexture.hasTransform &&
            std::abs(iridescence.iridescenceTexture.transform.offset.x - 0.15f) < 1.0e-6f &&
            std::abs(iridescence.iridescenceTexture.transform.scale.y - 2.0f) < 1.0e-6f,
        "the unbound iridescenceTexture is still parsed with its transform");
    check(iridescence.iridescenceThicknessTexture &&
            iridescence.iridescenceThicknessTexture.hasTransform &&
            std::abs(iridescence.iridescenceThicknessTexture.transform.offset.x + 0.1f) < 1.0e-6f &&
            std::abs(iridescence.iridescenceThicknessTexture.transform.offset.y - 0.25f) < 1.0e-6f &&
            std::abs(iridescence.iridescenceThicknessTexture.transform.rotation - 0.35f) < 1.0e-6f,
        "iridescenceThicknessTexture keeps its KHR_texture_transform");
    check(!iridescence.hasClearcoat && !iridescence.hasSheen && !iridescence.hasAnisotropy,
        "an iridescence-only material leaves the other layer flags clear");

    const mr::asset::Material& fabric = scene.materials[5];
    check(fabric.hasClearcoat && fabric.hasSheen && !fabric.hasAnisotropy &&
            !fabric.hasIridescence,
        "clearcoat and sheen combine on one material");
    check(std::abs(fabric.clearcoatFactor - 0.5f) < 1.0e-6f &&
            std::abs(fabric.clearcoatRoughnessFactor - 0.6f) < 1.0e-6f,
        "a combined material keeps its clearcoat factors");
    check(fabric.sheenColorFactor == glm::vec3(0.5f, 0.6f, 0.7f) &&
            std::abs(fabric.sheenRoughnessFactor - 0.5f) < 1.0e-6f,
        "a combined material keeps its sheen factors");

    const mr::asset::Material& full = scene.materials[6];
    check(full.hasClearcoat && full.hasSheen && full.hasAnisotropy &&
            full.hasIridescence,
        "all four layers can share one material");
    check(std::abs(full.clearcoatFactor - 0.9f) < 1.0e-6f &&
            std::abs(full.clearcoatRoughnessFactor - 0.1f) < 1.0e-6f &&
            std::abs(full.clearcoatNormalScale - 1.0f) < 1.0e-6f,
        "the full material keeps its coat parameters");
    check(full.sheenColorFactor == glm::vec3(0.3f, 0.5f, 0.4f) &&
            std::abs(full.sheenRoughnessFactor - 0.2f) < 1.0e-6f,
        "the full material keeps its sheen parameters");
    check(std::abs(full.anisotropyStrength - 0.4f) < 1.0e-6f &&
            std::abs(full.anisotropyRotation + 0.5f) < 1.0e-6f,
        "the full material keeps its anisotropy parameters");
    check(std::abs(full.iridescenceFactor - 0.3f) < 1.0e-6f &&
            std::abs(full.iridescenceIor - 2.0f) < 1.0e-6f &&
            std::abs(full.iridescenceThicknessMaximum - 300.0f) < 1.0e-4f,
        "the full material keeps its iridescence parameters");
    check(full.clearcoatTexture && full.clearcoatNormalTexture &&
            full.sheenColorTexture && full.anisotropyTexture &&
            full.iridescenceThicknessTexture,
        "the full material binds all five supported layer maps");
    check(!full.clearcoatRoughnessTexture && !full.sheenRoughnessTexture &&
            !full.iridescenceTexture,
        "the full material omits the three unbound maps");

    const mr::asset::Material& defaults = scene.materials[7];
    check(defaults.hasClearcoat && defaults.hasSheen && defaults.hasAnisotropy &&
            defaults.hasIridescence,
        "empty extension objects still opt the material into the layers");
    check(defaults.clearcoatFactor == 0.0f &&
            defaults.clearcoatRoughnessFactor == 0.0f &&
            defaults.clearcoatNormalScale == 1.0f,
        "empty clearcoat keeps its zero factors and unit normal scale");
    check(defaults.sheenColorFactor == glm::vec3(0.0f) &&
            defaults.sheenRoughnessFactor == 0.0f,
        "empty sheen keeps a black color and zero roughness");
    check(defaults.anisotropyStrength == 0.0f && defaults.anisotropyRotation == 0.0f,
        "empty anisotropy keeps zero strength and rotation");
    check(defaults.iridescenceFactor == 0.0f && defaults.iridescenceIor == 1.3f &&
            defaults.iridescenceThicknessMinimum == 100.0f &&
            defaults.iridescenceThicknessMaximum == 400.0f,
        "empty iridescence keeps the 1.3 ior and 100/400 nm defaults");
    check(!defaults.clearcoatTexture && !defaults.clearcoatNormalTexture &&
            !defaults.sheenColorTexture && !defaults.anisotropyTexture &&
            !defaults.iridescenceThicknessTexture,
        "empty extensions bind no layer textures");

    // All four names sit in the fixture's extensionsRequired list.
    check(clearcoat.hasClearcoat && sheen.hasSheen && anisotropy.hasAnisotropy &&
            iridescence.hasIridescence,
        "clearcoat, sheen, anisotropy and iridescence are accepted as required extensions");

    expectFailure("material_bad_clearcoat_factor.glb",
        "a clearcoatFactor above one is rejected",
        "KHR_materials_clearcoat.clearcoatFactor must be finite and in [0, 1].");
    expectFailure("material_bad_clearcoat_roughness.glb",
        "a negative clearcoatRoughnessFactor is rejected",
        "KHR_materials_clearcoat.clearcoatRoughnessFactor must be finite and in [0, 1].");
    expectFailure("material_bad_clearcoat_normal_scale.glb",
        "a non-numeric coat normal scale is rejected",
        "KHR_materials_clearcoat.clearcoatNormalTexture.scale must be a number.");
    expectFailure("material_bad_clearcoat_normal_transform.glb",
        "a malformed coat normal UV transform is rejected",
        "KHR_texture_transform.offset must be an array of two numbers.");
    expectFailure("material_bad_sheen_color.glb",
        "a short sheenColorFactor is rejected",
        "KHR_materials_sheen.sheenColorFactor must be an array of three numbers.");
    expectFailure("material_bad_sheen_roughness.glb",
        "a sheenRoughnessFactor above one is rejected",
        "KHR_materials_sheen.sheenRoughnessFactor must be finite and in [0, 1].");
    expectFailure("material_bad_anisotropy_strength.glb",
        "an anisotropyStrength above one is rejected",
        "KHR_materials_anisotropy.anisotropyStrength must be finite and in [0, 1].");
    expectFailure("material_bad_anisotropy_rotation.glb",
        "a non-numeric anisotropyRotation is rejected",
        "KHR_materials_anisotropy.anisotropyRotation must be a number.");
    expectFailure("material_bad_iridescence_ior.glb",
        "an iridescenceIor below one is rejected",
        "KHR_materials_iridescence.iridescenceIor must be finite and at least 1.");
    expectFailure("material_bad_iridescence_thickness.glb",
        "a negative thickness minimum is rejected",
        "KHR_materials_iridescence.iridescenceThicknessMinimum must be finite and non-negative.");
}

void testMaterialTransmission()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_transmission_extensions.glb",
              scene, error),
        "material transmission fixture loads");
    check(scene.materials.size() == 8, "material transmission fixture has eight materials");
    if (scene.materials.size() != 8) {
        return;
    }

    const mr::asset::Material& plain = scene.materials[0];
    check(!plain.hasTransmission && !plain.hasVolume,
        "a plain material opts into neither transmission nor volume");
    check(plain.transmissionFactor == 0.0f && plain.thicknessFactor == 0.0f,
        "a plain material keeps zero transmission and thickness");
    check(std::isinf(plain.attenuationDistance) && plain.attenuationDistance > 0.0f,
        "a plain material keeps the infinite attenuation distance");
    check(plain.attenuationColor == glm::vec3(1.0f),
        "a plain material keeps a white attenuation color");
    check(!plain.transmissionTexture && !plain.thicknessTexture,
        "a plain material binds no transmission textures");

    const mr::asset::Material& transmission = scene.materials[1];
    check(transmission.hasTransmission && !transmission.hasVolume,
        "KHR_materials_transmission is imported without volume");
    check(std::abs(transmission.transmissionFactor - 0.7f) < 1.0e-6f,
        "transmissionFactor is imported");
    check(!transmission.transmissionTexture && !transmission.thicknessTexture,
        "a factor-only material binds no transmission textures");
    check(std::isinf(transmission.attenuationDistance),
        "a transmission-only material keeps the infinite attenuation distance");

    const mr::asset::Material& textured = scene.materials[2];
    check(textured.hasTransmission && textured.hasVolume &&
            std::abs(textured.transmissionFactor - 0.9f) < 1.0e-6f &&
            std::abs(textured.thicknessFactor - 0.8f) < 1.0e-6f,
        "transmission and volume combine on one material");
    check(textured.transmissionTexture && textured.transmissionTexture.image >= 0 &&
            textured.transmissionTexture.hasTransform &&
            std::abs(textured.transmissionTexture.transform.offset.x - 0.15f) < 1.0e-6f &&
            std::abs(textured.transmissionTexture.transform.offset.y - 0.25f) < 1.0e-6f &&
            std::abs(textured.transmissionTexture.transform.rotation - 0.35f) < 1.0e-6f &&
            std::abs(textured.transmissionTexture.transform.scale.x - 1.5f) < 1.0e-6f &&
            std::abs(textured.transmissionTexture.transform.scale.y - 2.0f) < 1.0e-6f,
        "transmissionTexture keeps its KHR_texture_transform");
    check(textured.thicknessTexture && textured.thicknessTexture.image >= 0 &&
            textured.thicknessTexture.hasTransform &&
            std::abs(textured.thicknessTexture.transform.offset.x + 0.2f) < 1.0e-6f &&
            std::abs(textured.thicknessTexture.transform.offset.y - 0.1f) < 1.0e-6f &&
            std::abs(textured.thicknessTexture.transform.rotation + 0.4f) < 1.0e-6f &&
            std::abs(textured.thicknessTexture.transform.scale.x - 0.75f) < 1.0e-6f &&
            std::abs(textured.thicknessTexture.transform.scale.y - 1.25f) < 1.0e-6f,
        "thicknessTexture keeps its KHR_texture_transform");
    check(textured.transmissionTexture.image != textured.thicknessTexture.image,
        "the transmission and thickness slots keep distinct images");
    check(std::isinf(textured.attenuationDistance) &&
            textured.attenuationColor == glm::vec3(1.0f),
        "an absent attenuation keeps the infinite distance and white color");

    const mr::asset::Material& volume = scene.materials[3];
    check(volume.hasVolume, "a volume-only material still records KHR_materials_volume");
    check(!volume.hasTransmission && volume.transmissionFactor == 0.0f,
        "volume without transmission loads but stays non-transmissive");
    check(std::abs(volume.thicknessFactor - 0.75f) < 1.0e-6f &&
            std::abs(volume.attenuationDistance - 2.5f) < 1.0e-6f &&
            volume.attenuationColor == glm::vec3(0.8f, 0.9f, 0.95f),
        "an ignored volume still imports its fields");

    const mr::asset::Material& tinted = scene.materials[4];
    check(tinted.hasTransmission && tinted.hasVolume &&
            std::abs(tinted.transmissionFactor - 0.5f) < 1.0e-6f,
        "a tinted volume combines both extensions");
    check(std::abs(tinted.thicknessFactor - 1.25f) < 1.0e-6f &&
            std::abs(tinted.attenuationDistance - 0.75f) < 1.0e-6f &&
            tinted.attenuationColor == glm::vec3(0.9f, 0.3f, 0.2f),
        "a tinted volume imports thickness, distance and color");

    const mr::asset::Material& water = scene.materials[5];
    check(water.hasTransmission && std::abs(water.transmissionFactor - 1.0f) < 1.0e-6f,
        "a full transmission factor is imported");
    check(water.hasIor && std::abs(water.ior - 1.33f) < 1.0e-6f && !water.hasVolume,
        "transmission combines with a custom index of refraction");
    check(std::isinf(water.attenuationDistance),
        "an ior-only transmissive material keeps the infinite attenuation distance");

    const mr::asset::Material& defaults = scene.materials[6];
    check(defaults.hasTransmission && defaults.transmissionFactor == 0.0f,
        "an empty KHR_materials_transmission opts in with a zero factor");
    check(!defaults.hasVolume && std::isinf(defaults.attenuationDistance) &&
            defaults.attenuationColor == glm::vec3(1.0f),
        "an empty transmission extension keeps the volume defaults");
    check(!defaults.transmissionTexture && !defaults.thicknessTexture,
        "an empty transmission extension binds no textures");

    const mr::asset::Material& unlit = scene.materials[7];
    check(unlit.unlit && unlit.hasTransmission &&
            std::abs(unlit.transmissionFactor - 1.0f) < 1.0e-6f,
        "unlit and transmission both import; the renderer prefers unlit");

    // Both names sit in the fixture's extensionsRequired list.
    check(transmission.hasTransmission && textured.hasVolume,
        "transmission and volume are accepted as required extensions");

    expectFailure("material_bad_transmission_factor.glb",
        "a transmissionFactor above one is rejected",
        "KHR_materials_transmission.transmissionFactor must be finite and in [0, 1].");
    expectFailure("material_bad_transmission_factor_type.glb",
        "a non-numeric transmissionFactor is rejected",
        "KHR_materials_transmission.transmissionFactor must be a number.");
    expectFailure("material_bad_transmission_texture.glb",
        "an out-of-range transmission texture is rejected",
        "transmissionTexture references texture 99");
    expectFailure("material_bad_transmission_transform.glb",
        "a malformed transmission UV transform is rejected",
        "KHR_texture_transform.offset must be an array of two numbers.");
    expectFailure("material_bad_thickness_factor.glb",
        "a negative thicknessFactor is rejected",
        "KHR_materials_volume.thicknessFactor must be finite and non-negative.");
    expectFailure("material_bad_thickness_transform.glb",
        "a malformed thickness UV transform is rejected",
        "KHR_texture_transform.scale must be an array of two numbers.");
    expectFailure("material_bad_attenuation_distance.glb",
        "a zero attenuationDistance is rejected",
        "KHR_materials_volume.attenuationDistance must be finite and greater than 0.");
    expectFailure("material_bad_attenuation_distance_type.glb",
        "a non-numeric attenuationDistance is rejected",
        "KHR_materials_volume.attenuationDistance must be a number.");
    expectFailure("material_bad_attenuation_color_shape.glb",
        "a short attenuationColor is rejected",
        "KHR_materials_volume.attenuationColor must be an array of three numbers.");
    expectFailure("material_bad_attenuation_color_range.glb",
        "an attenuationColor above one is rejected",
        "KHR_materials_volume.attenuationColor must be finite and in [0, 1].");
}

void testMaterialDiffuseTransmission()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) +
                  "/material_diffuse_transmission_extensions.glb",
              scene, error),
        "material diffuse transmission fixture loads");
    check(scene.materials.size() == 8,
        "material diffuse transmission fixture has eight materials");
    if (scene.materials.size() != 8) {
        return;
    }

    const mr::asset::Material& plain = scene.materials[0];
    check(!plain.hasDiffuseTransmission && !plain.hasDispersion,
        "a plain material opts into neither diffuse transmission nor dispersion");
    check(plain.diffuseTransmissionFactor == 0.0f &&
            plain.diffuseTransmissionColorFactor == glm::vec3(1.0f) &&
            plain.dispersion == 0.0f,
        "a plain material keeps the extension defaults");
    check(!plain.diffuseTransmissionTexture && !plain.diffuseTransmissionColorTexture,
        "a plain material binds no diffuse transmission textures");

    const mr::asset::Material& diffuse = scene.materials[1];
    check(diffuse.hasDiffuseTransmission && !diffuse.hasDispersion,
        "KHR_materials_diffuse_transmission is imported without dispersion");
    check(std::abs(diffuse.diffuseTransmissionFactor - 0.6f) < 1.0e-6f,
        "diffuseTransmissionFactor is imported");
    check(diffuse.diffuseTransmissionColorFactor == glm::vec3(1.0f),
        "an absent diffuse transmission colour factor stays white");
    check(!diffuse.diffuseTransmissionTexture && !diffuse.diffuseTransmissionColorTexture,
        "a factor-only material binds no diffuse transmission textures");

    const mr::asset::Material& textured = scene.materials[2];
    check(textured.hasDiffuseTransmission &&
            std::abs(textured.diffuseTransmissionFactor - 0.75f) < 1.0e-6f,
        "a textured diffuse transmission material imports its factor");
    check(textured.diffuseTransmissionColorFactor ==
            glm::vec3(0.8f, 0.9f, 1.0f),
        "diffuseTransmissionColorFactor is imported");
    check(textured.diffuseTransmissionTexture &&
            textured.diffuseTransmissionTexture.image >= 0 &&
            textured.diffuseTransmissionTexture.hasTransform &&
            std::abs(textured.diffuseTransmissionTexture.transform.offset.x - 0.15f) <
                1.0e-6f &&
            std::abs(textured.diffuseTransmissionTexture.transform.offset.y - 0.25f) <
                1.0e-6f &&
            std::abs(textured.diffuseTransmissionTexture.transform.rotation - 0.35f) <
                1.0e-6f &&
            std::abs(textured.diffuseTransmissionTexture.transform.scale.x - 1.5f) <
                1.0e-6f &&
            std::abs(textured.diffuseTransmissionTexture.transform.scale.y - 2.0f) <
                1.0e-6f,
        "diffuseTransmissionTexture keeps its KHR_texture_transform");
    check(textured.diffuseTransmissionColorTexture &&
            textured.diffuseTransmissionColorTexture.image >= 0 &&
            textured.diffuseTransmissionColorTexture.hasTransform &&
            std::abs(
                textured.diffuseTransmissionColorTexture.transform.offset.x + 0.2f) <
                1.0e-6f &&
            std::abs(
                textured.diffuseTransmissionColorTexture.transform.offset.y - 0.1f) <
                1.0e-6f &&
            std::abs(
                textured.diffuseTransmissionColorTexture.transform.rotation + 0.4f) <
                1.0e-6f &&
            std::abs(
                textured.diffuseTransmissionColorTexture.transform.scale.x - 0.75f) <
                1.0e-6f &&
            std::abs(
                textured.diffuseTransmissionColorTexture.transform.scale.y - 1.25f) <
                1.0e-6f,
        "diffuseTransmissionColorTexture keeps its KHR_texture_transform");
    check(textured.diffuseTransmissionTexture.image !=
            textured.diffuseTransmissionColorTexture.image,
        "the mask and colour slots keep distinct images");

    const mr::asset::Material& overridden = scene.materials[3];
    check(overridden.hasTransmission &&
            std::abs(overridden.transmissionFactor - 0.7f) < 1.0e-6f &&
            overridden.hasDiffuseTransmission &&
            std::abs(overridden.diffuseTransmissionFactor - 0.9f) < 1.0e-6f,
        "a transmission override imports both layers; the renderer prefers transmission");

    const mr::asset::Material& zeroTransmission = scene.materials[4];
    check(zeroTransmission.hasTransmission &&
            zeroTransmission.transmissionFactor == 0.0f &&
            zeroTransmission.hasDiffuseTransmission &&
            std::abs(zeroTransmission.diffuseTransmissionFactor - 0.5f) < 1.0e-6f,
        "a zero transmission factor does not suppress the diffuse layer");

    const mr::asset::Material& dispersion = scene.materials[5];
    check(dispersion.hasDispersion &&
            std::abs(dispersion.dispersion - 0.8f) < 1.0e-6f,
        "dispersion is imported");
    check(dispersion.hasTransmission && dispersion.hasVolume,
        "dispersion combines with transmission and volume");

    const mr::asset::Material& ignoredDispersion = scene.materials[6];
    check(ignoredDispersion.hasDispersion &&
            std::abs(ignoredDispersion.dispersion - 0.5f) < 1.0e-6f &&
            ignoredDispersion.hasTransmission && !ignoredDispersion.hasVolume,
        "dispersion without volume loads but has no effect");

    const mr::asset::Material& defaults = scene.materials[7];
    check(defaults.hasDiffuseTransmission &&
            defaults.diffuseTransmissionFactor == 0.0f &&
            defaults.diffuseTransmissionColorFactor == glm::vec3(1.0f),
        "an empty KHR_materials_diffuse_transmission opts in with the defaults");
    check(defaults.hasDispersion && defaults.dispersion == 0.0f,
        "an empty KHR_materials_dispersion opts in with a zero dispersion");
    check(!defaults.diffuseTransmissionTexture &&
            !defaults.diffuseTransmissionColorTexture,
        "an empty diffuse transmission extension binds no textures");

    // Both names sit in the fixture's extensionsRequired list.
    check(diffuse.hasDiffuseTransmission && dispersion.hasDispersion,
        "diffuse transmission and dispersion are accepted as required extensions");

    expectFailure("material_bad_diffuse_transmission_factor.glb",
        "a diffuseTransmissionFactor above one is rejected",
        "KHR_materials_diffuse_transmission.diffuseTransmissionFactor must be finite and in [0, 1].");
    expectFailure("material_bad_diffuse_transmission_factor_type.glb",
        "a non-numeric diffuseTransmissionFactor is rejected",
        "KHR_materials_diffuse_transmission.diffuseTransmissionFactor must be a number.");
    expectFailure("material_bad_diffuse_transmission_texture.glb",
        "an out-of-range diffuse transmission texture is rejected",
        "diffuseTransmissionTexture references texture 99");
    expectFailure("material_bad_diffuse_transmission_transform.glb",
        "a malformed diffuse transmission UV transform is rejected",
        "KHR_texture_transform.offset must be an array of two numbers.");
    expectFailure("material_bad_diffuse_color_factor_shape.glb",
        "a short diffuse transmission colour factor is rejected",
        "KHR_materials_diffuse_transmission.diffuseTransmissionColorFactor must be an array of three numbers.");
    expectFailure("material_bad_diffuse_color_factor_range.glb",
        "a diffuse transmission colour factor above one is rejected",
        "KHR_materials_diffuse_transmission.diffuseTransmissionColorFactor must be finite and in [0, 1].");
    expectFailure("material_bad_diffuse_color_texture.glb",
        "an out-of-range diffuse transmission colour texture is rejected",
        "diffuseTransmissionColorTexture references texture 99");
    expectFailure("material_bad_diffuse_color_transform.glb",
        "a malformed diffuse transmission colour UV transform is rejected",
        "KHR_texture_transform.scale must be an array of two numbers.");
    expectFailure("material_bad_dispersion_negative.glb",
        "a negative dispersion is rejected",
        "KHR_materials_dispersion.dispersion must be finite and non-negative.");
    expectFailure("material_bad_dispersion_type.glb",
        "a non-numeric dispersion is rejected",
        "KHR_materials_dispersion.dispersion must be a number.");
}

void testMaterialVariants()
{
    const std::string fixture = MR_FIXTURE_DIR;
    std::string error;

    mr::asset::Scene core;
    check(load(fixture + "/material_variants.glb", core, error),
        "the KHR_materials_variants fixture loads without a selection");
    check(core.variants.size() == 3 && core.selectedVariant == -1,
        "no selection keeps the variant table and the -1 sentinel");
    if (core.variants.size() == 3) {
        check(core.variants[0] == "Red" && core.variants[1] == "Green" &&
                core.variants[2] == "Blue",
            "variants keep their file order and names");
    }
    check(core.materials.size() == 7, "the variant fixture imports seven materials");

    const mr::asset::Primitive* coreFull = primitiveFor(core, "Full coverage node");
    const mr::asset::Primitive* corePartial = primitiveFor(core, "Partial coverage node");
    const mr::asset::Primitive* coreUnmapped = primitiveFor(core, "No mapping node");
    const mr::asset::Primitive* coreSplit = primitiveFor(core, "Two mappings node");
    check(coreFull != nullptr && corePartial != nullptr && coreUnmapped != nullptr &&
            coreSplit != nullptr,
        "all four variant fixture primitives are drawn");
    if (coreFull != nullptr && corePartial != nullptr && coreUnmapped != nullptr &&
        coreSplit != nullptr) {
        check(coreFull->material == 0 && corePartial->material == 0 &&
                coreUnmapped->material == 0 && coreSplit->material == 0,
            "without a selection every primitive keeps its core material");
        check(coreFull->alphaMode == mr::asset::AlphaMode::Opaque && !coreFull->doubleSided,
            "the core material drives the drawable alpha state");
    }

    // Name selection and index selection resolve to the same variant and remap
    // identically; neither rewrites the material table.
    mr::asset::Scene byName;
    check(loadVariant(fixture + "/material_variants.glb", "Green", byName, error),
        "a variant name selects a variant");
    mr::asset::Scene byIndex;
    check(loadVariant(fixture + "/material_variants.glb", "1", byIndex, error),
        "a numeric variant selection resolves by index");
    check(byName.selectedVariant == 1 && byIndex.selectedVariant == 1,
        "the name and the index resolve to the same variant");
    for (const char* node : { "Full coverage node", "Partial coverage node",
             "No mapping node", "Two mappings node" }) {
        const mr::asset::Primitive* named = primitiveFor(byName, node);
        const mr::asset::Primitive* indexed = primitiveFor(byIndex, node);
        check(named != nullptr && indexed != nullptr && named->material == indexed->material,
            "name and index selection remap identically");
    }

    bool materialsUnchanged = byName.materials.size() == core.materials.size();
    if (materialsUnchanged) {
        for (std::size_t i = 0; i < core.materials.size(); ++i) {
            materialsUnchanged = materialsUnchanged &&
                byName.materials[i].baseColorFactor == core.materials[i].baseColorFactor &&
                byName.materials[i].alphaMode == core.materials[i].alphaMode &&
                byName.materials[i].alphaCutoff == core.materials[i].alphaCutoff &&
                byName.materials[i].doubleSided == core.materials[i].doubleSided &&
                byName.materials[i].metallicFactor == core.materials[i].metallicFactor &&
                byName.materials[i].roughnessFactor == core.materials[i].roughnessFactor;
        }
    }
    check(materialsUnchanged, "selection never rewrites the material table");

    const mr::asset::Primitive* greenFull = primitiveFor(byName, "Full coverage node");
    const mr::asset::Primitive* greenPartial = primitiveFor(byName, "Partial coverage node");
    const mr::asset::Primitive* greenUnmapped = primitiveFor(byName, "No mapping node");
    const mr::asset::Primitive* greenSplit = primitiveFor(byName, "Two mappings node");
    if (greenFull != nullptr && greenPartial != nullptr && greenUnmapped != nullptr &&
        greenSplit != nullptr) {
        check(greenFull->material == 2,
            "a full-coverage primitive takes the selected variant's material");
        check(greenPartial->material == 4,
            "a partial mapping applies exactly to the variant it lists");
        check(greenUnmapped->material == 0,
            "an unmapped primitive keeps its core material");
        check(greenSplit->material == 0,
            "a two-mapping primitive keeps its core material for the uncovered variant");
        check(greenFull->alphaMode == mr::asset::AlphaMode::Mask && greenFull->doubleSided,
            "alphaMode and doubleSided follow the remapped material");
    }

    mr::asset::Scene red;
    check(loadVariant(fixture + "/material_variants.glb", "0", red, error),
        "the first variant is reachable by index");
    const mr::asset::Primitive* redFull = primitiveFor(red, "Full coverage node");
    const mr::asset::Primitive* redPartial = primitiveFor(red, "Partial coverage node");
    const mr::asset::Primitive* redSplit = primitiveFor(red, "Two mappings node");
    check(red.selectedVariant == 0 && redFull != nullptr && redFull->material == 1 &&
            redPartial != nullptr && redPartial->material == 0 &&
            redSplit != nullptr && redSplit->material == 5,
        "the first variant remaps full and split coverage only");

    mr::asset::Scene blue;
    check(loadVariant(fixture + "/material_variants.glb", "Blue", blue, error),
        "the last variant is reachable by name");
    const mr::asset::Primitive* blueFull = primitiveFor(blue, "Full coverage node");
    const mr::asset::Primitive* bluePartial = primitiveFor(blue, "Partial coverage node");
    const mr::asset::Primitive* blueSplit = primitiveFor(blue, "Two mappings node");
    check(blue.selectedVariant == 2 && blueFull != nullptr && blueFull->material == 3 &&
            bluePartial != nullptr && bluePartial->material == 0 &&
            blueSplit != nullptr && blueSplit->material == 6,
        "the last variant remaps full and split coverage only");

    mr::asset::Scene duplicate;
    check(loadVariant(fixture + "/material_variants_duplicate.glb", "Twin", duplicate, error),
        "a duplicate variant name still loads");
    check(duplicate.variants.size() == 2 && duplicate.selectedVariant == 0,
        "a duplicate name selects its first occurrence");
    const mr::asset::Primitive* firstTwin = primitiveFor(duplicate, "Twin box node");
    check(firstTwin != nullptr && firstTwin->material == 1,
        "the first twin maps its primitive to the first material");

    mr::asset::Scene secondTwin;
    check(loadVariant(fixture + "/material_variants_duplicate.glb", "1", secondTwin, error),
        "the second twin is still reachable by index");
    const mr::asset::Primitive* secondTwinPrimitive = primitiveFor(secondTwin, "Twin box node");
    check(secondTwin.selectedVariant == 1 && secondTwinPrimitive != nullptr &&
            secondTwinPrimitive->material == 2,
        "index selection reaches the duplicate-name variant");

    mr::asset::Scene rejected;
    std::string selectionError;
    check(!loadVariant(fixture + "/material_variants.glb", "Greenish", rejected, selectionError),
        "an unknown variant name fails");
    check(selectionError.find(
              "Variant 'Greenish' was not found. Available variants: 'Red' (0), 'Green' (1), 'Blue' (2).") !=
            std::string::npos,
        "the unknown name error lists every available variant");
    check(!loadVariant(fixture + "/material_variants.glb", "9", rejected, selectionError) &&
            selectionError.find("Variant '9' was not found.") != std::string::npos,
        "an out-of-range variant index fails");
    check(!loadVariant(fixture + "/quantized_required.glb", "Default", rejected, selectionError) &&
            selectionError.find("declares no KHR_materials_variants variants") !=
                std::string::npos,
        "selecting a variant on an asset without the extension fails");

    expectFailure("material_bad_variants_root.glb",
        "a non-array variants table is rejected",
        "KHR_materials_variants must be an object with a 'variants' array.");
    expectFailure("material_bad_variants_name.glb",
        "a variant entry without a name is rejected",
        "variants[1] must be an object with a string 'name'.");
    expectFailure("material_bad_variants_mapping_material.glb",
        "a mapping material index out of range is rejected",
        "mapping[0] material 99 is out of range (1 material(s)).");
    expectFailure("material_bad_variants_mapping_index.glb",
        "a mapping variant index out of range is rejected",
        "mapping[0] variant 5 is out of range (1 variant(s)).");
    expectFailure("material_bad_variants_empty_mappings.glb",
        "an empty mappings array is rejected even without a selection",
        "mappings must be a non-empty array.");
}

void testMeshQuantization()
{
    const std::string fixture = MR_FIXTURE_DIR;
    std::string error;

    // Both declaration styles import: the required file is the spec path, the
    // used-only file exercises the registered lenient deviation.
    mr::asset::Scene required;
    check(load(fixture + "/quantized_required.glb", required, error),
        "a required KHR_mesh_quantization asset loads");
    check(required.vertices.size() == 3,
        "the required fixture imports its three quantized vertices");
    if (required.vertices.size() == 3) {
        check(vecNearly(required.vertices[0].position, glm::vec3(-1.0f, 0.0f, 0.0f)) &&
                vecNearly(required.vertices[1].position, glm::vec3(1.0f, 0.0f, 0.0f)) &&
                vecNearly(required.vertices[2].position, glm::vec3(0.0f, 1.0f, 0.0f)),
            "SHORT-normalized positions decode across the full [-1, 1] range");
    }

    mr::asset::Scene usedOnly;
    check(load(fixture + "/quantized_used_only.glb", usedOnly, error),
        "a used-only KHR_mesh_quantization asset loads");
    check(usedOnly.vertices.size() == 3 &&
            vecNearly(usedOnly.vertices[1].position, glm::vec3(1.0f, 0.0f, 0.0f)),
        "the used-only fixture decodes the same quantized positions");

    mr::asset::Scene scene;
    check(load(fixture + "/quantized_attributes.glb", scene, error),
        "the KHR_mesh_quantization attribute fixture loads");
    check(scene.vertices.size() == 15, "the attribute fixture imports fifteen vertices");
    check(scene.primitives.size() == 5, "the attribute fixture draws five primitives");

    // Every widened base attribute in one primitive.
    const mr::asset::Primitive* attributes = primitiveFor(scene, "Quantized attributes node");
    check(attributes != nullptr, "the quantized attribute node is drawn");
    if (attributes != nullptr && attributes->baseVertex + 3 <= scene.vertices.size()) {
        const mr::asset::Vertex& v0 = scene.vertices[attributes->baseVertex];
        const mr::asset::Vertex& v1 = scene.vertices[attributes->baseVertex + 1];
        const mr::asset::Vertex& v2 = scene.vertices[attributes->baseVertex + 2];

        check(vecNearly(v0.position, glm::vec3(-0.50001526f, 0.25000763f, 0.0f)) &&
                vecNearly(v1.position, glm::vec3(0.50001526f, 0.25000763f, 0.0f)) &&
                vecNearly(v2.position, glm::vec3(0.0f, -0.50001526f, 0.25000763f)),
            "SHORT-normalized positions divide by 32767");
        check(vecNearly(v0.normal, glm::vec3(0.0f, 0.0f, 1.0f)) &&
                vecNearly(v1.normal, glm::vec3(1.0f, 0.0f, 0.0f)) &&
                vecNearly(v2.normal, glm::vec3(0.0f, -1.0f, 0.0f)),
            "BYTE-normalized normals divide by 127");
        check(v0.tangent == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f) &&
                v1.tangent == glm::vec4(0.0f, 1.0f, 0.0f, -1.0f) &&
                v2.tangent == glm::vec4(0.0f, 0.0f, 1.0f, 1.0f),
            "BYTE-normalized tangents keep the raw w sign");
        check(nearly(v0.uv.x, 0.0f) && nearly(v0.uv.y, 0.0f) &&
                nearly(v1.uv.x, 1.0f) && nearly(v1.uv.y, 0.0f) &&
                nearly(v2.uv.x, 0.50000763f) && nearly(v2.uv.y, 1.0f),
            "USHORT-normalized UVs divide by 65535");
        check(vecNearly(glm::vec3(v0.color), glm::vec3(1.0f, 0.50196078f, 0.0f)) &&
                nearly(v0.color.a, 1.0f) &&
                vecNearly(glm::vec3(v1.color), glm::vec3(0.0f, 1.0f, 0.50196078f)) &&
                vecNearly(glm::vec3(v2.color), glm::vec3(0.50196078f, 0.0f, 1.0f)) &&
                nearly(v2.color.a, 0.50196078f),
            "UBYTE-normalized vertex colours divide by 255");
        check(vecNearly(attributes->localBoundsMin,
                  glm::vec3(-0.50001526f, -0.50001526f, 0.0f)) &&
                vecNearly(attributes->localBoundsMax,
                    glm::vec3(0.50001526f, 0.25000763f, 0.25000763f)),
            "the local AABB is decoded, not read from the accessor min/max");
        check(vecNearly(attributes->boundsMin,
                  glm::vec3(-0.25000763f, -0.25000763f, 0.0f)) &&
                vecNearly(attributes->boundsMax,
                    glm::vec3(0.25000763f, 0.12500381f, 0.12500381f)),
            "the node scale dequantizes the world AABB");
    }

    // Non-normalized integers keep their numeric value, which is what lets a
    // node transform do the dequantization.
    const mr::asset::Primitive* raw = primitiveFor(scene, "Unnormalized node");
    check(raw != nullptr, "the unnormalized attribute node is drawn");
    if (raw != nullptr && raw->baseVertex + 3 <= scene.vertices.size()) {
        check(vecNearly(scene.vertices[raw->baseVertex].position,
                  glm::vec3(100.0f, 0.0f, -100.0f)) &&
                vecNearly(scene.vertices[raw->baseVertex + 1].position,
                    glm::vec3(300.0f, 0.0f, 0.0f)) &&
                vecNearly(scene.vertices[raw->baseVertex + 2].position,
                    glm::vec3(100.0f, 200.0f, 0.0f)),
            "non-normalized integer positions decode to their numeric value");
        check(nearly(scene.vertices[raw->baseVertex + 1].uv.x, 2.0f) &&
                nearly(scene.vertices[raw->baseVertex + 2].uv.y, 2.0f),
            "non-normalized integer UVs decode to their numeric value");
        check(vecNearly(raw->localBoundsMin, glm::vec3(100.0f, 0.0f, -100.0f)) &&
                vecNearly(raw->localBoundsMax, glm::vec3(300.0f, 200.0f, 0.0f)),
            "the raw node's local bounds are in decoded units");
        check(vecNearly(raw->boundsMin, glm::vec3(51.0f, 0.0f, -50.0f)) &&
                vecNearly(raw->boundsMax, glm::vec3(151.0f, 100.0f, 0.0f)),
            "the node transform dequantizes the raw node into world space");
    }

    // Sparse quantized accessor over an absent base bufferView.
    const mr::asset::Primitive* sparse = primitiveFor(scene, "Sparse quantized node");
    check(sparse != nullptr, "the sparse quantized node is drawn");
    if (sparse != nullptr && sparse->baseVertex + 3 <= scene.vertices.size()) {
        check(vecNearly(scene.vertices[sparse->baseVertex].position,
                  glm::vec3(0.0f, 0.49999237f, 0.0f)) &&
                vecNearly(scene.vertices[sparse->baseVertex + 1].position, glm::vec3(0.0f)) &&
                vecNearly(scene.vertices[sparse->baseVertex + 2].position,
                    glm::vec3(0.49999237f, 0.49999237f, 0.0f)),
            "sparse quantized values decode over a zero base");
        check(vecNearly(sparse->localBoundsMin, glm::vec3(0.0f)) &&
                vecNearly(sparse->localBoundsMax,
                    glm::vec3(0.49999237f, 0.49999237f, 0.0f)),
            "accessor min/max in quantized units are ignored");
    }

    // Quantized morph deltas, including a non-normalized target.
    const mr::asset::Primitive* morphPrimitive = primitiveFor(scene, "Quantized morph node");
    const mr::asset::MorphGeometry* morph = morphFor(scene, morphPrimitive);
    check(morph != nullptr, "the quantized morph node keeps its morph block");
    if (morph != nullptr) {
        check(morph->declaredTargetCount == 2 && morph->targetCount == 2 &&
                morph->layout == mr::asset::MorphLayout::PositionNormal,
            "both quantized morph targets survive with a position+normal layout");
        check(deltasNearly(*morph, 0, 0, 0, glm::vec3(-0.50001526f, 0.0f, 0.0f)) &&
                deltasNearly(*morph, 1, 0, 0, glm::vec3(0.0f, 0.50001526f, 0.0f)) &&
                deltasNearly(*morph, 2, 0, 0, glm::vec3(0.0f, 0.0f, -0.50001526f)),
            "quantized SHORT morph position deltas decode like base positions");
        check(deltasNearly(*morph, 0, 0, 1, glm::vec3(0.0f, 1.0f, 0.0f)) &&
                deltasNearly(*morph, 1, 0, 1, glm::vec3(0.0f, 0.0f, 1.0f)) &&
                deltasNearly(*morph, 2, 0, 1, glm::vec3(-1.0f, 0.0f, 0.0f)),
            "quantized BYTE morph normal deltas decode like normals");
        check(deltasNearly(*morph, 0, 1, 0, glm::vec3(100.0f, 0.0f, 0.0f)) &&
                deltasNearly(*morph, 1, 1, 0, glm::vec3(0.0f, -200.0f, 0.0f)) &&
                deltasNearly(*morph, 2, 1, 0, glm::vec3(0.0f, 0.0f, 300.0f)) &&
                storedDelta(*morph, 0, 1, 1) == glm::vec4(0.0f),
            "a non-normalized morph target keeps raw deltas and a zero normal slot");
    }
    check(sliceNearly(scene, weightRangeFor(scene, "Quantized morph node"), 0, 0.25f) &&
            sliceNearly(scene, weightRangeFor(scene, "Quantized morph node"), 1, 0.5f),
        "the mesh weights line up with the quantized morph targets");

    // Quantized skin: dequantization lives in the inverse bind matrices.
    const mr::asset::Primitive* skinned = primitiveFor(scene, "Quantized skin node");
    check(skinned != nullptr && skinned->skin >= 0 &&
            static_cast<std::size_t>(skinned->skin) < scene.skins.size(),
        "the quantized skin node binds a skin");
    if (skinned != nullptr && skinned->skin >= 0 &&
        static_cast<std::size_t>(skinned->skin) < scene.skins.size()) {
        const mr::asset::Skin& skin = scene.skins[static_cast<std::size_t>(skinned->skin)];
        check(skin.joints.size() == 2 && skin.inverseBindMatrices.size() == 2,
            "the skin keeps two joints and their inverse bind matrices");
        if (skin.joints.size() == 2 && skin.inverseBindMatrices.size() == 2) {
            check(scene.nodes[skin.joints[0]].name == "Skin joint 0" &&
                    scene.nodes[skin.joints[1]].name == "Skin joint 1",
                "the skin joints resolve to the fixture nodes");
            check(matNearly(skin.inverseBindMatrices[0], glm::mat4(1.0f)) &&
                    matNearly(skin.inverseBindMatrices[1],
                        glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, 0.0f))),
                "the inverse bind matrices carry the asset-side dequantization");
        }
    }
    if (skinned != nullptr && skinned->baseVertex + 3 <= scene.vertices.size()) {
        const mr::asset::Vertex& v0 = scene.vertices[skinned->baseVertex];
        const mr::asset::Vertex& v1 = scene.vertices[skinned->baseVertex + 1];
        const mr::asset::Vertex& v2 = scene.vertices[skinned->baseVertex + 2];
        check(vecNearly(v0.position, glm::vec3(-0.25000763f, 0.0f, 0.0f)) &&
                vecNearly(v1.position, glm::vec3(0.25000763f, 0.0f, 0.0f)) &&
                vecNearly(v2.position, glm::vec3(0.0f, 0.50001526f, 0.0f)),
            "the skinned positions decode in bind space");
        check(v0.joints == glm::uvec4(0u, 1u, 0u, 0u) &&
                v1.joints == glm::uvec4(1u, 0u, 0u, 0u) &&
                v2.joints == glm::uvec4(0u, 0u, 0u, 0u),
            "integer JOINTS_0 values stay unnormalized");
        check(nearly(v0.weights.x, 0.50196078f) && nearly(v0.weights.y, 0.49803922f) &&
                nearly(v0.weights.z, 0.0f) && nearly(v0.weights.w, 0.0f) &&
                nearly(v1.weights.x, 1.0f) && nearly(v2.weights.y, 1.0f),
            "normalized UBYTE skin weights divide by 255");
        check(nearly(v0.weights.x + v0.weights.y + v0.weights.z + v0.weights.w, 1.0f) &&
                nearly(v1.weights.x + v1.weights.y + v1.weights.z + v1.weights.w, 1.0f) &&
                nearly(v2.weights.x + v2.weights.y + v2.weights.z + v2.weights.w, 1.0f),
            "imported skin weights stay normalized");
    }

    // Hard negatives: base attributes fail the asset and name the attribute.
    expectFailure("quantized_bad_position_type.glb",
        "an INT32 POSITION is rejected with the extension required",
        "POSITION uses an unsupported componentType 5124 (not normalized).");
    expectFailure("quantized_missing_declaration.glb",
        "a quantized attribute without the extension declaration is rejected",
        "POSITION uses a quantized componentType 5122 (normalized), which requires KHR_mesh_quantization in extensionsRequired.");
    expectFailure("quantized_bad_normal.glb",
        "a non-normalized SHORT NORMAL is rejected",
        "NORMAL uses an unsupported componentType 5122 (not normalized).");
    expectFailure("quantized_bad_tangent.glb",
        "a normalized USHORT TANGENT is rejected",
        "TANGENT uses an unsupported componentType 5123 (normalized).");
    expectFailure("quantized_bad_texcoord.glb",
        "an INT32 TEXCOORD is rejected",
        "TEXCOORD_0 uses an unsupported componentType 5124 (not normalized).");
    expectFailure("quantized_bad_color.glb",
        "a normalized BYTE COLOR is rejected; the extension does not widen COLOR",
        "COLOR_0 uses an unsupported componentType 5120 (normalized).");
    expectFailure("quantized_draco.glb",
        "Draco cannot be combined with quantized attributes",
        "KHR_draco_mesh_compression cannot be combined with quantized attributes.");

    // Morph negatives keep the lenient fallback: the asset loads, only the
    // offending target or attribute is dropped, and the weight slot stays.
    mr::asset::Scene badMorphPosition;
    check(load(fixture + "/quantized_bad_morph_position.glb", badMorphPosition, error),
        "an illegal quantized morph POSITION does not fail the asset");
    const mr::asset::MorphGeometry* droppedPosition = morphFor(
        badMorphPosition, primitiveFor(badMorphPosition, "Bad morph position node"));
    check(droppedPosition != nullptr && droppedPosition->targetCount == 1 &&
            droppedPosition->layout == mr::asset::MorphLayout::Position,
        "the rejected morph target keeps its slot");
    if (droppedPosition != nullptr) {
        bool zero = true;
        for (const glm::vec4& delta : droppedPosition->deltas) {
            zero = zero && delta == glm::vec4(0.0f);
        }
        check(zero, "the rejected morph target stores zero deltas");
    }
    check(sliceNearly(badMorphPosition,
              weightRangeFor(badMorphPosition, "Bad morph position node"), 0, 0.5f),
        "the rejected morph target keeps its weight slot");

    mr::asset::Scene badMorphNormal;
    check(load(fixture + "/quantized_bad_morph_normal.glb", badMorphNormal, error),
        "an illegal quantized morph NORMAL only drops that attribute");
    const mr::asset::MorphGeometry* droppedNormal = morphFor(
        badMorphNormal, primitiveFor(badMorphNormal, "Bad morph normal node"));
    check(droppedNormal != nullptr && droppedNormal->targetCount == 1 &&
            droppedNormal->layout == mr::asset::MorphLayout::Position &&
            droppedNormal->deltas.size() == 3u,
        "the surviving morph target drops back to a position-only layout");
    if (droppedNormal != nullptr) {
        check(deltasNearly(*droppedNormal, 0, 0, 0, glm::vec3(-0.50001526f, 0.0f, 0.0f)),
            "the surviving quantized position delta still decodes");
    }

    // The showcase twin stores the exact floats the quantized integers decode
    // to, so both files must produce bit-identical shader inputs.
    mr::asset::Scene quantizedShowcase;
    mr::asset::Scene floatShowcase;
    check(load(std::string(MR_ASSET_DIR) + "/models/quantized_showcase.glb",
              quantizedShowcase, error),
        "the quantized showcase loads");
    check(load(std::string(MR_ASSET_DIR) + "/models/quantized_showcase_float.glb",
              floatShowcase, error),
        "the float twin loads");

    check(quantizedShowcase.vertices.size() == floatShowcase.vertices.size() &&
            quantizedShowcase.vertices.size() > 1000,
        "the twins import the same non-trivial vertex count");
    check(quantizedShowcase.primitives.size() == 4 &&
            floatShowcase.primitives.size() == 4,
        "the twins draw the same four primitives");
    check(quantizedShowcase.indices == floatShowcase.indices,
        "the twins share the index stream");

    bool verticesIdentical =
        quantizedShowcase.vertices.size() == floatShowcase.vertices.size();
    for (std::size_t i = 0; verticesIdentical && i < quantizedShowcase.vertices.size(); ++i) {
        const mr::asset::Vertex& quantizedVertex = quantizedShowcase.vertices[i];
        const mr::asset::Vertex& floatVertex = floatShowcase.vertices[i];
        verticesIdentical =
            quantizedVertex.position == floatVertex.position &&
            quantizedVertex.normal == floatVertex.normal &&
            quantizedVertex.uv == floatVertex.uv &&
            quantizedVertex.tangent == floatVertex.tangent &&
            quantizedVertex.color == floatVertex.color &&
            quantizedVertex.joints == floatVertex.joints &&
            quantizedVertex.weights == floatVertex.weights;
    }
    check(verticesIdentical,
        "quantized and float twins produce bit-identical vertex data");

    bool primitivesIdentical =
        quantizedShowcase.primitives.size() == floatShowcase.primitives.size();
    for (std::size_t i = 0; primitivesIdentical && i < quantizedShowcase.primitives.size(); ++i) {
        const mr::asset::Primitive& a = quantizedShowcase.primitives[i];
        const mr::asset::Primitive& b = floatShowcase.primitives[i];
        primitivesIdentical =
            a.firstIndex == b.firstIndex &&
            a.indexCount == b.indexCount &&
            a.baseVertex == b.baseVertex &&
            a.vertexCount == b.vertexCount &&
            a.material == b.material &&
            a.node == b.node &&
            a.skin == b.skin &&
            a.morph == b.morph &&
            a.morphWeightBase == b.morphWeightBase &&
            a.morphWeightCount == b.morphWeightCount &&
            a.boundsMin == b.boundsMin && a.boundsMax == b.boundsMax &&
            a.localBoundsMin == b.localBoundsMin && a.localBoundsMax == b.localBoundsMax;
    }
    check(primitivesIdentical,
        "the twins resolve identical primitive ranges and bounds");

    bool morphsIdentical =
        quantizedShowcase.morphs.size() == floatShowcase.morphs.size();
    for (std::size_t i = 0; morphsIdentical && i < quantizedShowcase.morphs.size(); ++i) {
        const mr::asset::MorphGeometry& a = quantizedShowcase.morphs[i];
        const mr::asset::MorphGeometry& b = floatShowcase.morphs[i];
        morphsIdentical =
            a.vertexBase == b.vertexBase && a.vertexCount == b.vertexCount &&
            a.declaredTargetCount == b.declaredTargetCount &&
            a.targetCount == b.targetCount && a.layout == b.layout &&
            a.deltas == b.deltas;
    }
    check(quantizedShowcase.morphs.size() == 1 && morphsIdentical,
        "the twins store bit-identical morph deltas");

    check(quantizedShowcase.boundsMin == floatShowcase.boundsMin &&
            quantizedShowcase.boundsMax == floatShowcase.boundsMax,
        "the twins report identical scene bounds");

    bool nodesIdentical = quantizedShowcase.nodes.size() == floatShowcase.nodes.size();
    for (std::size_t i = 0; nodesIdentical && i < quantizedShowcase.nodes.size(); ++i) {
        nodesIdentical =
            quantizedShowcase.nodes[i].name == floatShowcase.nodes[i].name &&
            quantizedShowcase.nodes[i].worldTransform == floatShowcase.nodes[i].worldTransform;
    }
    check(nodesIdentical, "the twins resolve identical node transforms");

    bool lightsIdentical =
        quantizedShowcase.lights.size() == floatShowcase.lights.size();
    for (std::size_t i = 0; lightsIdentical && i < quantizedShowcase.lights.size(); ++i) {
        const mr::asset::PunctualLight& a = quantizedShowcase.lights[i];
        const mr::asset::PunctualLight& b = floatShowcase.lights[i];
        lightsIdentical =
            a.type == b.type && a.color == b.color && a.intensity == b.intensity &&
            a.direction == b.direction && a.position == b.position;
    }
    check(lightsIdentical && quantizedShowcase.lights.size() == 1,
        "the twins share the key light");

    bool materialsIdentical =
        quantizedShowcase.materials.size() == floatShowcase.materials.size();
    for (std::size_t i = 0;
         materialsIdentical && i < quantizedShowcase.materials.size(); ++i) {
        const mr::asset::Material& a = quantizedShowcase.materials[i];
        const mr::asset::Material& b = floatShowcase.materials[i];
        materialsIdentical =
            a.baseColorFactor == b.baseColorFactor &&
            a.emissiveFactor == b.emissiveFactor &&
            a.metallicFactor == b.metallicFactor &&
            a.roughnessFactor == b.roughnessFactor &&
            a.normalTexture.image == b.normalTexture.image &&
            a.baseColorTexture.image == b.baseColorTexture.image &&
            a.metallicRoughnessTexture.image == b.metallicRoughnessTexture.image;
    }
    check(materialsIdentical, "the twins resolve identical material inputs");
}

void testDraco()
{
    const std::string fixture = MR_FIXTURE_DIR;
    std::string error;

    mr::asset::Scene compressed;
    check(load(std::string(MR_ASSET_DIR) + "/models/draco_showcase.glb", compressed, error),
        "Draco showcase loads");
    mr::asset::Scene uncompressed;
    check(load(std::string(MR_ASSET_DIR) + "/models/draco_showcase_raw.glb", uncompressed, error),
        "uncompressed Draco twin loads");

    check(compressed.dracoPrimitives == 3,
        "three compressed meshes decode once despite four node instances");
    check(uncompressed.dracoPrimitives == 0,
        "the uncompressed twin reports no Draco primitives");
    check(compressed.primitives.size() == uncompressed.primitives.size(),
        "compressed and raw twins draw the same primitive count");
    check(compressed.vertices.size() == uncompressed.vertices.size(),
        "compressed and raw twins import the same vertex count");

    // Draco remaps points and cyclically rotates face corners, so compare the
    // triangle stream as a sorted multiset with a canonical first corner.
    using CornerKey = std::array<float, 8>;
    using TriangleKey = std::array<float, 24>;
    const auto triangleKeys = [](const mr::asset::Scene& scene) {
        std::vector<TriangleKey> keys;
        keys.reserve(scene.indices.size() / 3);
        for (std::size_t i = 0; i + 2 < scene.indices.size(); i += 3) {
            std::array<CornerKey, 3> corners{};
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const mr::asset::Vertex& vertex = scene.vertices[scene.indices[i + corner]];
                CornerKey& key = corners[corner];
                for (int component = 0; component < 3; ++component) {
                    key[component] = vertex.position[component];
                    key[component + 3] = vertex.normal[component];
                }
                key[6] = vertex.uv.x;
                key[7] = vertex.uv.y;
            }
            std::size_t first = 0;
            if (corners[1] < corners[first]) {
                first = 1;
            }
            if (corners[2] < corners[first]) {
                first = 2;
            }
            TriangleKey key{};
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const CornerKey& source = corners[(first + corner) % 3];
                std::copy(source.begin(), source.end(), key.begin() + corner * source.size());
            }
            keys.push_back(key);
        }
        std::sort(keys.begin(), keys.end());
        return keys;
    };
    check(triangleKeys(compressed) == triangleKeys(uncompressed),
        "lossless Draco reproduces every triangle's positions, normals and UVs");

    bool primitivesMatch = compressed.primitives.size() == uncompressed.primitives.size();
    for (std::size_t i = 0; primitivesMatch && i < compressed.primitives.size(); ++i) {
        const mr::asset::Primitive& actual = compressed.primitives[i];
        const mr::asset::Primitive& expected = uncompressed.primitives[i];
        if (actual.firstIndex != expected.firstIndex ||
            actual.indexCount != expected.indexCount ||
            actual.baseVertex != expected.baseVertex ||
            actual.vertexCount != expected.vertexCount ||
            actual.material != expected.material ||
            actual.node != expected.node ||
            !(actual.localBoundsMin == expected.localBoundsMin) ||
            !(actual.localBoundsMax == expected.localBoundsMax)) {
            primitivesMatch = false;
        }
    }
    check(primitivesMatch, "Draco primitives share the uncompressed layout and bounds");

    mr::asset::Scene triangle;
    check(load(fixture + "/draco_triangle.glb", triangle, error),
        "a required KHR_draco_mesh_compression is supported");
    check(triangle.primitives.size() == 1 && triangle.vertices.size() == 3 &&
            triangle.indices == std::vector<std::uint32_t>{ 0, 1, 2 } &&
            triangle.dracoPrimitives == 1,
        "the Draco triangle decodes three vertices and one face");
    if (triangle.vertices.size() == 3) {
        check(triangle.vertices[0].position == glm::vec3(-0.35f, -0.3f, 0.0f) &&
                triangle.vertices[1].position == glm::vec3(0.4f, -0.25f, 0.0f) &&
                triangle.vertices[2].position == glm::vec3(0.0f, 0.4f, 0.0f) &&
                triangle.vertices[1].uv == glm::vec2(1.0f, 0.0f),
            "Draco triangle positions and UVs are bit-exact");
    }

    mr::asset::Scene disabled;
    error.clear();
    check(!mr::asset::loadGltf(fixture + "/draco_triangle.glb", -1, disabled, error,
              mr::asset::LoadOptions{ true, false }),
        "--no-draco rejects a Draco-compressed primitive");
    check(error.find("--no-draco") != std::string::npos,
        "--no-draco failure names the flag and the fix");
}

std::size_t taggedPrimitives(const mr::asset::Scene& scene)
{
    std::size_t tagged = 0;
    for (const mr::asset::Primitive& primitive : scene.primitives) {
        if (primitive.lod >= 0) {
            ++tagged;
        }
    }
    return tagged;
}

bool levelsMatch(const mr::asset::LodChain& chain, std::initializer_list<float> coverage)
{
    if (chain.levels.size() != coverage.size()) {
        return false;
    }
    std::size_t level = 0;
    for (float threshold : coverage) {
        if (!nearly(chain.levels[level].coverage, threshold)) {
            return false;
        }
        ++level;
    }
    return true;
}

bool orderMatch(const std::vector<int>& order, std::initializer_list<int> expected)
{
    if (order.size() != expected.size()) {
        return false;
    }
    std::size_t index = 0;
    for (int node : expected) {
        if (order[index++] != node) {
            return false;
        }
    }
    return true;
}

void testLodChains()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/lod_chain.gltf", scene, error),
        "a scene required to have MSFT_lod loads");

    // One chain per reachable chain root, in ascending node order.
    check(scene.lodChains.size() == 4, "every chain root becomes one chain");
    if (scene.lodChains.size() != 4) {
        return;
    }
    check(scene.lodChains[0].root == 0 && scene.lodChains[1].root == 3 &&
            scene.lodChains[2].root == 5 && scene.lodChains[3].root == 9,
        "chains keep their root node index");
    check(scene.lodChains[0].levels.size() == 3 && scene.lodChains[1].levels.size() == 2 &&
            scene.lodChains[2].levels.size() == 3 && scene.lodChains[3].levels.size() == 2,
        "levels are the root plus every declared member");

    // Declared thresholds, the case-insensitive key spelling, and the default ladder.
    check(levelsMatch(scene.lodChains[0], { 0.6f, 0.25f, 0.05f }),
        "extras.MSFT_screencoverage is imported per level");
    check(levelsMatch(scene.lodChains[1], { 0.3f, 0.02f }),
        "the coverage key is matched without case");
    check(levelsMatch(scene.lodChains[2], { 0.5f, 0.2f, 0.01f }),
        "a chain without extras gets the documented default thresholds");
    check(levelsMatch(scene.lodChains[3], { 0.5f, 0.2f }),
        "a nested chain gets the default ladder for its own level count");

    // Members are re-parented under the chain root so the pose pass composes them.
    check(scene.nodes[1].parent == 0 && scene.nodes[2].parent == 0 &&
            scene.nodes[4].parent == 3 && scene.nodes[7].parent == 5 &&
            scene.nodes[9].parent == 0 && scene.nodes[10].parent == 9,
        "LOD members become children of their chain root");
    check(scene.nodes[1].inScene && scene.nodes[2].inScene && scene.nodes[8].inScene &&
            scene.nodes[4].inScene && scene.nodes[6].inScene && scene.nodes[7].inScene &&
            scene.nodes[10].inScene,
        "LOD members and their subtrees join the scene");
    check(scene.nodeOrder.size() == inSceneNodeCount(scene) &&
            parentOrderIsTopological(scene),
        "the LOD pass keeps the traversal order well formed");
    check(orderMatch(scene.nodeOrder, { 0, 9, 3, 5, 1, 2, 8, 4, 6, 7, 10 }),
        "scene nodes come first, then members in chain order");

    // World transforms of a member and of a member's own child.
    check(vecNearly(scene.nodes[1].worldTransform[3], glm::vec3(4.0f, 0.0f, 0.0f)),
        "a member keeps its own translation under the root");
    check(vecNearly(scene.nodes[8].worldTransform[3], glm::vec3(8.0f, 2.0f, 0.0f)),
        "a member subtree composes with the member transform");
    check(vecNearly(scene.nodes[10].worldTransform[3], glm::vec3(0.0f, 0.0f, 9.0f)),
        "a nested chain's member inherits its own root");

    // Tagging follows the nearest tagged ancestor, so a nested chain keeps its
    // own level even while sitting inside another chain's level-0 subtree.
    check(scene.primitives.size() == 11 && taggedPrimitives(scene) == 11,
        "every primitive of a fully chained scene is tagged");
    const mr::asset::Primitive* nested = primitiveFor(scene, "Chain D nested in A");
    const mr::asset::Primitive* nestedLevel = primitiveFor(scene, "D level 1");
    const mr::asset::Primitive* inherited = primitiveFor(scene, "A level 2 child");
    const mr::asset::Primitive* deep = primitiveFor(scene, "C level 2");
    check(nested != nullptr && nestedLevel != nullptr && inherited != nullptr && deep != nullptr,
        "the chained fixture keeps all four roots");
    if (nested != nullptr && nestedLevel != nullptr && inherited != nullptr && deep != nullptr) {
        check(nested->lod == 3 && nested->lodLevel == 0,
            "a chain root nested in another chain tags its own chain");
        check(nestedLevel->lod == 3 && nestedLevel->lodLevel == 1,
            "the nested member selects for its own chain");
        check(inherited->lod == 0 && inherited->lodLevel == 2,
            "an untagged child inherits the level of its nearest tagged ancestor");
        check(deep->lod == 2 && deep->lodLevel == 2,
            "level tags match the chain and level of the owning node");
    }

    // Per-level statistics feed the draw-count reporting.
    check(scene.lodChains[0].levels[0].primitives == 1 &&
            scene.lodChains[0].levels[1].primitives == 1 &&
            scene.lodChains[0].levels[2].primitives == 2,
        "a member's inherited primitive counts toward its level");
    check(scene.lodChains[1].levels[0].primitives == 1 &&
            scene.lodChains[1].levels[1].primitives == 1 &&
            scene.lodChains[2].levels[2].primitives == 1 &&
            scene.lodChains[3].levels[1].primitives == 1,
        "single-node levels hold exactly their own primitive");
    check(scene.lodChains[0].levels[0].triangles == 1 &&
            scene.lodChains[0].levels[2].triangles == 2 &&
            scene.lodChains[2].levels[1].triangles == 1,
        "level triangle counts come from indexCount / 3");
    check(scene.lodChains[0].triangles(9) == 0u,
        "asking a chain for a level it does not have yields no triangles");

    // Members enlarge the scene AABB, which is what auto-framing sees.
    check(scene.boundsMax.x >= 8.0f && scene.boundsMin.z <= -28.0f,
        "scene bounds include the imported LOD levels");
}

void testLodLevelCap()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/lod_levels.gltf", scene, error),
        "an over-declared MSFT_lod chain still loads");
    check(mr::asset::kLodMaxLevels == 4 && mr::asset::kLodDefaultCoverage[3] == 0.0f,
        "the level cap and the last default threshold are as designed");
    check(scene.lodChains.size() == 2, "both five-level chains are imported");
    if (scene.lodChains.size() != 2) {
        return;
    }
    check(scene.lodChains[0].levels.size() == mr::asset::kLodMaxLevels &&
            scene.lodChains[1].levels.size() == mr::asset::kLodMaxLevels,
        "levels stop at the cap");
    check(levelsMatch(scene.lodChains[0], { 0.9f, 0.5f, 0.2f, 0.05f }),
        "declared thresholds keep their order up to the cap");
    check(levelsMatch(scene.lodChains[1], { 0.5f, 0.2f, 0.01f, 0.0f }),
        "the default ladder covers the capped level count");
    check(scene.nodeOrder.size() == 8 &&
            orderMatch(scene.nodeOrder, { 0, 5, 1, 2, 3, 6, 7, 8 }),
        "the level past the cap is never traversed");
    check(!scene.nodes[4].inScene && !scene.nodes[9].inScene,
        "nodes beyond the cap stay out of the scene");
    check(scene.primitives.size() == 8 && taggedPrimitives(scene) == 8,
        "only the capped levels contribute primitives");
}

void testLodValidation()
{
    mr::asset::Scene scene;
    std::string error;
    // Every rejected condition voids one chain and must never fail the load: an
    // asset from another tool still draws its level 0.
    check(load(std::string(MR_FIXTURE_DIR) + "/lod_invalid.gltf", scene, error),
        "malformed LOD chains void themselves instead of failing the asset");
    check(scene.lodChains.size() == 1, "only the well-formed chain survives");
    if (scene.lodChains.size() != 1) {
        return;
    }
    check(scene.lodChains[0].root == 18 && scene.lodChains[0].levels.size() == 2 &&
            levelsMatch(scene.lodChains[0], { 0.5f, 0.2f }),
        "the surviving chain is the one with a valid member and default thresholds");

    check(scene.nodes[19].inScene && scene.nodes[19].parent == 18 &&
            vecNearly(scene.nodes[19].worldTransform[3], glm::vec3(3.0f, 0.0f, 0.0f)),
        "a valid member is re-parented and keeps its transform");
    check(!scene.nodes[1].inScene && !scene.nodes[5].inScene && !scene.nodes[7].inScene &&
            !scene.nodes[9].inScene && !scene.nodes[11].inScene &&
            !scene.nodes[13].inScene && !scene.nodes[15].inScene &&
            !scene.nodes[17].inScene && !scene.nodes[21].inScene,
        "no voided chain inserts a node");
    check(scene.primitives.size() == 13 && taggedPrimitives(scene) == 2,
        "voided chains draw as ordinary level-0 geometry");

    const mr::asset::Primitive* untagged = primitiveFor(scene, "Out of range ids");
    const mr::asset::Primitive* claimed = primitiveFor(scene, "Claimed level");
    check(untagged != nullptr && untagged->lod == -1 && untagged->lodLevel == 0,
        "a primitive of a voided chain carries no LOD tag");
    check(claimed != nullptr && claimed->lod == 0 && claimed->lodLevel == 1,
        "the one valid member is tagged");
}

// The registry keys image views by ImageData::sourceKey, so the identity each
// source kind produces is a compatibility surface, not an implementation detail.
std::string identityPath(const std::string& path)
{
#ifdef _WIN32
    return mr::asset::asciiLower(mr::asset::normalizePath(path));
#else
    return mr::asset::normalizePath(path);
#endif
}

void testImageSourceKeys()
{
    const std::string fixture = std::string(MR_FIXTURE_DIR);
    mr::asset::Scene scene;
    std::string error;

    // A GLB chunk has no file of its own, so its model carries the identity.
    check(load(fixture + "/material_extensions.glb", scene, error),
        "embedded image fixture loads");
    check(scene.images.size() == 1, "the material fixture keeps one embedded image");
    if (scene.images.size() == 1) {
        check(scene.images[0].sourceKey ==
                identityPath(fixture + "/material_extensions.glb") + "#image/0",
            "an embedded GLB image is keyed by model path and index");
    }

    // A .ktx2 beside the model is its own file even though the importer produced
    // the pixels, and its core PNG fallback stays inside the model.
    mr::asset::Scene ktx2;
    check(load(fixture + "/ktx2_uastc.gltf", ktx2, error), "UASTC fixture loads for identity");
    check(ktx2.images.size() == 2, "the UASTC fixture keeps the KTX2 and its PNG fallback");
    if (ktx2.images.size() == 2) {
        check(ktx2.images[0].sourceKey == identityPath(fixture + "/ktx2_uastc.ktx2"),
            "a KTX2 source is keyed by its own path");
        check(ktx2.images[1].sourceKey ==
                identityPath(fixture + "/ktx2_uastc.gltf") + "#image/1",
            "a data URI image is keyed by model path and index");
    }

    // An external PNG is keyed by the file, not by the model that names it.
    const std::string externalDirectory =
        std::string(MR_ASSET_DIR) + "/models/外部 资产";
    mr::asset::Scene external;
    check(load(externalDirectory + "/外部场景.gltf", external, error),
        "external texture scene loads for the identity check");
    check(external.images.size() == 1, "the external scene keeps one image");
    if (external.images.size() == 1) {
        check(external.images[0].sourceKey ==
                identityPath(externalDirectory + "/纹理 图像.png"),
            "an external PNG is keyed by its normalized path");
    }

    // The escape fixture names a PNG that really exists one directory up, so a
    // rejection can only come from the root guard.
    mr::asset::Scene escaped;
    std::string escapeError;
    check(!mr::asset::loadGltf(fixture + "/escape_root.gltf", -1, escaped, escapeError),
        "an image above the model directory is rejected");
    check(escapeError.find("escapes the model directory") != std::string::npos,
        "the rejection names the root guard");
    check(escapeError.find("../outside.png") != std::string::npos,
        "the rejection names the URI");

#ifdef _WIN32
    // One file, two spellings: the key folds and the open still finds it.
    const std::string lower = fixture + "/case_key.gltf";
    const std::string upper = fixture + "/CASE_KEY.GLTf";
    const mr::asset::LoadOptions options;
    const mr::asset::AssetKey lowerKey = mr::asset::makeAssetKey(lower, -1, options);
    const mr::asset::AssetKey upperKey = mr::asset::makeAssetKey(upper, -1, options);
    check(lowerKey == upperKey, "a differently cased path folds to one asset key");
    check(mr::asset::AssetKeyHash{}(lowerKey) == mr::asset::AssetKeyHash{}(upperKey),
        "the folded keys hash alike");

    mr::asset::Scene lowerScene;
    mr::asset::Scene upperScene;
    check(load(lower, lowerScene, error), "the lowercase spelling loads");
    check(load(upper, upperScene, error), "the uppercase spelling opens the same model");
    check(upperScene.vertices.size() == lowerScene.vertices.size() &&
            upperScene.indices.size() == lowerScene.indices.size() &&
            upperScene.images.size() == lowerScene.images.size(),
        "both spellings decode the same geometry");
    if (upperScene.images.size() == 1 && lowerScene.images.size() == 1) {
        check(upperScene.images[0].sourceKey == lowerScene.images[0].sourceKey,
            "the image identity does not depend on the caller's path casing");
    }
#endif
}

void testSceneMerge()
{
    // Two synthetic sources populate every table that merge renumbers, so each
    // assertion below can name the exact offset or dedupe decision it checks.
    mr::asset::Scene a;
    a.path = "a.gltf";
    a.name = "A";
    a.vertices.resize(3);
    a.indices = { 0, 1, 2 };
    for (int i = 0; i < 3; ++i) {
        a.vertices[static_cast<std::size_t>(i)].position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
    }

    mr::asset::Primitive firstPrimitive;
    firstPrimitive.firstIndex = 0;
    firstPrimitive.indexCount = 3;
    firstPrimitive.baseVertex = 0;
    firstPrimitive.vertexCount = 3;
    firstPrimitive.material = 0;
    firstPrimitive.node = 1;
    firstPrimitive.skin = 0;
    firstPrimitive.morph = 0;
    firstPrimitive.morphWeightBase = 0;
    firstPrimitive.morphWeightCount = 1;
    firstPrimitive.lod = 0;
    a.primitives.push_back(firstPrimitive);

    mr::asset::Material red;
    red.name = "red";
    red.roughnessFactor = 0.5f;
    red.baseColorFactor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    red.baseColorTexture.image = 0;
    red.baseColorTexture.sampler = 0;
    a.materials.push_back(red);
    a.materials.emplace_back();

    a.images.resize(2);
    a.images[0].sourceKey = "/tex/shared.png";
    a.samplers.emplace_back();

    a.nodes.resize(2);
    a.nodes[0].name = "root";
    a.nodes[0].inScene = true;
    a.nodes[1].name = "child";
    a.nodes[1].parent = 0;
    a.nodes[1].inScene = true;
    a.nodeOrder = { 0, 1 };

    mr::asset::PunctualLight firstLight;
    firstLight.node = 1;
    a.lights.push_back(firstLight);

    mr::asset::Skin firstSkin;
    firstSkin.joints = { 1 };
    firstSkin.inverseBindMatrices.push_back(glm::mat4(1.0f));
    a.skins.push_back(firstSkin);

    mr::asset::Animation spin;
    spin.name = "spin";
    mr::asset::AnimationChannel spinChannel;
    spinChannel.node = 1;
    spin.channels.push_back(spinChannel);
    a.animations.push_back(spin);

    mr::asset::MorphGeometry firstMorph;
    firstMorph.vertexBase = 0;
    firstMorph.vertexCount = 3;
    firstMorph.declaredTargetCount = 1;
    firstMorph.targetCount = 1;
    firstMorph.deltas.resize(3);
    a.morphs.push_back(firstMorph);
    a.nodeMorphWeights.resize(2);
    a.nodeMorphWeights[1].offset = 0;
    a.nodeMorphWeights[1].count = 1;
    a.morphWeightDefaults = { 0.5f };

    mr::asset::LodChain firstChain;
    firstChain.root = 0;
    firstChain.levels = { { 0.5f, 1, 1 }, { 0.0f, 1, 1 } };
    a.lodChains.push_back(firstChain);

    a.dracoPrimitives = 1;
    a.variants = { "a", "b" };
    a.selectedVariant = 1;
    a.boundsMin = glm::vec3(-1.0f);
    a.boundsMax = glm::vec3(1.0f);

    mr::asset::Scene b;
    b.path = "b.gltf";
    b.name = "B";
    b.vertices.resize(3);
    b.indices = { 0, 1, 2 };

    mr::asset::Primitive secondPrimitive = firstPrimitive;
    secondPrimitive.node = 1;
    b.primitives.push_back(secondPrimitive);
    mr::asset::Primitive staticPrimitive = firstPrimitive;
    staticPrimitive.material = 2;
    staticPrimitive.node = 1;
    staticPrimitive.skin = -1;
    staticPrimitive.morph = -1;
    staticPrimitive.lod = -1;
    b.primitives.push_back(staticPrimitive);

    b.materials.push_back(red);
    mr::asset::Material blue = red;
    blue.name = "blue";
    b.materials.push_back(blue);
    mr::asset::Material redOtherUv = red;
    redOtherUv.baseColorTexture.texCoord = 1;
    b.materials.push_back(redOtherUv);
    b.materials.emplace_back();

    b.images.resize(2);
    b.images[0].sourceKey = "/tex/shared.png";
    b.samplers.emplace_back();
    mr::asset::SamplerDesc clampSampler;
    clampSampler.wrapS = 33071;
    b.samplers.push_back(clampSampler);

    b.nodes.resize(2);
    b.nodes[0].name = "broot";
    b.nodes[0].inScene = true;
    b.nodes[1].name = "bchild";
    b.nodes[1].parent = 0;
    b.nodes[1].inScene = true;
    b.nodeOrder = { 0, 1 };

    mr::asset::PunctualLight secondLight;
    secondLight.node = 1;
    b.lights.push_back(secondLight);

    mr::asset::Skin secondSkin;
    secondSkin.joints = { 1 };
    secondSkin.inverseBindMatrices.push_back(glm::mat4(1.0f));
    b.skins.push_back(secondSkin);

    mr::asset::Animation walk;
    walk.name = "walk";
    mr::asset::AnimationChannel walkChannel;
    walkChannel.node = 1;
    walk.channels.push_back(walkChannel);
    b.animations.push_back(walk);

    mr::asset::MorphGeometry secondMorph;
    secondMorph.vertexBase = 0;
    secondMorph.vertexCount = 3;
    secondMorph.declaredTargetCount = 1;
    secondMorph.targetCount = 1;
    secondMorph.deltas.resize(3);
    b.morphs.push_back(secondMorph);
    b.nodeMorphWeights.resize(2);
    b.nodeMorphWeights[1].offset = 0;
    b.nodeMorphWeights[1].count = 1;
    b.morphWeightDefaults = { 0.25f };

    mr::asset::LodChain secondChain;
    secondChain.root = 0;
    secondChain.levels = { { 0.5f, 1, 1 }, { 0.0f, 1, 1 } };
    b.lodChains.push_back(secondChain);

    b.dracoPrimitives = 2;
    b.variants = { "b", "c" };
    b.selectedVariant = 0;
    b.boundsMin = glm::vec3(-2.0f);
    b.boundsMax = glm::vec3(2.0f);

    std::vector<mr::asset::Scene> pair;
    pair.push_back(std::move(a));
    pair.push_back(std::move(b));

    mr::asset::Scene merged;
    mr::asset::MergeStats stats;
    std::size_t failedSource = 0;
    std::string error;
    check(mr::asset::mergeScenes(std::move(pair), merged, stats, failedSource, error),
        "the synthetic pair merges");
    check(error.empty(), "a successful merge leaves the error empty");

    check(merged.sources.size() == 2, "the merged scene records both sources");
    if (merged.sources.size() == 2) {
        check(merged.sources[0].path == "a.gltf" && merged.sources[0].firstNode == 0 &&
                merged.sources[0].nodeCount == 2,
            "the first source owns the first node range");
        check(merged.sources[1].path == "b.gltf" && merged.sources[1].firstNode == 2 &&
                merged.sources[1].nodeCount == 2,
            "the second source starts at the first node base");
    }
    check(merged.path == "a.gltf" && merged.name == "A",
        "path and name come from the first source");

    check(merged.vertices.size() == 6, "vertices append without dedupe");
    check(merged.indices.size() == 6, "indices append with the base offset");
    if (merged.vertices.size() == 6) {
        check(merged.vertices[3].position.x == 0.0f, "the second source's first vertex lands after the first");
    }

    check(merged.primitives.size() == 3, "every source primitive survives");
    if (merged.primitives.size() == 3) {
        const mr::asset::Primitive& p0 = merged.primitives[0];
        check(p0.firstIndex == 0 && p0.baseVertex == 0, "the first source keeps its bases");
        check(p0.material == 0 && p0.node == 1 && p0.skin == 0 && p0.morph == 0 &&
                p0.lod == 0 && p0.morphWeightBase == 0,
            "the first source keeps its references");
        const mr::asset::Primitive& p1 = merged.primitives[1];
        check(p1.firstIndex == 3 && p1.baseVertex == 3, "the second source shifts index and vertex bases");
        check(p1.material == 0 && p1.node == 3 && p1.skin == 1 && p1.morph == 1 && p1.lod == 1,
            "the second source shifts node, skin, morph and chain references");
        check(p1.morphWeightBase == 1, "the second source shifts its morph weight base");
        const mr::asset::Primitive& p2 = merged.primitives[2];
        check(p2.material == 3, "a primitive keeps its own deduplicated material");
        check(p2.skin == -1 && p2.morph == -1 && p2.lod == -1, "absent references stay -1");
        check(p2.morphWeightBase == 1, "an un-morphed primitive still takes the weight base");
    }

    check(merged.materials.size() == 4, "materials dedupe by name and every render field");
    if (merged.materials.size() == 4) {
        check(merged.materials[0].name == "red" && merged.materials[0].roughnessFactor == 0.5f,
            "an equal named material reuses the first occurrence");
        check(merged.materials[1].name.empty(), "two unnamed fallbacks merge");
        check(merged.materials[2].name == "blue", "a different name never merges");
        check(merged.materials[3].name == "red" &&
                merged.materials[3].baseColorTexture.texCoord == 1,
            "a different texture texCoord never merges");
        check(merged.materials[2].baseColorTexture.image == 0,
            "texture image indices are remapped before comparison");
    }
    check(stats.sharedMaterials == 2, "two source materials reused an existing entry");

    check(merged.images.size() == 3, "a shared source key dedupes while empty keys never do");
    if (merged.images.size() == 3) {
        check(merged.images[0].sourceKey == "/tex/shared.png", "the shared key lands once");
        check(merged.images[1].sourceKey.empty() && merged.images[2].sourceKey.empty(),
            "empty source keys append per occurrence");
    }
    check(stats.sharedImages == 1, "one image occurrence reused the shared key");

    check(merged.samplers.size() == 2, "samplers dedupe by value");
    check(stats.sharedSamplers == 1, "one sampler occurrence reused the equal descriptor");

    check(merged.nodes.size() == 4, "nodes append with the base offset");
    if (merged.nodes.size() == 4) {
        check(merged.nodes[1].parent == 0, "the first source keeps its parent");
        check(merged.nodes[3].parent == 2, "a parent shifts by the node base");
    }
    check(merged.nodeOrder.size() == 4 && merged.nodeOrder[2] == 2 && merged.nodeOrder[3] == 3,
        "node order shifts by the node base");

    check(merged.lights.size() == 2, "lights append in source order");
    if (merged.lights.size() == 2) {
        check(merged.lights[0].node == 1 && merged.lights[1].node == 3, "light nodes shift by the node base");
    }

    check(merged.skins.size() == 2, "skins never cross sources");
    if (merged.skins.size() == 2) {
        check(merged.skins[0].joints.size() == 1 && merged.skins[0].joints[0] == 1,
            "the first skin keeps its joint");
        check(merged.skins[1].joints.size() == 1 && merged.skins[1].joints[0] == 3,
            "a skin joint shifts by the node base");
    }

    check(merged.animations.size() == 2, "one merged animation list");
    if (merged.animations.size() == 2 && merged.animations[1].channels.size() == 1) {
        check(merged.animations[0].channels[0].node == 1 &&
                merged.animations[1].channels[0].node == 3,
            "animation channels shift by the node base");
    }

    check(merged.morphs.size() == 2, "morph geometry appends");
    if (merged.morphs.size() == 2) {
        check(merged.morphs[0].vertexBase == 0 && merged.morphs[1].vertexBase == 3,
            "a morph block shifts by the vertex base");
    }

    check(merged.nodeMorphWeights.size() == 4, "morph weight ranges follow the node table");
    if (merged.nodeMorphWeights.size() == 4) {
        check(!merged.nodeMorphWeights[0].valid() && !merged.nodeMorphWeights[2].valid(),
            "nodes without targets stay invalid");
        check(merged.nodeMorphWeights[1].offset == 0 && merged.nodeMorphWeights[3].offset == 1,
            "a weight range shifts by the prior defaults");
    }
    check(merged.morphWeightDefaults.size() == 2 && merged.morphWeightDefaults[0] == 0.5f &&
            merged.morphWeightDefaults[1] == 0.25f,
        "morph defaults append in source order");

    check(merged.lodChains.size() == 2, "LOD chains never cross sources");
    if (merged.lodChains.size() == 2) {
        check(merged.lodChains[0].root == 0 && merged.lodChains[1].root == 2,
            "a chain root shifts by the node base");
    }

    check(merged.dracoPrimitives == 3, "Draco counts sum");
    check(merged.variants.size() == 3 && merged.variants[0] == "a" && merged.variants[1] == "b" &&
            merged.variants[2] == "c",
        "variants union in source order");
    check(merged.selectedVariant == -1, "the merged selection is informational only");
    check(merged.boundsMin.x == -2.0f && merged.boundsMin.y == -2.0f && merged.boundsMin.z == -2.0f &&
            merged.boundsMax.x == 2.0f && merged.boundsMax.y == 2.0f && merged.boundsMax.z == 2.0f,
        "bounds union over the sources");

    // The registry metadata estimate has to bill the source table and its
    // paths, or a merged entry under-reports its heap footprint.
    {
        mr::asset::Scene withSources = merged;
        const std::size_t full = mr::asset::estimateMetadataBytes(withSources);
        withSources.sources.clear();
        const std::size_t withoutSources = mr::asset::estimateMetadataBytes(withSources);
        check(full >= withoutSources + 2 * sizeof(mr::asset::SceneSource) + 12u,
            "metadata bytes count the source table and its paths");
    }

    // An empty source contributes no nodes, no primitives and no bounds.
    {
        mr::asset::Scene empty;
        empty.path = "empty.gltf";
        mr::asset::Scene solid;
        solid.path = "solid.gltf";
        solid.primitives.emplace_back();
        solid.materials.emplace_back();
        solid.boundsMin = glm::vec3(-3.0f);
        solid.boundsMax = glm::vec3(3.0f);

        std::vector<mr::asset::Scene> pair2;
        pair2.push_back(std::move(empty));
        pair2.push_back(std::move(solid));
        mr::asset::Scene merged2;
        mr::asset::MergeStats stats2;
        std::size_t failed2 = 0;
        std::string error2;
        check(mr::asset::mergeScenes(std::move(pair2), merged2, stats2, failed2, error2),
            "an empty source is allowed");
        check(merged2.boundsMin.x == -3.0f && merged2.boundsMax.x == 3.0f,
            "an empty source does not drag bounds to the origin");
        check(merged2.sources.size() == 2 && merged2.sources[0].nodeCount == 0 &&
                merged2.sources[0].firstNode == 0 && merged2.sources[1].firstNode == 0,
            "an empty source still records its empty node range");
    }

    // Repeating one source doubles geometry and shares every identity table.
    {
        const auto makeDuplicate = []() {
            mr::asset::Scene scene;
            scene.path = "dup.gltf";
            scene.vertices.resize(3);
            scene.indices = { 0, 1, 2 };
            mr::asset::Primitive primitive;
            primitive.indexCount = 3;
            primitive.vertexCount = 3;
            scene.primitives.push_back(primitive);
            mr::asset::Material material;
            material.name = "dup";
            scene.materials.push_back(material);
            mr::asset::ImageData image;
            image.sourceKey = "/tex/dup.png";
            scene.images.push_back(image);
            scene.samplers.emplace_back();
            return scene;
        };

        std::vector<mr::asset::Scene> pair3;
        pair3.push_back(makeDuplicate());
        pair3.push_back(makeDuplicate());
        mr::asset::Scene merged3;
        mr::asset::MergeStats stats3;
        std::size_t failed3 = 0;
        std::string error3;
        check(mr::asset::mergeScenes(std::move(pair3), merged3, stats3, failed3, error3),
            "a repeated source merges");
        check(merged3.vertices.size() == 6 && merged3.primitives.size() == 2,
            "a repeated source doubles its geometry");
        check(merged3.materials.size() == 1 && merged3.images.size() == 1 &&
                merged3.samplers.size() == 1,
            "a repeated source shares its material, image and sampler");
        check(stats3.sharedMaterials == 1 && stats3.sharedImages == 1 &&
                stats3.sharedSamplers == 1,
            "every repeated identity counts as shared");
        check(merged3.primitives.size() == 2 && merged3.primitives[1].firstIndex == 3,
            "the repeated geometry still shifts its index base");
    }

    // An empty request and a request above the source cap are rejected whole.
    {
        std::vector<mr::asset::Scene> none;
        mr::asset::Scene merged4;
        mr::asset::MergeStats stats4;
        std::size_t failed4 = 0;
        std::string error4;
        check(!mr::asset::mergeScenes(std::move(none), merged4, stats4, failed4, error4),
            "an empty request is rejected");
        check(error4.find("at least one source") != std::string::npos,
            "the empty request says why");
    }
    {
        std::vector<mr::asset::Scene> many(mr::asset::kMaxMergedSources + 1);
        mr::asset::Scene merged5;
        mr::asset::MergeStats stats5;
        std::size_t failed5 = 0;
        std::string error5;
        check(!mr::asset::mergeScenes(std::move(many), merged5, stats5, failed5, error5),
            "more than 64 sources are rejected");
        check(failed5 == mr::asset::kMaxMergedSources,
            "the rejection names the first source over the cap");
        check(error5.find("64 sources") != std::string::npos,
            "the rejection says how many sources are allowed");
    }

    // The merged tables are re-checked against the import limits; each overflow
    // names the source that pushed the total over and leaves the target alone.
    {
        mr::asset::Scene kept;
        kept.path = "keep.gltf";
        kept.vertices.resize(1);

        mr::asset::Scene first;
        first.images.resize(100);
        mr::asset::Scene second;
        second.images.resize(mr::asset::kMaxImages - 100 + 1);
        std::vector<mr::asset::Scene> over;
        over.push_back(std::move(first));
        over.push_back(std::move(second));
        mr::asset::MergeStats stats6;
        std::size_t failed6 = 0;
        std::string error6;
        check(!mr::asset::mergeScenes(std::move(over), kept, stats6, failed6, error6),
            "the merged image table is re-checked");
        check(failed6 == 1, "the image overflow names the second source");
        check(error6.find("128 images") != std::string::npos, "the image rejection names the limit");
        check(kept.path == "keep.gltf" && kept.vertices.size() == 1,
            "a failed merge leaves the target scene untouched");
    }
    {
        mr::asset::Scene first;
        first.indices.assign(mr::asset::kMaxIndices / 2 + 1, 0u);
        mr::asset::Scene second;
        second.indices.assign(mr::asset::kMaxIndices / 2 + 1, 0u);
        std::vector<mr::asset::Scene> over;
        over.push_back(std::move(first));
        over.push_back(std::move(second));
        mr::asset::Scene merged7;
        mr::asset::MergeStats stats7;
        std::size_t failed7 = 0;
        std::string error7;
        check(!mr::asset::mergeScenes(std::move(over), merged7, stats7, failed7, error7),
            "the merged index total is re-checked");
        check(failed7 == 1, "the index overflow names the second source");
        check(error7.find("24000000 indices") != std::string::npos,
            "the index rejection names the limit");
    }
    {
        mr::asset::Scene first;
        first.materials.resize(2049);
        for (std::size_t i = 0; i < first.materials.size(); ++i) {
            first.materials[i].name = "m" + std::to_string(i);
        }
        mr::asset::Scene second;
        second.materials.resize(2049);
        for (std::size_t i = 0; i < second.materials.size(); ++i) {
            second.materials[i].name = "n" + std::to_string(i);
        }
        std::vector<mr::asset::Scene> over;
        over.push_back(std::move(first));
        over.push_back(std::move(second));
        mr::asset::Scene merged8;
        mr::asset::MergeStats stats8;
        std::size_t failed8 = 0;
        std::string error8;
        check(!mr::asset::mergeScenes(std::move(over), merged8, stats8, failed8, error8),
            "the merged material table is re-checked");
        check(failed8 == 1, "the material overflow names the second source");
        check(error8.find("4096 materials") != std::string::npos,
            "the material rejection names the limit");
    }
    {
        mr::asset::Scene first;
        first.materials.emplace_back();
        first.primitives.resize(mr::asset::kMaxPrimitives / 2 + 1);
        mr::asset::Scene second;
        second.materials.emplace_back();
        second.primitives.resize(mr::asset::kMaxPrimitives / 2 + 1);
        std::vector<mr::asset::Scene> over;
        over.push_back(std::move(first));
        over.push_back(std::move(second));
        mr::asset::Scene merged9;
        mr::asset::MergeStats stats9;
        std::size_t failed9 = 0;
        std::string error9;
        check(!mr::asset::mergeScenes(std::move(over), merged9, stats9, failed9, error9),
            "the merged primitive total is re-checked");
        check(failed9 == 1, "the primitive overflow names the second source");
        check(error9.find("65536 primitives") != std::string::npos,
            "the primitive rejection names the limit");
    }
}

void testFailures()
{
    expectFailure("triangles_strip.gltf", "triangle strips are rejected");
    expectFailure("missing_image.gltf", "missing external image is rejected", "was not loaded");
    expectFailure("bad_accessor.gltf", "out-of-range accessor is rejected");
    expectFailure("required_extension.gltf", "unsupported required extension is rejected");
    expectFailure("draco_corrupt.glb", "a corrupt Draco bitstream is rejected");
    expectFailure("draco_bad_buffer_view.glb", "an out-of-range Draco bufferView is rejected");
    expectFailure("draco_missing_attribute.glb", "a missing attribute mapping is rejected");
    expectFailure("draco_non_triangle.glb", "a non-triangle Draco primitive is rejected");
    expectFailure("draco_morph.glb", "Draco with morph targets is rejected");
    expectFailure("light_bad_index.gltf", "out-of-range light reference is rejected");
    expectFailure("light_bad_cone.gltf", "spot cone angles are validated");
    expectFailure("light_bad_type.gltf", "unknown light types are rejected");
    expectFailure("material_bad_transform_offset.glb", "malformed texture transform offset is rejected");
    expectFailure("material_bad_transform_scale.glb", "malformed texture transform scale is rejected");
    expectFailure("material_bad_transform_rotation.glb", "malformed texture transform rotation is rejected");
    expectFailure("material_bad_transform_texcoord.glb", "malformed texture transform texCoord is rejected");
    expectFailure("material_bad_emissive_strength.glb", "negative emissive strength is rejected");
    expectFailure("ktx2_bad_magic.gltf", "a corrupt KTX2 container is rejected");
    expectFailure("ktx2_unsupported.gltf", "an unsupported native KTX2 format is rejected");
    expectFailure("does_not_exist.glb", "missing file is rejected");
}

}

int main()
{
    testMinimalCube();
    testShowcase();
    testExternalScene();
    testSparseAccessor();
    testMissingNormals();
    testInterleavedNormalizedAttributes();
    testPunctualLights();
    testAnimationShowcase();
    testAnimationSampling();
    testSkinning();
    testMorph();
    testMorphShowcase();
    testKtx2Textures();
    testImageSourceKeys();
    testMaterialExtensions();
    testMaterialShadingExtensions();
    testMaterialLayers();
    testMaterialTransmission();
    testMaterialDiffuseTransmission();
    testMaterialVariants();
    testMeshQuantization();
    testDraco();
    testLodChains();
    testLodLevelCap();
    testLodValidation();
    testSceneMerge();
    testFailures();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all glTF checks passed\n");
    return 0;
}
