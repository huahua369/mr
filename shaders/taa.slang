#include "mr_shared.slang"

// M16-01 temporal anti-aliasing resolve. One full-screen pass blends the
// current jittered HDR frame with the history re-projected through the
// view-projection the history slot was written with. v1 has no per-object
// motion vectors, so the history is clamped to the 3x3 neighbourhood and
// dropped when the reprojection leaves the screen; animated, skinned, morphed
// and transmissive silhouettes are the known ghosting cases.

[[vk::binding(0, 3)]]
ConstantBuffer<TaaPSUniforms> taaUniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> currentColor;
[[vk::binding(1, 2)]]
Sampler2D<float> currentDepth;
[[vk::binding(2, 2)]]
Sampler2D<float4> historyColor;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> currentColor : register(t0, space2);
[[vk::binding(1, 2)]]
Texture2D<float> currentDepth : register(t1, space2);
[[vk::binding(2, 2)]]
Texture2D<float4> historyColor : register(t2, space2);

[[vk::binding(3, 2)]]
SamplerState colorSampler : register(s0, space2);
[[vk::binding(4, 2)]]
SamplerState depthSampler : register(s1, space2);
[[vk::binding(5, 2)]]
SamplerState historySampler : register(s2, space2);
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

    float3 tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(-1.0, -1.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(0.0, -1.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(1.0, -1.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(-1.0, 0.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(1.0, 0.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(-1.0, 1.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(0.0, 1.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);
    tap = MR_SAMPLE(currentColor, colorSampler, uv + float2(1.0, 1.0) * texel).rgb;
    lo = min(lo, tap);
    hi = max(hi, tap);

    return clamp(history, lo, hi);
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    const float2 uv = input.uv;
    const float3 current = MR_SAMPLE(currentColor, colorSampler, uv).rgb;

    if (taaUniforms.params.w < 0.5)
    {
        return float4(current, 1.0);
    }

    // Current pixel -> view-projected world position, then into the history's
    // clip space. NDC is +Y up and texture v is +Y down, hence the y flip.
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
    float2 previousUv = previousClip.xy / previousClip.w;
    previousUv = float2(previousUv.x * 0.5 + 0.5, 0.5 - previousUv.y * 0.5);
    if (any(previousUv < 0.0) || any(previousUv > 1.0))
    {
        return float4(current, 1.0);
    }

    const float3 history = MR_SAMPLE(historyColor, historySampler, previousUv).rgb;
    const float3 clamped = clampHistory(history, uv, taaUniforms.params.xy);
    return float4(lerp(clamped, current, taaUniforms.params.z), 1.0);
}
