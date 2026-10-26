#pragma once

#include "asset/gltf.h"
#include "gpu/resources.h"
#include "render/frustum.h"
#include "render/lod.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace mr::gpu {
class Device;
}

namespace mr {
class Renderer;
}

namespace mr::cull {

// Storage layouts shared with shaders/cull.slang. The sizes are pinned below, so
// a struct that drifts from the shader cannot silently misread a buffer.
struct Primitive
{
    glm::vec4 boundsMin;
    glm::vec4 boundsMax;
    // 0 when the primitive belongs to no chain, otherwise chain index + 1.
    std::uint32_t chain = 0;
    std::uint32_t level = 0;
    std::uint32_t flags = 0;
    std::uint32_t indexCount = 0;
};

struct Chain
{
    glm::vec4 centerRadius;
    glm::vec4 coverage;
    std::uint32_t levelCount = 0;
    std::uint32_t pad[3]{};
};

struct Uniform
{
    // 0-5 camera frustum, 6-11 light frustum.
    glm::vec4 planes[12];
    glm::vec4 cameraPosition;
    float tanHalfAngle = 0.0f;
    std::uint32_t maxLevel = 0;
    std::uint32_t lodEnabled = 0;
    std::uint32_t primitiveCount = 0;
    std::uint32_t shadowEnabled = 0;
    // The constant buffer pads its tail to 16 bytes; spelled out here so one
    // memcpy of sizeof(Uniform) writes exactly the bytes the stage declares.
    std::uint32_t pad[3]{};
};

// Pinned against the struct bodies in shaders/cull.slang: the compute stage reads
// these bytes straight out of storage buffers and one constant buffer, so an
// offset that moves silently turns into a wrong judgement instead of an error.
static_assert(sizeof(Primitive) == 48);
static_assert(offsetof(Primitive, boundsMax) == 16);
static_assert(offsetof(Primitive, chain) == 32);
static_assert(offsetof(Primitive, level) == 36);
static_assert(offsetof(Primitive, flags) == 40);
static_assert(offsetof(Primitive, indexCount) == 44);
static_assert(sizeof(Chain) == 48);
static_assert(offsetof(Chain, coverage) == 16);
static_assert(offsetof(Chain, levelCount) == 32);
static_assert(sizeof(Uniform) == 240);
static_assert(offsetof(Uniform, cameraPosition) == 192);
static_assert(offsetof(Uniform, tanHalfAngle) == 208);
static_assert(offsetof(Uniform, maxLevel) == 212);
static_assert(offsetof(Uniform, lodEnabled) == 216);
static_assert(offsetof(Uniform, primitiveCount) == 220);
static_assert(offsetof(Uniform, shadowEnabled) == 224);
static_assert(std::is_trivially_copyable_v<Primitive>);
static_assert(std::is_trivially_copyable_v<Chain>);
static_assert(std::is_trivially_copyable_v<Uniform>);

inline constexpr std::uint32_t kFlagBlend = 1u;
inline constexpr std::uint32_t kHeaderWords = 8u;
inline constexpr std::uint32_t kReasonDrawn = 0u;
inline constexpr std::uint32_t kReasonFrustum = 1u;
inline constexpr std::uint32_t kReasonLodLevel = 2u;
inline constexpr std::uint32_t kReasonLodFloor = 3u;
// 0 = untagged, 1-4 = chosen level + 1, 7 = the whole chain was dropped.
inline constexpr std::uint32_t kLevelDropped = 7u;

// Counter slots the compute stage accumulates with InterlockedAdd; the CPU
// evaluator fills the same array so one comparison covers every judgement.
enum Counter : std::size_t
{
    kVisible = 0,
    kFrustumCulled,
    kLodCulled,
    kShadowVisible,
    kTrianglesDrawn,
    kTrianglesAtLod0,
    kCounters
};

inline constexpr std::size_t kCounterWords = 8u;

struct Result
{
    std::array<std::uint32_t, kCounterWords> counters{};
    std::vector<std::uint32_t> words;
};

inline std::uint32_t packWord(
    bool visible,
    bool shadow,
    std::uint32_t levelField,
    std::uint32_t reason)
{
    return (visible ? 1u : 0u) | (shadow ? 2u : 0u) | (levelField << 2u) |
        (reason << 5u);
}

// One thread of shaders/cull.slang, evaluated on the CPU over the same bytes.
void evaluateCpu(
    const Uniform& uniform,
    const std::vector<Primitive>& primitives,
    const std::vector<Chain>& chains,
    Result& result);

// Runs the compute stage over one input set and reads the counters and words
// back. Every call rebuilds its buffers, because the counters must start zeroed
// and a GPU clear would add a second discipline for a probe that never runs in a
// frame path.
class Evaluator
{
public:
    bool initialize(const gpu::Device& device, const std::string& shaderPath, std::string& error);
    void shutdown();

    bool evaluate(
        const Uniform& uniform,
        const std::vector<Primitive>& primitives,
        const std::vector<Chain>& chains,
        Result& result,
        std::string& error);

private:
    const gpu::Device* device_ = nullptr;
    gpu::ComputePipeline pipeline_;
};

// Fixed, deterministic viewer poses: a 4 yaw by 4 zoom grid plus four extremes.
// Animation is pinned at t=0 by the probe itself, so a pose never depends on
// wall clock or on how many frames the run took.
struct Pose
{
    float yawDegrees;
    float pitchDegrees;
    float zoom;
};

const std::vector<Pose>& probePoses();

// --cull-probe: compares the GPU evaluator with the CPU evaluator and with the
// renderer's own draw-list counters for every pose. False means at least one
// pose disagreed, and the caller exits non-zero.
bool runCullProbe(
    gpu::Device& device,
    Renderer& renderer,
    const std::string& shaderPath,
    std::string& error);

}
