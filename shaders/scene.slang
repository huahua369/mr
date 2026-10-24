#include "mr_shared.slang"
#include "scene_shade.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space1 = vertex uniform buffers, space2 = pixel textures/samplers,
//   space3 = pixel uniform buffers. The pixel-side declarations live in
//   scene_shade.slang so oit.slang shades identically.
[[vk::binding(0, 1)]]
ConstantBuffer<SceneFrameVS> frameVS : register(b0, space1);

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float4 tangent : TEXCOORD3;
    [[vk::location(4)]] float4 color : TEXCOORD4;

    // Instance-rate slot 1: the model matrix columns, then the normal matrix
    // columns. SDL_GPU requires TEXCOORD semantics for the D3D12 vertex layout.
    [[vk::location(5)]] float4 modelColumn0 : TEXCOORD5;
    [[vk::location(6)]] float4 modelColumn1 : TEXCOORD6;
    [[vk::location(7)]] float4 modelColumn2 : TEXCOORD7;
    [[vk::location(8)]] float4 modelColumn3 : TEXCOORD8;
    [[vk::location(9)]] float4 normalColumn0 : TEXCOORD9;
    [[vk::location(10)]] float4 normalColumn1 : TEXCOORD10;
    [[vk::location(11)]] float4 normalColumn2 : TEXCOORD11;
    [[vk::location(12)]] float4 normalColumn3 : TEXCOORD12;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldNormal : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldTangent : TEXCOORD3;
    [[vk::location(4)]] float tangentSign : TEXCOORD4;
    [[vk::location(5)]] float4 color : TEXCOORD5;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    float4x4 model = columnsToMatrix(
        input.modelColumn0, input.modelColumn1, input.modelColumn2, input.modelColumn3);
    float4x4 normalMatrix = columnsToMatrix(
        input.normalColumn0, input.normalColumn1, input.normalColumn2, input.normalColumn3);

    float4 worldPosition = mul(model, float4(input.position, 1.0));

    output.position = mul(frameVS.viewProjection, worldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = mul((float3x3)normalMatrix, input.normal);
    output.worldTangent = mul((float3x3)model, input.tangent.xyz);
    output.tangentSign = input.tangent.w;
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 PSMain(PSInput input) : SV_Target
{
    return shadeScene(input);
}
