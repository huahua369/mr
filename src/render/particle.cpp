#include "render/particle.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mr::particle {

namespace {

constexpr float kPi = 3.14159265358979323846f;

std::uint64_t splitmix64(std::uint64_t value)
{
    value += 0x9e3779b97f4a7c15ull;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
    return value ^ (value >> 31);
}

std::uint64_t seedFor(
    std::uint64_t seed,
    std::uint64_t tickIndex,
    std::uint32_t emitterId,
    std::uint64_t serial)
{
    std::uint64_t hash = splitmix64(static_cast<std::uint64_t>(seed) ^ 0xa5a5a5a5a5a5a5a5ull);
    hash = splitmix64(hash ^ tickIndex);
    hash = splitmix64(hash ^ (static_cast<std::uint64_t>(emitterId) * 0x9e3779b97f4a7c15ull));
    return splitmix64(hash ^ serial);
}

struct Rng
{
    std::uint64_t state = 0;

    float next()
    {
        state = splitmix64(state);
        return static_cast<float>((state >> 40) & 0xffffffu) * (1.0f / 16777216.0f);
    }
};

float lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

void mixWord(std::uint64_t& hash, std::uint32_t value)
{
    hash ^= value;
    hash *= 0x100000001b3ull;
}

void mixFloat(std::uint64_t& hash, float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    mixWord(hash, bits);
}

} // namespace

bool System::create(const EmitterDesc& desc, std::uint32_t& outId, std::string& error)
{
    if (emitters_.size() >= kMaxEmitters) {
        error = "emitter limit reached (max 64).";
        return false;
    }
    if (desc.maxParticles < 1u || desc.maxParticles > kMaxPerEmitter) {
        error = "max_particles must be 1..16384.";
        return false;
    }
    if (totalReserved() + desc.maxParticles > kMaxTotal) {
        error = "particle budget exceeded (reserved max_particles must stay at most 65536).";
        return false;
    }
    const float lengthSquared = glm::dot(desc.direction, desc.direction);
    if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-8f) {
        error = "direction must be finite with a non-zero length.";
        return false;
    }
    Emitter emitter;
    emitter.id = nextId_++;
    emitter.desc = desc;
    emitter.direction = glm::normalize(desc.direction);
    emitter.particles.reserve(desc.maxParticles);
    emitters_.push_back(std::move(emitter));
    outId = emitters_.back().id;
    return true;
}

bool System::setParams(std::uint32_t id, const EmitterDesc& desc, std::string& error)
{
    Emitter* emitter = findMutable(id);
    if (!emitter) {
        error = "unknown emitter id.";
        return false;
    }
    if (desc.maxParticles != emitter->desc.maxParticles) {
        error = "max_particles cannot change after creation.";
        return false;
    }
    const float lengthSquared = glm::dot(desc.direction, desc.direction);
    if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-8f) {
        error = "direction must be finite with a non-zero length.";
        return false;
    }
    emitter->desc = desc;
    emitter->direction = glm::normalize(desc.direction);
    return true;
}

bool System::destroy(std::uint32_t id)
{
    for (auto it = emitters_.begin(); it != emitters_.end(); ++it) {
        if (it->id == id) {
            emitters_.erase(it);
            return true;
        }
    }
    return false;
}

bool System::emit(std::uint32_t id, std::uint32_t count, std::string& error)
{
    if (!findEmitter(id)) {
        error = "unknown emitter id.";
        return false;
    }
    pendingBursts_.emplace_back(id, count);
    return true;
}

void System::clearForAdopt()
{
    emitters_.clear();
    pendingBursts_.clear();
    droppedSpawns_ = 0;
}

void System::spawn(
    Emitter& emitter,
    std::uint64_t count,
    std::uint64_t seed,
    std::uint64_t tickIndex)
{
    if (count == 0) {
        return;
    }
    const EmitterDesc& desc = emitter.desc;
    const std::uint32_t capacity = desc.maxParticles;
    const std::uint32_t used = static_cast<std::uint32_t>(emitter.particles.size());
    const std::uint32_t available = used < capacity ? capacity - used : 0u;
    const std::uint64_t spawnCount = count < available ? count : available;
    droppedSpawns_ += count - spawnCount;
    if (spawnCount == 0) {
        return;
    }
    const glm::vec3 dir = emitter.direction;
    const glm::vec3 helper = std::abs(dir.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f)
                                                    : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 tangent = glm::normalize(glm::cross(helper, dir));
    const glm::vec3 bitangent = glm::cross(dir, tangent);
    const float cosLimit = std::cos(std::min(desc.spread, kPi));
    const std::uint32_t cells = desc.atlasColumns * desc.atlasRows;
    emitter.particles.reserve(static_cast<std::size_t>(used + spawnCount));
    for (std::uint64_t index = 0; index < spawnCount; ++index) {
        const std::uint64_t serial = emitter.spawnSerial++;
        Rng rng{ seedFor(seed, tickIndex, emitter.id, serial) };
        Particle particle;
        particle.lifetime = lerp(desc.lifetimeMin, desc.lifetimeMax, rng.next());
        particle.age = 0.0f;
        const float cosTheta = 1.0f - rng.next() * (1.0f - cosLimit);
        const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
        const float phi = rng.next() * (2.0f * kPi);
        const glm::vec3 coneDirection = dir * cosTheta +
            tangent * (sinTheta * std::cos(phi)) + bitangent * (sinTheta * std::sin(phi));
        particle.velocity = coneDirection * lerp(desc.velocityMin, desc.velocityMax, rng.next());
        particle.position = desc.position;
        particle.rotation = lerp(desc.rotationMin, desc.rotationMax, rng.next());
        particle.sizeStart = desc.sizeStart;
        particle.sizeEnd = desc.sizeEnd;
        particle.colorStart = desc.colorStart;
        particle.colorEnd = desc.colorEnd;
        particle.cell = cells > 0u
            ? static_cast<std::uint32_t>(
                  splitmix64(serial ^ (static_cast<std::uint64_t>(emitter.id) << 32)) % cells)
            : 0u;
        emitter.particles.push_back(particle);
    }
}

void System::step(
    float dt,
    std::uint64_t seed,
    std::uint64_t tickIndex,
    float windX,
    float windZ)
{
    for (const auto& burst : pendingBursts_) {
        Emitter* emitter = findMutable(burst.first);
        if (emitter) {
            spawn(*emitter, burst.second, seed, tickIndex);
        }
    }
    pendingBursts_.clear();
    if (!(dt > 0.0f) || !std::isfinite(dt)) {
        return;
    }
    for (Emitter& emitter : emitters_) {
        if ((emitter.desc.flags & kFlagDisabled) == 0 && emitter.desc.rate > 0.0f) {
            emitter.spawnAccumulator +=
                static_cast<double>(emitter.desc.rate) * static_cast<double>(dt);
            if (emitter.spawnAccumulator >= 1.0) {
                const double whole = std::floor(emitter.spawnAccumulator);
                emitter.spawnAccumulator -= whole;
                const std::uint64_t requested =
                    whole > 1.0e9 ? 1000000000ull : static_cast<std::uint64_t>(whole);
                spawn(emitter, requested, seed, tickIndex);
            }
        }
    }
    const glm::vec3 wind(windX, 0.0f, windZ);
    for (Emitter& emitter : emitters_) {
        const glm::vec3 gravity = emitter.desc.gravity;
        const float drag = emitter.desc.drag;
        auto& list = emitter.particles;
        for (Particle& particle : list) {
            particle.velocity += (gravity + (wind - particle.velocity) * drag) * dt;
            particle.position += particle.velocity * dt;
            particle.age += dt;
        }
        std::erase_if(list, [](const Particle& particle) {
            return particle.age >= particle.lifetime;
        });
    }
}

bool System::hasEmitter(std::uint32_t id) const
{
    return findEmitter(id) != nullptr;
}

const Emitter* System::findEmitter(std::uint32_t id) const
{
    for (const Emitter& emitter : emitters_) {
        if (emitter.id == id) {
            return &emitter;
        }
    }
    return nullptr;
}

Emitter* System::findMutable(std::uint32_t id)
{
    for (Emitter& emitter : emitters_) {
        if (emitter.id == id) {
            return &emitter;
        }
    }
    return nullptr;
}

std::uint32_t System::totalReserved() const
{
    std::uint32_t total = 0u;
    for (const Emitter& emitter : emitters_) {
        total += emitter.desc.maxParticles;
    }
    return total;
}

Stats System::stats() const
{
    Stats out;
    out.emitters = static_cast<std::uint32_t>(emitters_.size());
    out.maxParticles = totalReserved();
    out.droppedSpawns = droppedSpawns_;
    for (const Emitter& emitter : emitters_) {
        out.activeParticles += static_cast<std::uint32_t>(emitter.particles.size());
    }
    return out;
}

std::uint64_t System::stateHash() const
{
    std::uint64_t hash = 1469598103934665603ull;
    mixWord(hash, static_cast<std::uint32_t>(emitters_.size()));
    for (const Emitter& emitter : emitters_) {
        mixWord(hash, emitter.id);
        mixWord(hash, static_cast<std::uint32_t>(emitter.particles.size()));
        for (const Particle& particle : emitter.particles) {
            mixFloat(hash, particle.position.x);
            mixFloat(hash, particle.position.y);
            mixFloat(hash, particle.position.z);
            mixFloat(hash, particle.velocity.x);
            mixFloat(hash, particle.velocity.y);
            mixFloat(hash, particle.velocity.z);
            mixFloat(hash, particle.age);
            mixFloat(hash, particle.lifetime);
            mixFloat(hash, particle.rotation);
            mixWord(hash, particle.cell);
        }
    }
    return hash;
}

} // namespace mr::particle
