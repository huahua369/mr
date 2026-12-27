#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace mr::animation {

// M24 frozen limits (docs/m21-m27-freeze.md §5.1).
constexpr std::uint32_t kMaxLayers = 4u;
constexpr std::uint32_t kMaxEventsPerClip = 64u;
constexpr std::uint32_t kMaxEventsTotal = 1024u;
constexpr std::uint32_t kEventQueueCapacity = 64u;

constexpr std::uint32_t kFlagLoop = 1u << 0;
constexpr std::uint32_t kFlagPaused = 1u << 1;
constexpr std::uint32_t kFlagAdditive = 1u << 2;
constexpr std::uint32_t kFlagKnown =
    kFlagLoop | kFlagPaused | kFlagAdditive;

struct LayerParams
{
    std::uint32_t layer = 0;
    std::uint32_t clip = 0;
    std::uint32_t flags = kFlagLoop;
    float time = 0.0f;
    float speed = 1.0f;
    float weight = 1.0f;
};

struct EventDesc
{
    std::uint32_t clip = 0;
    std::uint32_t event_id = 0;
    float time = 0.0f;
};

struct EventTrigger
{
    std::uint32_t clip = 0;
    std::uint32_t event_id = 0;
    std::uint32_t layer = 0;
    float clip_time = 0.0f;
};

struct Layer
{
    bool active = false;
    std::uint32_t clip = 0;
    std::uint32_t flags = kFlagLoop;
    float time = 0.0f;
    float speed = 1.0f;
    float weight = 1.0f;

    bool loop() const { return (flags & kFlagLoop) != 0u; }
    bool paused() const { return (flags & kFlagPaused) != 0u; }
    bool additive() const { return (flags & kFlagAdditive) != 0u; }
};

struct Crossfade
{
    bool active = false;
    std::uint32_t clip = 0;
    std::uint32_t flags = kFlagLoop;
    float duration = 0.0f;
    float elapsed = 0.0f;
    float startTime = 0.0f;
    float speed = 1.0f;
    // Snapshot of the non-additive source layers captured when the fade began.
    std::array<Layer, kMaxLayers> sources{};
    std::array<bool, kMaxLayers> sourceActive{};

    bool loop() const { return (flags & kFlagLoop) != 0u; }
};

struct EntityLayers
{
    std::array<Layer, kMaxLayers> layers{};
    Crossfade fade{};
    std::deque<EventTrigger> events;
    bool warnedOverflow = false;
};

// True when a forward time step from previous to next crossed eventTime once.
bool crossedEventTime(float previous, float next, float eventTime,
    float duration, bool loop);

// Pure CPU animation-layer state and clip event scheduler. No GPU resources,
// no engine lifetime assumptions: the renderer calls advance() once per fixed
// tick and the C ABI translates its result into MrClipEventTrigger records.
class State
{
public:
    void clear();

    bool validLayerParams(const LayerParams& params, std::size_t clipCount,
        std::string& error) const;
    bool setLayer(std::uint32_t entity, const LayerParams& params,
        std::size_t clipCount, std::string& error);
    bool clearLayer(std::uint32_t entity, std::uint32_t layer,
        std::string& error);
    bool clearLayer(std::uint32_t entity, std::uint32_t layer)
    {
        std::string ignored;
        return clearLayer(entity, layer, ignored);
    }
    // duration <= 0 is an immediate switch (single layer 0, no fade);
    // otherwise the current blended layer weights are captured as the source
    // and fade down linearly while the target layer 0 rises to 1.
    bool crossfade(std::uint32_t entity, std::uint32_t clip,
        std::uint32_t flags, float startTime, float speed, float duration,
        std::size_t clipCount, std::string& error);

    bool addEvent(const EventDesc& desc, float clipDuration,
        std::string& error);
    std::vector<EventDesc> eventsForClip(std::uint32_t clip) const;

    // Poll FIFO triggers. capacity == 0 is legal and consumes nothing.
    bool pollEvents(std::uint32_t entity, EventTrigger* out,
        std::uint32_t capacity, std::uint32_t& outCount);
    // Legacy single-clip bindings report their triggers with layer = 0.
    void pushLegacyEvent(std::uint32_t entity, const EventTrigger& trigger);

    bool hasLayers(std::uint32_t entity) const;
    const EntityLayers* findEntity(std::uint32_t entity) const;
    const std::unordered_map<std::uint32_t, EntityLayers>& entities() const
    {
        return entities_;
    }
    std::size_t entityCount() const { return entities_.size(); }
    std::size_t eventCount() const { return events_.size(); }
    std::uint32_t overflowWarnings() const { return overflowWarnings_; }

    // Advances every entity's active layers and emits forward-crossing
    // events in (layer ascending, event time ascending) order. clipDurations
    // is indexed by clip and must cover every active layer's clip.
    void advance(float dt, const std::vector<float>& clipDurations);

    // Returns the active layer list for mixer evaluation. Base layers are
    // emitted before additive layers so additive terms fold onto the base.
    void collectLayers(std::uint32_t entity, std::vector<Layer>& out) const;

private:
    struct StoredEvent
    {
        EventDesc desc;
    };

    void applyCrossfade(EntityLayers& state);
    void enqueue(EntityLayers& state, const EventTrigger& trigger);

    std::unordered_map<std::uint32_t, EntityLayers> entities_;
    std::vector<StoredEvent> events_;
    std::uint32_t overflowWarnings_ = 0;
};

} // namespace mr::animation
