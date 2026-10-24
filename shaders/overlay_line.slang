#include "mr_shared.slang"

[[vk::binding(0, 1)]]
ConstantBuffer<SceneFrameVS> frameVS : register(b0, space1);

struct VSInput
{
    [[vk::location(0)]] float4 position : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(frameVS.viewProjection, input.position);
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    return input.color;
}
