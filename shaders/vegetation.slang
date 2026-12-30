#include "mr_shared.slang"

// Vegetation channel for TreeGenStudio: carries the original TreeGen wind
// contract (sway / flutter / _hang) and the baked bark + leaf atlases in mr's
// GPU pipeline without touching any existing scene shader variant. The vertex
// uniform mirrors mr::shader::VegetationFrameVS in render/shader_types.h.
struct VegetationFrameVS
{
    float4x4 viewProjection;
    float4 windParams;     // x: time, y: force, z: height, w: isLeaf
    float4 breeze;         // xy: wind direction
    float4 sunDir;         // xyz: normalized light direction
    float4 sunColor;       // rgb
    float4 skyColor;       // rgb
    float4 groundColor;    // rgb
    float4 fogColor;       // rgb
    float4 fogParams;      // x: density, y: useBark, z: origin offset, w: unused
    float4 cameraPosition; // xyz
};

[[vk::binding(0, 1)]]
ConstantBuffer<VegetationFrameVS> frameVS : register(b0, space1);

struct VegetationFramePS
{
    float4 sunDir;
    float4 sunColor;
    float4 skyColor;
    float4 groundColor;
    float4 fogColor;
    float4 fogParams;      // x: density, y: useBark, z: useLeaf, w: isLeaf
    float4 cameraPosition;
    float4 underColour;    // rgb: underside colour, w: undersideMix
};

[[vk::binding(0, 3)]]
ConstantBuffer<VegetationFramePS> framePS : register(b0, space3);

// Single 512x1024 atlas: upper half (v 0..0.5) is the original 4-quadrant
// leaf albedo+alpha, lower half (v 0.5..1) is the baked bark albedo. One
// sampler slot keeps the Vulkan/SPIR-V and D3D12 bindings identical.
#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> atlasTex;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> atlasTex : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState atlasSampler : register(s0, space2);
#endif

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float4 color : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD3;
    [[vk::location(4)]] float4 wind : TEXCOORD4;
    [[vk::location(5)]] float4 hang : TEXCOORD5;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldPosition : TEXCOORD3;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    const float time = frameVS.windParams.x;
    const float force = frameVS.windParams.y;
    const float height = frameVS.windParams.z;
    const float isLeaf = frameVS.windParams.w;
    const float2 breeze = frameVS.breeze.xy;
    const float offset = frameVS.fogParams.z;

    float3 transformed = input.position;
    float3 n = input.normal;
    if (force > 0.0001)
    {
        const float gust = sin(1.72 * time + offset +
            dot(input.position.xz, float2(0.35, 0.22)));
        // Original trunk sway: force * weight^2 * min(1, height * 0.55),
        // modulated by 0.084 + 0.112 * gust (0.274 Hz) + 0.047 * sin(2.45t + y).
        const float weight = clamp(input.position.y / max(0.001, height), 0.0, 1.0);
        const float sway = force * weight * weight * min(1.0, height * 0.55);
        transformed.xz += breeze * sway * (0.084 + 0.112 * gust +
            0.047 * sin(2.45 * time + input.position.y + offset));

        // Leaf flutter (leaf cards only,枝干网格无此属性).
        const float phase = 6.283185 * input.wind.y + offset;
        const float rate = 8.0 + input.wind.z * 7.0;
        const float t = time * rate + phase;
        const float tip = isLeaf > 0.5 ? input.wind.x * input.wind.x *
            input.wind.w * force * (0.055 + 0.13 * input.wind.z) : 0.0;
        // Second harmonic at 1.71 * rate; phase is NOT scaled by the harmonic.
        const float wave = sin(t) + 0.34 * sin(1.71 * rate * time + 2.71 * phase);
        transformed += tip * (0.78 + 0.27 * gust) *
            (n * wave + float3(breeze.x, 0.35, breeze.y) * 0.48 * cos(t));
        if (isLeaf > 0.5)
            n = normalize(n + float3(cos(t) * 0.12, 0.0, sin(t) * 0.12));

        // Original _hang swing for drooping twigs and hanging plant stems.
        if (input.hang.x > 0.001)
        {
            const float freeLen = input.hang.x * 4.0;
            const float swing = freeLen * min(1.0, 0.35 + 0.4 * freeLen) *
                min(2.0, force);
            const float beat = 6.283185 * input.hang.y + offset;
            transformed.xz += breeze * swing *
                (0.035 + 0.05 * gust + 0.028 * sin(2.3 * time + beat));
            transformed.xz += float2(-breeze.y, breeze.x) * swing * 0.022 *
                sin(1.37 * time + beat * 1.7);
        }
    }

    output.worldPosition = transformed;
    output.position = mul(frameVS.viewProjection, float4(transformed, 1.0));
    output.normal = n;
    output.color = input.color;
    output.uv = input.uv;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    float3 N = normalize(input.normal);
    if (!isFrontFace)
        N = -N;
    const float3 L = normalize(framePS.sunDir.xyz);
    const float3 camPos = framePS.cameraPosition.xyz;
    const float isLeaf = framePS.fogParams.w;

    const float ndl = dot(N, L);
    const float diffuse = max(0.0, ndl);
    const float wrap = max(0.0, (ndl + 0.35) / 1.35);
    const float hemi = 0.5 + 0.5 * N.y;
    const float3 ambient = lerp(framePS.groundColor.rgb, framePS.skyColor.rgb, hemi) * 0.45;

    float3 baseCol = input.color.rgb;
    if (framePS.fogParams.z > 0.5)
    {
        // Original TreeGen bakes the 4-quadrant leaf atlas in sRGB and cuts
        // holes at alpha < 0.43; vertex colour carries only the brightness
        // multiplier, so the leaf silhouette, veins, teeth and spots come
        // straight from the atlas.
#if defined(MR_VULKAN)
        const float4 leaf = atlasTex.Sample(input.uv * float2(1.0, 0.5));
#else
        const float4 leaf = atlasTex.Sample(atlasSampler, input.uv * float2(1.0, 0.5));
#endif
        if (leaf.a < 0.43)
            discard;
        baseCol *= pow(leaf.rgb, float3(2.2, 2.2, 2.2));
        const float undersideMix = framePS.underColour.w;
        if (!isFrontFace && undersideMix > 0.001)
        {
            const float brightness = dot(baseCol, float3(0.2126, 0.7152, 0.0722));
            const float3 under = framePS.underColour.rgb *
                pow(max(0.0, brightness), 0.5 - 0.24 * undersideMix * undersideMix);
            baseCol = lerp(baseCol, under, undersideMix);
        }
    }
    else if (framePS.fogParams.y > 0.5)
    {
#if defined(MR_VULKAN)
        baseCol *= atlasTex.Sample(input.uv * float2(1.0, 0.5) + float2(0.0, 0.5)).rgb;
#else
        baseCol *= atlasTex.Sample(atlasSampler,
            input.uv * float2(1.0, 0.5) + float2(0.0, 0.5)).rgb;
#endif
    }
    float3 lit = baseCol * (ambient + framePS.sunColor.rgb * lerp(diffuse, wrap, isLeaf));
    if (isLeaf > 0.5)
    {
        // Original i1e leaf transmission: mix with sqrt luminance for the
        // soft backlit glow, combining back-face sun and view-aligned rim.
        const float3 V = normalize(camPos - input.worldPosition);
        const float3 transmitted = lerp(baseCol, sqrt(max(float3(0.0, 0.0, 0.0), baseCol)), 0.33);
        const float back = 0.098 * max(0.0, -ndl) +
                           0.024 * pow(max(0.0, -dot(V, L)), 4.0);
        lit += transmitted * framePS.sunColor.rgb * back;
    }

    const float dist = length(camPos - input.worldPosition);
    const float fog = 1.0 - exp(-pow(dist * framePS.fogParams.x, 1.6));
    // The original OpenGL shader wrote display-referred sRGB straight to the
    // framebuffer; mr's HDR chain applies ACES + linearToSrgb afterwards, so
    // convert the display-referred result back to linear before returning.
    const float3 display = lerp(lit, framePS.fogColor.rgb, clamp(fog, 0.0, 1.0));
    const float3 linear = pow(saturate(display), float3(2.2, 2.2, 2.2));
    return float4(linear, input.color.a);
}
