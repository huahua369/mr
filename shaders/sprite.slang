#include "mr_shared.slang"

// One view-plane billboard batch (M13-00). The quad is generated from
// SV_VertexID, so the only vertex stream is the instance array: position,
// size, rotation, color and a texture sub-rect, all in the order the published
// MrSpriteInstance uses. The struct stays here rather than in mr_shared.slang
// so adding it cannot change any existing shader product.
struct SpriteFrameVS
{
    float4x4 viewProjection;
    float4 right;
    float4 up;
};

[[vk::binding(0, 1)]]
ConstantBuffer<SpriteFrameVS> frameVS : register(b0, space1);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> spriteTexture;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> spriteTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState spriteSampler : register(s0, space2);
#endif

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float2 size : TEXCOORD1;
    [[vk::location(2)]] float rotation : TEXCOORD2;
    [[vk::location(3)]] float4 color : TEXCOORD3;
    [[vk::location(4)]] float4 uvRect : TEXCOORD4;
    uint vertexID : SV_VertexID;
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
    // Two triangles in the camera's right/up plane. The corners are in
    // clockwise order for a triangle list and the pipeline culls nothing.
    float2 corners[6] = {
        float2(-0.5, -0.5), float2(0.5, -0.5), float2(0.5, 0.5),
        float2(-0.5, -0.5), float2(0.5, 0.5), float2(-0.5, 0.5)
    };
    float2 corner = corners[input.vertexID];
    float2 scaled = corner * input.size;
    float c = cos(input.rotation);
    float s = sin(input.rotation);
    float2 rotated = float2(
        scaled.x * c - scaled.y * s,
        scaled.x * s + scaled.y * c);
    float3 world = input.position +
        frameVS.right.xyz * rotated.x + frameVS.up.xyz * rotated.y;

    VSOutput output;
    output.position = mul(frameVS.viewProjection, float4(world, 1.0));
    // uv_rect is (u0, v0, u1, v1) with (0, 0) at the texture's top-left and v
    // growing downward, which is the importer's and SDL_GPU's convention.
    float2 uv01 = float2(corner.x + 0.5, 0.5 - corner.y);
    output.uv = float2(
        input.uvRect.x + (input.uvRect.z - input.uvRect.x) * uv01.x,
        input.uvRect.y + (input.uvRect.w - input.uvRect.y) * uv01.y);
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float4 texel = MR_SAMPLE_LEVEL(spriteTexture, spriteSampler, input.uv, 0.0);
    return input.color * texel;
}
