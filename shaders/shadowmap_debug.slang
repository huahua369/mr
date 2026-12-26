#include "mr_shared.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space2 = pixel textures/samplers, space3 = pixel uniform buffers.
[[vk::binding(0, 3)]]
ConstantBuffer<ShadowDebugPSUniforms> uniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2DArray<float> shadowDepth;
#else
[[vk::binding(0, 2)]]
Texture2DArray<float> shadowDepth : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState shadowDepthSampler : register(s0, space2);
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

    // SDL_GPU NDC is +Y up; texture v=0 is the top row.
    position.y = -position.y;
    output.position = float4(position, 0.0, 1.0);
    output.uv = uv;
    return output;
}

float3 linearToSrgb(float3 color)
{
    color = saturate(color);
    float3 lo = color * 12.92;
    float3 hi = 1.055 * pow(color, float3(1.0 / 2.4)) - 0.055;
    return lerp(lo, hi, step(float3(0.0031308), color));
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    const float3 background = float3(0.02, 0.035, 0.07);
    const bool encodeSrgb = uniforms.params.x > 0.5;

    // Keep the square shadow map undistorted: pillar/letterbox inside the target.
    const float aspect = max(uniforms.params.y, 0.0001);
    float2 delta = input.uv - 0.5;
    delta.x *= aspect > 1.0 ? aspect : 1.0;
    delta.y *= aspect < 1.0 ? 1.0 / aspect : 1.0;
    const float2 mapUv = delta + 0.5;
    if (any(mapUv < 0.0) || any(mapUv > 1.0))
    {
        float3 bars = encodeSrgb ? linearToSrgb(background) : background;
        return float4(bars, 1.0);
    }

    const uint cascadeCount = uint(uniforms.params.z + 0.5);
    float2 mapUvLayer = mapUv;
    uint layer = 0u;
    bool tileValid = true;
    if (cascadeCount > 1u)
    {
        // 2x2 tiles: top-left = cascade 0, top-right = 1, bottom-left = 2,
        // bottom-right = 3; slots beyond the live count stay background.
        const float2 tile = min(floor(mapUv * 2.0), 1.0);
        layer = uint(tile.x) + uint(tile.y) * 2u;
        mapUvLayer = frac(mapUv * 2.0);
        tileValid = layer < cascadeCount;
    }

    const float depth = tileValid
        ? MR_SAMPLE_LEVEL(shadowDepth, shadowDepthSampler,
            float3(mapUvLayer, float(layer)), 0.0)
        : 1.0;
    float3 color;
    if (depth >= 0.99999)
    {
        color = background;
    }
    else
    {
        const float3 nearColor = float3(1.0, 0.78, 0.25);
        const float3 farColor = float3(0.12, 0.3, 0.7);
        color = lerp(nearColor, farColor, saturate(depth));
    }

    // Outline the square map so empty texels are distinguishable from the bars.
    const float2 edgeDistance = cascadeCount > 1u
        ? min(mapUvLayer, 1.0 - mapUvLayer)
        : min(mapUv, 1.0 - mapUv);
    const float borderWidth = 2.0 * max(fwidth(mapUvLayer.x), fwidth(mapUvLayer.y));
    if (min(edgeDistance.x, edgeDistance.y) <= borderWidth)
    {
        color = float3(0.5, 0.55, 0.62);
    }

    if (encodeSrgb)
    {
        color = linearToSrgb(color);
    }
    return float4(color, 1.0);
}
