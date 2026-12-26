#include "mr_shared.slang"
#include "oit_resolve.slang"

[[vk::binding(0, 3)]]
ConstantBuffer<TonemapPSUniforms> tonemapUniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> hdrTexture;

[[vk::binding(1, 2)]]
Sampler2D<float4> oitAccumTexture;

[[vk::binding(2, 2)]]
Sampler2D<float4> oitWeightsTexture;

[[vk::binding(3, 2)]]
Sampler2D<float4> bloomTexture;

// M23 premultiplied particle layer, composited after the OIT resolve so
// particles sit above transparents and below bloom / the tone curve.
[[vk::binding(4, 2)]]
Sampler2D<float4> particleTexture;
#else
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

[[vk::binding(6, 2)]]
Texture2D<float4> bloomTexture : register(t3, space2);

[[vk::binding(7, 2)]]
SamplerState bloomSampler : register(s3, space2);

[[vk::binding(8, 2)]]
Texture2D<float4> particleTexture : register(t4, space2);

[[vk::binding(9, 2)]]
SamplerState particleSampler : register(s4, space2);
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
    float3 hdr = MR_SAMPLE(hdrTexture, hdrSampler, input.uv).rgb;

    if (tonemapUniforms.oitEnabled != 0)
    {
        // Resolve the weighted-blended accumulation straight onto the opaque
        // background; see shaders/include/oit_resolve.slang.
        float4 accum = MR_SAMPLE(oitAccumTexture, oitAccumSampler, input.uv);
        float2 sums = MR_SAMPLE(oitWeightsTexture, oitWeightsSampler, input.uv).xy;
        hdr = resolveOitAccum(accum, sums, hdr);
    }

    if (tonemapUniforms.particleEnabled != 0)
    {
        // The particle target holds premultiplied over-composited layers, so
        // the union is particle.rgb + background * (1 - particle.a).
        float4 particles = MR_SAMPLE(particleTexture, particleSampler, input.uv);
        hdr = particles.rgb + hdr * (1.0 - particles.a);
    }

    // Normals/material are already display values: bypass exposure, bloom and
    // the tone curve, keeping only the transfer function the target expects.
    if (tonemapUniforms.debugView != 0)
    {
        float3 unlit = hdr;
        if (tonemapUniforms.outputSrgb != 0)
        {
            unlit = linearToSrgb(unlit);
        }
        return float4(unlit, 1.0);
    }

    float3 exposed = hdr * tonemapUniforms.exposure;

    if (tonemapUniforms.bloomEnabled != 0)
    {
        // The pyramid is already thresholded and exposure-scaled, so the
        // composite is a plain additive term before the tone curve.
        exposed += tonemapUniforms.bloomIntensity *
            MR_SAMPLE(bloomTexture, bloomSampler, input.uv).rgb;
    }

    float3 mapped = acesFilm(exposed);

    if (tonemapUniforms.outputSrgb != 0)
    {
        mapped = linearToSrgb(mapped);
    }

    return float4(mapped, 1.0);
}