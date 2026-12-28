// Forward+ 2D cluster build (M6-01 P1). One thread owns one 16x16 pixel tile
// and walks the light list in ascending order, so the stored index lists are
// deterministic and need no atomics. The probe in render/cluster.cpp reads
// counts/indices back and compares them with the CPU reference.
//
// SDL_GPU binding contract (D3D12 registers), per SDL_CreateGPUComputePipeline:
//   (t[n], space0) read-only storage buffers, (u[n], space1) read-write storage
//   buffers, (b[n], space2) uniform buffers. The fragment side of P2 will bind
//   the same four buffers at t16..t19, space2.
struct ClusterLightGPU
{
    // The first four fields mirror SceneLightPS in mr_shared.slang.
    float4 positionRange;
    float4 directionType;
    float4 colorIntensity;
    float4 cone;
    // xyz: view-space center, w: range (> 0 in the clustered pool).
    float4 viewCenterRange;
};

struct ClusterParams
{
    uint lightCount;
    uint tilesX;
    uint tilesY;
    uint tileSize;
};

struct ClusterView
{
    float4x4 projection;
    // x: width, y: height, z: near plane, w: reserved.
    float4 viewport;
};

// On Metal the uniform buffer comes first in SDL's [[buffer]] order, so the
// two read-only storage buffers shift up by one and the read-write ones start
// after them at buffer(3)/buffer(4).
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<ClusterLightGPU> lights : register(t1, space0);

[[vk::binding(1, 0)]]
StructuredBuffer<ClusterParams> params : register(t2, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<ClusterLightGPU> lights : register(t0, space0);

[[vk::binding(1, 0)]]
StructuredBuffer<ClusterParams> params : register(t1, space0);
#endif

// Slang lowers RWBuffer to an OpTypeImage with Dim=Buffer on Vulkan while SDL
// binds the slot as a storage buffer, so the Vulkan form is RWStructuredBuffer
// (same split as cull.slang). Metal binds the slot as a storage buffer too.
#if defined(MR_VULKAN)
[[vk::binding(0, 1)]]
RWStructuredBuffer<uint> counts;
[[vk::binding(1, 1)]]
RWStructuredBuffer<uint> indices;
#elif defined(MR_METAL)
[[vk::binding(0, 1)]]
RWStructuredBuffer<uint> counts : register(u3, space1);
[[vk::binding(1, 1)]]
RWStructuredBuffer<uint> indices : register(u4, space1);
#else
[[vk::binding(0, 1)]]
RWBuffer<uint> counts : register(u0, space1);
[[vk::binding(1, 1)]]
RWBuffer<uint> indices : register(u1, space1);
#endif

[[vk::binding(0, 2)]]
ConstantBuffer<ClusterView> view : register(b0, space2);

static const uint kMaxIndicesPerTile = 64u;
static const uint kOverflowBit = 0x80000000u;

bool angularExtent(
    float tangent,
    float tanTheta,
    float projection,
    out float minimum,
    out float maximum)
{
    // tan(angle +/- theta) from tan(angle) and tan(theta). A denominator at or
    // below zero means the cone crosses that axis' 90-degree plane, and the
    // caller conservatively covers the whole screen.
    minimum = 0.0;
    maximum = 0.0;
    const float lowerDenominator = 1.0 + tangent * tanTheta;
    const float upperDenominator = 1.0 - tangent * tanTheta;
    if (!(lowerDenominator > 1.0e-9) || !(upperDenominator > 1.0e-9))
    {
        return false;
    }
    const float low = projection * (tangent - tanTheta) / lowerDenominator;
    const float high = projection * (tangent + tanTheta) / upperDenominator;
    // Written as !(abs <= bound) so a NaN also takes the conservative path.
    if (!(abs(low) <= 1.0e30) || !(abs(high) <= 1.0e30))
    {
        return false;
    }
    minimum = min(low, high);
    maximum = max(low, high);
    return true;
}

// 0 = projected, 1 = full screen, 2 = entirely behind the camera.
uint projectLight(ClusterLightGPU light, out float4 bounds)
{
    bounds = float4(0.0, 0.0, 0.0, 0.0);
    const float width = view.viewport.x;
    const float height = view.viewport.y;
    const float nearPlane = view.viewport.z;
    const float3 center = light.viewCenterRange.xyz;
    const float radius = max(light.viewCenterRange.w, 0.0);

    const float distanceSquared = dot(center, center);
    const float distance = sqrt(distanceSquared);
    if (distance <= radius)
    {
        return 1;
    }
    // z grows towards the camera; center.z + radius >= 0 is entirely behind it.
    if (center.z + radius >= 0.0)
    {
        return 2;
    }
    if (center.z + radius >= -nearPlane)
    {
        return 1;
    }

    const float tangentRadius = radius /
        sqrt(max(distanceSquared - radius * radius, 1.0e-12));
    const float inverseDepth = 1.0 / -center.z;
    const float tangentX = center.x * inverseDepth;
    const float tangentY = center.y * inverseDepth;

    float ndcMinX;
    float ndcMaxX;
    float ndcMinY;
    float ndcMaxY;
    if (!angularExtent(tangentX, tangentRadius, view.projection[0][0], ndcMinX, ndcMaxX) ||
        !angularExtent(tangentY, tangentRadius, view.projection[1][1], ndcMinY, ndcMaxY))
    {
        return 1;
    }

    // One pixel of slack absorbs the float/double difference between this
    // stage and the CPU probe; the probe's upper bound adds a whole tile.
    const float inflation = 1.0;
    bounds = float4(
        (ndcMinX * 0.5 + 0.5) * width - inflation,
        (0.5 - ndcMaxY * 0.5) * height - inflation,
        (ndcMaxX * 0.5 + 0.5) * width + inflation,
        (0.5 - ndcMinY * 0.5) * height + inflation);
    return 0;
}

[numthreads(8, 8, 1)]
[shader("compute")]
void CSMain(uint3 threadID : SV_DispatchThreadID)
{
    if (threadID.x >= params[0].tilesX || threadID.y >= params[0].tilesY)
    {
        return;
    }

    const uint tile = threadID.y * params[0].tilesX + threadID.x;
    const uint firstIndex = tile * kMaxIndicesPerTile;
    const float width = view.viewport.x;
    const float height = view.viewport.y;
    const float tileMinX = float(threadID.x * params[0].tileSize);
    const float tileMinY = float(threadID.y * params[0].tileSize);
    const float tileMaxX = min(tileMinX + float(params[0].tileSize), width);
    const float tileMaxY = min(tileMinY + float(params[0].tileSize), height);

    uint count = 0u;
    for (uint index = 0u; index < params[0].lightCount; ++index)
    {
        float4 bounds;
        const uint state = projectLight(lights[index], bounds);
        bool hit = state == 1u;
        if (state == 0u)
        {
            hit = bounds.x < tileMaxX && bounds.z > tileMinX &&
                bounds.y < tileMaxY && bounds.w > tileMinY;
        }
        if (hit)
        {
            if (count < kMaxIndicesPerTile)
            {
                indices[firstIndex + count] = index;
            }
            ++count;
        }
    }

    // Bit 31 tells the fragment stage to walk the whole clustered pool instead
    // of the truncated list; correctness is preserved, only speed is lost.
    counts[tile] = count > kMaxIndicesPerTile
        ? (kOverflowBit | kMaxIndicesPerTile)
        : count;
}
