// M27 water stage: analytic long-wave displacement on the shared clipmap
// ring grid, Beer-Lambert depth absorption, shoreline soft intersection against
// the pre-water depth copy, screen-space refraction/reflection, IBL, CSM and
// Forward+ punctual lighting, plus shared M23 fog and M26 runtime IBL.

#include "mr_shared.slang"

struct WaterFrameVS
{
    float4x4 viewProjection;
    float4 center;     // xy: snapped grid centre, z: grid scale, w: unused
    float4 bounds;     // minX, minZ, maxX, maxZ
    float4 waveA;      // level, waveHeight, waveLength, waveSpeed
    float4 advection;  // dir.x, dir.y, advect, time
};

struct WaterFramePS
{
    float4 cameraPosition;
    float4 lightDirectionIntensity;
    float4 lightColor;
    float4 skyAmbient;
    float4 groundAmbient;
    float4x4 lightViewProjection;
    float4 shadowParams;
    float4 shadowTexel;
    float4 iblParams;
    float4 debugParams;
    float4x4 cascadeLightViewProjection[4];
    float4x4 cascadeCameraView;
    float4 cascadeShadowParams[4];
    float4 cascadeTexel[4];
    float4 cascadeParams;
    float4 screenParams;   // 1/w, 1/h, near, far
    FogWeatherBlock fogWeather;
};

struct WaterBodyPS
{
    float4 waterBounds;    // minX, minZ, maxX, maxZ
    float4 waterLevel;     // level, absorption, roughness, flags
    float4 waveParams;     // waveHeight, waveLength, waveSpeed, time
    float4 waveAdvection;  // dir.x, dir.y, advect, hasTerrain
    float4 shallowColor;
    float4 deepColor;
    float4 waterExtra;     // refraction, foamWidth, foamIntensity, bedHeight
    float4 heightGrid;     // width, height, 1 / spacing, spacing
    float4 heightWorld;    // originX, originZ, 1 / width, 1 / height
};

[[vk::binding(0, 1)]]
ConstantBuffer<WaterFrameVS> frameVS : register(b0, space1);

[[vk::binding(0, 3)]]
ConstantBuffer<WaterFramePS> framePS : register(b0, space3);
[[vk::binding(1, 3)]]
ConstantBuffer<SceneLightsPS> lightsPS : register(b1, space3);
[[vk::binding(2, 3)]]
ConstantBuffer<WaterBodyPS> bodyPS : register(b2, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]] Sampler2D<float4> texColorCopy;
[[vk::binding(1, 2)]] Sampler2D<float> texDepthCopy;
[[vk::binding(2, 2)]] Sampler2DArray<float> texShadow;
[[vk::binding(3, 2)]] Sampler2D<float> texHeight;
[[vk::binding(4, 2)]] SamplerCube<float4> texIrradiance;
[[vk::binding(5, 2)]] SamplerCube<float4> texPrefiltered;
[[vk::binding(6, 2)]] Sampler2D<float4> texBrdfLut;
#else
[[vk::binding(0, 2)]] Texture2D<float4> texColorCopy : register(t0, space2);
[[vk::binding(1, 2)]] SamplerState sampColorCopy : register(s0, space2);
[[vk::binding(2, 2)]] Texture2D<float> texDepthCopy : register(t1, space2);
[[vk::binding(3, 2)]] SamplerState sampDepthCopy : register(s1, space2);
[[vk::binding(4, 2)]] Texture2DArray<float> texShadow : register(t2, space2);
[[vk::binding(5, 2)]] SamplerState sampShadow : register(s2, space2);
[[vk::binding(6, 2)]] Texture2D<float> texHeight : register(t3, space2);
[[vk::binding(7, 2)]] SamplerState sampHeight : register(s3, space2);
[[vk::binding(8, 2)]] TextureCube<float4> texIrradiance : register(t4, space2);
[[vk::binding(9, 2)]] SamplerState sampIrradiance : register(s4, space2);
[[vk::binding(10, 2)]] TextureCube<float4> texPrefiltered : register(t5, space2);
[[vk::binding(11, 2)]] SamplerState sampPrefiltered : register(s5, space2);
[[vk::binding(12, 2)]] Texture2D<float4> texBrdfLut : register(t6, space2);
[[vk::binding(13, 2)]] SamplerState sampBrdfLut : register(s6, space2);
#endif

#if defined(MR_WATER_FP)
struct WaterClusterLight
{
    float4 positionRange;
    float4 directionType;
    float4 colorIntensity;
    float4 cone;
    float4 viewCenterRange;
};

struct WaterClusterParams
{
    uint lightCount;
    uint tilesX;
    uint tilesY;
    uint tileSize;
};

#if defined(MR_METAL)
[[vk::binding(7, 2)]] StructuredBuffer<WaterClusterLight> clusterLights : MR_METAL_PS_REG0;
[[vk::binding(8, 2)]] StructuredBuffer<uint> clusterCounts : MR_METAL_PS_REG1;
[[vk::binding(9, 2)]] StructuredBuffer<uint> clusterIndices : MR_METAL_PS_REG2;
[[vk::binding(10, 2)]] StructuredBuffer<WaterClusterParams> clusterParams : MR_METAL_PS_REG3;
#elif defined(MR_VULKAN)
[[vk::binding(7, 2)]] StructuredBuffer<WaterClusterLight> clusterLights;
[[vk::binding(8, 2)]] StructuredBuffer<uint> clusterCounts;
[[vk::binding(9, 2)]] StructuredBuffer<uint> clusterIndices;
[[vk::binding(10, 2)]] StructuredBuffer<WaterClusterParams> clusterParams;
#else
[[vk::binding(7, 2)]] StructuredBuffer<WaterClusterLight> clusterLights : register(t7, space2);
[[vk::binding(8, 2)]] StructuredBuffer<uint> clusterCounts : register(t8, space2);
[[vk::binding(9, 2)]] StructuredBuffer<uint> clusterIndices : register(t9, space2);
[[vk::binding(10, 2)]] StructuredBuffer<WaterClusterParams> clusterParams : register(t10, space2);
#endif

static const uint kWaterClusterMaxIndicesPerTile = 64u;
static const uint kWaterClusterOverflowBit = 0x80000000u;
static const uint kWaterClusterCountMask = 0x7fffffffu;
#endif

static const float PI = 3.14159265358979323846f;
static const float TWO_PI = 6.28318530717958647692f;
static const float WATER_F0 = 0.02f;

struct WaterVSInput
{
    [[vk::location(0)]] float2 cell : TEXCOORD0;
    [[vk::location(1)]] float2 level : TEXCOORD1;
};

struct WaterPSInput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
};

// Matches water::waveHeightAt in src/render/water.cpp field for field.
float waterLongWave(float2 p, float amp, float k, float2 dir, float2 perp,
    float advect, float time)
{
    if (amp <= 0.0)
    {
        return 0.0;
    }
    const float theta1 = dot(p, dir) * k - time * advect * k;
    const float theta2 = dot(p, perp) * (k * 1.7) - time * advect * k * 0.63;
    return amp * (0.7 * sin(theta1) + 0.3 * sin(theta2));
}

float3 waterWaveNormal(float2 p, float amp, float k, float2 dir, float2 perp,
    float advect, float time)
{
    if (amp <= 0.0)
    {
        return float3(0.0, 1.0, 0.0);
    }
    const float theta1 = dot(p, dir) * k - time * advect * k;
    const float theta2 = dot(p, perp) * (k * 1.7) - time * advect * k * 0.63;
    const float d1 = amp * 0.7 * k * cos(theta1);
    const float d2 = amp * 0.3 * (k * 1.7) * cos(theta2);
    return normalize(float3(-(d1 * dir.x + d2 * perp.x), 1.0,
        -(d1 * dir.y + d2 * perp.y)));
}

[shader("vertex")]
WaterPSInput VSMain(WaterVSInput input)
{
    WaterPSInput output;
    const float scale = frameVS.center.z;
    const float cellWorld = input.level.x * scale;
    const float2 worldXZ = frameVS.center.xy + input.cell * cellWorld;
    const float2 bounds = clamp(worldXZ, frameVS.bounds.xy, frameVS.bounds.zw);

    // Ring LOD attenuates the long-wave displacement to zero on coarse cells.
    const float lodFade = saturate((16.0 - cellWorld) / 12.0);
    const float amp = frameVS.waveA.y * lodFade;
    const float k = TWO_PI / max(frameVS.waveA.z, 0.5);
    const float2 dir = frameVS.advection.xy;
    const float2 perp = float2(-dir.y, dir.x);
    const float height = frameVS.waveA.x + waterLongWave(bounds, amp, k,
        dir, perp, frameVS.advection.z, frameVS.advection.w);

    const float3 worldPos = float3(bounds.x, height, bounds.y);
    output.worldPosition = worldPos;
    output.position = mul(frameVS.viewProjection, float4(worldPos, 1.0));
    return output;
}

float waterHeightAt(float x, float z)
{
    const float2 gx = (float2(x, z) - bodyPS.heightWorld.xy) * bodyPS.heightWorld.z;
    const float2 clamped = clamp(gx, float2(0.0), bodyPS.heightGrid.xy - 1.0);
    const float2 size = bodyPS.heightGrid.zw;
    const float2 base = floor(clamped);
    const float2 f = clamped - base;
    const float h00 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (base + float2(0.5, 0.5)) * size, 0.0).x;
    const float h10 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (base + float2(1.5, 0.5)) * size, 0.0).x;
    const float h01 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (base + float2(0.5, 1.5)) * size, 0.0).x;
    const float h11 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (base + float2(1.5, 1.5)) * size, 0.0).x;
    return lerp(lerp(h00, h10, f.x), lerp(h01, h11, f.x), f.y);
}

float fresnelSchlick(float cosTheta, float3 f0)
{
    const float f = pow(saturate(1.0 - cosTheta), 5.0);
    return f0.x + (1.0 - f0.x) * f;
}

float distributionGGX(float3 n, float3 h, float roughness)
{
    const float a = max(roughness * roughness, 0.0025);
    const float a2 = a * a;
    const float nDotH = max(dot(n, h), 0.0);
    const float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1.0e-5);
}

float geometrySmith(float3 n, float3 v, float3 l, float roughness)
{
    const float r = roughness + 1.0;
    const float k = (r * r) / 8.0;
    const float nDotV = max(dot(n, v), 0.0);
    const float nDotL = max(dot(n, l), 0.0);
    const float gv = nDotV / (nDotV * (1.0 - k) + k);
    const float gl = nDotL / (nDotL * (1.0 - k) + k);
    return gv * gl;
}

float3 fresnelSchlickVec(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(saturate(1.0 - cosTheta), 5.0);
}

float punctualDistanceAttenuation(float distance, float range)
{
    if (range <= 0.0)
    {
        return 1.0;
    }
    const float x = saturate(1.0 - distance / range);
    return x * x;
}

float punctualSpotAttenuation(float cosAngle, float innerConeCos, float outerConeCos)
{
    const float span = max(innerConeCos - outerConeCos, 1.0e-4);
    const float t = saturate((cosAngle - outerConeCos) / span);
    return t * t * (3.0 - 2.0 * t);
}

float3 shadeDirectLight(float3 shadingNormal, float3 toView, float3 toLight,
    float3 radiance, float shadow, float3 baseColor, float roughness, float3 f0)
{
    const float3 halfVector = normalize(toView + toLight);
    const float nDotL = saturate(dot(shadingNormal, toLight));
    const float nDotV = max(dot(shadingNormal, toView), 1.0e-5);
    const float3 fresnel = fresnelSchlickVec(saturate(dot(halfVector, toView)), f0);
    const float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    const float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);
    const float3 specular = (ndf * geometry * fresnel) /
        max(4.0 * nDotV * nDotL, 1.0e-4);
    return ((1.0 - fresnel) * baseColor / PI + specular) * radiance * nDotL * shadow;
}

float sampleCascadeShadow(float3 worldPosition, uint cascade)
{
    const float4 params = framePS.cascadeShadowParams[cascade];
    if (params.w < 0.5)
    {
        return 1.0;
    }
    const float3 offsetPosition = worldPosition + float3(0.0, params.y, 0.0);
    const float4 shadowClip = mul(framePS.cascadeLightViewProjection[cascade],
        float4(offsetPosition, 1.0));
    const float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    if (shadowNdc.x < -1.0 || shadowNdc.x > 1.0 ||
        shadowNdc.y < -1.0 || shadowNdc.y > 1.0 ||
        shadowNdc.z < 0.0 || shadowNdc.z > 1.0)
    {
        return 1.0;
    }
    const float2 shadowUv = float2(shadowNdc.x * 0.5 + 0.5, 0.5 - shadowNdc.y * 0.5);
    const float receiverDepth = shadowNdc.z - params.x;
    const float radius = params.z;
    const float2 texel = framePS.cascadeTexel[cascade].xx;
    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            const float2 uv = saturate(shadowUv + float2(x, y) * texel * radius);
            const float storedDepth = MR_SAMPLE_LEVEL(texShadow, sampShadow,
                float3(uv, float(cascade)), 0.0);
            visibility += receiverDepth <= storedDepth ? 1.0 : 0.0;
        }
    }
    return visibility * (1.0 / 9.0);
}

float waterDirectionalShadow(float3 worldPosition)
{
    if ((uint(bodyPS.waterLevel.w + 0.5) & 32u) == 0u ||
        framePS.shadowParams.w < 0.5)
    {
        return 1.0;
    }
    if (framePS.cascadeParams.x > 1.5)
    {
        const uint count = uint(framePS.cascadeParams.x);
        const float viewDepth = -(mul(framePS.cascadeCameraView,
            float4(worldPosition, 1.0)).z);
        uint cascade = 0u;
        [unroll] for (uint index = 0u; index < 4u; ++index)
        {
            if (index < count && viewDepth > framePS.cascadeTexel[index].z)
            {
                cascade = index + 1u;
            }
        }
        cascade = min(cascade, count - 1u);
        float shadow = sampleCascadeShadow(worldPosition, cascade);
        const float blend = framePS.cascadeParams.y;
        if (blend > 0.0 && cascade + 1u < count)
        {
            const float splitNear = cascade == 0u
                ? framePS.cascadeParams.z
                : framePS.cascadeTexel[cascade - 1u].z;
            const float splitFar = framePS.cascadeTexel[cascade].z;
            const float band = blend * max(splitFar - splitNear, 0.0);
            if (band > 1.0e-5 && viewDepth > splitFar - band)
            {
                const float t = saturate((viewDepth - (splitFar - band)) / band);
                shadow = lerp(shadow,
                    sampleCascadeShadow(worldPosition, cascade + 1u), t);
            }
        }
        return shadow;
    }

    const float3 offsetPosition = worldPosition + float3(0.0, framePS.shadowParams.y, 0.0);
    const float4 shadowClip = mul(framePS.lightViewProjection,
        float4(offsetPosition, 1.0));
    const float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    if (shadowNdc.x < -1.0 || shadowNdc.x > 1.0 ||
        shadowNdc.y < -1.0 || shadowNdc.y > 1.0 ||
        shadowNdc.z < 0.0 || shadowNdc.z > 1.0)
    {
        return 1.0;
    }
    const float2 shadowUv = float2(shadowNdc.x * 0.5 + 0.5, 0.5 - shadowNdc.y * 0.5);
    const float receiverDepth = shadowNdc.z - framePS.shadowParams.x;
    const float2 texel = framePS.shadowTexel.xx * framePS.shadowParams.z;
    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            const float2 uv = saturate(shadowUv + float2(x, y) * texel);
            const float storedDepth = MR_SAMPLE_LEVEL(texShadow, sampShadow,
                float3(uv, 0.0), 0.0);
            visibility += receiverDepth <= storedDepth ? 1.0 : 0.0;
        }
    }
    return visibility * (1.0 / 9.0);
}

[shader("fragment")]
float4 PSMain(WaterPSInput input) : SV_Target
{
    const float3 worldPos = input.worldPosition;
    const float2 screenUv = input.position.xy * framePS.screenParams.xy;
    const uint flags = uint(bodyPS.waterLevel.w + 0.5);
    const float time = bodyPS.waveParams.w;
    const float level = bodyPS.waterLevel.x;
    const float k = TWO_PI / max(bodyPS.waveParams.y, 0.5);
    const float2 dir = bodyPS.waveAdvection.xy;
    const float2 perp = float2(-dir.y, dir.x);
    const float amp = (flags & 1u) != 0u ? bodyPS.waveParams.x : 0.0;

    // Soft shoreline / building-intersection band from the pre-water depth copy.
    const float sceneDepth = MR_SAMPLE_LEVEL(texDepthCopy, sampDepthCopy, screenUv, 0.0).x;
    const float waterViewDepth = -(mul(framePS.cascadeCameraView,
        float4(worldPos, 1.0)).z);
    const float softEdge = saturate((sceneDepth - waterViewDepth) / 0.25);
    if (softEdge < 0.01)
    {
        discard;
    }

    // Analytic long-wave normal plus procedural detail and rain ripples.
    float3 normal = waterWaveNormal(worldPos.xz, amp, k, dir, perp,
        bodyPS.waveAdvection.z, time);
    if (amp > 0.0)
    {
        const float2 advected = worldPos.xz - bodyPS.waveAdvection.xy * time * 0.4;
        const float d1 = cos(advected.x * 1.7 + advected.y * 0.9 + time * 1.6) * 0.045;
        const float d2 = sin(advected.y * 2.3 - advected.x * 0.7 - time * 1.1) * 0.045;
        normal = normalize(normal + float3(d1, 0.0, d2));
    }
    const float rain = saturate(framePS.fogWeather.rainSnow.x);
    if (rain > 0.0)
    {
        const float2 cell = frac(worldPos.xz * 0.75) - 0.5;
        const float radius = length(cell);
        const float ripple = sin(radius * 44.0 - time * 13.0) *
            exp(-radius * 6.0) * 0.18 * rain;
        normal = normalize(normal + float3(cell.x * ripple, 0.0, cell.y * ripple));
    }

    const float bed = bodyPS.waveAdvection.w > 0.5
        ? waterHeightAt(worldPos.x, worldPos.z)
        : bodyPS.waterExtra.w;
    const float columnDepth = max(level - bed, 0.0);
    const float absorption = bodyPS.waterLevel.y;
    const float transmittance = exp(-absorption * columnDepth);
    const float3 bodyColor = lerp(bodyPS.deepColor.rgb,
        bodyPS.shallowColor.rgb, transmittance);

    const float roughness = clamp(0.04 + bodyPS.waterLevel.z * 0.92, 0.04, 1.0);
    const float3 toView = normalize(framePS.cameraPosition.xyz - worldPos);
    const float viewCosine = saturate(dot(normal, toView));
    const float3 f0 = float3(WATER_F0, WATER_F0, WATER_F0);
    const float fresnel = fresnelSchlick(viewCosine, f0);

    const float3 preColor = MR_SAMPLE_LEVEL(texColorCopy, sampColorCopy,
        screenUv, 0.0).rgb;
    float3 transmitted = preColor * transmittance +
        bodyColor * (1.0 - transmittance);
    if ((flags & 8u) != 0u && bodyPS.waterExtra.x > 0.0)
    {
        const float2 offset = normal.xz * bodyPS.waterExtra.x * 0.035;
        const float2 refrUv = screenUv + offset;
        if (refrUv.x >= 0.0 && refrUv.x <= 1.0 &&
            refrUv.y >= 0.0 && refrUv.y <= 1.0)
        {
            const float refrDepth = MR_SAMPLE_LEVEL(texDepthCopy, sampDepthCopy,
                refrUv, 0.0).x;
            if (refrDepth < framePS.screenParams.z * 0.999)
            {
                const float3 refrColor = MR_SAMPLE_LEVEL(texColorCopy, sampColorCopy,
                    refrUv, 0.0).rgb;
                transmitted = refrColor * transmittance +
                    bodyColor * (1.0 - transmittance);
            }
        }
    }

    float3 reflected = framePS.skyAmbient.rgb;
    if (framePS.iblParams.x > 0.5)
    {
        const float3 reflectionDir = reflect(-toView, normal);
        const float mip = roughness * framePS.iblParams.y;
        reflected = MR_SAMPLE_LEVEL(texPrefiltered, sampPrefiltered,
            reflectionDir, mip).rgb;
    }
    if ((flags & 16u) != 0u)
    {
        // Low-sample screen-space reflection against the pre-water colour copy;
        // misses keep the IBL reflection above. No reflection camera or RT.
        const float3 viewRay = reflect(-toView, normal);
        const float4 projected = mul(framePS.cascadeCameraView,
            float4(viewRay, 0.0));
        const float2 stepUv = projected.xy * framePS.screenParams.xy * 0.012;
        [unroll] for (uint step = 1u; step <= 8u; ++step)
        {
            const float2 sampleUv = screenUv + stepUv * float(step);
            if (sampleUv.x < 0.0 || sampleUv.x > 1.0 ||
                sampleUv.y < 0.0 || sampleUv.y > 1.0)
            {
                break;
            }
            const float hitDepth = MR_SAMPLE_LEVEL(texDepthCopy, sampDepthCopy,
                sampleUv, 0.0).x;
            if (hitDepth < framePS.screenParams.z * 0.999 &&
                hitDepth > waterViewDepth - 2.0)
            {
                reflected = MR_SAMPLE_LEVEL(texColorCopy, sampColorCopy,
                    sampleUv, 0.0).rgb;
                break;
            }
        }
    }

    float3 color = lerp(transmitted, reflected, fresnel);

    const float shadow = waterDirectionalShadow(worldPos);
    const float3 radiance = framePS.lightColor.rgb * framePS.lightDirectionIntensity.w;
    const float3 toLight = normalize(-framePS.lightDirectionIntensity.xyz);
    float3 direct = shadeDirectLight(normal, toView, toLight, radiance, shadow,
        bodyColor * (1.0 - fresnel), roughness, f0);

    const uint lightCount = uint(lightsPS.counts.x + 0.5);
    for (uint index = 0u; index < lightCount; ++index)
    {
        const SceneLightPS light = lightsPS.lights[index];
        float3 punctualToLight;
        float3 punctualRadiance;
        if (light.directionType.w < 0.5)
        {
            punctualToLight = normalize(-light.directionType.xyz);
            punctualRadiance = light.colorIntensity.rgb * light.colorIntensity.w;
        }
        else
        {
            const float3 offset = light.positionRange.xyz - worldPos;
            const float distanceToLight = length(offset);
            punctualToLight = offset / max(distanceToLight, 1.0e-4);
            punctualRadiance = light.colorIntensity.rgb * (light.colorIntensity.w *
                punctualDistanceAttenuation(distanceToLight, light.positionRange.w));
            if (light.directionType.w > 1.5)
            {
                punctualRadiance *= punctualSpotAttenuation(
                    dot(light.directionType.xyz, -punctualToLight),
                    light.cone.x, light.cone.y);
            }
        }
        direct += shadeDirectLight(normal, toView, punctualToLight,
            punctualRadiance, 1.0, bodyColor * (1.0 - fresnel), roughness, f0);
    }

#if defined(MR_WATER_FP)
    if (clusterParams[0].tilesX > 0u && clusterParams[0].tilesY > 0u)
    {
        const uint tileSize = max(clusterParams[0].tileSize, 1u);
        const uint2 pixel = uint2(uint(max(input.position.x, 0.0)),
            uint(max(input.position.y, 0.0)));
        const uint tile = min(pixel.y / tileSize, clusterParams[0].tilesY - 1u) *
            clusterParams[0].tilesX +
            min(pixel.x / tileSize, clusterParams[0].tilesX - 1u);
        const uint packed = clusterCounts[tile];
        const bool overflow = (packed & kWaterClusterOverflowBit) != 0u;
        const uint clusteredCount = overflow
            ? clusterParams[0].lightCount
            : (packed & kWaterClusterCountMask);
        for (uint entry = 0u; entry < clusteredCount; ++entry)
        {
            const uint lightIndex = overflow
                ? entry
                : clusterIndices[tile * kWaterClusterMaxIndicesPerTile + entry];
            const WaterClusterLight light = clusterLights[lightIndex];
            const float3 offset = light.positionRange.xyz - worldPos;
            const float distanceToLight = length(offset);
            const float3 punctualToLight = offset / max(distanceToLight, 1.0e-4);
            float3 punctualRadiance = light.colorIntensity.rgb *
                (light.colorIntensity.w *
                    punctualDistanceAttenuation(distanceToLight, light.positionRange.w));
            if (light.directionType.w > 1.5)
            {
                punctualRadiance *= punctualSpotAttenuation(
                    dot(light.directionType.xyz, -punctualToLight),
                    light.cone.x, light.cone.y);
            }
            direct += shadeDirectLight(normal, toView, punctualToLight,
                punctualRadiance, 1.0, bodyColor * (1.0 - fresnel), roughness, f0);
        }
    }
#endif

    float3 ambient;
    if (framePS.iblParams.x > 0.5)
    {
        const float3 irradiance = MR_SAMPLE(texIrradiance, sampIrradiance, normal).rgb;
        const float2 brdf = MR_SAMPLE(texBrdfLut, sampBrdfLut,
            float2(viewCosine, roughness)).rg;
        ambient = (1.0 - fresnel) * bodyColor * irradiance +
            reflected * (f0 * brdf.x + brdf.y);
    }
    else
    {
        const float3 ambientIrradiance = lerp(framePS.groundAmbient.rgb,
            framePS.skyAmbient.rgb, 0.5 + 0.5 * normal.y);
        ambient = (1.0 - fresnel) * bodyColor * ambientIrradiance +
            reflected * fresnel;
    }
    color += direct + ambient;

    float foam = 0.0;
    if ((flags & 4u) != 0u && bodyPS.waterExtra.y > 0.0)
    {
        const float band = 1.0 - saturate(columnDepth / bodyPS.waterExtra.y);
        const float crest = 0.65 + 0.35 * sin(dot(worldPos.xz, dir) * 1.3 - time * 2.0);
        foam = saturate(band * crest * bodyPS.waterExtra.z + rain * 0.12 * band);
        color = lerp(color, float3(0.92, 0.96, 0.98), foam);
    }

    if (framePS.debugParams.x > 0.5)
    {
        return float4(lerp(bodyPS.deepColor.rgb, bodyPS.shallowColor.rgb,
            transmittance) + normal * 0.12 + foam * 0.4, 1.0);
    }

    color = mrApplyFog(color, framePS.cameraPosition.xyz, worldPos,
        framePS.fogWeather);
    return float4(color, softEdge);
}
