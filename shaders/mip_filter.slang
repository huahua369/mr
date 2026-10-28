// One 2x box-filter step for an asset image mip chain. The compute stage reads
// four texels of the previous level (hardware decodes sRGB on Load) and writes
// the linear average into a scratch texture; the caller then draws that scratch
// into the real mip level, which is where the sRGB encode happens.
//
// SDL_GPU binding contract (D3D12 spaces):
//   space0 = sampled textures + samplers, space1 = read-write storage,
//   space2 = compute uniform buffers.
#if defined(MR_VULKAN)
// SDL's compute read set binds this slot as one combined sampler, and Sampler2D
// still offers the Load the box filter uses.
[[vk::binding(0, 0)]]
Sampler2D<float4> sourceTexture;
#else
[[vk::binding(0, 0)]]
Texture2D<float4> sourceTexture : register(t0, space0);

// SDL binds sampled textures and samplers through one table, so a sampler must
// exist even though Load bypasses filtering entirely.
[[vk::binding(1, 0)]]
SamplerState pointSampler : register(s0, space0);
#endif

[[vk::binding(0, 1)]]
RWTexture2D<float4> destinationTexture : register(u0, space1);

struct MipFilterParams
{
    uint destinationWidth;
    uint destinationHeight;
    uint sourceWidth;
    uint sourceHeight;
    uint sourceLevel;
    uint normalMap;
    uint linearTarget;
    uint pad0;
};

[[vk::binding(0, 2)]]
ConstantBuffer<MipFilterParams> params : register(b0, space2);

[numthreads(8, 8, 1)]
[shader("compute")]
void CSMain(uint3 threadID : SV_DispatchThreadID)
{
    if (threadID.x >= params.destinationWidth || threadID.y >= params.destinationHeight) {
        return;
    }

    // Same edge clamp as the CPU reference: odd dimensions re-read the last
    // texel instead of sampling outside the level.
    const uint x0 = min(threadID.x * 2, params.sourceWidth - 1);
    const uint x1 = min(threadID.x * 2 + 1, params.sourceWidth - 1);
    const uint y0 = min(threadID.y * 2, params.sourceHeight - 1);
    const uint y1 = min(threadID.y * 2 + 1, params.sourceHeight - 1);

    const int3 level = int3(0, 0, int(params.sourceLevel));
    float4 a = sourceTexture.Load(level + int3(int(x0), int(y0), 0));
    float4 b = sourceTexture.Load(level + int3(int(x1), int(y0), 0));
    float4 c = sourceTexture.Load(level + int3(int(x0), int(y1), 0));
    float4 d = sourceTexture.Load(level + int3(int(x1), int(y1), 0));
    float4 result = (a + b + c + d) * 0.25;

    if (params.normalMap != 0) {
        float3 normal = result.rgb * 2.0 - 1.0;
        float lengthSquared = dot(normal, normal);
        normal = lengthSquared > 1.0e-12 ? normal * rsqrt(lengthSquared) : float3(0.0, 0.0, 1.0);
        result.rgb = normal * 0.5 + 0.5;
    }

    if (params.linearTarget != 0) {
        // The scratch is 8-bit here, and hardware UNORM stores round ties to
        // even while the CPU reference rounds them up. Quantise with the CPU
        // rule first so storing n/255 reproduces byte n exactly.
        result = floor(result * 255.0 + 0.5) / 255.0;
    }

    destinationTexture[threadID.xy] = result;
}
