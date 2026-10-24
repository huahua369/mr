#include "mr_shared.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space1 = vertex uniform buffers, space2 = pixel textures/samplers,
//   space3 = pixel uniform buffers.
[[vk::binding(0, 1)]]
ConstantBuffer<SceneVSUniforms> vsUniforms : register(b0, space1);

[[vk::binding(0, 3)]]
ConstantBuffer<ScenePSUniforms> psUniforms : register(b0, space3);

[[vk::binding(0, 2)]]
Texture2D<float4> albedoTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState albedoSampler : register(s0, space2);

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldNormal : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    float4 worldPosition = mul(vsUniforms.model, float4(input.position, 1.0));

    output.position = mul(vsUniforms.modelViewProjection, float4(input.position, 1.0));
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = mul((float3x3)vsUniforms.model, input.normal);
    output.uv = input.uv;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float3 normal = normalize(input.worldNormal);
    float3 lightDirection = normalize(psUniforms.lightDirectionIntensity.xyz);
    float3 toLight = -lightDirection;
    float3 toCamera = normalize(psUniforms.cameraPositionExposure.xyz - input.worldPosition);
    float3 halfVector = normalize(toLight + toCamera);

    float ndotl = saturate(dot(normal, toLight));
    float specular = pow(saturate(dot(normal, halfVector)), 48.0) * 0.2;

    float4 albedo = albedoTexture.Sample(albedoSampler, input.uv) * psUniforms.baseColorFactor;
    float3 lit = albedo.rgb * (0.18 + 0.82 * ndotl) + specular;
    return float4(lit, albedo.a);
}
