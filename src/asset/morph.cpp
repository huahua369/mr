#include "asset/morph.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mr::asset {
namespace {

bool deltaAt(
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    std::uint32_t target,
    std::uint32_t slot,
    glm::vec4& delta)
{
    const std::uint32_t stride = morph.strideInFloat4();
    if (slot >= stride ||
        target >= morph.targetCount ||
        vertexIndex >= morph.vertexCount) {
        return false;
    }
    const std::size_t entry =
        (static_cast<std::size_t>(vertexIndex) * morph.targetCount + target) * stride + slot;
    if (entry >= morph.deltas.size()) {
        return false;
    }
    delta = morph.deltas[entry];
    return true;
}

// Weighted sum of one attribute slot across the stored targets. Zero-weight
// targets are skipped, which is the same uniform branch the shader takes.
glm::vec3 accumulateDelta(
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights,
    std::uint32_t slot)
{
    glm::vec3 sum(0.0f);
    if (weights == nullptr || slot >= morph.strideInFloat4()) {
        return sum;
    }
    for (std::uint32_t target = 0; target < morph.targetCount; ++target) {
        const float weight = weights[target];
        if (!(weight > 0.0f) || !std::isfinite(weight)) {
            continue;
        }
        glm::vec4 delta(0.0f);
        if (deltaAt(morph, vertexIndex, target, slot, delta) && std::isfinite(delta.x)) {
            sum += weight * glm::vec3(delta);
        }
    }
    return sum;
}

glm::vec3 normalizedOr(const glm::vec3& base, const glm::vec3& value)
{
    const float lengthSquared = glm::dot(value, value);
    return lengthSquared > 1.0e-20f && std::isfinite(lengthSquared)
        ? value / std::sqrt(lengthSquared)
        : base;
}

}

void normalizeMorphWeights(const float* source, std::size_t count, float* destination)
{
    if (source == nullptr || destination == nullptr || count == 0) {
        return;
    }

    float total = 0.0f;
    for (std::size_t index = 0; index < count; ++index) {
        const float value = source[index];
        const float clamped = std::isfinite(value) && value > 0.0f
            ? std::min(value, 1.0f)
            : 0.0f;
        destination[index] = clamped;
        total += clamped;
    }
    if (total > 1.0f) {
        for (std::size_t index = 0; index < count; ++index) {
            destination[index] /= total;
        }
    }
}

glm::vec3 applyMorphPosition(
    const Vertex& vertex,
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights)
{
    return vertex.position + accumulateDelta(morph, vertexIndex, weights, 0);
}

glm::vec3 applyMorphNormal(
    const Vertex& vertex,
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights)
{
    const glm::vec3 displaced = vertex.normal +
        accumulateDelta(morph, vertexIndex, weights, 1);
    return normalizedOr(vertex.normal, displaced);
}

glm::vec4 applyMorphTangent(
    const Vertex& vertex,
    const MorphGeometry& morph,
    std::uint32_t vertexIndex,
    const float* weights)
{
    // The w component carries the bitangent sign and never has a delta.
    const glm::vec3 displaced = glm::vec3(vertex.tangent) +
        accumulateDelta(morph, vertexIndex, weights, 2);
    return glm::vec4(normalizedOr(glm::vec3(vertex.tangent), displaced), vertex.tangent.w);
}

bool computeMorphBounds(
    const Vertex* vertices,
    const MorphGeometry& morph,
    glm::vec3& boundsMin,
    glm::vec3& boundsMax)
{
    if (vertices == nullptr || morph.vertexCount == 0 ||
        morph.vertexBase + morph.vertexCount > 0xFFFFFFFFu) {
        return false;
    }

    glm::vec3 resultMin(std::numeric_limits<float>::max());
    glm::vec3 resultMax(-std::numeric_limits<float>::max());
    const auto fold = [&](const glm::vec3& point) {
        resultMin = glm::min(resultMin, point);
        resultMax = glm::max(resultMax, point);
    };

    for (std::uint32_t index = 0; index < morph.vertexCount; ++index) {
        const glm::vec3& position = vertices[morph.vertexBase + index].position;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            return false;
        }
        fold(position);
    }

    // Every target at full weight, which bounds any [0, 1] combination of them.
    for (std::uint32_t target = 0; target < morph.targetCount; ++target) {
        for (std::uint32_t index = 0; index < morph.vertexCount; ++index) {
            glm::vec4 delta(0.0f);
            if (!deltaAt(morph, index, target, 0, delta)) {
                continue;
            }
            const glm::vec3 displaced =
                vertices[morph.vertexBase + index].position + glm::vec3(delta);
            if (std::isfinite(displaced.x) && std::isfinite(displaced.y) &&
                std::isfinite(displaced.z)) {
                fold(displaced);
            }
        }
    }

    if (resultMin.x > resultMax.x) {
        return false;
    }
    boundsMin = resultMin;
    boundsMax = resultMax;
    return true;
}

void morphDeltaBounds(
    const MorphGeometry& morph,
    glm::vec3& deltaMin,
    glm::vec3& deltaMax)
{
    glm::vec3 resultMin(0.0f);
    glm::vec3 resultMax(0.0f);
    for (std::uint32_t target = 0; target < morph.targetCount; ++target) {
        for (std::uint32_t index = 0; index < morph.vertexCount; ++index) {
            glm::vec4 delta(0.0f);
            if (!deltaAt(morph, index, target, 0, delta) || !std::isfinite(delta.x)) {
                continue;
            }
            resultMin = glm::min(resultMin, glm::vec3(delta));
            resultMax = glm::max(resultMax, glm::vec3(delta));
        }
    }
    deltaMin = resultMin;
    deltaMax = resultMax;
}

}
