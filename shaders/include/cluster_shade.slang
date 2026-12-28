#pragma once

// Forward+ fragment-side view of the four cluster buffers built by
// shaders/cluster_build.slang (M6-01 P2). The bindings only exist inside the
// MR_FORWARD_PLUS variants, so every non-FP product keeps the pre-M6-01
// preprocessed text and bytecode unchanged.
//
// SDL_GPU places pixel-stage storage buffers after the sixteen sampler slots on
// D3D12 (t16..t19, space2, P0 probe) and as set2 bindings 16..19 on Vulkan.
// They consume no sampler, which is what lets the transmission pass keep its
// sixteen combined slots and the fragment uniforms stay at b0..b3.
struct ClusterLightGPU
{
    // The first four fields mirror SceneLightPS exactly.
    float4 positionRange;
    float4 directionType;
    float4 colorIntensity;
    float4 cone;
    // xyz: view-space center, w: range (always > 0 in the clustered pool).
    float4 viewCenterRange;
};

struct ClusterParams
{
    uint lightCount;
    uint tilesX;
    uint tilesY;
    uint tileSize;
};

#if defined(MR_METAL)
[[vk::binding(16, 2)]]
StructuredBuffer<ClusterLightGPU> clusterLights : MR_METAL_PS_REG0;
[[vk::binding(17, 2)]]
StructuredBuffer<uint> clusterCounts : MR_METAL_PS_REG1;
[[vk::binding(18, 2)]]
StructuredBuffer<uint> clusterIndices : MR_METAL_PS_REG2;
[[vk::binding(19, 2)]]
StructuredBuffer<ClusterParams> clusterParams : MR_METAL_PS_REG3;
#elif defined(MR_VULKAN)
[[vk::binding(16, 2)]]
StructuredBuffer<ClusterLightGPU> clusterLights;
[[vk::binding(17, 2)]]
StructuredBuffer<uint> clusterCounts;
[[vk::binding(18, 2)]]
StructuredBuffer<uint> clusterIndices;
[[vk::binding(19, 2)]]
StructuredBuffer<ClusterParams> clusterParams;
#else
[[vk::binding(16, 2)]]
StructuredBuffer<ClusterLightGPU> clusterLights : register(t16, space2);
[[vk::binding(17, 2)]]
StructuredBuffer<uint> clusterCounts : register(t17, space2);
[[vk::binding(18, 2)]]
StructuredBuffer<uint> clusterIndices : register(t18, space2);
[[vk::binding(19, 2)]]
StructuredBuffer<ClusterParams> clusterParams : register(t19, space2);
#endif

static const uint kClusterMaxIndicesPerTile = 64u;
static const uint kClusterOverflowBit = 0x80000000u;
static const uint kClusterCountMask = 0x7fffffffu;

// Row-major tile holding this fragment; callers first check that the grid is
// non-empty so a frame recorded before the first build cannot underflow.
uint clusterTileIndex(float2 position, ClusterParams params)
{
    const uint tileSize = max(params.tileSize, 1u);
    const uint2 pixel = uint2(uint(max(position.x, 0.0)), uint(max(position.y, 0.0)));
    const uint x = min(pixel.x / tileSize, params.tilesX - 1u);
    const uint y = min(pixel.y / tileSize, params.tilesY - 1u);
    return y * params.tilesX + x;
}
