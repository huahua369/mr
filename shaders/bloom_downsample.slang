#include "mr_shared.slang"

// 13-tap downsample step of the bloom pyramid: nine outer taps two source
// texels apart plus four inner diagonal taps one texel apart, combined as
// (outerAvg + 2 * innerAvg) / 3. Written by the caller with no blending.

[[vk::binding(0, 3)]]
ConstantBuffer<BloomPSUniforms> bloomUniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> sourceTexture;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> sourceTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState sourceSampler : register(s0, space2);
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

float3 tap(float2 uv, float2 offset)
{
    return MR_SAMPLE(sourceTexture, sourceSampler, uv + offset).rgb;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float2 t = bloomUniforms.texelSize.xy;
    float2 uv = input.uv;

    float3 outer = tap(uv, t * float2(-2.0, -2.0)) + tap(uv, t * float2(0.0, -2.0)) +
        tap(uv, t * float2(2.0, -2.0)) + tap(uv, t * float2(-2.0, 0.0)) +
        tap(uv, float2(0.0, 0.0)) + tap(uv, t * float2(2.0, 0.0)) +
        tap(uv, t * float2(-2.0, 2.0)) + tap(uv, t * float2(0.0, 2.0)) +
        tap(uv, t * float2(2.0, 2.0));
    outer *= 1.0 / 9.0;

    float3 inner = tap(uv, t * float2(-1.0, -1.0)) + tap(uv, t * float2(1.0, -1.0)) +
        tap(uv, t * float2(-1.0, 1.0)) + tap(uv, t * float2(1.0, 1.0));
    inner *= 0.25;

    return float4((outer + 2.0 * inner) / 3.0, 1.0);
}