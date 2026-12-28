// GPU mirror of the CPU cull and LOD judgement for one explicit view. Used only
// by --cull-probe: one thread per primitive, and the words plus the counters it
// produces are compared with the CPU evaluator in render/cull.h, so the probe
// reviews the judgement itself and never drives drawing.
//
// SDL_GPU binding contract (D3D12 registers), per SDL_CreateGPUComputePipeline:
//   (t[n], space0) = sampled textures, read-only storage textures, read-only
//                    storage buffers; (u[n], space1) = read-write storage
//                    textures then read-write storage buffers; (b[n], space2) =
//                    uniform buffers. There are no sampled resources here, so the
//                    two read-only buffers take t0 and t1 in space0.
struct CullPrimitive
{
    float4 boundsMin;
    float4 boundsMax;
    // 0 when the primitive belongs to no chain, otherwise chain index + 1.
    uint chain;
    uint level;
    // bit0 = alpha blended, which the CPU path keeps out of the shadow pass.
    uint flags;
    uint indexCount;
};

struct CullChain
{
    // Uploaded from the CPU selector's own level-0 union, so both sides measure
    // the same sphere.
    float4 centerRadius;
    // Descending lower bounds, one per level.
    float4 coverage;
    uint levelCount;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct CullUniform
{
    // 0-5 are the camera frustum, 6-11 the light frustum that shadow casters
    // are tested against.
    float4 planes[12];
    float4 cameraPosition;
    float tanHalfAngle;
    uint maxLevel;
    uint lodEnabled;
    uint primitiveCount;
    uint shadowEnabled;
};

// SDL's Metal layout puts the one uniform buffer at buffer(0), so the two
// read-only storage buffers shift up by one there (same registers as t1/t2).
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<CullPrimitive> primitives : register(t1, space0);

[[vk::binding(1, 0)]]
StructuredBuffer<CullChain> chains : register(t2, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<CullPrimitive> primitives : register(t0, space0);

[[vk::binding(1, 0)]]
StructuredBuffer<CullChain> chains : register(t1, space0);
#endif

// Words 0-7 are the counters, one per primitive result follows at 8 + index.
// On Vulkan the results slot is a storage buffer: Slang lowers RWBuffer to an
// OpTypeImage with Dim=Buffer plus Capability ImageBuffer, while SDL binds the
// slot as a storage buffer, so the descriptor types disagree
// (VUID-VkComputePipelineCreateInfo-layout-07990). The RWBuffer form is kept for
// DXIL, whose bytes the pixel gates froze and whose UAV views SDL creates raw.
// Metal also binds the slot as a storage buffer, after the uniform and the two
// read-only buffers.
#if defined(MR_VULKAN)
[[vk::binding(0, 1)]]
RWStructuredBuffer<uint> results;
#elif defined(MR_METAL)
[[vk::binding(0, 1)]]
RWStructuredBuffer<uint> results : register(u3, space1);
#else
[[vk::binding(0, 1)]]
RWBuffer<uint> results : register(u0, space1);
#endif

[[vk::binding(0, 2)]]
ConstantBuffer<CullUniform> params : register(b0, space2);

static const uint kHeaderWords = 8;
static const uint kFlagBlend = 1u;
static const uint kReasonDrawn = 0u;
static const uint kReasonFrustum = 1u;
static const uint kReasonLodLevel = 2u;
static const uint kReasonLodFloor = 3u;
// 0 = untagged, 1-4 = chosen level + 1, 7 = the whole chain was dropped.
static const uint kLevelDropped = 7u;

bool insideFrustum(uint first, float3 boundsMin, float3 boundsMax)
{
    for (uint offset = 0u; offset < 6u; ++offset) {
        const float4 plane = params.planes[first + offset];
        // The same positive-vertex pick as Frustum::intersects on the CPU, so a
        // boundary case is decided the same way on both sides.
        const float3 positive = float3(
            plane.x >= 0.0 ? boundsMax.x : boundsMin.x,
            plane.y >= 0.0 ? boundsMax.y : boundsMin.y,
            plane.z >= 0.0 ? boundsMax.z : boundsMin.z);
        if (dot(plane.xyz, positive) + plane.w < 0.0) {
            return false;
        }
    }
    return true;
}

// Written like lod::screenCoverage: sqrt, never rsqrt or length(), because an
// approximate reciprocal root flips decisions right where a chain changes level.
float screenCoverage(float3 center, float radius)
{
    const float3 offset = center - params.cameraPosition.xyz;
    const float distance = sqrt(dot(offset, offset));
    const float extent = distance * params.tanHalfAngle;
    if (!(extent > 0.0)) {
        return 3.402823466385288598e38;
    }
    return radius / extent;
}

int selectLevel(float coverage, float4 thresholds, uint levelCount)
{
    const uint limit = min(levelCount, params.maxLevel + 1u);
    for (uint level = 0u; level < limit; ++level) {
        if (coverage >= thresholds[level]) {
            return int(level);
        }
    }
    return -1;
}

[numthreads(64, 1, 1)]
[shader("compute")]
void CSMain(uint3 threadID : SV_DispatchThreadID)
{
    const uint index = threadID.x;
    if (index >= params.primitiveCount) {
        return;
    }

    const CullPrimitive primitive = primitives[index];
    const float3 boundsMin = primitive.boundsMin.xyz;
    const float3 boundsMax = primitive.boundsMax.xyz;
    const uint triangles = primitive.indexCount / 3u;

    bool tagged = false;
    int chosen = 0;
    if (primitive.chain > 0u) {
        tagged = true;
        if (params.lodEnabled != 0u) {
            const CullChain chain = chains[primitive.chain - 1u];
            chosen = selectLevel(
                screenCoverage(chain.centerRadius.xyz, chain.centerRadius.w),
                chain.coverage,
                chain.levelCount);
        }
        // lodEnabled == 0 is --no-lod: the chain stays pinned to its first level
        // instead of skipping the level test, so the flag draws exactly what an
        // asset carrying only its LOD0 nodes draws.
    }
    const bool lodSkipped = tagged && int(primitive.level) != chosen;

    // The CPU path decides shadow casters before it tests the camera frustum,
    // and it counts a LOD drop only for what the frustum accepted; the order
    // below is that same sequence, not an equivalent one.
    const bool shadow = params.shadowEnabled != 0u &&
        (primitive.flags & kFlagBlend) == 0u &&
        !lodSkipped &&
        insideFrustum(6u, boundsMin, boundsMax);
    if (shadow) {
        InterlockedAdd(results[3], 1u);
    }

    uint reason = kReasonDrawn;
    bool visible = false;
    if (!insideFrustum(0u, boundsMin, boundsMax)) {
        reason = kReasonFrustum;
        InterlockedAdd(results[1], 1u);
    } else {
        if (!tagged || primitive.level == 0u) {
            InterlockedAdd(results[5], triangles);
        }
        if (lodSkipped) {
            reason = chosen < 0 ? kReasonLodFloor : kReasonLodLevel;
            InterlockedAdd(results[2], 1u);
        } else {
            visible = true;
            InterlockedAdd(results[0], 1u);
            InterlockedAdd(results[4], triangles);
        }
    }

    const uint levelField = !tagged ? 0u : (chosen < 0 ? kLevelDropped : uint(chosen + 1));
    results[kHeaderWords + index] =
        (visible ? 1u : 0u) |
        (shadow ? 2u : 0u) |
        (levelField << 2u) |
        (reason << 5u);
}
