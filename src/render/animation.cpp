#include "render/animation.h"

#include "asset/animation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mr::animation {

namespace {

bool finite(float value) { return std::isfinite(value); }

float activeWeight(const Layer& layer)
{
    return layer.active ? std::clamp(layer.weight, 0.0f, 1.0f) : 0.0f;
}

} // namespace

bool crossedEventTime(float previous, float next, float eventTime,
    float duration, bool loop)
{
    if (!(duration > 0.0f) || !(eventTime >= 0.0f) || !(eventTime < duration)) {
        return false;
    }
    if (loop) {
        return next < previous
            ? (eventTime > previous || eventTime <= next)
            : (eventTime > previous && eventTime <= next);
    }
    return eventTime > previous && eventTime <= next;
}

void State::clear()
{
    entities_.clear();
    events_.clear();
    overflowWarnings_ = 0;
}

bool State::validLayerParams(const LayerParams& params, std::size_t clipCount,
    std::string& error) const
{
    if (params.layer >= kMaxLayers) {
        error = "layer is at or past MR_ENTITY_CLIP_MAX_LAYERS (4).";
        return false;
    }
    if (params.clip >= clipCount) {
        error = "clip_index is at or past the animation table size.";
        return false;
    }
    if ((params.flags & ~kFlagKnown) != 0u) {
        error = "clip layer flags contain unknown bits.";
        return false;
    }
    if (params.layer == 0u && (params.flags & kFlagAdditive) != 0u) {
        error = "layer 0 cannot be additive.";
        return false;
    }
    if (!finite(params.time) || params.time < 0.0f) {
        error = "clip layer time must be finite and non-negative.";
        return false;
    }
    if (!finite(params.speed) || !finite(params.weight)) {
        error = "clip layer speed and weight must be finite.";
        return false;
    }
    return true;
}

bool State::setLayer(std::uint32_t entity, const LayerParams& params,
    std::size_t clipCount, std::string& error)
{
    if (!validLayerParams(params, clipCount, error)) {
        return false;
    }
    EntityLayers& state = entities_[entity];
    state.fade = Crossfade{};
    Layer& layer = state.layers[params.layer];
    layer.active = true;
    layer.clip = params.clip;
    layer.flags = params.flags;
    layer.time = params.time;
    layer.speed = std::clamp(params.speed, 0.0f, 10.0f);
    layer.weight = std::clamp(params.weight, 0.0f, 1.0f);
    return true;
}

bool State::clearLayer(std::uint32_t entity, std::uint32_t layer,
    std::string& error)
{
    const auto it = entities_.find(entity);
    if (it == entities_.end()) {
        error = "entity has no clip layers.";
        return false;
    }
    EntityLayers& state = it->second;
    if (layer == std::numeric_limits<std::uint32_t>::max()) {
        entities_.erase(it);
        return true;
    }
    if (layer >= kMaxLayers || !state.layers[layer].active) {
        error = "layer is not active on this entity.";
        return false;
    }
    state.layers[layer] = Layer{};
    bool anyActive = false;
    for (const Layer& item : state.layers) {
        anyActive = anyActive || item.active;
    }
    if (!anyActive && !state.fade.active) {
        entities_.erase(it);
    }
    return true;
}

void State::applyCrossfade(EntityLayers& state)
{
    const float t = std::clamp(
        state.fade.elapsed / std::max(state.fade.duration, 1.0e-6f),
        0.0f, 1.0f);
    const float down = 1.0f - t;
    for (std::uint32_t index = 0; index < kMaxLayers; ++index) {
        if (state.fade.sourceActive[index]) {
            state.layers[index] = state.fade.sources[index];
            state.layers[index].weight *= down;
        }
    }
    Layer& target = state.layers[0];
    target.active = true;
    target.clip = state.fade.clip;
    target.flags = state.fade.flags;
    target.speed = state.fade.speed;
    target.weight = t;
    if (t >= 1.0f) {
        const std::array<bool, kMaxLayers> sourceActive = state.fade.sourceActive;
        state.fade = Crossfade{};
        // Drop source-only slots whose weight reached zero; additive layers
        // captured before the fade remain untouched.
        for (std::uint32_t index = 1; index < kMaxLayers; ++index) {
            if (sourceActive[index] && state.layers[index].weight <= 0.0f) {
                state.layers[index] = Layer{};
            }
        }
    }
}

bool State::crossfade(std::uint32_t entity, std::uint32_t clip,
    std::uint32_t flags, float startTime, float speed, float duration,
    std::size_t clipCount, std::string& error)
{
    if (clip >= clipCount) {
        error = "clip_index is at or past the animation table size.";
        return false;
    }
    if ((flags & ~kFlagKnown) != 0u || (flags & kFlagAdditive) != 0u) {
        error = "crossfade target flags are invalid.";
        return false;
    }
    if (!finite(duration) || duration < 0.0f || !finite(startTime) ||
        startTime < 0.0f || !finite(speed)) {
        error = "crossfade parameters must be finite and non-negative.";
        return false;
    }
    EntityLayers& state = entities_[entity];
    const float clampedSpeed = std::clamp(speed, 0.0f, 10.0f);
    const float clamped = std::clamp(duration, 0.0f, 60.0f);
    if (clamped <= 0.0f) {
        state.fade = Crossfade{};
        // Immediate switch: equivalent to one layer 0 set at playback time.
        for (std::uint32_t index = 1; index < kMaxLayers; ++index) {
            state.layers[index] = Layer{};
        }
        Layer& layer = state.layers[0];
        layer.active = true;
        layer.clip = clip;
        layer.flags = flags;
        layer.time = startTime;
        layer.speed = clampedSpeed;
        layer.weight = 1.0f;
        return true;
    }

    // Re-fading mid-blend captures the *current* blended pose as source: the
    // target's own weight is folded into the source snapshot so restarting the
    // fade never jumps.
    Crossfade fade{};
    fade.active = true;
    fade.clip = clip;
    fade.flags = flags;
    fade.duration = clamped;
    fade.elapsed = 0.0f;
    fade.startTime = startTime;
    fade.speed = clampedSpeed;
    for (std::uint32_t index = 0; index < kMaxLayers; ++index) {
        if (state.layers[index].active && !state.layers[index].additive()) {
            fade.sources[index] = state.layers[index];
            fade.sourceActive[index] = true;
        }
    }
    state.fade = fade;
    applyCrossfade(state);
    return true;
}

bool State::addEvent(const EventDesc& desc, float clipDuration,
    std::string& error)
{
    if (!finite(desc.time) || desc.time < 0.0f || desc.time >= clipDuration) {
        error = "event time_seconds must lie in [0, clip_duration).";
        return false;
    }
    if (events_.size() >= kMaxEventsTotal) {
        error = "the session clip event table is full (1024 entries).";
        return false;
    }
    const auto it = std::find_if(events_.begin(), events_.end(),
        [&desc](const StoredEvent& existing) {
            return existing.desc.clip == desc.clip &&
                existing.desc.event_id == desc.event_id &&
                std::fabs(existing.desc.time - desc.time) < 1.0e-6f;
        });
    if (it != events_.end()) {
        error = "an identical event is already registered on this clip.";
        return false;
    }
    const std::size_t perClip = std::count_if(events_.begin(), events_.end(),
        [&desc](const StoredEvent& existing) {
            return existing.desc.clip == desc.clip;
        });
    if (perClip >= kMaxEventsPerClip) {
        error = "clip has reached MR_CLIP_EVENT_MAX_PER_CLIP (64 events).";
        return false;
    }
    events_.push_back(StoredEvent{ desc });
    return true;
}

std::vector<EventDesc> State::eventsForClip(std::uint32_t clip) const
{
    std::vector<EventDesc> out;
    for (const StoredEvent& item : events_) {
        if (item.desc.clip == clip) {
            out.push_back(item.desc);
        }
    }
    std::sort(out.begin(), out.end(),
        [](const EventDesc& lhs, const EventDesc& rhs) {
            if (lhs.time != rhs.time) {
                return lhs.time < rhs.time;
            }
            return lhs.event_id < rhs.event_id;
        });
    return out;
}

void State::enqueue(EntityLayers& state, const EventTrigger& trigger)
{
    if (state.events.size() >= kEventQueueCapacity) {
        if (!state.warnedOverflow) {
            state.warnedOverflow = true;
            ++overflowWarnings_;
        }
        return;
    }
    state.events.push_back(trigger);
}

bool State::pollEvents(std::uint32_t entity, EventTrigger* out,
    std::uint32_t capacity, std::uint32_t& outCount)
{
    outCount = 0;
    const auto it = entities_.find(entity);
    if (it == entities_.end()) {
        return true;
    }
    const std::size_t count = std::min<std::size_t>(
        capacity, it->second.events.size());
    for (std::size_t index = 0; index < count; ++index) {
        out[index] = it->second.events[index];
    }
    it->second.events.erase(it->second.events.begin(),
        it->second.events.begin() + static_cast<std::ptrdiff_t>(count));
    it->second.warnedOverflow = false;
    outCount = static_cast<std::uint32_t>(count);
    return true;
}

void State::pushLegacyEvent(std::uint32_t entity, const EventTrigger& trigger)
{
    enqueue(entities_[entity], trigger);
}

bool State::hasLayers(std::uint32_t entity) const
{
    return entities_.find(entity) != entities_.end();
}

const EntityLayers* State::findEntity(std::uint32_t entity) const
{
    const auto it = entities_.find(entity);
    return it == entities_.end() ? nullptr : &it->second;
}

void State::advance(float dt, const std::vector<float>& clipDurations)
{
    if (!(dt > 0.0f) || !finite(dt)) {
        return;
    }
    const auto timeAt = [&clipDurations](std::size_t clip) -> float {
        return clip < clipDurations.size() ? clipDurations[clip] : 0.0f;
    };

    for (auto& entry : entities_) {
        EntityLayers& state = entry.second;
        std::array<bool, kMaxLayers> preAdvanced{};
        std::array<float, kMaxLayers> preAdvancedTime{};
        if (state.fade.active) {
            state.fade.elapsed += dt;
            preAdvanced = state.fade.sourceActive;
            for (std::uint32_t index = 0; index < kMaxLayers; ++index) {
                if (preAdvanced[index]) {
                    preAdvancedTime[index] = state.fade.sources[index].time;
                    state.fade.sources[index].time = asset::advanceAnimationTime(
                        state.fade.sources[index].time,
                        timeAt(state.fade.sources[index].clip),
                        dt,
                        state.fade.sources[index].speed,
                        state.fade.sources[index].loop());
                }
            }
            applyCrossfade(state);
            if (state.fade.active) {
                state.layers[0].time = asset::wrapAnimationTime(
                    state.fade.startTime + state.fade.elapsed * state.fade.speed,
                    timeAt(state.fade.clip),
                    state.fade.loop());
            }
        }

        // Collect forward-crossing events in (layer, event time) order.
        struct Pending
        {
            EventTrigger trigger;
            float time;
        };
        std::vector<Pending> pending;
        for (std::uint32_t index = 0; index < kMaxLayers; ++index) {
            Layer& layer = state.layers[index];
            if (!layer.active || layer.paused() || layer.speed <= 0.0f ||
                activeWeight(layer) <= 0.0f) {
                continue;
            }
            const float duration = timeAt(layer.clip);
            if (!(duration > 0.0f)) {
                continue;
            }
            const float previous = preAdvanced[index]
                ? preAdvancedTime[index]
                : layer.time;
            const float next = preAdvanced[index]
                ? layer.time
                : asset::advanceAnimationTime(
                    previous, duration, dt, layer.speed, layer.loop());
            layer.time = next;
            for (const StoredEvent& item : events_) {
                if (item.desc.clip != layer.clip) {
                    continue;
                }
                if (crossedEventTime(previous, next, item.desc.time, duration,
                        layer.loop())) {
                    pending.push_back(Pending{
                        EventTrigger{ item.desc.clip, item.desc.event_id,
                            index, item.desc.time },
                        item.desc.time });
                }
            }
        }
        std::stable_sort(pending.begin(), pending.end(),
            [](const Pending& lhs, const Pending& rhs) {
                if (lhs.trigger.layer != rhs.trigger.layer) {
                    return lhs.trigger.layer < rhs.trigger.layer;
                }
                return lhs.time < rhs.time;
            });
        for (const Pending& item : pending) {
            enqueue(state, item.trigger);
        }
    }
}

void State::collectLayers(std::uint32_t entity, std::vector<Layer>& out) const
{
    out.clear();
    const auto it = entities_.find(entity);
    if (it == entities_.end()) {
        return;
    }
    const EntityLayers& state = it->second;
    if (state.fade.active) {
        // Source layers first, then the fading-in target, then additive layers.
        // The source weights scale down with (1 - t) so the blended pose stays
        // continuous from the pre-fade state to the target clip.
        const float t = std::clamp(
            state.fade.elapsed / std::max(state.fade.duration, 1.0e-6f),
            0.0f, 1.0f);
        const float down = 1.0f - t;
        for (std::uint32_t index = 0; index < kMaxLayers; ++index) {
            if (state.fade.sourceActive[index]) {
                Layer source = state.fade.sources[index];
                source.weight *= down;
                if (source.weight > 0.0f) {
                    out.push_back(source);
                }
            }
        }
        Layer target{};
        target.active = true;
        target.clip = state.fade.clip;
        target.flags = state.fade.flags;
        target.weight = t;
        if (target.weight > 0.0f) {
            out.push_back(target);
        }
        for (std::uint32_t index = 1; index < kMaxLayers; ++index) {
            if (state.layers[index].active && state.layers[index].additive()) {
                out.push_back(state.layers[index]);
            }
        }
        return;
    }
    for (std::uint32_t index = 0; index < kMaxLayers; ++index) {
        if (state.layers[index].active && !state.layers[index].additive()) {
            out.push_back(state.layers[index]);
        }
    }
    for (std::uint32_t index = 1; index < kMaxLayers; ++index) {
        if (state.layers[index].active && state.layers[index].additive()) {
            out.push_back(state.layers[index]);
        }
    }
}

} // namespace mr::animation
