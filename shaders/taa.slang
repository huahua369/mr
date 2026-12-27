#include "mr_shared.slang"

// M16-01 temporal anti-aliasing resolve, upgraded in M24 to consume the
// opaque motion-vector target. The motion pass writes (previousUv - currentUv)
// for rigid, skinned and morphed opaque geometry with camera jitter excluded;
// the resolve subtracts its own jitter delta, rejects history at depth
// discontinuities, applies a 3x3 neighbourhood colour clamp and optional
// sharpening. Transparent, particle and sky pixels have zero motion, so they
// fall back to the camera reprojection of the depth buffer.

[[vk::binding(0, 3)]]
ConstantBuffer<TaaPSUniforms> taaUniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> currentColor;
[[vk::binding(1, 2)]]
Sampler2D<float> currentDepth;
[[vk::binding(2, 2)]]
Sampler2D<float4> historyColor;
[[vk::binding(3, 2)]]
Sampler2D<float4> motionVector;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> currentColor : register(t0, space2);
[[vk::binding(1, 2)]]
Texture2D<float> currentDepth : register(t1, space2);
[[vk::binding(2, 2)]]
Texture2D<float4> historyColor : register(t2, space2);
[[vk::binding(3, 2)]]
Texture2D<float4> motionVector : register(t3, space2);

[[vk::binding(4, 2)]]
SamplerState colorSampler : register(s0, space2);
[[vk::binding(5, 2)]]
SamplerState depthSampler : register(s1, space2);
[[vk::binding(6, 2)]]
SamplerState historySampler : register(s2, space2);
[[vk::binding(7, 2)]]
SamplerState motionSampler : register(s3, space2);
#endif

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOutput VSMain(uint vertexID : SV_VertexID)
{
    VSOutput output;
    float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    float2 position = uv * 2.0 - 1.0;

    // SDL_GPU NDC is +Y up; texture v=0 is the top row.
    position.y = -position.y;
    output.position = float4(position, 0.0, 1.0);
    output.uv = uv;
    return output;
}

float3 clampHistory(float3 history, float2 uv, float2 texel)
{
    float3 rgb = MR_SAMPLE(currentColor, colorSampler, uv).rgb;
    float3 lo = rgb;
    float3 hi = rgb;
    float3 mean = rgb;

    float3 tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(-1.0, -1.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(0.0, -1.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(1.0, -1.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(-1.0, 0.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(1.0, 0.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(-1.0, 1.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(0.0, 1.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(1.0, 1.0) * texel).rgb;
    lo = min(lo, tap); hi = max(hi, tap); mean += tap;

    return clamp(history, lo, hi);
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    const float2 uv = input.uv;
    const float2 texel = taaUniforms.params.xy;
    float3 current = MR_SAMPLE(currentColor, colorSampler, uv).rgb;

    if (taaUniforms.params.w < 0.5)
    {
        return float4(current, 1.0);
    }

    const float depth = MR_SAMPLE(currentDepth, depthSampler, uv).x;
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world = mul(taaUniforms.inverseViewProjection, float4(ndc, depth, 1.0));
    if (abs(world.w) < 1e-6)
    {
        return float4(current, 1.0);
    }
    world /= world.w;

    float4 previousClip = mul(taaUniforms.previousViewProjection, float4(world.xyz, 1.0));
    if (abs(previousClip.w) < 1e-6)
    {
        return float4(current, 1.0);
    }
    float2 previousUv = float2(previousClip.xy / previousClip.w);
    previousUv = float2(previousUv.x * 0.5 + 0.5, 0.5 - previousUv.y * 0.5);

    // M24: opaque pixels carry their exact UV velocity; everything else keeps
    // the depth-based camera reprojection. Motion is stored unjittered, so add
    // the resolve's own jitter delta to line up with the current sample.
    if (taaUniforms.knobs.y > 0.5)
    {
        const float4 motion = MR_SAMPLE(motionVector, motionSampler, uv);
        if (motion.w > 0.5)
        {
            previousUv = uv + motion.xy + taaUniforms.knobs.zw;
        }
    }

    // Depth / normal discontinuity rejection: a large local depth spread
    // means the current pixel sits on a silhouette or a geometric edge, so
    // history from a different surface must not bleed across it.
    float depthMin = depth;
    float depthMax = depth;
    const float2 offsets[8] = {
        float2(-1.0, -1.0), float2(0.0, -1.0), float2(1.0, -1.0),
        float2(-1.0,  0.0),                     float2(1.0,  0.0),
        float2(-1.0,  1.0), float2(0.0,  1.0), float2(1.0,  1.0)
    };
    for (uint i = 0u; i < 8u; ++i)
    {
        const float tap = MR_SAMPLE(currentDepth, depthSampler,
            uv + offsets[i] * texel).x;
        depthMin = min(depthMin, tap);
        depthMax = max(depthMax, tap);
    }
    const float discontinuity = (depthMax - depthMin) /
        max(depthMax, 1.0e-4);
    const float reject = discontinuity > 0.02 ? 0.0 : 1.0;

    if (any(previousUv < 0.0) || any(previousUv > 1.0))
    {
        return float4(current, 1.0);
    }

    const float3 history = MR_SAMPLE(historyColor, historySampler, previousUv).rgb;
    const float3 clamped = clampHistory(history, uv, texel);

    // Optional unsharp mask from the same 3x3 neighbourhood, applied to the
    // current sample before temporal accumulation.
    if (taaUniforms.knobs.x > 0.0)
    {
        float3 blur = float3(0.0, 0.0, 0.0);
        for (uint i = 0u; i < 8u; ++i)
        {
            blur += MR_SAMPLE(currentColor, colorSampler,
                uv + offsets[i] * texel).rgb;
        }
        blur *= 0.125;
        current = max(current + taaUniforms.knobs.x * (current - blur),
            float3(0.0, 0.0, 0.0));
    }

    const float weight = taaUniforms.params.z * reject;
    return float4(lerp(current, clamped, weight), 1.0);
}
