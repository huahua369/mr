#include "mr_shared.slang"

// M23 particle renderer. One instanced pipeline family draws every CPU-simulated
// emitter (billboards or velocity-stretched streaks, atlas sub-rects, optional
// lit shading, optional soft depth fade) and the stateless camera-space
// precipitation. The fragment resolves the emitter texture / procedural rain and
// snow shapes, applies the shared fog block, and writes premultiplied values so
// the post pass can composite the layer over the resolved OIT image:
//
//   additive  blend ONE / ONE        rgb = c * a, alpha = 0
//   alpha/lit blend ONE / (1 - srcA) rgb = c * a, alpha = a
//
// Layouts mirror mr::shader::ParticleFrameVS / ParticleFramePS / ParticleInstance.

struct ParticleFrameVS
{
    float4x4 viewProjection;
    float4 cameraPosition;
    float4 cameraRight;
    float4 cameraUp;
    float4 timing;   // x: accumulated step clock, y: weather mode (0 emitter, 1 rain, 2 snow)
    float4 wind;     // x: wind_x, y: wind_z
};

struct ParticleFramePS
{
    FogWeatherBlock fogWeather;
    float4 params;         // x: weather mode, y: near, z: far, w: soft range (0 = off)
    float4 screen;         // xy: 1 / target size, zw: target size
    float4 cameraPosition; // xyz: camera position, w: 1 when perspective
};

[[vk::binding(0, 1)]]
ConstantBuffer<ParticleFrameVS> frameVS : register(b0, space1);

[[vk::binding(0, 3)]]
ConstantBuffer<ParticleFramePS> framePS : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> particleTexture;

[[vk::binding(1, 2)]]
Sampler2D<float> sceneDepth;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> particleTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState particleSampler : register(s0, space2);

[[vk::binding(2, 2)]]
Texture2D<float> sceneDepth : register(t1, space2);

[[vk::binding(3, 2)]]
SamplerState depthSampler : register(s1, space2);
#endif

struct VSInput
{
    [[vk::location(0)]] float4 positionSize : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
    [[vk::location(2)]] float4 misc : TEXCOORD2;
    [[vk::location(3)]] float4 uvRect : TEXCOORD3;
    [[vk::location(4)]] float4 velocity : TEXCOORD4;
    uint vertexID : SV_VertexID;
    uint instanceID : SV_InstanceID;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
    [[vk::location(2)]] float3 worldPos : TEXCOORD2;
    [[vk::location(3)]] float4 params : TEXCOORD3; // x: emitter flags, y: clip.w, z: ndc depth
};

uint hashUint(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

float hash01(uint instance, uint channel)
{
    const uint mixed = hashUint(instance * 747796405u + channel * 2891336453u + 0x9e3779b9u);
    return float(mixed & 0xffffffu) * (1.0 / 16777216.0);
}

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    const float2 corners[6] = {
        float2(-0.5, -0.5), float2(0.5, -0.5), float2(0.5, 0.5),
        float2(-0.5, -0.5), float2(0.5, 0.5), float2(-0.5, 0.5)
    };
    const float2 corner = corners[input.vertexID];
    const int weatherMode = int(frameVS.timing.y + 0.5);
    const float3 camPos = frameVS.cameraPosition.xyz;

    float3 world;
    float2 uv;
    float4 color;
    float flags = 0.0;

    if (weatherMode != 0)
    {
        // Stateless precipitation: each instance derives a deterministic start
        // point in a volume around the camera and wraps through it by the step
        // clock. No buffer or CPU simulation entry backs these instances.
        const uint id = input.instanceID;
        const float r1 = hash01(id, 1u);
        const float r2 = hash01(id, 2u);
        const float r3 = hash01(id, 3u);
        const float r4 = hash01(id, 4u);
        const float3 forward = normalize(cross(frameVS.cameraUp.xyz, frameVS.cameraRight.xyz));
        const float3 center = camPos + forward * 4.0;
        const float radius = 11.0;
        const float height = 14.0;
        const float windX = frameVS.wind.x;
        const float windZ = frameVS.wind.y;
        const float fallSpeed = weatherMode == 1 ? 16.0 : 1.6;
        const float windScale = weatherMode == 1 ? 0.22 : 0.55;
        const float3 velocity = float3(windX * windScale, -fallSpeed, windZ * windScale);
        float3 rel = float3((r1 * 2.0 - 1.0) * radius, r2 * height, (r3 * 2.0 - 1.0) * radius);
        rel += velocity * frameVS.timing.x;
        rel.x = fmod(rel.x + radius, 2.0 * radius) - radius;
        rel.z = fmod(rel.z + radius, 2.0 * radius) - radius;
        rel.y = fmod(rel.y, height) - 2.0;
        world = center + rel;

        if (weatherMode == 1)
        {
            const float3 dir = normalize(velocity);
            const float3 toCam = normalize(camPos - world);
            const float3 side = normalize(cross(dir, toCam) + float3(1.0e-5, 0.0, 0.0));
            world += side * (corner.x * 0.014) + dir * (corner.y * 0.95);
            color = float4(0.60, 0.68, 0.78, 0.50);
        }
        else
        {
            const float sway = sin(frameVS.timing.x * 1.7 + r4 * 31.0) * 0.30;
            world += frameVS.cameraRight.xyz * (corner.x * 0.060 + sway) +
                frameVS.cameraUp.xyz * (corner.y * 0.060);
            color = float4(0.94, 0.96, 1.0, 0.85);
        }
        uv = float2(corner.x + 0.5, 0.5 - corner.y);
    }
    else
    {
        flags = input.misc.y;
        const uint flagBits = uint(flags + 0.5);
        const float3 pos = input.positionSize.xyz;
        const float size = input.positionSize.w;
        if ((flagBits & 4u) != 0u)
        {
            const float3 vel = input.velocity.xyz;
            const float speed = length(vel);
            const float3 dir = speed > 1.0e-4
                ? vel / speed
                : float3(0.0, -1.0, 0.0);
            const float3 viewDir = normalize(camPos - pos);
            const float3 side = normalize(cross(dir, viewDir) + float3(1.0e-5, 0.0, 0.0));
            const float stretch = size + speed * 0.03;
            world = pos + side * (corner.x * size) + dir * (corner.y * stretch);
        }
        else
        {
            const float2 scaled = corner * size;
            const float c = cos(input.misc.x);
            const float s = sin(input.misc.x);
            const float2 rotated = float2(
                scaled.x * c - scaled.y * s, scaled.x * s + scaled.y * c);
            world = pos + frameVS.cameraRight.xyz * rotated.x +
                frameVS.cameraUp.xyz * rotated.y;
        }
        uv = input.uvRect.xy + float2(corner.x + 0.5, 0.5 - corner.y) * input.uvRect.zw;
        color = input.color;
    }

    const float4 clip = mul(frameVS.viewProjection, float4(world, 1.0));
    VSOutput output;
    output.position = clip.w > 0.05 ? clip : float4(2.0, 2.0, 2.0, 1.0);
    output.uv = uv;
    output.color = color;
    output.worldPos = world;
    const float ndcDepth = clip.w > 1.0e-6 ? clip.z / clip.w : 1.0;
    output.params = float4(flags, clip.w, ndcDepth, 0.0);
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    const int weatherMode = int(framePS.params.x + 0.5);
    float4 texel;
    if (weatherMode == 1)
    {
        const float crossFade = smoothstep(0.0, 0.30, input.uv.x) *
            (1.0 - smoothstep(0.70, 1.0, input.uv.x));
        const float alongFade = smoothstep(0.0, 0.20, input.uv.y) *
            (1.0 - smoothstep(0.80, 1.0, input.uv.y));
        texel = float4(1.0, 1.0, 1.0, crossFade * alongFade);
    }
    else if (weatherMode == 2)
    {
        const float2 d = input.uv * 2.0 - 1.0;
        const float radial = saturate(1.0 - dot(d, d));
        texel = float4(1.0, 1.0, 1.0, radial * radial);
    }
    else
    {
        texel = MR_SAMPLE_LEVEL(particleTexture, particleSampler, input.uv, 0.0);
    }

    const uint flags = uint(input.params.x + 0.5);
    const float nearPlane = min(framePS.params.y, framePS.params.z - 1.0e-3);
    const float farPlane = framePS.params.z;
    const float viewDepth = framePS.cameraPosition.w > 0.5
        ? input.params.y
        : lerp(nearPlane, farPlane, saturate(input.params.z));
    const float2 screenUv = input.position.xy * framePS.screen.xy;
    const float depthSample = MR_SAMPLE_LEVEL(sceneDepth, depthSampler, screenUv, 0.0).x;
    const float sceneLinear = framePS.cameraPosition.w > 0.5
        ? (farPlane * nearPlane) / max(farPlane - depthSample * (farPlane - nearPlane), 1.0e-4)
        : nearPlane + depthSample * (farPlane - nearPlane);
    if (viewDepth > sceneLinear + 1.0e-4)
    {
        discard;
    }

    float4 color = input.color * texel;
    if ((flags & 2u) != 0u)
    {
        const float3 toCam = normalize(framePS.cameraPosition.xyz - input.worldPos);
        const float3 toSun = -normalize(
            framePS.fogWeather.sunDirection.xyz + float3(1.0e-6, 0.0, 0.0));
        color.rgb *= 0.30 + 0.70 * saturate(dot(toCam, toSun));
    }

    float fade = 1.0;
    const float softRange = framePS.params.w;
    if ((flags & 8u) != 0u && softRange > 0.0)
    {
        fade = saturate((sceneLinear - viewDepth) / softRange);
    }
    color.rgb *= fade;
    color.a *= fade;
    color.rgb = mrApplyFog(
        color.rgb, framePS.cameraPosition.xyz, input.worldPos, framePS.fogWeather);

    if ((flags & 1u) != 0u)
    {
        return float4(color.rgb * color.a, 0.0);
    }
    return float4(color.rgb * color.a, color.a);
}
