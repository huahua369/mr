#include "mr_shared.slang"

// Depth-only directional shadow pass. Alpha-masked casters discard against the
// base color texture so their cutout silhouette is preserved.
[[vk::binding(0, 1)]]
ConstantBuffer<SceneFrameVS> frameVS : register(b0, space1);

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

    // Instance-rate slot 1: the model matrix columns. The depth-only pass needs
    // no shading basis, so the normal matrix stays on the CPU side.
    [[vk::location(5)]] float4 modelColumn0 : TEXCOORD5;
    [[vk::location(6)]] float4 modelColumn1 : TEXCOORD6;
    [[vk::location(7)]] float4 modelColumn2 : TEXCOORD7;
    [[vk::location(8)]] float4 modelColumn3 : TEXCOORD8;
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
    float4x4 model = columnsToMatrix(
        input.modelColumn0, input.modelColumn1, input.modelColumn2, input.modelColumn3);
    float4 worldPosition = mul(model, float4(input.position, 1.0));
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
        // Match the main pass alpha cutout, including KHR_texture_transform.
        float2 baseColorUv = applyMaterialUvTransform(
            input.uv, materialPS.uvTransformA[0], materialPS.uvTransformB[0]);
        float alpha = baseColorTexture.Sample(baseColorSampler, baseColorUv).a *
            materialPS.baseColorFactor.a * input.color.a;
        if (alpha < materialPS.factors.z)
        {
            discard;
        }
    }
}
