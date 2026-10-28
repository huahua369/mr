#include "mr_shared.slang"
#include "ibl_common.slang"

// Filters the generated sky cubemap into the IBL convolution chains.
// SDL_GPU binding contract (D3D12 spaces):
//   space2 = pixel textures/samplers, space3 = pixel uniform buffers.
[[vk::binding(0, 3)]]
ConstantBuffer<IblFilterPSUniforms> uniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
SamplerCube<float4> skyCube;
#else
[[vk::binding(0, 2)]]
TextureCube<float4> skyCube : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState skySampler : register(s0, space2);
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

    position.y = -position.y;
    output.position = float4(position, 0.0, 1.0);
    output.uv = uv;
    return output;
}

static const uint IBL_FILTER_SAMPLES = 128u;

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    uint face = uint(uniforms.faceParams.x + 0.5);
    float roughness = saturate(uniforms.faceParams.y);
    float sourceMip = max(uniforms.faceParams.z, 0.0);
    float3 normal = iblCubeFaceDirection(face, input.uv);

    if (uniforms.sourceParams.x < 0.5)
    {
        // Irradiance: cosine-weighted average of the environment, which is the
        // diffuse convolution divided by PI.
        float3 sum = float3(0.0, 0.0, 0.0);
        [loop] for (uint i = 0u; i < IBL_FILTER_SAMPLES; ++i)
        {
            float3 sampleDirection = iblCosineSampleHemisphere(iblHammersley(i, IBL_FILTER_SAMPLES), normal);
            sum += MR_SAMPLE_LEVEL(skyCube, skySampler, sampleDirection, sourceMip).rgb;
        }
        return float4(sum / float(IBL_FILTER_SAMPLES), 1.0);
    }

    // Prefiltered specular: GGX importance sampling weighted by NdotL, so the
    // result is radiance rather than irradiance.
    float3 view = normal;
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 0.0;

    [loop] for (uint i = 0u; i < IBL_FILTER_SAMPLES; ++i)
    {
        float3 halfVector = iblImportanceSampleGGX(iblHammersley(i, IBL_FILTER_SAMPLES), normal, max(roughness, 0.002));
        float3 light = normalize(2.0 * dot(view, halfVector) * halfVector - view);
        float nDotL = saturate(dot(normal, light));

        if (nDotL > 0.0)
        {
            sum += MR_SAMPLE_LEVEL(skyCube, skySampler, light, sourceMip).rgb * nDotL;
            weight += nDotL;
        }
    }

    if (weight <= 0.0)
    {
        return float4(MR_SAMPLE_LEVEL(skyCube, skySampler, normal, sourceMip).rgb, 1.0);
    }
    return float4(sum / weight, 1.0);
}
