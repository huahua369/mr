// Terrain shades with two fragment uniform buffers, one fewer than the scene
// family, so its Metal storage buffers start at buffer(2). Must precede the
// mr_shared.slang include that expands the Metal register aliases.
#define MR_METAL_PS_SB_BASE 2
#include "terrain_common.slang"

// M22 terrain stage. The vertex stage samples the R32F height map, displaces
// the fixed ring clipmap grid and morphs the outer band toward the coarser
// ring; the fragment stage blends four splat layers, shades them with the same
// directional CSM, point/spot and IBL model the scene uses, and participates
// in SSAO through its own prepass entry in terrain_prepass.slang.

// Fragment-side view of the four cluster buffers built by cluster_build.slang.
// The fourteen samplers occupy t0..t13, so the storage buffers start at t14
// instead of t16 the scene stages use. The struct layouts match
// cluster_shade.slang field for field.
#if defined(MR_TERRAIN_FP)
struct TerrainClusterLight
{
    float4 positionRange;
    float4 directionType;
    float4 colorIntensity;
    float4 cone;
    float4 viewCenterRange;
};

struct TerrainClusterParams
{
    uint lightCount;
    uint tilesX;
    uint tilesY;
    uint tileSize;
};

#if defined(MR_METAL)
[[vk::binding(14, 2)]]
StructuredBuffer<TerrainClusterLight> clusterLights : MR_METAL_PS_REG0;
[[vk::binding(15, 2)]]
StructuredBuffer<uint> clusterCounts : MR_METAL_PS_REG1;
[[vk::binding(16, 2)]]
StructuredBuffer<uint> clusterIndices : MR_METAL_PS_REG2;
[[vk::binding(17, 2)]]
StructuredBuffer<TerrainClusterParams> clusterParams : MR_METAL_PS_REG3;
#elif defined(MR_VULKAN)
[[vk::binding(14, 2)]]
StructuredBuffer<TerrainClusterLight> clusterLights;
[[vk::binding(15, 2)]]
StructuredBuffer<uint> clusterCounts;
[[vk::binding(16, 2)]]
StructuredBuffer<uint> clusterIndices;
[[vk::binding(17, 2)]]
StructuredBuffer<TerrainClusterParams> clusterParams;
#else
[[vk::binding(14, 2)]]
StructuredBuffer<TerrainClusterLight> clusterLights : register(t14, space2);
[[vk::binding(15, 2)]]
StructuredBuffer<uint> clusterCounts : register(t15, space2);
[[vk::binding(16, 2)]]
StructuredBuffer<uint> clusterIndices : register(t16, space2);
[[vk::binding(17, 2)]]
StructuredBuffer<TerrainClusterParams> clusterParams : register(t17, space2);
#endif

static const uint kTerrainClusterMaxIndicesPerTile = 64u;
static const uint kTerrainClusterOverflowBit = 0x80000000u;
static const uint kTerrainClusterCountMask = 0x7fffffffu;

uint terrainClusterTileIndex(float2 position, TerrainClusterParams params)
{
    const uint tileSize = max(params.tileSize, 1u);
    const uint2 pixel = uint2(uint(max(position.x, 0.0)), uint(max(position.y, 0.0)));
    const uint x = min(pixel.x / tileSize, params.tilesX - 1u);
    const uint y = min(pixel.y / tileSize, params.tilesY - 1u);
    return y * params.tilesX + x;
}
#endif

// Screen-space ambient occlusion buffer: four-float header then one factor per
// pixel. Same layout as scene_shade.slang; legacy starts at t14 (slot 0) and
// the Forward+ family follows the four cluster buffers at t18 (slot 4).
#if defined(MR_TERRAIN_AO)
#if defined(MR_TERRAIN_FP)
#if defined(MR_METAL)
[[vk::binding(18, 2)]]
StructuredBuffer<float> screenAOBuffer : MR_METAL_PS_REG4;
#elif defined(MR_VULKAN)
[[vk::binding(18, 2)]]
StructuredBuffer<float> screenAOBuffer;
#else
[[vk::binding(18, 2)]]
StructuredBuffer<float> screenAOBuffer : register(t18, space2);
#endif
#else
#if defined(MR_METAL)
[[vk::binding(14, 2)]]
StructuredBuffer<float> screenAOBuffer : MR_METAL_PS_REG0;
#elif defined(MR_VULKAN)
[[vk::binding(14, 2)]]
StructuredBuffer<float> screenAOBuffer;
#else
[[vk::binding(14, 2)]]
StructuredBuffer<float> screenAOBuffer : register(t14, space2);
#endif
#endif

float terrainScreenAo(float2 pixel)
{
    const uint aoWidth = uint(screenAOBuffer[0]);
    const uint aoHeight = uint(screenAOBuffer[1]);
    if (aoWidth == 0u || aoHeight == 0u)
    {
        return 1.0;
    }
    const uint aoX = uint(clamp(pixel.x, 0.0, float(aoWidth) - 0.5));
    const uint aoY = uint(clamp(pixel.y, 0.0, float(aoHeight) - 0.5));
    return screenAOBuffer[4u + aoY * aoWidth + aoX];
}
#endif

// Vertex stage resources: the height map lives in the vertex resource set
// (space0 on D3D12, set0 on Vulkan) and occupies its first sampler slot.
#if defined(MR_VULKAN)
[[vk::binding(0, 0)]]
Sampler2D<float> texHeightVS;
#else
[[vk::binding(0, 0)]]
Texture2D<float> texHeightVS : register(t0, space0);
[[vk::binding(1, 0)]]
SamplerState sampHeightVS : register(s0, space0);
#endif

[[vk::binding(0, 1)]]
ConstantBuffer<TerrainFrameVS> frameVS : register(b0, space1);

float terrainSampleHeightVS(float x, float z)
{
    const float gx = clamp((x - frameVS.heightWorld.x) * frameVS.heightWorld.z,
        0.0, frameVS.heightInfo.x - 1.0);
    const float gz = clamp((z - frameVS.heightWorld.y) * frameVS.heightWorld.z,
        0.0, frameVS.heightInfo.y - 1.0);
    const int ix = int(floor(gx));
    const int iz = int(floor(gz));
    const float fx = gx - float(ix);
    const float fz = gz - float(iz);
    const float2 size = frameVS.heightInfo.zw;
    const float h00 = MR_SAMPLE_LEVEL(texHeightVS, sampHeightVS,
        (float2(ix, iz) + 0.5) * size, 0.0);
    const float h10 = MR_SAMPLE_LEVEL(texHeightVS, sampHeightVS,
        (float2(ix + 1, iz) + 0.5) * size, 0.0);
    const float h01 = MR_SAMPLE_LEVEL(texHeightVS, sampHeightVS,
        (float2(ix, iz + 1) + 0.5) * size, 0.0);
    const float h11 = MR_SAMPLE_LEVEL(texHeightVS, sampHeightVS,
        (float2(ix + 1, iz + 1) + 0.5) * size, 0.0);
    const float top = lerp(h00, h10, fx);
    const float bottom = lerp(h01, h11, fx);
    return lerp(top, bottom, fz);
}

[shader("vertex")]
TerrainVSOutput VSMain(TerrainVSInput input)
{
    // center.z carries the lod_bias base-cell scale applied to every ring.
    const float cellSize = input.level.x * frameVS.center.z;
    const float outerCells = input.level.y;
    const float2 cell = terrainMorphedCell(input.cell, outerCells);
    const float2 worldXZ = frameVS.center.xy + cell * cellSize;
    const float height = terrainSampleHeightVS(worldXZ.x, worldXZ.y);

    // Finite-difference normal in world space, still from the height texture;
    // the fragment stage recomputes a sharper normal for shading.
    const float eps = max(frameVS.heightWorld.w * 0.5, 1.0e-4);
    const float hLeft = terrainSampleHeightVS(worldXZ.x - eps, worldXZ.y);
    const float hRight = terrainSampleHeightVS(worldXZ.x + eps, worldXZ.y);
    const float hDown = terrainSampleHeightVS(worldXZ.x, worldXZ.y - eps);
    const float hUp = terrainSampleHeightVS(worldXZ.x, worldXZ.y + eps);
    const float dhdx = (hRight - hLeft) / (2.0 * eps);
    const float dhdz = (hUp - hDown) / (2.0 * eps);

    TerrainVSOutput output;
    output.worldPosition = float3(worldXZ.x, height, worldXZ.y);
    output.worldNormal = normalize(float3(-dhdx, 1.0, -dhdz));
    output.position = mul(frameVS.viewProjection, float4(output.worldPosition, 1.0));
    return output;
}

// Fragment stage.
struct TerrainFramePS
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
    float4 terrainWorld;
    float4 splatParams;
    float4 layerTiling[4];
    float4 layerInfo[4];
    float4 heightGrid;
    // M23 fog and weather block, appended after every frozen terrain field.
    FogWeatherBlock fogWeather;
};

[[vk::binding(0, 3)]]
ConstantBuffer<TerrainFramePS> framePS : register(b0, space3);

[[vk::binding(1, 3)]]
ConstantBuffer<SceneLightsPS> lightsPS : register(b1, space3);

// Fragment sampler table, fourteen dense slots in the order the renderer
// binds: 4 albedo, 4 normal, splat, height, shadow, irradiance, prefiltered,
// brdf LUT. SDL_GPU's Vulkan branch uses one combined sampler per slot; the
// DXIL branch uses a texture and a sampler at the matching t/s index.
#if defined(MR_VULKAN)
[[vk::binding(0, 2)]] Sampler2D<float4> texAlbedo0;
[[vk::binding(1, 2)]] Sampler2D<float4> texAlbedo1;
[[vk::binding(2, 2)]] Sampler2D<float4> texAlbedo2;
[[vk::binding(3, 2)]] Sampler2D<float4> texAlbedo3;
[[vk::binding(4, 2)]] Sampler2D<float4> texNormal0;
[[vk::binding(5, 2)]] Sampler2D<float4> texNormal1;
[[vk::binding(6, 2)]] Sampler2D<float4> texNormal2;
[[vk::binding(7, 2)]] Sampler2D<float4> texNormal3;
[[vk::binding(8, 2)]] Sampler2D<float4> texSplat;
[[vk::binding(9, 2)]] Sampler2D<float> texHeight;
[[vk::binding(10, 2)]] Sampler2DArray<float> texShadow;
[[vk::binding(11, 2)]] SamplerCube<float4> texIrradiance;
[[vk::binding(12, 2)]] SamplerCube<float4> texPrefiltered;
[[vk::binding(13, 2)]] Sampler2D<float4> texBrdfLut;
#else
[[vk::binding(0, 2)]] Texture2D<float4> texAlbedo0 : register(t0, space2);
[[vk::binding(1, 2)]] SamplerState sampAlbedo0 : register(s0, space2);
[[vk::binding(2, 2)]] Texture2D<float4> texAlbedo1 : register(t1, space2);
[[vk::binding(3, 2)]] SamplerState sampAlbedo1 : register(s1, space2);
[[vk::binding(4, 2)]] Texture2D<float4> texAlbedo2 : register(t2, space2);
[[vk::binding(5, 2)]] SamplerState sampAlbedo2 : register(s2, space2);
[[vk::binding(6, 2)]] Texture2D<float4> texAlbedo3 : register(t3, space2);
[[vk::binding(7, 2)]] SamplerState sampAlbedo3 : register(s3, space2);
[[vk::binding(8, 2)]] Texture2D<float4> texNormal0 : register(t4, space2);
[[vk::binding(9, 2)]] SamplerState sampNormal0 : register(s4, space2);
[[vk::binding(10, 2)]] Texture2D<float4> texNormal1 : register(t5, space2);
[[vk::binding(11, 2)]] SamplerState sampNormal1 : register(s5, space2);
[[vk::binding(12, 2)]] Texture2D<float4> texNormal2 : register(t6, space2);
[[vk::binding(13, 2)]] SamplerState sampNormal2 : register(s6, space2);
[[vk::binding(14, 2)]] Texture2D<float4> texNormal3 : register(t7, space2);
[[vk::binding(15, 2)]] SamplerState sampNormal3 : register(s7, space2);
[[vk::binding(16, 2)]] Texture2D<float4> texSplat : register(t8, space2);
[[vk::binding(17, 2)]] SamplerState sampSplat : register(s8, space2);
[[vk::binding(18, 2)]] Texture2D<float> texHeight : register(t9, space2);
[[vk::binding(19, 2)]] SamplerState sampHeight : register(s9, space2);
[[vk::binding(20, 2)]] Texture2DArray<float> texShadow : register(t10, space2);
[[vk::binding(21, 2)]] SamplerState sampShadow : register(s10, space2);
[[vk::binding(22, 2)]] TextureCube<float4> texIrradiance : register(t11, space2);
[[vk::binding(23, 2)]] SamplerState sampIrradiance : register(s11, space2);
[[vk::binding(24, 2)]] TextureCube<float4> texPrefiltered : register(t12, space2);
[[vk::binding(25, 2)]] SamplerState sampPrefiltered : register(s12, space2);
[[vk::binding(26, 2)]] Texture2D<float4> texBrdfLut : register(t13, space2);
[[vk::binding(27, 2)]] SamplerState sampBrdfLut : register(s13, space2);
#endif

static const float PI = 3.14159265359;

// The fragment stage samples the same height grid the vertex stage displaced.
// heightGrid is (heightWidth, heightHeight, 1/spacing, spacing).
float terrainHeightAt(float x, float z)
{
    const float width = framePS.heightGrid.x;
    const float height = framePS.heightGrid.y;
    const float invSpacing = framePS.heightGrid.z;
    const float gx = clamp((x - framePS.terrainWorld.x) * invSpacing, 0.0, width - 1.0);
    const float gz = clamp((z - framePS.terrainWorld.y) * invSpacing, 0.0, height - 1.0);
    const int ix = int(floor(gx));
    const int iz = int(floor(gz));
    const float fx = gx - float(ix);
    const float fz = gz - float(iz);
    const float2 size = float2(1.0 / width, 1.0 / height);
    const float h00 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (float2(ix, iz) + 0.5) * size, 0.0);
    const float h10 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (float2(ix + 1, iz) + 0.5) * size, 0.0);
    const float h01 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (float2(ix, iz + 1) + 0.5) * size, 0.0);
    const float h11 = MR_SAMPLE_LEVEL(texHeight, sampHeight,
        (float2(ix + 1, iz + 1) + 0.5) * size, 0.0);
    return lerp(lerp(h00, h10, fx), lerp(h01, h11, fx), fz);
}

float distributionGGX(float3 normal, float3 halfVector, float roughness)
{
    const float a = roughness * roughness;
    const float a2 = a * a;
    const float nDotH = saturate(dot(normal, halfVector));
    const float denominator = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denominator * denominator, 1.0e-7);
}

float geometrySchlickGGX(float nDotV, float roughness)
{
    const float k = roughness * roughness * 0.5;
    return nDotV / max(nDotV * (1.0 - k) + k, 1.0e-7);
}

float geometrySmith(float3 normal, float3 toView, float3 toLight, float roughness)
{
    return geometrySchlickGGX(saturate(dot(normal, toView)), roughness) *
        geometrySchlickGGX(saturate(dot(normal, toLight)), roughness);
}

float3 fresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 fresnelSchlickRoughness(float cosTheta, float3 f0, float roughness)
{
    return f0 + (max(float3(1.0 - roughness), f0) - f0) * pow(1.0 - cosTheta, 5.0);
}

float punctualDistanceAttenuation(float distance, float range)
{
    const float distanceSquared = max(distance * distance, 1.0e-6);
    float attenuation = 1.0 / distanceSquared;
    if (range > 0.0)
    {
        const float window = saturate(1.0 - pow(distance / range, 4.0));
        attenuation *= window * window;
    }
    return attenuation;
}

float punctualSpotAttenuation(float cosAngle, float innerConeCos, float outerConeCos)
{
    const float span = max(innerConeCos - outerConeCos, 1.0e-4);
    const float t = saturate((cosAngle - outerConeCos) / span);
    return t * t * (3.0 - 2.0 * t);
}

float3 shadeDirectLight(float3 shadingNormal, float3 toView, float3 toLight,
    float3 radiance, float shadow, float3 baseColor, float metallic,
    float roughness, float3 f0)
{
    const float3 halfVector = normalize(toView + toLight);
    const float nDotL = saturate(dot(shadingNormal, toLight));
    const float nDotV = max(dot(shadingNormal, toView), 1.0e-5);
    const float3 fresnel = fresnelSchlick(saturate(dot(halfVector, toView)), f0);
    const float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    const float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);
    const float3 specular = (ndf * geometry * fresnel) /
        max(4.0 * nDotV * nDotL, 1.0e-4);
    const float3 diffuseWeight = (1.0 - fresnel) * (1.0 - metallic);
    return (diffuseWeight * baseColor / PI + specular) * radiance * nDotL * shadow;
}

float sampleCascadeShadow(float3 worldPosition, float3 geometricNormal, uint cascade)
{
    const float4 params = framePS.cascadeShadowParams[cascade];
    if (params.w < 0.5)
    {
        return 1.0;
    }
    const float3 toLight = -framePS.lightDirectionIntensity.xyz;
    const float3 offsetDirection = dot(geometricNormal, toLight) < 0.0
        ? -geometricNormal
        : geometricNormal;
    const float3 offsetPosition = worldPosition + offsetDirection * params.y;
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
    const float layer = float(cascade);
    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            const float2 uv = saturate(shadowUv + float2(x, y) * texel * radius);
            const float storedDepth = MR_SAMPLE_LEVEL(texShadow, sampShadow,
                float3(uv, layer), 0.0);
            visibility += receiverDepth <= storedDepth ? 1.0 : 0.0;
        }
    }
    return visibility * (1.0 / 9.0);
}

float sampleDirectionalShadow(float3 worldPosition, float3 geometricNormal)
{
    if (framePS.shadowParams.w < 0.5)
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
        float shadow = sampleCascadeShadow(worldPosition, geometricNormal, cascade);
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
                    sampleCascadeShadow(worldPosition, geometricNormal, cascade + 1u), t);
            }
        }
        return shadow;
    }

    const float3 toLight = -framePS.lightDirectionIntensity.xyz;
    const float3 offsetDirection = dot(geometricNormal, toLight) < 0.0
        ? -geometricNormal
        : geometricNormal;
    const float3 offsetPosition = worldPosition + offsetDirection * framePS.shadowParams.y;
    const float4 shadowClip = mul(framePS.lightViewProjection, float4(offsetPosition, 1.0));
    const float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    if (shadowNdc.x < -1.0 || shadowNdc.x > 1.0 ||
        shadowNdc.y < -1.0 || shadowNdc.y > 1.0 ||
        shadowNdc.z < 0.0 || shadowNdc.z > 1.0)
    {
        return 1.0;
    }
    const float2 shadowUv = float2(shadowNdc.x * 0.5 + 0.5, 0.5 - shadowNdc.y * 0.5);
    const float receiverDepth = shadowNdc.z - framePS.shadowParams.x;
    const float radius = framePS.shadowParams.z;
    const float2 texel = framePS.shadowTexel.xx;
    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            const float2 uv = saturate(shadowUv + float2(x, y) * texel * radius);
            const float storedDepth = MR_SAMPLE_LEVEL(texShadow, sampShadow,
                float3(uv, 0.0), 0.0);
            visibility += receiverDepth <= storedDepth ? 1.0 : 0.0;
        }
    }
    return visibility * (1.0 / 9.0);
}

struct TerrainPSInput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float3 worldNormal : TEXCOORD1;
};

[shader("fragment")]
float4 PSMain(TerrainPSInput input) : SV_Target
{
    const float3 worldPos = input.worldPosition;
    const float spacing = framePS.heightGrid.w;
    const float eps = max(spacing * 0.5, 1.0e-4);
    const float hLeft = terrainHeightAt(worldPos.x - eps, worldPos.z);
    const float hRight = terrainHeightAt(worldPos.x + eps, worldPos.z);
    const float hDown = terrainHeightAt(worldPos.x, worldPos.z - eps);
    const float hUp = terrainHeightAt(worldPos.x, worldPos.z + eps);
    const float3 tangent = normalize(float3(2.0 * eps, hRight - hLeft, 0.0));
    const float3 bitangent = normalize(float3(0.0, hUp - hDown, 2.0 * eps));
    const float3 geometricNormal = normalize(cross(bitangent, tangent));

    const float2 extent = max(framePS.terrainWorld.zw, float2(1.0e-6));
    const float2 splatUv = clamp(
        (worldPos.xz - framePS.terrainWorld.xy) / extent, float2(0.0), float2(1.0));
    float4 weights = MR_SAMPLE(texSplat, sampSplat, splatUv);
    const uint layerCount = uint(framePS.splatParams.z + 0.5);
    weights.x = layerCount > 0u ? max(weights.x, 0.0) : 0.0;
    weights.y = layerCount > 1u ? max(weights.y, 0.0) : 0.0;
    weights.z = layerCount > 2u ? max(weights.z, 0.0) : 0.0;
    weights.w = layerCount > 3u ? max(weights.w, 0.0) : 0.0;
    const float weightSum = weights.x + weights.y + weights.z + weights.w;
    weights = weightSum > 1.0e-6 ? weights / weightSum : float4(1.0, 0.0, 0.0, 0.0);

    float3 baseColor = float3(0.0, 0.0, 0.0);
    float3 tangentNormal = float3(0.0, 0.0, 0.0);
    float roughness = 0.0;

    if (weights.x > 0.0)
    {
        const float2 uv = worldPos.xz / framePS.layerTiling[0].xy;
        baseColor += weights.x * MR_SAMPLE(texAlbedo0, sampAlbedo0, uv).rgb;
        const float3 n = framePS.layerInfo[0].y > 0.5
            ? MR_SAMPLE(texNormal0, sampNormal0, uv).xyz * 2.0 - 1.0
            : float3(0.0, 0.0, 1.0);
        tangentNormal += weights.x * n;
        roughness += weights.x * framePS.layerInfo[0].x;
    }
    if (weights.y > 0.0)
    {
        const float2 uv = worldPos.xz / framePS.layerTiling[1].xy;
        baseColor += weights.y * MR_SAMPLE(texAlbedo1, sampAlbedo1, uv).rgb;
        const float3 n = framePS.layerInfo[1].y > 0.5
            ? MR_SAMPLE(texNormal1, sampNormal1, uv).xyz * 2.0 - 1.0
            : float3(0.0, 0.0, 1.0);
        tangentNormal += weights.y * n;
        roughness += weights.y * framePS.layerInfo[1].x;
    }
    if (weights.z > 0.0)
    {
        const float2 uv = worldPos.xz / framePS.layerTiling[2].xy;
        baseColor += weights.z * MR_SAMPLE(texAlbedo2, sampAlbedo2, uv).rgb;
        const float3 n = framePS.layerInfo[2].y > 0.5
            ? MR_SAMPLE(texNormal2, sampNormal2, uv).xyz * 2.0 - 1.0
            : float3(0.0, 0.0, 1.0);
        tangentNormal += weights.z * n;
        roughness += weights.z * framePS.layerInfo[2].x;
    }
    if (weights.w > 0.0)
    {
        const float2 uv = worldPos.xz / framePS.layerTiling[3].xy;
        baseColor += weights.w * MR_SAMPLE(texAlbedo3, sampAlbedo3, uv).rgb;
        const float3 n = framePS.layerInfo[3].y > 0.5
            ? MR_SAMPLE(texNormal3, sampNormal3, uv).xyz * 2.0 - 1.0
            : float3(0.0, 0.0, 1.0);
        tangentNormal += weights.w * n;
        roughness += weights.w * framePS.layerInfo[3].x;
    }

    roughness = clamp(roughness, 0.04, 1.0);
    const float3 shadingNormal = normalize(
        tangent * tangentNormal.x + bitangent * tangentNormal.y +
        geometricNormal * max(tangentNormal.z, 1.0e-4));
    // M23 weather surface response (wetness / snow_cover); zero is a no-op.
    mrApplyWeatherSurface(baseColor, roughness, shadingNormal, framePS.fogWeather);

    if (framePS.debugParams.x > 0.5)
    {
        if (framePS.debugParams.x < 1.5)
        {
            return float4(shadingNormal * 0.5 + 0.5, 1.0);
        }
        if (framePS.debugParams.x > 3.5 && framePS.debugParams.x < 4.5)
        {
            const float fogAmount = mrFogAmount(
                framePS.cameraPosition.xyz, worldPos, framePS.fogWeather);
            return float4(fogAmount, fogAmount, fogAmount, 1.0);
        }
        return float4(baseColor, 1.0);
    }

    const float3 toView = normalize(framePS.cameraPosition.xyz - worldPos);
    const float3 toLight = normalize(-framePS.lightDirectionIntensity.xyz);
    const float3 f0 = float3(0.04, 0.04, 0.04);
    const float shadow = sampleDirectionalShadow(worldPos, geometricNormal);
    const float3 radiance = framePS.lightColor.rgb * framePS.lightDirectionIntensity.w;
    float3 direct = shadeDirectLight(shadingNormal, toView, toLight, radiance, shadow,
        baseColor, 0.0, roughness, f0);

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
        direct += shadeDirectLight(shadingNormal, toView, punctualToLight,
            punctualRadiance, 1.0, baseColor, 0.0, roughness, f0);
    }

#if defined(MR_TERRAIN_FP)
    if (clusterParams[0].tilesX > 0u && clusterParams[0].tilesY > 0u)
    {
        const uint clusterTile = terrainClusterTileIndex(input.position.xy, clusterParams[0]);
        const uint packed = clusterCounts[clusterTile];
        const bool overflow = (packed & kTerrainClusterOverflowBit) != 0u;
        const uint clusteredCount = overflow
            ? clusterParams[0].lightCount
            : (packed & kTerrainClusterCountMask);
        for (uint entry = 0u; entry < clusteredCount; ++entry)
        {
            const uint lightIndex = overflow
                ? entry
                : clusterIndices[clusterTile * kTerrainClusterMaxIndicesPerTile + entry];
            const TerrainClusterLight light = clusterLights[lightIndex];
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
            direct += shadeDirectLight(shadingNormal, toView, punctualToLight,
                punctualRadiance, 1.0, baseColor, 0.0, roughness, f0);
        }
    }
#endif

    float3 ambient;
    if (framePS.iblParams.x > 0.5)
    {
        const float viewCosine = saturate(dot(shadingNormal, toView));
        const float3 irradiance = MR_SAMPLE(texIrradiance, sampIrradiance,
            shadingNormal).rgb;
        const float3 reflection = reflect(-toView, shadingNormal);
        const float3 prefiltered = MR_SAMPLE_LEVEL(texPrefiltered, sampPrefiltered,
            reflection, roughness * framePS.iblParams.y).rgb;
        const float2 brdf = MR_SAMPLE(texBrdfLut, sampBrdfLut,
            float2(viewCosine, roughness)).rg;
        const float3 ambientFresnel = fresnelSchlickRoughness(viewCosine, f0, roughness);
        ambient = (1.0 - ambientFresnel) * baseColor * irradiance +
            prefiltered * (f0 * brdf.x + brdf.y);
    }
    else
    {
        const float3 ambientIrradiance = lerp(framePS.groundAmbient.rgb,
            framePS.skyAmbient.rgb, 0.5 + 0.5 * shadingNormal.y);
        ambient = baseColor * ambientIrradiance +
            f0 * ambientIrradiance * (1.0 - roughness) * (1.0 - roughness);
    }

#if defined(MR_TERRAIN_AO)
    ambient *= terrainScreenAo(input.position.xy);
#endif

    // M23 unified fog evaluation on the terrain result (mode 0 is exact no-op;
    // the fog debug view already returned its grayscale coverage).
    const float3 terrainLit = direct + ambient;
    if (framePS.debugParams.x > 3.5 && framePS.debugParams.x < 4.5)
    {
        return float4(terrainLit, 1.0);
    }
    return float4(mrApplyFog(terrainLit, framePS.cameraPosition.xyz,
        worldPos, framePS.fogWeather), 1.0);
}
