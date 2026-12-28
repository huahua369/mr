// M25 HZB conservative occlusion cull for static instance-group batches.
// One thread per candidate batch. It projects the batch's world AABB with the
// current view-projection, checks every covered HZB texel and zeroes only the
// instanceCount of the indirect draw argument when the whole AABB is strictly
// farther than the maximum previously visible depth across that region.
//
// The CPU keeps the full indirect argument for every batch; when the previous
// frame's depth is not yet valid (first frame, resize, scene swap, camera jump)
// `cullParams.counts.y` is 0 and every command stays at full instanceCount.
//
// SDL_GPU binding contract (D3D12 spaces):
//   space0 = sampled HZB + sampler, space1 = readonly boxes,
//   space2 = read-write indirect draw commands, space3 = uniform buffer.
#include "mr_shared.slang"

#if defined(MR_VULKAN)
[[vk::binding(0, 0)]]
Sampler2D<float> hzbTexture;
#else
[[vk::binding(0, 0)]]
Texture2D<float> hzbTexture : register(t0, space0);
[[vk::binding(1, 0)]]
SamplerState pointSampler : register(s0, space0);
#endif

struct HzbBox
{
    float4 boundsMin;
    float4 boundsMax;
};

// 32 B per draw so the command buffer can be addressed by slot * 32 directly
// with SDL_DrawGPUIndexedPrimitivesIndirect, whose payload is the first 20 B.
struct HzbDrawCommand
{
    uint4 header; // indexCount, instanceCount, firstIndex, baseVertex
    uint4 tail;   // firstInstance, reserved
};

struct HzbCullParams
{
    float4x4 viewProjection;
    uint4 screen; // x: width, y: height, z: hzbWidth, w: hzbHeight
    uint4 counts; // x: boxCount, y: depthValid, z: depthBiasBits, w: pad
};

[[vk::binding(1, 0)]]
StructuredBuffer<HzbBox> boxes : register(t1, space0);
// SDL's Metal layout puts the uniform buffer first and the one read-only
// storage buffer right after it, so the read-write buffer lands at buffer(2).
#if defined(MR_METAL)
[[vk::binding(0, 1)]]
RWStructuredBuffer<HzbDrawCommand> commands : register(u2, space1);
#else
[[vk::binding(0, 1)]]
RWStructuredBuffer<HzbDrawCommand> commands : register(u0, space1);
#endif
[[vk::binding(0, 2)]]
ConstantBuffer<HzbCullParams> cullParams : register(b0, space2);

[shader("compute")]
[numthreads(64, 1, 1)]
void CSMain(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    const uint index = dispatchThreadID.x;
    if (index >= cullParams.counts.x)
    {
        return;
    }
    const HzbBox box = boxes[index];
    float minX = 1.0e30;
    float minY = 1.0e30;
    float minZ = 1.0e30;
    float maxX = -1.0e30;
    float maxY = -1.0e30;
    bool behindCamera = false;
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 point = float3(
            (corner & 1u) != 0u ? box.boundsMax.x : box.boundsMin.x,
            (corner & 2u) != 0u ? box.boundsMax.y : box.boundsMin.y,
            (corner & 4u) != 0u ? box.boundsMax.z : box.boundsMin.z);
        const float4 clip = mul(cullParams.viewProjection, float4(point, 1.0));
        if (clip.w <= 1.0e-5)
        {
            behindCamera = true;
            break;
        }
        const float2 ndc = clip.xy / clip.w;
        minX = min(minX, ndc.x);
        maxX = max(maxX, ndc.x);
        minY = min(minY, ndc.y);
        maxY = max(maxY, ndc.y);
        minZ = min(minZ, clip.z / clip.w);
    }
    // A box touching the near plane cannot be conservatively tested against
    // the previous depth, so leave its full draw intact.
    if (behindCamera)
    {
        return;
    }
    if (minX > 1.0 || minY > 1.0 || maxX < -1.0 || maxY < -1.0)
    {
        commands[index].header.y = 0u;
        return;
    }
    if (cullParams.counts.y == 0u)
    {
        return;
    }

    // UV.y is (1 - ndc.y) * 0.5 on both backends (see taa.slang).
    const float2 uvMin = float2(minX * 0.5 + 0.5, 0.5 - maxY * 0.5);
    const float2 uvMax = float2(maxX * 0.5 + 0.5, 0.5 - minY * 0.5);
    const float2 hzbSize = float2(cullParams.screen.z, cullParams.screen.w);
    // One HZB texel of margin absorbs sub-pixel camera motion.
    const int2 low = int2(max(floor(uvMin * hzbSize) - 1.0, float2(0.0, 0.0)));
    const int2 high = int2(min(ceil(uvMax * hzbSize) + 1.0, hzbSize - 1.0));
    float farthest = 0.0;
    for (int y = low.y; y <= high.y; ++y)
    {
        for (int x = low.x; x <= high.x; ++x)
        {
            farthest = max(farthest, hzbTexture.Load(int3(x, y, 0)));
        }
    }
    const float bias = asfloat(cullParams.counts.z);
    if (minZ > farthest + bias)
    {
        commands[index].header.y = 0u;
    }
}
