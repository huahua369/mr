#include "mr_shared.slang"
#include "oit_resolve.slang"

// First bloom pass: reads the composited 1x HDR target (including the OIT
// resolve, so transparent emissive surfaces bloom like opaque ones), applies
// the exposure-scaled soft-knee threshold and writes level 0 of the pyramid at
// half resolution.

[[vk::binding(0, 3)]]
ConstantBuffer<BloomPSUniforms> bloomUniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> hdrTexture;

[[vk::binding(1, 2)]]
Sampler2D<float4> oitAccumTexture;

[[vk::binding(2, 2)]]
Sampler2D<float4> oitWeightsTexture;

// M23 premultiplied particle layer (bloom thresholds the composited frame).
[[vk::binding(3, 2)]]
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
Texture2D<float4> particleTexture : register(t3, space2);

[[vk::binding(7, 2)]]
SamplerState particleSampler : register(s3, space2);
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

float3 sampleComposited(float2 uv)
{
    float3 color = MR_SAMPLE(hdrTexture, hdrSampler, uv).rgb;
    if (bloomUniforms.thresholdKnee.w != 0)
    {
        float4 accum = MR_SAMPLE(oitAccumTexture, oitAccumSampler, uv);
        float2 sums = MR_SAMPLE(oitWeightsTexture, oitWeightsSampler, uv).xy;
        color = resolveOitAccum(accum, sums, color);
    }
    if (bloomUniforms.texelSize.z > 0.5)
    {
        float4 particles = MR_SAMPLE(particleTexture, particleSampler, uv);
        color = particles.rgb + color * (1.0 - particles.a);
    }
    return color;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float2 halfTexel = bloomUniforms.texelSize.xy * 0.5;
    float3 color = sampleComposited(input.uv + float2(-halfTexel.x, -halfTexel.y));
    color += sampleComposited(input.uv + float2(halfTexel.x, -halfTexel.y));
    color += sampleComposited(input.uv + float2(-halfTexel.x, halfTexel.y));
    color += sampleComposited(input.uv + float2(halfTexel.x, halfTexel.y));
    color *= 0.25 * bloomUniforms.thresholdKnee.z;

    // Soft-knee threshold relative to display white: everything below
    // threshold - knee is dropped, the knee ramps quadratically and above
    // threshold + knee the contribution is linear at full weight.
    float threshold = bloomUniforms.thresholdKnee.x;
    float knee = max(bloomUniforms.thresholdKnee.y, 1.0e-6);
    float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee);
    float contribution = max(soft, luma - threshold) / max(luma, 1.0e-6);

    return float4(color * contribution, 1.0);
}