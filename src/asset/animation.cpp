#include "asset/animation.h"

#include "asset/gltf.h"

#include <algorithm>
#include <cmath>

namespace mr::asset {
namespace {

glm::mat4 composeTrs(
    const glm::vec3& translation,
    const glm::quat& rotation,
    const glm::vec3& scale)
{
    return glm::translate(glm::mat4(1.0f), translation) *
        glm::mat4_cast(rotation) *
        glm::scale(glm::mat4(1.0f), scale);
}

glm::vec4 valueAt(const AnimationChannel& channel, std::size_t key)
{
    const std::vector<glm::vec4>& values = channel.sampler.values;
    if (channel.sampler.interpolation == AnimationInterpolation::CubicSpline) {
        return values[key * 3 + 1];
    }
    return values[key];
}

glm::vec4 hermite(
    const glm::vec4& start,
    const glm::vec4& startTangent,
    const glm::vec4& end,
    const glm::vec4& endTangent,
    float t)
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * start +
        (t3 - 2.0f * t2 + t) * startTangent +
        (-2.0f * t3 + 3.0f * t2) * end +
        (t3 - t2) * endTangent;
}

glm::quat normalizedOrIdentity(const glm::vec4& value)
{
    const float lengthSquared = value.x * value.x + value.y * value.y +
        value.z * value.z + value.w * value.w;
    if (!(lengthSquared > 1.0e-12f) || !std::isfinite(lengthSquared)) {
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    return glm::normalize(glm::quat(value.w, value.x, value.y, value.z));
}

glm::vec4 rotationVector(const glm::quat& rotation)
{
    return glm::vec4(rotation.x, rotation.y, rotation.z, rotation.w);
}

// Weights channels store `targetCount` scalars per key: one block for
// STEP/LINEAR, or in-tangent/value/out-tangent blocks for CUBICSPLINE.
const float* weightsKeyBlock(const AnimationSampler& sampler, std::size_t key, std::size_t block)
{
    const std::size_t blocksPerKey =
        sampler.interpolation == AnimationInterpolation::CubicSpline ? 3 : 1;
    return sampler.scalars.data() + (key * blocksPerKey + block) * sampler.targetCount;
}

float hermiteScalar(float start, float startTangent, float end, float endTangent, float t)
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * start +
        (t3 - 2.0f * t2 + t) * startTangent +
        (-2.0f * t3 + 3.0f * t2) * end +
        (t3 - t2) * endTangent;
}

}

float wrapAnimationTime(float time, float duration, bool loop)
{
    if (!(duration > 0.0f) || !std::isfinite(time)) {
        return 0.0f;
    }
    if (!loop) {
        return std::clamp(time, 0.0f, duration);
    }
    float wrapped = std::fmod(time, duration);
    if (wrapped < 0.0f) {
        wrapped += duration;
    }
    return wrapped;
}

float advanceAnimationTime(
    float time,
    float duration,
    float deltaSeconds,
    float speed,
    bool loop)
{
    if (!(duration > 0.0f) || !(speed > 0.0f) || !(deltaSeconds > 0.0f)) {
        return wrapAnimationTime(time, duration, loop);
    }
    return wrapAnimationTime(time + deltaSeconds * speed, duration, loop);
}

glm::vec4 sampleAnimationChannel(const AnimationChannel& channel, float time)
{
    const AnimationSampler& sampler = channel.sampler;
    if (sampler.times.empty() || sampler.values.empty()) {
        return glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    }

    const std::size_t lastKey = sampler.times.size() - 1;
    if (!(time > sampler.times.front())) {
        return valueAt(channel, 0);
    }
    if (!(time < sampler.times.back())) {
        return valueAt(channel, lastKey);
    }

    const auto upper = std::upper_bound(
        sampler.times.begin(),
        sampler.times.end(),
        time);
    const std::size_t right = static_cast<std::size_t>(upper - sampler.times.begin());
    const std::size_t left = right - 1;
    if (sampler.interpolation == AnimationInterpolation::Step) {
        return valueAt(channel, left);
    }

    const float time0 = sampler.times[left];
    const float time1 = sampler.times[right];
    const float span = time1 - time0;
    if (!(span > 0.0f)) {
        return valueAt(channel, right);
    }
    const float t = std::clamp((time - time0) / span, 0.0f, 1.0f);

    if (sampler.interpolation == AnimationInterpolation::CubicSpline) {
        const glm::vec4 start = valueAt(channel, left);
        const glm::vec4 end = valueAt(channel, right);
        const glm::vec4 startTangent = sampler.values[left * 3 + 2] * span;
        const glm::vec4 endTangent = sampler.values[right * 3 + 0] * span;
        const glm::vec4 value = hermite(start, startTangent, end, endTangent, t);
        if (channel.path == AnimationPath::Rotation) {
            return rotationVector(normalizedOrIdentity(value));
        }
        return value;
    }

    const glm::vec4 start = valueAt(channel, left);
    const glm::vec4 end = valueAt(channel, right);
    if (channel.path == AnimationPath::Rotation) {
        glm::quat first = normalizedOrIdentity(start);
        glm::quat second = normalizedOrIdentity(end);
        if (glm::dot(first, second) < 0.0f) {
            second = -second;
        }
        return rotationVector(glm::slerp(first, second, t));
    }
    return glm::mix(start, end, t);
}

void sampleAnimationWeightsChannel(const AnimationChannel& channel, float time, float* out)
{
    const AnimationSampler& sampler = channel.sampler;
    const std::size_t count = sampler.targetCount;
    if (out == nullptr || count == 0) {
        return;
    }
    std::fill_n(out, count, 0.0f);
    const std::size_t blocksPerKey =
        sampler.interpolation == AnimationInterpolation::CubicSpline ? 3 : 1;
    if (sampler.times.empty() ||
        sampler.scalars.size() < sampler.times.size() * blocksPerKey * count) {
        return;
    }

    const std::size_t valueBlock =
        sampler.interpolation == AnimationInterpolation::CubicSpline ? 1 : 0;
    const std::size_t lastKey = sampler.times.size() - 1;
    if (!(time > sampler.times.front())) {
        std::copy_n(weightsKeyBlock(sampler, 0, valueBlock), count, out);
        return;
    }
    if (!(time < sampler.times.back())) {
        std::copy_n(weightsKeyBlock(sampler, lastKey, valueBlock), count, out);
        return;
    }

    const auto upper = std::upper_bound(
        sampler.times.begin(),
        sampler.times.end(),
        time);
    const std::size_t right = static_cast<std::size_t>(upper - sampler.times.begin());
    const std::size_t left = right - 1;
    if (sampler.interpolation == AnimationInterpolation::Step) {
        std::copy_n(weightsKeyBlock(sampler, left, valueBlock), count, out);
        return;
    }

    const float time0 = sampler.times[left];
    const float time1 = sampler.times[right];
    const float span = time1 - time0;
    if (!(span > 0.0f)) {
        std::copy_n(weightsKeyBlock(sampler, right, valueBlock), count, out);
        return;
    }
    const float t = std::clamp((time - time0) / span, 0.0f, 1.0f);

    const float* start = weightsKeyBlock(sampler, left, valueBlock);
    const float* end = weightsKeyBlock(sampler, right, valueBlock);
    if (sampler.interpolation == AnimationInterpolation::CubicSpline) {
        const float* startTangent = weightsKeyBlock(sampler, left, 2);
        const float* endTangent = weightsKeyBlock(sampler, right, 0);
        for (std::size_t target = 0; target < count; ++target) {
            out[target] = hermiteScalar(
                start[target],
                startTangent[target] * span,
                end[target],
                endTangent[target] * span,
                t);
        }
        return;
    }
    for (std::size_t target = 0; target < count; ++target) {
        out[target] = start[target] + (end[target] - start[target]) * t;
    }
}

namespace {

// The baseline half of a pose: the node table's own TRS, or the matrix an
// authored node carries. Both evaluators start here, so a scene evaluated
// without a clip and one evaluated under a clip share the same defaults.
void initializePose(const Scene& scene, AnimationPose& pose)
{
    const std::size_t nodeCount = scene.nodes.size();
    pose.translations.resize(nodeCount);
    pose.rotations.resize(nodeCount);
    pose.scales.resize(nodeCount);
    pose.local.resize(nodeCount);
    pose.world.assign(nodeCount, glm::mat4(1.0f));
    pose.weights = scene.morphWeightDefaults;

    for (std::size_t index = 0; index < nodeCount; ++index) {
        const SceneNode& node = scene.nodes[index];
        pose.translations[index] = node.translation;
        pose.rotations[index] = node.rotation;
        pose.scales[index] = node.scale;
        pose.local[index] = node.hasMatrix
            ? node.localMatrix
            : composeTrs(node.translation, node.rotation, node.scale);
    }
}

// Parents before children, which is what Scene::nodeOrder guarantees.
void composeWorldPose(const Scene& scene, AnimationPose& pose)
{
    const std::size_t nodeCount = scene.nodes.size();
    for (const int nodeIndex : scene.nodeOrder) {
        if (nodeIndex < 0) {
            continue;
        }
        const std::size_t index = static_cast<std::size_t>(nodeIndex);
        if (index >= nodeCount) {
            continue;
        }
        const SceneNode& node = scene.nodes[index];
        if (!node.hasMatrix) {
            pose.local[index] = composeTrs(
                pose.translations[index],
                pose.rotations[index],
                pose.scales[index]);
        }
        const int parent = node.parent;
        pose.world[index] = parent >= 0 && static_cast<std::size_t>(parent) < nodeCount
            ? pose.world[static_cast<std::size_t>(parent)] * pose.local[index]
            : pose.local[index];
    }
}

}

// Runtime pose layer (v1.5). Writes each override's TRS into the pose and
// recomputes that node's local matrix in place. Runs after `initializePose`
// and before any clip layer, so the simulation's placement is the baseline the
// clips land on. A node the Scene authors as a matrix keeps that matrix unless
// it is overridden — an override writes the local outright and
// `composeWorldPose` leaves a hasMatrix node's local untouched, so the
// override is the last word either way.
void applyPoseOverrides(
    const Scene& scene,
    AnimationPose& pose,
    const std::vector<PoseOverride>& overrides)
{
    const std::size_t nodeCount = scene.nodes.size();
    for (const PoseOverride& override : overrides) {
        if (override.node >= nodeCount) {
            continue;
        }
        pose.translations[override.node] = override.translation;
        pose.rotations[override.node] = override.rotation;
        pose.scales[override.node] = override.scale;
        pose.local[override.node] = composeTrs(
            override.translation, override.rotation, override.scale);
    }
}

void evaluateScenePose(
    const Scene& scene,
    AnimationPose& pose,
    const std::vector<PoseOverride>& overrides)
{
    initializePose(scene, pose);
    applyPoseOverrides(scene, pose, overrides);
    composeWorldPose(scene, pose);
}

void evaluateAnimationPose(
    const Scene& scene,
    const Animation& animation,
    float time,
    AnimationPose& pose)
{
    initializePose(scene, pose);
    applyAnimationChannels(scene, animation, time, {}, pose);
    composeWorldPose(scene, pose);
}

void evaluateLayeredPose(
    const Scene& scene,
    const AnimationLayer* layers,
    std::size_t count,
    AnimationPose& pose,
    const std::vector<PoseOverride>& overrides)
{
    initializePose(scene, pose);
    applyPoseOverrides(scene, pose, overrides);
    for (std::size_t index = 0; index < count; ++index) {
        const AnimationLayer& layer = layers[index];
        if (layer.animation == nullptr) {
            continue;
        }
        applyAnimationChannels(scene, *layer.animation, layer.time, layer.nodes,
            pose, layer.weight, layer.additive, layer.nodeRemap);
    }
    composeWorldPose(scene, pose);
}

void applyAnimationChannels(
    const Scene& scene,
    const Animation& animation,
    float time,
    const std::vector<int>& nodes,
    AnimationPose& pose,
    float weight,
    bool additive,
    const std::unordered_map<int, int>* nodeRemap)
{
    const std::size_t nodeCount = scene.nodes.size();
    const bool filter = !nodes.empty();
    const auto resolve = [nodeRemap](int node) {
        if (nodeRemap == nullptr) {
            return node;
        }
        const auto it = nodeRemap->find(node);
        return it == nodeRemap->end() ? node : it->second;
    };
    const auto wanted = [&nodes](int node) {
        return std::find(nodes.begin(), nodes.end(), node) != nodes.end();
    };
    const float w = std::clamp(weight, 0.0f, 1.0f);
    const bool exact = !additive && w >= 1.0f;

    for (const AnimationChannel& channel : animation.channels) {
        if (channel.node < 0) {
            continue;
        }
        const int mapped = resolve(channel.node);
        if (mapped < 0 || static_cast<std::size_t>(mapped) >= nodeCount) {
            continue;
        }
        if (filter && !wanted(mapped)) {
            continue;
        }
        const std::size_t node = static_cast<std::size_t>(mapped);
        if (channel.path == AnimationPath::Weights) {
            if (node >= scene.nodeMorphWeights.size()) {
                continue;
            }
            const MorphWeightRange& range = scene.nodeMorphWeights[node];
            if (!range.valid() || range.count != channel.sampler.targetCount ||
                static_cast<std::size_t>(range.offset) + range.count > pose.weights.size()) {
                continue;
            }
            float* target = pose.weights.data() + range.offset;
            if (exact) {
                sampleAnimationWeightsChannel(channel, time, target);
            } else {
                std::vector<float> sampled(range.count, 0.0f);
                sampleAnimationWeightsChannel(channel, time, sampled.data());
                for (std::size_t k = 0; k < range.count; ++k) {
                    target[k] = additive
                        ? std::clamp(target[k] + sampled[k] * w, 0.0f, 1.0f)
                        : glm::mix(target[k], sampled[k], w);
                }
            }
            continue;
        }

        const glm::vec4 value = sampleAnimationChannel(channel, time);
        switch (channel.path) {
        case AnimationPath::Translation:
            if (exact) {
                pose.translations[node] = glm::vec3(value);
            } else if (additive) {
                pose.translations[node] += glm::vec3(value) * w;
            } else {
                pose.translations[node] = glm::mix(
                    pose.translations[node], glm::vec3(value), w);
            }
            break;
        case AnimationPath::Rotation: {
            const glm::quat target = normalizedOrIdentity(value);
            if (exact) {
                pose.rotations[node] = target;
            } else if (additive) {
                const glm::quat delta = glm::slerp(
                    glm::quat(1.0f, 0.0f, 0.0f, 0.0f), target, w);
                pose.rotations[node] = glm::normalize(pose.rotations[node] * delta);
            } else {
                pose.rotations[node] = glm::normalize(
                    glm::slerp(pose.rotations[node], target, w));
            }
            break;
        }
        case AnimationPath::Scale:
            if (exact) {
                pose.scales[node] = glm::vec3(value);
            } else if (additive) {
                pose.scales[node] *= glm::vec3(1.0f) +
                    (glm::vec3(value) - glm::vec3(1.0f)) * w;
            } else {
                pose.scales[node] = glm::mix(
                    pose.scales[node], glm::vec3(value), w);
            }
            break;
        case AnimationPath::Weights:
            break;
        }
    }
}

}
