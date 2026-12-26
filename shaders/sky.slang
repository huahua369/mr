#include "mr_shared.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space2 = pixel textures/samplers, space3 = pixel uniform buffers.
//   The background is the same cubemap the IBL prefilter consumes, so sky and
//   reflections cannot disagree.
[[vk::binding(0, 3)]]
ConstantBuffer<SkyPSUniforms> skyUniforms : register(b0, space3);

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

    // SDL_GPU NDC is +Y up; uv.y = 0 is the top row.
    position.y = -position.y;

    // The sky is drawn after opaque geometry with a depth test, so it sits on
    // the far plane and only fills pixels nothing else has written.
    output.position = float4(position, 1.0, 1.0);
    output.uv = uv;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);

    float4 nearPoint = mul(skyUniforms.inverseViewProjection, float4(ndc, 0.0, 1.0));
    float4 farPoint = mul(skyUniforms.inverseViewProjection, float4(ndc, 1.0, 1.0));
    float3 direction = normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);

    const float3 skyColor =
        MR_SAMPLE_LEVEL(skyCube, skySampler, direction, 0.0).rgb;
    // M23: the sky shares the fog block; a representative far distance of
    // 1000 m keeps mode 0 bit-identical and lets dense fog close the horizon.
    const float3 fogPoint = skyUniforms.cameraPosition.xyz + direction * 1000.0;
    if (skyUniforms.debugParams.x > 3.5 && skyUniforms.debugParams.x < 4.5)
    {
        const float fogAmount = mrFogAmount(
            skyUniforms.cameraPosition.xyz, fogPoint, skyUniforms.fogWeather);
        return float4(fogAmount, fogAmount, fogAmount, 1.0);
    }
    return float4(mrApplyFog(skyColor, skyUniforms.cameraPosition.xyz,
        fogPoint, skyUniforms.fogWeather), 1.0);
}
