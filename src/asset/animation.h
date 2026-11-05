#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace mr::asset {

struct Scene;

enum class AnimationInterpolation : std::uint8_t
{
    Step,
    Linear,
    CubicSpline
};

enum class AnimationPath : std::uint8_t
{
    Translation,
    Rotation,
    Scale,
    // Morph target weights: one SCALAR per (key, target) instead of a vec4.
    Weights
};

struct AnimationSampler
{
    AnimationInterpolation interpolation = AnimationInterpolation::Linear;
    std::vector<float> times;
    // CUBICSPLINE stores in-tangent, value, out-tangent per key.
    std::vector<glm::vec4> values;
    // Weights channels use `scalars` (targetCount entries per key, same
    // CUBICSPLINE triple ordering) and leave `values` empty.
    std::vector<float> scalars;
    std::size_t targetCount = 0;
};

struct AnimationChannel
{
    int node = -1;
    AnimationPath path = AnimationPath::Translation;
    AnimationSampler sampler;
};

struct Animation
{
    std::string name;
    float duration = 0.0f;
    std::vector<AnimationChannel> channels;
};

struct AnimationPose
{
    std::vector<glm::vec3> translations;
    std::vector<glm::quat> rotations;
    std::vector<glm::vec3> scales;
    std::vector<glm::mat4> local;
    std::vector<glm::mat4> world;
    // Flat morph weights matching Scene::morphWeightDefaults; sampled by the
    // node ranges in Scene::nodeMorphWeights.
    std::vector<float> weights;
};

// duration <= 0 marks a static clip; looping wraps with fmod and non-looping
// playback clamps at the end.
float wrapAnimationTime(float time, float duration, bool loop);
float advanceAnimationTime(
    float time,
    float duration,
    float deltaSeconds,
    float speed,
    bool loop);

// xyz is the value for translation/scale; w is the scalar for rotation.
glm::vec4 sampleAnimationChannel(const AnimationChannel& channel, float time);

// Weights channels sample one value per morph target. `out` must have
// channel.sampler.targetCount entries; values are written unclamped so the
// caller can apply the shared normalization policy once.
void sampleAnimationWeightsChannel(const AnimationChannel& channel, float time, float* out);

// A pose with no clip applied: every node at the TRS or matrix the Scene holds,
// composed in nodeOrder. The runtime entity writes (M7-03) land here, so a scene
// with no animation still needs the same world matrices and morph defaults the
// clip evaluator would have produced.
void evaluateScenePose(const Scene& scene, AnimationPose& pose);

void evaluateAnimationPose(
    const Scene& scene,
    const Animation& animation,
    float time,
    AnimationPose& pose);

}
