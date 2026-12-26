#pragma once

// M23 CPU particle simulation. Deterministic fixed-step emitters feed a pool
// whose capacity is the sum of every live emitter's reserved max_particles
// (MR_PARTICLE_MAX_TOTAL). Nothing here touches the GPU or the clock: the
// renderer feeds clamped frame / fixed-step deltas, a seed and a tick index,
// and copies the live particles into its per-frame instance stream.

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mr::particle {

inline constexpr std::uint32_t kMaxPerEmitter = 16384u;
inline constexpr std::uint32_t kMaxTotal = 65536u;
inline constexpr std::uint32_t kMaxEmitters = 64u;

inline constexpr std::uint32_t kFlagAdditive = 1u << 0;
inline constexpr std::uint32_t kFlagLit = 1u << 1;
inline constexpr std::uint32_t kFlagStretch = 1u << 2;
inline constexpr std::uint32_t kFlagSoft = 1u << 3;
inline constexpr std::uint32_t kFlagDisabled = 1u << 4;
inline constexpr std::uint32_t kFlagKnownMask =
    kFlagAdditive | kFlagLit | kFlagStretch | kFlagSoft | kFlagDisabled;

// Validated and clamped emitter description. The API layer rejects malformed
// input before it gets here; every value is finite and inside its frozen range.
struct EmitterDesc
{
    std::uint32_t flags = 0;
    std::uint32_t maxParticles = 0;
    std::uint32_t atlasColumns = 1;
    std::uint32_t atlasRows = 1;
    glm::vec3 position{ 0.0f };
    glm::vec3 direction{ 0.0f, 1.0f, 0.0f };
    float spread = 0.0f;
    float rate = 0.0f;
    float lifetimeMin = 0.0f;
    float lifetimeMax = 0.0f;
    float sizeStart = 0.0f;
    float sizeEnd = 0.0f;
    float velocityMin = 0.0f;
    float velocityMax = 0.0f;
    glm::vec3 gravity{ 0.0f };
    float drag = 0.0f;
    float rotationMin = 0.0f;
    float rotationMax = 0.0f;
    glm::vec4 colorStart{ 1.0f };
    glm::vec4 colorEnd{ 1.0f };
    std::string texturePath;
};

struct Particle
{
    glm::vec3 position{ 0.0f };
    glm::vec3 velocity{ 0.0f };
    float age = 0.0f;
    float lifetime = 1.0f;
    float sizeStart = 0.0f;
    float sizeEnd = 0.0f;
    float rotation = 0.0f;
    glm::vec4 colorStart{ 1.0f };
    glm::vec4 colorEnd{ 1.0f };
    std::uint32_t cell = 0;
};

struct Emitter
{
    std::uint32_t id = 0;
    EmitterDesc desc;
    glm::vec3 direction{ 0.0f, 1.0f, 0.0f };
    double spawnAccumulator = 0.0;
    std::uint64_t spawnSerial = 0;
    std::vector<Particle> particles;
};

struct Stats
{
    std::uint32_t emitters = 0;
    std::uint32_t activeParticles = 0;
    std::uint32_t maxParticles = 0;
    std::uint64_t droppedSpawns = 0;
};

class System
{
public:
    // Creates an emitter when the emitter count and the reserved particle
    // budget allow it. Ids start at 1 and are never reused, not even across a
    // scene adopt; outId is untouched on failure.
    bool create(const EmitterDesc& desc, std::uint32_t& outId, std::string& error);

    // Replaces the parameters of one live emitter. max_particles may not
    // change; the whole update is refused when it does.
    bool setParams(std::uint32_t id, const EmitterDesc& desc, std::string& error);

    // Destroys one emitter and every particle it owns.
    bool destroy(std::uint32_t id);

    // Queues an immediate burst. Capacity is enforced at the start of the next
    // simulation step; the overflow is counted in dropped_spawns.
    bool emit(std::uint32_t id, std::uint32_t count, std::string& error);

    // Scene adopt: every emitter and particle goes away, the dropped counter
    // resets, the id counter keeps running so ids are never reused.
    void clearForAdopt();

    // One simulation step. Bursts queued since the previous step land first in
    // call order, then each enabled emitter adds rate * dt continuous spawns,
    // then every live particle integrates gravity, drag toward the wind and
    // expires at its lifetime.
    void step(float dt, std::uint64_t seed, std::uint64_t tickIndex, float windX, float windZ);

    bool hasEmitter(std::uint32_t id) const;
    const Emitter* findEmitter(std::uint32_t id) const;

    Stats stats() const;
    std::uint64_t stateHash() const;
    const std::vector<Emitter>& emitters() const { return emitters_; }

private:
    Emitter* findMutable(std::uint32_t id);
    void spawn(Emitter& emitter, std::uint64_t count, std::uint64_t seed, std::uint64_t tickIndex);
    std::uint32_t totalReserved() const;

    std::vector<Emitter> emitters_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pendingBursts_;
    std::uint32_t nextId_ = 1;
    std::uint64_t droppedSpawns_ = 0;
};

// Deterministic per-particle instance handed to the renderer. The layout is
// mirrored by shaders/particle.slang and shader::ParticleInstance (80 bytes).
struct RenderInstance
{
    glm::vec4 positionSize; // xyz: world position, w: edge length
    glm::vec4 color;        // linear RGBA
    glm::vec4 misc;         // x: rotation, y: flags, z: unused, w: unused
    glm::vec4 uvRect;       // xy: top-left uv, zw: uv size
    glm::vec4 velocity;     // xyz: velocity (for STRETCH), w: unused
};

} // namespace mr::particle
