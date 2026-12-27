// M25 HZB build: 4x4 max reduction of the previous frame's depth into the
// conservative hierarchical depth pyramid. A texel holds the FARTHEST depth
// visible in its footprint, so any object strictly behind every texel covered
// by its projected bounds was occluded in that frame.
//
// SDL_GPU binding contract (D3D12 spaces):
//   space0 = sampled depth + sampler, space1 = rw storage texture,
//   space2 = compute uniform buffer.
#include "mr_shared.slang"

#if defined(MR_VULKAN)
// SDL's compute read set binds this slot as one combined sampler.
[[vk::binding(0, 0)]]
Sampler2D<float> sourceDepth;
#else
[[vk::binding(0, 0)]]
Texture2D<float> sourceDepth : register(t0, space0);
[[vk::binding(1, 0)]]
SamplerState pointSampler : register(s0, space0);
#endif

[[vk::binding(0, 1)]]
RWTexture2D<float> hzbLevel : register(u0, space1);

struct HzbBuildParams
{
    uint sourceWidth;
    uint sourceHeight;
    uint levelWidth;
    uint levelHeight;
};

[[vk::binding(0, 2)]]
ConstantBuffer<HzbBuildParams> buildParams : register(b0, space2);

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    if (dispatchThreadID.x >= buildParams.levelWidth ||
        dispatchThreadID.y >= buildParams.levelHeight)
    {
        return;
    }
    const uint2 origin = dispatchThreadID.xy * 4u;
    const uint2 limit = uint2(buildParams.sourceWidth - 1u,
        buildParams.sourceHeight - 1u);
    float farthest = 0.0;
    for (uint dy = 0u; dy < 4u; ++dy)
    {
        for (uint dx = 0u; dx < 4u; ++dx)
        {
            const uint2 texel = min(origin + uint2(dx, dy), limit);
            farthest = max(farthest, sourceDepth.Load(int3(texel, 0)));
        }
    }
    hzbLevel[dispatchThreadID.xy] = farthest;
}
