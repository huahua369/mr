#include "asset/skinning.h"

#include <cmath>
#include <limits>

namespace mr::asset {
namespace {

template <typename Accumulate>
bool accumulateInfluences(
    const Vertex& vertex,
    const std::vector<glm::mat4>& palette,
    float& totalWeight,
    Accumulate&& accumulate)
{
    totalWeight = 0.0f;
    for (int influence = 0; influence < 4; ++influence) {
        const float weight = vertex.weights[influence];
        if (!(weight > 0.0f) || !std::isfinite(weight)) {
            continue;
        }
        const std::size_t joint = vertex.joints[influence];
        if (joint >= palette.size()) {
            continue;
        }
        accumulate(joint, weight);
        totalWeight += weight;
    }
    return totalWeight > 0.0f;
}

}

bool computeSkinPalette(
    const Scene& scene,
    const std::vector<glm::mat4>& nodeWorld,
    int skinIndex,
    std::vector<glm::mat4>& palette)
{
    if (skinIndex < 0 || static_cast<std::size_t>(skinIndex) >= scene.skins.size()) {
        return false;
    }
    const Skin& skin = scene.skins[static_cast<std::size_t>(skinIndex)];
    if (!skin.valid ||
        skin.joints.size() != skin.inverseBindMatrices.size() ||
        skin.joints.size() > kMaxSkinJoints) {
        return false;
    }

    palette.resize(skin.joints.size());
    for (std::size_t joint = 0; joint < skin.joints.size(); ++joint) {
        const int node = skin.joints[joint];
        if (node < 0 || static_cast<std::size_t>(node) >= nodeWorld.size()) {
            return false;
        }
        palette[joint] = nodeWorld[static_cast<std::size_t>(node)] * skin.inverseBindMatrices[joint];
    }
    return true;
}

bool computeSkinnedBounds(
    const Primitive& primitive,
    const std::vector<glm::mat4>& palette,
    glm::vec3& boundsMin,
    glm::vec3& boundsMax)
{
    return computeSkinnedBounds(
        primitive,
        palette.data(),
        palette.size(),
        boundsMin,
        boundsMax);
}

bool computeSkinnedBounds(
    const Primitive& primitive,
    const glm::mat4* palette,
    std::size_t paletteSize,
    glm::vec3& boundsMin,
    glm::vec3& boundsMax)
{
    if (palette == nullptr ||
        primitive.jointBoundsMin.size() != paletteSize ||
        primitive.jointBoundsMax.size() != paletteSize) {
        return false;
    }

    glm::vec3 resultMin(std::numeric_limits<float>::max());
    glm::vec3 resultMax(-std::numeric_limits<float>::max());
    bool any = false;
    for (std::size_t joint = 0; joint < paletteSize; ++joint) {
        const glm::vec3& localMin = primitive.jointBoundsMin[joint];
        const glm::vec3& localMax = primitive.jointBoundsMax[joint];
        if (localMin.x > localMax.x || localMin.y > localMax.y || localMin.z > localMax.z) {
            continue;
        }
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local(
                (corner & 1) ? localMax.x : localMin.x,
                (corner & 2) ? localMax.y : localMin.y,
                (corner & 4) ? localMax.z : localMin.z);
            const glm::vec3 world = glm::vec3(palette[joint] * glm::vec4(local, 1.0f));
            if (!std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z)) {
                return false;
            }
            resultMin = glm::min(resultMin, world);
            resultMax = glm::max(resultMax, world);
            any = true;
        }
    }

    if (!any) {
        return false;
    }
    boundsMin = resultMin;
    boundsMax = resultMax;
    return true;
}

glm::vec3 skinPosition(const Vertex& vertex, const std::vector<glm::mat4>& palette)
{
    glm::vec3 result(0.0f);
    float totalWeight = 0.0f;
    const bool any = accumulateInfluences(
        vertex,
        palette,
        totalWeight,
        [&](std::size_t joint, float weight) {
            result += weight * glm::vec3(palette[joint] * glm::vec4(vertex.position, 1.0f));
        });
    return any ? result / totalWeight : vertex.position;
}

glm::vec3 skinNormal(const Vertex& vertex, const std::vector<glm::mat4>& palette)
{
    glm::vec3 result(0.0f);
    float totalWeight = 0.0f;
    accumulateInfluences(
        vertex,
        palette,
        totalWeight,
        [&](std::size_t joint, float weight) {
            result += weight * (glm::mat3(palette[joint]) * vertex.normal);
        });
    const float lengthSquared = glm::dot(result, result);
    return lengthSquared > 1.0e-20f ? result / std::sqrt(lengthSquared) : glm::vec3(0.0f);
}

glm::vec4 skinTangent(const Vertex& vertex, const std::vector<glm::mat4>& palette)
{
    glm::vec3 result(0.0f);
    float totalWeight = 0.0f;
    accumulateInfluences(
        vertex,
        palette,
        totalWeight,
        [&](std::size_t joint, float weight) {
            result += weight * (glm::mat3(palette[joint]) * glm::vec3(vertex.tangent));
        });
    const float lengthSquared = glm::dot(result, result);
    return glm::vec4(
        lengthSquared > 1.0e-20f ? result / std::sqrt(lengthSquared) : glm::vec3(0.0f),
        vertex.tangent.w);
}

}
