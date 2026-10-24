#include "mr_shared.slang"

[[vk::binding(0, 3)]]
ConstantBuffer<TonemapPSUniforms> tonemapUniforms : register(b0, space3);

[[vk::binding(0, 2)]]
Texture2D<float4> hdrTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState hdrSampler : register(s0, space2);

[[vk::binding(2, 2)]]
Texture2D<float4> oitAccumTexture : register(t1, space2);

[[vk::binding(3, 2)]]
SamplerState oitAccumSampler : register(s1, space2);

[[vk::binding(4, 2)]]
Texture2D<float4> oitWeightsTexture : register(t2, space2);

[[vk::binding(5, 2)]]
SamplerState oitWeightsSampler : register(s2, space2);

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

float3 acesFilm(float3 color)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((color * (a * color + b)) / (color * (c * color + d) + e));
}

float3 linearToSrgb(float3 color)
{
    color = saturate(color);
    float3 lo = color * 12.92;
    float3 hi = 1.055 * pow(color, float3(1.0 / 2.4)) - 0.055;
    return lerp(lo, hi, step(float3(0.0031308), color));
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float3 hdr = hdrTexture.Sample(hdrSampler, input.uv).rgb;

    if (tonemapUniforms.oitEnabled != 0)
    {
        // Resolve the weighted-blended accumulation straight onto the opaque
        // background. The colour is a weight-averaged premultiplied value, while
        // the coverage comes from the summed ln(1 - alpha), which reproduces the
        // sorted-blending revealage exactly. Scaling the averaged colour by
        // coverage / alphaEst keeps a single layer identical to SRC_ALPHA
        // blending; see shaders/oit.slang.
        float4 accum = oitAccumTexture.Sample(oitAccumSampler, input.uv);
        float2 sums = oitWeightsTexture.Sample(oitWeightsSampler, input.uv).xy;
        float weightSum = max(sums.x, 1.0e-6);
        float3 premul = accum.rgb / weightSum;
        float alphaEst = max(accum.a / weightSum, 1.0e-6);
        float revealage = exp(max(sums.y, -30.0));
        float coverage = 1.0 - revealage;
        hdr = premul * (coverage / alphaEst) + hdr * revealage;
    }

    float3 mapped = acesFilm(hdr * tonemapUniforms.exposure);

    if (tonemapUniforms.outputSrgb != 0)
    {
        mapped = linearToSrgb(mapped);
    }

    return float4(mapped, 1.0);
}
