#include "mr_shared.slang"

// Depth-only directional shadow pass. Alpha-masked casters discard against the
// base color texture so their cutout silhouette is preserved.
[[vk::binding(0, 1)]]
ConstantBuffer<SceneFrameVS> frameVS : register(b0, space1);

[[vk::binding(1, 1)]]
ConstantBuffer<SceneDrawVS> drawVS : register(b1, space1);

[[vk::binding(0, 3)]]
ConstantBuffer<SceneMaterialPS> materialPS : register(b0, space3);

[[vk::binding(0, 2)]]
Texture2D<float4> baseColorTexture : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState baseColorSampler : register(s0, space2);

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(4)]] float4 color : TEXCOORD4;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    float4 worldPosition = mul(drawVS.model, float4(input.position, 1.0));
    output.position = mul(frameVS.viewProjection, worldPosition);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

[shader("fragment")]
void PSMain(VSOutput input)
{
    float alphaMode = materialPS.factors.w;
    if (alphaMode > 0.5 && alphaMode < 1.5)
    {
        float alpha = baseColorTexture.Sample(baseColorSampler, input.uv).a *
            materialPS.baseColorFactor.a * input.color.a;
        if (alpha < materialPS.factors.z)
        {
            discard;
        }
    }
}
