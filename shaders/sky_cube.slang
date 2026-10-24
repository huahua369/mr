#include "mr_shared.slang"
#include "sky_common.slang"
#include "ibl_common.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space3 = pixel uniform buffers. This pass only evaluates the analytic sky,
//   so it binds no textures.
[[vk::binding(0, 3)]]
ConstantBuffer<SkyCubePSUniforms> uniforms : register(b0, space3);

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

    // SDL_GPU NDC is +Y up; the cube face's v=0 row is the top row.
    position.y = -position.y;
    output.position = float4(position, 0.0, 1.0);
    output.uv = uv;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    uint face = uint(uniforms.face.x + 0.5);
    float3 direction = iblCubeFaceDirection(face, input.uv);

    float3 color = mrEvaluateSky(
        direction,
        uniforms.lightDirectionIntensity.xyz,
        uniforms.lightColor.rgb,
        uniforms.lightDirectionIntensity.w,
        uniforms.skyZenith.rgb,
        uniforms.skyHorizon.rgb,
        uniforms.groundColor.rgb);

    return float4(color, 1.0);
}
