#include "mr_shared.slang"

// Compact FXAA working on the sRGB-encoded LDR image the tonemap wrote:
// luminance comes from the display-encoded values, the edge direction from the
// corner cross, and the blend from 2- or 4-tap averages along the direction.
// Fixed single preset (no quality levels, no subpixel term).

[[vk::binding(0, 3)]]
ConstantBuffer<FxaaPSUniforms> fxaaUniforms : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> sourceTexture;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> sourceTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState sourceSampler : register(s0, space2);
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

float lumaOf(float2 uv)
{
    float3 rgb = MR_SAMPLE(sourceTexture, sourceSampler, uv).rgb;
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

float3 srgbToLinear(float3 color)
{
    float3 lo = color / 12.92;
    float3 hi = pow((color + 0.055) / 1.055, float3(2.4));
    return lerp(lo, hi, step(float3(0.04045), color));
}

float3 outputColor(float3 displayColor)
{
    // The source and the shader math live in display space; an sRGB-format
    // target would encode again, so hand the hardware linear values instead.
    if (fxaaUniforms.targetSrgb != 0.0)
    {
        return srgbToLinear(displayColor);
    }
    return displayColor;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    float2 rcp = fxaaUniforms.rcpFrame;
    float2 uv = input.uv;

    float3 rgbM = MR_SAMPLE(sourceTexture, sourceSampler, uv).rgb;
    float lumaM = dot(rgbM, float3(0.299, 0.587, 0.114));
    float lumaNW = lumaOf(uv + float2(-1.0, -1.0) * rcp);
    float lumaNE = lumaOf(uv + float2(1.0, -1.0) * rcp);
    float lumaSW = lumaOf(uv + float2(-1.0, 1.0) * rcp);
    float lumaSE = lumaOf(uv + float2(1.0, 1.0) * rcp);
    float lumaN = lumaOf(uv + float2(0.0, -1.0) * rcp);
    float lumaS = lumaOf(uv + float2(0.0, 1.0) * rcp);
    float lumaW = lumaOf(uv + float2(-1.0, 0.0) * rcp);
    float lumaE = lumaOf(uv + float2(1.0, 0.0) * rcp);

    float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaW, lumaE)));
    float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaW, lumaE)));

    // Cheap early out when the neighbourhood is flat; 1/6 and 1/12 are the
    // usual relative and absolute contrast thresholds.
    if (lumaMax - lumaMin < max(1.0 / 12.0, lumaMax * (1.0 / 6.0)))
    {
        return float4(outputColor(rgbM), 1.0);
    }

    // Edge direction runs perpendicular to the corner-luma gradient; the
    // reduction term keeps near-flat diagonals from producing huge steps.
    float2 dir = float2(
        -((lumaNW + lumaNE) - (lumaSW + lumaSE)),
        (lumaNW + lumaSW) - (lumaNE + lumaSE));
    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (1.0 / 32.0), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, float2(-8.0, -8.0), float2(8.0, 8.0)) * rcp;

    float3 rgbA = 0.5 * (
        MR_SAMPLE(sourceTexture, sourceSampler, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
        MR_SAMPLE(sourceTexture, sourceSampler, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    float3 rgbB = rgbA * 0.5 + 0.25 * (
        MR_SAMPLE(sourceTexture, sourceSampler, uv + dir * -0.5).rgb +
        MR_SAMPLE(sourceTexture, sourceSampler, uv + dir * 0.5).rgb);
    float lumaB = dot(rgbB, float3(0.299, 0.587, 0.114));

    // The wider filter can overshoot on thin features; fall back to the
    // tighter pair when its luminance leaves the neighbourhood range.
    float3 filtered = rgbA;
    if (lumaB <= lumaMax && lumaB >= lumaMin)
    {
        filtered = rgbB;
    }

    return float4(outputColor(filtered), 1.0);
}