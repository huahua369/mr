#include "mr_shared.slang"

[[vk::binding(0, 3)]]
ConstantBuffer<SkyPSUniforms> skyUniforms : register(b0, space3);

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
    output.position = float4(position, 0.0, 1.0);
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

    float up = saturate(direction.y);
    float3 color = lerp(skyUniforms.skyHorizon.rgb, skyUniforms.skyZenith.rgb, pow(up, 0.45));
    color = lerp(color, skyUniforms.groundColor.rgb, smoothstep(0.0, 0.35, -direction.y));

    float3 toSun = -normalize(skyUniforms.lightDirectionIntensity.xyz);
    float sun = pow(saturate(dot(direction, toSun)), 512.0);
    color += skyUniforms.lightColor.rgb * skyUniforms.lightDirectionIntensity.w * sun * 2.0;

    return float4(color, 1.0);
}
