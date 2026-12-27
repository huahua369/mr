#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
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

// Runtime pose layer (v1.5 Scene/Game split). A simulation-owned placement for
// one node, applied as the pose's baseline seed: it replaces what
// `SceneNode.translation/rotation/scale` would seed without the Scene node
// table ever being written, so the editor's edited pose survives a running
// simulation and reappears untouched when the layer clears.
struct PoseOverride
{
    std::size_t node = 0;
    glm::vec3 translation { 0.0f };
    glm::quat rotation { 1.0f, 0.0f, 0.0f, 0.0f };
    glm::vec3 scale { 1.0f };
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
// clip evaluator would have produced. `overrides` (v1.5 runtime pose layer)
// replaces the baseline TRS for their nodes before any clip layer runs — the
// simulation's placement is the seed the clips (disjoint by the M10-02 row 7
// partition) would overwrite on top of, and the Scene node table itself is
// never touched.
void evaluateScenePose(
    const Scene& scene,
    AnimationPose& pose,
    const std::vector<PoseOverride>& overrides = {});

void evaluateAnimationPose(
    const Scene& scene,
    const Animation& animation,
    float time,
    AnimationPose& pose);

// Layered-clip mixer (v1.2). One pose = baseline, then each layer's channel
// overrides at its own time, then a single world compose. A layer with an
// empty `nodes` covers every node its channels target; layers listed later
// overwrite earlier ones on overlapping nodes. `animation` may be null —
// that layer contributes nothing (kept so callers can address layers
// uniformly).
struct AnimationLayer
{
    const Animation* animation = nullptr;
    float time = 0.0f;
    std::vector<int> nodes;
    // M24 weighted / additive blending. Defaults reproduce the v1.2
    // overwrite path bit for bit.
    float weight = 1.0f;
    bool additive = false;
    // M25-02: optional template-node -> copy-node map applied to every channel
    // before the `nodes` filter, so a clip authored on the prototype drives a
    // duplicated skeleton. Null keeps the identity.
    const std::unordered_map<int, int>* nodeRemap = nullptr;
};

void evaluateLayeredPose(
    const Scene& scene,
    const AnimationLayer* layers,
    std::size_t count,
    AnimationPose& pose,
    const std::vector<PoseOverride>& overrides = {});

// Layered-clip support (v1.2). Applies `animation`'s channel overrides at
// `time` onto an already-initialized pose, but only for the nodes in `nodes`
// (channels targeting anything else are skipped). The caller composes world
// matrices once after all layers landed. `nodes` empty means every node the
// channels target — the same node set `evaluateAnimationPose` would write.
void applyAnimationChannels(
    const Scene& scene,
    const Animation& animation,
    float time,
    const std::vector<int>& nodes,
    AnimationPose& pose,
    float weight = 1.0f,
    bool additive = false,
    const std::unordered_map<int, int>* nodeRemap = nullptr);

}
