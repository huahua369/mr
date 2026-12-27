#pragma once

#include "gpu/resources.h"

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <utility>

namespace mr::gpu {

enum class PipelineKind : std::uint8_t
{
    Opaque,
    Blend,
    Oit,
    Transmission,
    Shadow,
    // The M6-03 depth-normal prepass: no blend, its own single-sample depth,
    // so it must not share a cache entry with the shading pipelines that read
    // the same vertex shaders.
    Prepass,
    // M24 opaque motion-vector pass (RGBA16F target, single-sample depth).
    Motion
};

// Everything that changes the compiled graphics pipeline state. Shader
// identity is the SDL shader object, so swapping a variant that reuses the
// same shader objects still hits. Blend state follows from `kind`, and the
// vertex layout is identified by Renderer::VertexVariant.
struct GraphicsPipelineKey
{
    SDL_GPUShader* vertexShader = nullptr;
    SDL_GPUShader* fragmentShader = nullptr;
    std::uint8_t vertexLayout = 0;
    PipelineKind kind = PipelineKind::Opaque;
    bool doubleSided = false;
    std::uint8_t colorTargetCount = 0;
    SDL_GPUTextureFormat colorFormats[2] = {
        SDL_GPU_TEXTUREFORMAT_INVALID, SDL_GPU_TEXTUREFORMAT_INVALID };
    SDL_GPUTextureFormat depthFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCompareOp depthCompare = SDL_GPU_COMPAREOP_INVALID;
    bool depthWrite = false;
    bool depthTest = false;
    SDL_GPUSampleCount sampleCount = SDL_GPU_SAMPLECOUNT_1;

    bool operator==(const GraphicsPipelineKey&) const = default;
};

struct GraphicsPipelineKeyHash
{
    std::size_t operator()(const GraphicsPipelineKey& key) const noexcept
    {
        std::size_t seed = std::hash<SDL_GPUShader*>{}(key.vertexShader);
        const auto combine = [&seed](std::size_t value) {
            seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
        };
        combine(std::hash<SDL_GPUShader*>{}(key.fragmentShader));
        combine(key.vertexLayout);
        combine(static_cast<std::size_t>(key.kind));
        combine(key.doubleSided ? 1u : 0u);
        combine(key.colorTargetCount);
        for (SDL_GPUTextureFormat format : key.colorFormats) {
            combine(static_cast<std::size_t>(format));
        }
        combine(static_cast<std::size_t>(key.depthFormat));
        combine(static_cast<std::size_t>(key.depthCompare));
        combine(key.depthWrite ? 1u : 0u);
        combine(key.depthTest ? 1u : 0u);
        combine(static_cast<std::size_t>(key.sampleCount));
        return seed;
    }
};

// Values are owned by the cache: clear() destroys them through their RAII
// wrapper. Counts are diagnostic only and survive clear().
template <typename Key, typename Value, typename Hash = std::hash<Key>>
class KeyedCache
{
public:
    template <typename Factory>
    Value& acquire(const Key& key, Factory&& factory)
    {
        const auto found = entries_.find(key);
        if (found != entries_.end()) {
            ++hits_;
            return found->second;
        }
        ++misses_;
        return entries_.emplace(key, factory()).first->second;
    }

    void clear() { entries_.clear(); }

    std::size_t hits() const { return hits_; }
    std::size_t misses() const { return misses_; }
    std::size_t size() const { return entries_.size(); }

private:
    std::unordered_map<Key, Value, Hash> entries_;
    std::size_t hits_ = 0;
    std::size_t misses_ = 0;
};

using GraphicsPipelineCache =
    KeyedCache<GraphicsPipelineKey, GraphicsPipeline, GraphicsPipelineKeyHash>;

}
