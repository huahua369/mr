// transmission needs four fragment uniform buffers, one more than the scene
// family that shares cluster_shade.slang and screenAOBuffer; MR_METAL_PS_SB_BASE
// must be defined before mr_shared.slang expands the Metal register aliases.
#define MR_METAL_PS_SB_BASE 4
#include "mr_shared.slang"
#if MR_FORWARD_PLUS
#include "cluster_shade.slang"
#endif

// Screen-space transmission (KHR_materials_transmission, KHR_materials_volume,
// KHR_materials_diffuse_transmission and KHR_materials_dispersion). This
// fragment stage replaces the pixel with what the surface transmits: the
// pre-transmission HDR colour refracted through the normal (split into three
// per-channel IORs when dispersion is on), faded by the volume attenuation,
// plus the surface's own reflection and emission. Materials with diffuse
// transmission reuse the same pass in a second mode that samples the colour
// straight behind the pixel instead of refracting.
//
// It is a separate file because the sixteen-sampler limit is already spent on
// scene.frag / oit.frag: the transmission pass binds seven material maps, the
// two specular-transmission maps, the two diffuse-transmission maps, the colour
// copy, the shadow map and the three IBL cubes — exactly sixteen.
//
// SDL_GPU binding contract (D3D12 spaces):
//   space1 = vertex uniform buffers, space2 = pixel textures/samplers,
//   space3 = pixel uniform buffers. The vertex stage is the shared scene.vert
//   family, so this file only declares the pixel side.
//
// The math helpers below intentionally duplicate scene_shade.slang. Pulling
// them into a shared include would change scene.frag's preprocessed text and
// therefore its DXIL, and every earlier pixel baseline was captured with that
// exact instruction stream.
struct TransmissionPS
{
    float4x4 viewProjection;
    float4 screenParams;       // xy: target width/height, zw: 1 / width, 1 / height
    float4 transmissionParams; // x: factor, y: thickness, z: attenuation distance, w: ior
    float4 attenuationColor;   // rgb: attenuation colour, w: 1 when the volume is active
    float4 transmissionUvA;
    float4 transmissionUvB;
    float4 thicknessUvA;
    float4 thicknessUvB;
    float4 diffuseParams;      // x: factor, y: dispersion, z: diffuse mode, w: dispersion active
    float4 diffuseColor;       // rgb: diffuse transmission colour factor
    float4 diffuseUvA;
    float4 diffuseUvB;
    float4 diffuseColorUvA;
    float4 diffuseColorUvB;
};

[[vk::binding(0, 3)]]
ConstantBuffer<SceneFramePS> framePS : register(b0, space3);

[[vk::binding(1, 3)]]
ConstantBuffer<SceneMaterialPS> materialPS : register(b1, space3);

[[vk::binding(2, 3)]]
ConstantBuffer<SceneLightsPS> lightsPS : register(b2, space3);

[[vk::binding(3, 3)]]
ConstantBuffer<TransmissionPS> transmissionPS : register(b3, space3);

// The Vulkan branch keeps one combined sampler per slot, numbered in the order
// src/render/renderer.cpp binds them: seven material slots, then transmission,
// thickness, the two diffuse-transmission maps, the colour copy, the shadow map
// and the three IBL cubes.
#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> baseColorTexture;
[[vk::binding(1, 2)]]
Sampler2D<float4> metallicRoughnessTexture;
[[vk::binding(2, 2)]]
Sampler2D<float4> normalTexture;
[[vk::binding(3, 2)]]
Sampler2D<float4> occlusionTexture;
[[vk::binding(4, 2)]]
Sampler2D<float4> emissiveTexture;
[[vk::binding(5, 2)]]
Sampler2D<float4> specularTexture;
[[vk::binding(6, 2)]]
Sampler2D<float4> specularColorTexture;
[[vk::binding(7, 2)]]
Sampler2D<float4> transmissionTexture;
[[vk::binding(8, 2)]]
Sampler2D<float4> thicknessTexture;
[[vk::binding(9, 2)]]
Sampler2D<float4> diffuseTransmissionTexture;
[[vk::binding(10, 2)]]
Sampler2D<float4> diffuseTransmissionColorTexture;
[[vk::binding(11, 2)]]
Sampler2D<float4> sceneColorTexture;
[[vk::binding(12, 2)]]
Sampler2DArray<float> shadowMap;
[[vk::binding(13, 2)]]
SamplerCube<float4> irradianceCube;
[[vk::binding(14, 2)]]
SamplerCube<float4> prefilteredCube;
[[vk::binding(15, 2)]]
Sampler2D<float4> brdfLut;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> baseColorTexture : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState baseColorSampler : register(s0, space2);

[[vk::binding(2, 2)]]
Texture2D<float4> metallicRoughnessTexture : register(t1, space2);
[[vk::binding(3, 2)]]
SamplerState metallicRoughnessSampler : register(s1, space2);

[[vk::binding(4, 2)]]
Texture2D<float4> normalTexture : register(t2, space2);
[[vk::binding(5, 2)]]
SamplerState normalSampler : register(s2, space2);

[[vk::binding(6, 2)]]
Texture2D<float4> occlusionTexture : register(t3, space2);
[[vk::binding(7, 2)]]
SamplerState occlusionSampler : register(s3, space2);

[[vk::binding(8, 2)]]
Texture2D<float4> emissiveTexture : register(t4, space2);
[[vk::binding(9, 2)]]
SamplerState emissiveSampler : register(s4, space2);

[[vk::binding(10, 2)]]
Texture2D<float4> specularTexture : register(t5, space2);
[[vk::binding(11, 2)]]
SamplerState specularSampler : register(s5, space2);

[[vk::binding(12, 2)]]
Texture2D<float4> specularColorTexture : register(t6, space2);
[[vk::binding(13, 2)]]
SamplerState specularColorSampler : register(s6, space2);

[[vk::binding(14, 2)]]
Texture2D<float4> transmissionTexture : register(t7, space2);
[[vk::binding(15, 2)]]
SamplerState transmissionSampler : register(s7, space2);

[[vk::binding(16, 2)]]
Texture2D<float4> thicknessTexture : register(t8, space2);
[[vk::binding(17, 2)]]
SamplerState thicknessSampler : register(s8, space2);

[[vk::binding(18, 2)]]
Texture2D<float4> diffuseTransmissionTexture : register(t9, space2);
[[vk::binding(19, 2)]]
SamplerState diffuseTransmissionSampler : register(s9, space2);

[[vk::binding(20, 2)]]
Texture2D<float4> diffuseTransmissionColorTexture : register(t10, space2);
[[vk::binding(21, 2)]]
SamplerState diffuseTransmissionColorSampler : register(s10, space2);

[[vk::binding(22, 2)]]
Texture2D<float4> sceneColorTexture : register(t11, space2);
[[vk::binding(23, 2)]]
SamplerState sceneColorSampler : register(s11, space2);

[[vk::binding(24, 2)]]
Texture2DArray<float> shadowMap : register(t12, space2);
[[vk::binding(25, 2)]]
SamplerState shadowSampler : register(s12, space2);

[[vk::binding(26, 2)]]
TextureCube<float4> irradianceCube : register(t13, space2);
[[vk::binding(27, 2)]]
SamplerState irradianceSampler : register(s13, space2);

[[vk::binding(28, 2)]]
TextureCube<float4> prefilteredCube : register(t14, space2);
[[vk::binding(29, 2)]]
SamplerState prefilteredSampler : register(s14, space2);

[[vk::binding(30, 2)]]
Texture2D<float4> brdfLut : register(t15, space2);
[[vk::binding(31, 2)]]
SamplerState brdfLutSampler : register(s15, space2);
#endif

// --- M6-03 screen-space ambient occlusion --------------------------------
// Same shape and same guard as scene_shade.slang: MR_SCREEN_AO is defined only
// by the transmission AO twins, so the shipped products keep their bytecode.
// This file duplicates the helper rather than including it, for the same reason
// the shading helpers above do -- scene_shade.slang holds sixteen sampler
// declarations this pass has no room for.
#if defined(MR_SCREEN_AO)
static const uint kAoHeaderElements = 4u;

#if defined(MR_METAL)
#if MR_FORWARD_PLUS
[[vk::binding(20, 2)]]
StructuredBuffer<float> screenAOBuffer : MR_METAL_PS_REG4;
#else
[[vk::binding(16, 2)]]
StructuredBuffer<float> screenAOBuffer : MR_METAL_PS_REG0;
#endif
#elif MR_FORWARD_PLUS
[[vk::binding(20, 2)]]
StructuredBuffer<float> screenAOBuffer : register(t20, space2);
#else
[[vk::binding(16, 2)]]
StructuredBuffer<float> screenAOBuffer : register(t16, space2);
#endif

float screenSpaceAo(float2 pixel)
{
    const uint aoWidth = uint(screenAOBuffer[0]);
    const uint aoHeight = uint(screenAOBuffer[1]);
    if (aoWidth == 0u || aoHeight == 0u) {
        return 1.0;
    }
    const uint aoX = uint(clamp(pixel.x, 0.0, float(aoWidth) - 0.5));
    const uint aoY = uint(clamp(pixel.y, 0.0, float(aoHeight) - 0.5));
    return screenAOBuffer[kAoHeaderElements + aoY * aoWidth + aoX];
}
#endif

struct PSInput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldNormal : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldTangent : TEXCOORD3;
    [[vk::location(4)]] float tangentSign : TEXCOORD4;
    [[vk::location(5)]] float4 color : TEXCOORD5;
    bool frontFace : SV_IsFrontFace;
};

static const float PI = 3.14159265359;

float distributionGGX(float3 normal, float3 halfVector, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float nDotH = saturate(dot(normal, halfVector));
    float denominator = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denominator * denominator, 1.0e-7);
}

float geometrySchlickGGX(float nDotV, float roughness)
{
    float k = roughness * roughness * 0.5;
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

float3 fresnelSchlickF90(float cosTheta, float3 f0, float f90)
{
    return f0 + (f90 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 fresnelSchlickRoughnessF90(float cosTheta, float3 f0, float f90, float roughness)
{
    return f0 + (max(float3(f90 * (1.0 - roughness)), f0) - f0) *
        pow(1.0 - cosTheta, 5.0);
}

float maxComponent(float3 value)
{
    return max(value.r, max(value.g, value.b));
}

float punctualDistanceAttenuation(float distance, float range)
{
    float distanceSquared = max(distance * distance, 1.0e-6);
    float attenuation = 1.0 / distanceSquared;
    if (range > 0.0)
    {
        float window = saturate(1.0 - pow(distance / range, 4.0));
        attenuation *= window * window;
    }
    return attenuation;
}

float punctualSpotAttenuation(float cosAngle, float innerConeCos, float outerConeCos)
{
    float span = max(innerConeCos - outerConeCos, 1.0e-4);
    float t = saturate((cosAngle - outerConeCos) / span);
    return t * t * (3.0 - 2.0 * t);
}

// Identical lobe to shadeDirectLightExtended in scene_shade.slang; baseColor is
// pre-scaled by (1 - transmission) by the caller so only the diffuse part fades.
float3 shadeDirectLightExtended(
    float3 shadingNormal,
    float3 toView,
    float3 toLight,
    float3 radiance,
    float shadow,
    float3 baseColor,
    float metallic,
    float roughness,
    float3 f0,
    float f90)
{
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    float3 fresnel = fresnelSchlickF90(saturate(dot(halfVector, toView)), f0, f90);
    float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);

    float3 specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    float diffuseWeight = (1.0 - maxComponent(fresnel)) * (1.0 - metallic);
    return (diffuseWeight * baseColor / PI + specular) * radiance * nDotL * shadow;
}

float3 shadeDirectLight(
    float3 shadingNormal,
    float3 toView,
    float3 toLight,
    float3 radiance,
    float shadow,
    float3 baseColor,
    float metallic,
    float roughness,
    float3 f0)
{
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    float3 fresnel = fresnelSchlick(saturate(dot(halfVector, toView)), f0);
    float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);

    float3 specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    float3 diffuseWeight = (1.0 - fresnel) * (1.0 - metallic);
    return (diffuseWeight * baseColor / PI + specular) * radiance * nDotL * shadow;
}

struct TangentFrame
{
    float3 tangent;
    float3 bitangent;
};

TangentFrame derivativeTangentFrame(float3 normal, float3 worldPosition, float2 uv)
{
    float3 dpdx = ddx(worldPosition);
    float3 dpdy = ddy(worldPosition);
    float2 duvdx = ddx(uv);
    float2 duvdy = ddy(uv);

    float3 dp2perp = cross(dpdy, normal);
    float3 dp1perp = cross(normal, dpdx);
    float3 tangent = dp2perp * duvdx.x + dp1perp * duvdy.x;
    float3 bitangent = dp2perp * duvdx.y + dp1perp * duvdy.y;
    float lengthSquared = max(dot(tangent, tangent), dot(bitangent, bitangent));

    TangentFrame frame;
    if (lengthSquared < 1.0e-12)
    {
        float3 up = abs(normal.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        frame.tangent = normalize(cross(up, normal));
        frame.bitangent = cross(normal, frame.tangent);
    }
    else
    {
        float invLength = rsqrt(lengthSquared);
        frame.tangent = tangent * invLength;
        frame.bitangent = bitangent * invLength;
    }

    return frame;
}

void applyNormalUvTransform(
    float4 transformA,
    float3 normal,
    inout float3 tangent,
    inout float3 bitangent)
{
    float determinant = transformA.x * transformA.w - transformA.y * transformA.z;
    if (abs(determinant) < 1.0e-8)
    {
        return;
    }

    float3 correctedTangent =
        (transformA.w * tangent - transformA.z * bitangent) / determinant;
    float3 correctedBitangent =
        (-transformA.y * tangent + transformA.x * bitangent) / determinant;

    tangent = correctedTangent - normal * dot(normal, correctedTangent);
    bitangent = correctedBitangent - normal * dot(normal, correctedBitangent);
    tangent = normalize(tangent);
    bitangent = normalize(bitangent - tangent * dot(tangent, bitangent));
}

// M21 per-cascade lookup: the depth array holds one layer per cascade; each
// layer carries its own matrix, bias, normal offset, PCF radius and texel size.
float sampleCascadeShadow(float3 worldPosition, float3 geometricNormal, uint cascade)
{
    float4 params = framePS.cascadeShadowParams[cascade];
    if (params.w < 0.5)
    {
        return 1.0;
    }

    float3 toLight = -framePS.lightDirectionIntensity.xyz;
    float3 offsetDirection = dot(geometricNormal, toLight) < 0.0
        ? -geometricNormal
        : geometricNormal;
    float3 offsetPosition = worldPosition + offsetDirection * params.y;
    float4 shadowClip = mul(framePS.cascadeLightViewProjection[cascade], float4(offsetPosition, 1.0));
    float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    if (shadowNdc.x < -1.0 || shadowNdc.x > 1.0 ||
        shadowNdc.y < -1.0 || shadowNdc.y > 1.0 ||
        shadowNdc.z < 0.0 || shadowNdc.z > 1.0)
    {
        return 1.0;
    }

    float2 shadowUv = float2(shadowNdc.x * 0.5 + 0.5, 0.5 - shadowNdc.y * 0.5);
    float receiverDepth = shadowNdc.z - params.x;
    float radius = params.z;
    float2 texel = framePS.cascadeTexel[cascade].xx;
    float layer = float(cascade);

    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 uv = saturate(shadowUv + float2(x, y) * texel * radius);
            float storedDepth = MR_SAMPLE_LEVEL(shadowMap, shadowSampler, float3(uv, layer), 0.0);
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

    float3 toLight = -framePS.lightDirectionIntensity.xyz;
    float3 offsetDirection = dot(geometricNormal, toLight) < 0.0
        ? -geometricNormal
        : geometricNormal;
    float3 offsetPosition = worldPosition + offsetDirection * framePS.shadowParams.y;
    float4 shadowClip = mul(framePS.lightViewProjection, float4(offsetPosition, 1.0));
    float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    if (shadowNdc.x < -1.0 || shadowNdc.x > 1.0 ||
        shadowNdc.y < -1.0 || shadowNdc.y > 1.0 ||
        shadowNdc.z < 0.0 || shadowNdc.z > 1.0)
    {
        return 1.0;
    }

    float2 shadowUv = float2(shadowNdc.x * 0.5 + 0.5, 0.5 - shadowNdc.y * 0.5);
    float receiverDepth = shadowNdc.z - framePS.shadowParams.x;
    float radius = framePS.shadowParams.z;
    float2 texel = framePS.shadowTexel.xx;

    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 uv = saturate(shadowUv + float2(x, y) * texel * radius);
            float storedDepth = MR_SAMPLE_LEVEL(shadowMap, shadowSampler, float3(uv, 0.0), 0.0);
            visibility += receiverDepth <= storedDepth ? 1.0 : 0.0;
        }
    }
    return visibility * (1.0 / 9.0);
}

// Volume attenuation of KHR_materials_volume: the per-channel exponential decay
// over the path length. The thin-wall approximation feeds the same thickness the
// refraction offset used, so there is no back-face thickness pre-pass.
float3 volumeAttenuation(float thickness)
{
    if (transmissionPS.attenuationColor.w < 0.5 ||
        transmissionPS.transmissionParams.z <= 0.0 ||
        thickness <= 0.0)
    {
        return float3(1.0, 1.0, 1.0);
    }
    float3 base = max(transmissionPS.attenuationColor.rgb, float3(1.0e-4));
    float exponent = thickness / transmissionPS.transmissionParams.z;
    return exp2(log2(base) * exponent);
}

// Five-tap cross around the background uv; roughness turns the point sample
// into frosted glass. Shared by the refracted and the diffuse backgrounds.
float3 sampleBackgroundCross(float2 uv, float roughness)
{
    float2 radius = float2(
        roughness * 8.0 * transmissionPS.screenParams.z,
        roughness * 8.0 * transmissionPS.screenParams.w);
    return MR_SAMPLE(sceneColorTexture, sceneColorSampler, uv).rgb * 0.4 +
        MR_SAMPLE(sceneColorTexture, sceneColorSampler,
            uv + float2(radius.x, 0.0)).rgb * 0.15 +
        MR_SAMPLE(sceneColorTexture, sceneColorSampler,
            uv - float2(radius.x, 0.0)).rgb * 0.15 +
        MR_SAMPLE(sceneColorTexture, sceneColorSampler,
            uv + float2(0.0, radius.y)).rgb * 0.15 +
        MR_SAMPLE(sceneColorTexture, sceneColorSampler,
            uv - float2(0.0, radius.y)).rgb * 0.15;
}

// Refracts the fragment position through the shading normal and projects the
// hit into the pre-transmission colour copy. uv stays the current pixel when
// the ray leaves the screen or lands behind the camera.
float3 sampleTransmitted(float3 worldPosition, float3 shadingNormal, float3 toView,
    float2 fallbackUv, float roughness, float thickness)
{
    float2 uv = fallbackUv;
    float ior = max(transmissionPS.transmissionParams.w, 1.0);
    float3 incident = -toView;
    float3 refracted = refract(incident, shadingNormal, 1.0 / ior);
    if (dot(refracted, refracted) < 1.0e-8)
    {
        // Total internal reflection: the ray never leaves, so nothing behind
        // the surface is visible and straight-through is the least wrong guess.
        refracted = incident;
    }

    float3 hit = worldPosition + refracted * thickness;
    float4 clip = mul(transmissionPS.viewProjection, float4(hit, 1.0));
    if (clip.w > 0.0)
    {
        float2 ndc = clip.xy / clip.w;
        float2 candidate = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (candidate.x >= 0.0 && candidate.x <= 1.0 &&
            candidate.y >= 0.0 && candidate.y <= 1.0)
        {
            uv = candidate;
        }
    }

    return sampleBackgroundCross(uv, roughness);
}

// KHR_materials_dispersion: the refracting IOR splits into three per-channel
// values around the material IOR. Each channel re-projects the same thickness
// offset, reads its own five-tap cross and keeps one component, so the
// background is sampled fifteen times instead of five.
float3 sampleTransmittedDispersed(float3 worldPosition, float3 shadingNormal,
    float3 toView, float2 fallbackUv, float roughness, float thickness, float dispersion)
{
    float materialIor = transmissionPS.transmissionParams.w;
    float halfSpread = (max(materialIor, 1.0) - 1.0) * 0.025 * dispersion;
    float3 background = float3(0.0, 0.0, 0.0);
    [unroll] for (int channel = 0; channel < 3; ++channel)
    {
        float channelIor = materialIor + (float(channel) - 1.0) * halfSpread;
        float2 uv = fallbackUv;
        float3 incident = -toView;
        float3 refracted = refract(incident, shadingNormal, 1.0 / max(channelIor, 1.0e-3));
        if (dot(refracted, refracted) < 1.0e-8)
        {
            refracted = incident;
        }

        float3 hit = worldPosition + refracted * thickness;
        float4 clip = mul(transmissionPS.viewProjection, float4(hit, 1.0));
        if (clip.w > 0.0)
        {
            float2 ndc = clip.xy / clip.w;
            float2 candidate = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
            if (candidate.x >= 0.0 && candidate.x <= 1.0 &&
                candidate.y >= 0.0 && candidate.y <= 1.0)
            {
                uv = candidate;
            }
        }

        float3 sampled = sampleBackgroundCross(uv, roughness);
        if (channel == 0)
        {
            background.r = sampled.r;
        }
        else if (channel == 1)
        {
            background.g = sampled.g;
        }
        else
        {
            background.b = sampled.b;
        }
    }
    return background;
}

[shader("fragment")]
float4 PSMain(PSInput input) : SV_Target
{
    float2 baseColorUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[0], materialPS.uvTransformB[0]);
    float2 metallicRoughnessUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[1], materialPS.uvTransformB[1]);
    float2 normalUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[2], materialPS.uvTransformB[2]);
    float2 occlusionUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[3], materialPS.uvTransformB[3]);
    float2 emissiveUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[4], materialPS.uvTransformB[4]);

    float4 baseColor = MR_SAMPLE(baseColorTexture, baseColorSampler, baseColorUv) *
        materialPS.baseColorFactor * input.color;

    // BLEND never enters this pass, so only MASK cuts here.
    float alphaMode = materialPS.factors.w;
    if (alphaMode > 0.5 && alphaMode < 1.5 && baseColor.a < materialPS.factors.z)
    {
        discard;
    }

    float3 metallicRoughness =
        MR_SAMPLE(metallicRoughnessTexture, metallicRoughnessSampler, metallicRoughnessUv).rgb;
    float metallic = saturate(metallicRoughness.b * materialPS.factors.x);
    float roughness = clamp(metallicRoughness.g * materialPS.factors.y, 0.04, 1.0);
    float occlusion = lerp(1.0, MR_SAMPLE(occlusionTexture, occlusionSampler, occlusionUv).r,
        materialPS.textureParams.y);

    float3 normal = normalize(input.worldNormal);
    if (!input.frontFace)
    {
        normal = -normal;
    }

    float3 tangent = input.worldTangent;
    float3 bitangent;
    if (dot(tangent, tangent) > 1.0e-8)
    {
        tangent = normalize(tangent - normal * dot(normal, tangent));
        bitangent = cross(normal, tangent) * (input.tangentSign < 0.0 ? -1.0 : 1.0);
        if (materialPS.textureParams.z > 0.5)
        {
            applyNormalUvTransform(materialPS.uvTransformA[2], normal, tangent, bitangent);
        }
    }
    else
    {
        TangentFrame frame = derivativeTangentFrame(normal, input.worldPosition, normalUv);
        tangent = frame.tangent;
        bitangent = frame.bitangent;
    }

    float3 tangentNormal = MR_SAMPLE(normalTexture, normalSampler, normalUv).xyz * 2.0 - 1.0;
    tangentNormal.xy *= materialPS.textureParams.x;
    float3 shadingNormal = normalize(
        tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z);
    // M23 weather surface response, shared with the opaque and OIT stages.
    mrApplyWeatherSurface(baseColor.rgb, roughness, shadingNormal, framePS.fogWeather);

    float3 toView = normalize(framePS.cameraPosition.xyz - input.worldPosition);
    float3 toLight = normalize(-framePS.lightDirectionIntensity.xyz);
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    // M5-01 ior / specular, identical to the opaque path.
    uint extensionFlags = uint(materialPS.extensionParams.z + 0.5);
    bool extendedShading =
        (extensionFlags & (kMaterialFlagIor | kMaterialFlagSpecular)) != 0;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float f90 = 1.0;
    if (extendedShading)
    {
        float dielectricIor = 0.04;
        if ((extensionFlags & kMaterialFlagIor) != 0)
        {
            float ior = max(materialPS.extensionParams.x, 0.0);
            float ratio = (ior - 1.0) / (ior + 1.0);
            dielectricIor = ratio * ratio;
        }

        float3 dielectricF0 = float3(dielectricIor, dielectricIor, dielectricIor);
        float dielectricF90 = 1.0;
        if ((extensionFlags & kMaterialFlagSpecular) != 0)
        {
            float2 specularUv = applyMaterialUvTransform(
                input.uv, materialPS.uvTransformA[5], materialPS.uvTransformB[5]);
            float2 specularColorUv = applyMaterialUvTransform(
                input.uv, materialPS.uvTransformA[6], materialPS.uvTransformB[6]);
            float specularStrength = materialPS.extensionParams.y *
                MR_SAMPLE(specularTexture, specularSampler, specularUv).a;
            float3 specularColor = materialPS.specularColorFactor.rgb *
                MR_SAMPLE(specularColorTexture, specularColorSampler, specularColorUv).rgb;
            dielectricF0 = min(dielectricF0 * specularColor, float3(1.0)) *
                specularStrength;
            dielectricF90 = specularStrength;
        }

        f0 = lerp(dielectricF0, baseColor.rgb, metallic);
        f90 = lerp(dielectricF90, 1.0, metallic);
    }

    // Two shading modes share this pass. Specular transmission refracts the
    // background through the normal; diffuse transmission samples the colour
    // straight behind the pixel and tints it. They are exclusive, and the CPU
    // classification writes the same predicate into diffuseParams.z.
    bool diffuseMode = transmissionPS.diffuseParams.z > 0.5;
    float transmission = 0.0;
    float thickness = 0.0;
    float diffuseTransmission = 0.0;
    float3 diffuseTint = float3(1.0, 1.0, 1.0);
    float3 background = float3(0.0, 0.0, 0.0);
    if (diffuseMode)
    {
        float2 diffuseUv = applyMaterialUvTransform(
            input.uv, transmissionPS.diffuseUvA, transmissionPS.diffuseUvB);
        float2 diffuseColorUv = applyMaterialUvTransform(
            input.uv, transmissionPS.diffuseColorUvA, transmissionPS.diffuseColorUvB);
        // The mask reads alpha; the colour map reads RGB and is bound as sRGB.
        diffuseTransmission = saturate(transmissionPS.diffuseParams.x *
            MR_SAMPLE(diffuseTransmissionTexture, diffuseTransmissionSampler, diffuseUv).a);
        diffuseTint = transmissionPS.diffuseColor.rgb *
            MR_SAMPLE(diffuseTransmissionColorTexture, diffuseTransmissionColorSampler,
                diffuseColorUv).rgb;
        background = sampleBackgroundCross(input.uv, roughness);
    }
    else
    {
        // Transmission coverage and thin-wall thickness. Textures default to
        // white, and the white map leaves the factors alone (R and G are 1).
        float2 transmissionUv = applyMaterialUvTransform(
            input.uv, transmissionPS.transmissionUvA, transmissionPS.transmissionUvB);
        float2 thicknessUv = applyMaterialUvTransform(
            input.uv, transmissionPS.thicknessUvA, transmissionPS.thicknessUvB);
        transmission = saturate(transmissionPS.transmissionParams.x *
            MR_SAMPLE(transmissionTexture, transmissionSampler, transmissionUv).r);
        thickness = max(transmissionPS.transmissionParams.y *
            MR_SAMPLE(thicknessTexture, thicknessSampler, thicknessUv).g, 0.0);

        background = transmissionPS.diffuseParams.w > 0.5
            ? sampleTransmittedDispersed(input.worldPosition, shadingNormal, toView,
                input.uv, roughness, thickness, transmissionPS.diffuseParams.y)
            : sampleTransmitted(input.worldPosition, shadingNormal, toView,
                input.uv, roughness, thickness);
    }
    float3 attenuation = volumeAttenuation(thickness);
    // Share of the diffuse lobe the surface keeps; the rest leaves as the
    // transmitted term. Every direct/ambient diffuse factor below uses this.
    float diffuseScale = 1.0 - (diffuseMode ? diffuseTransmission : transmission);

    float3 fresnel;
    float3 diffuseWeight;
    if (extendedShading)
    {
        fresnel = fresnelSchlickF90(saturate(dot(halfVector, toView)), f0, f90);
        diffuseWeight = (1.0 - maxComponent(fresnel)) * (1.0 - metallic);
    }
    else
    {
        fresnel = fresnelSchlick(saturate(dot(halfVector, toView)), f0);
        diffuseWeight = (1.0 - fresnel) * (1.0 - metallic);
    }

    // Fresnel at the view angle, not the half vector: it is the share of the
    // incoming light the surface reflects instead of transmitting.
    float3 surfaceFresnel = extendedShading
        ? fresnelSchlickF90(nDotV, f0, f90)
        : fresnelSchlick(nDotV, f0);
    float3 transmitted = diffuseMode
        ? background * (diffuseTransmission * (1.0 - maxComponent(surfaceFresnel))) *
            diffuseTint * (1.0 - metallic)
        : background * (transmission * (1.0 - maxComponent(surfaceFresnel))) *
            baseColor.rgb * attenuation;

    float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);
    float shadow = sampleDirectionalShadow(input.worldPosition, normal);
    if (framePS.shadowParams.w > 1.5)
    {
        return float4(shadow, shadow, shadow, 1.0);
    }

    float3 radiance = framePS.lightColor.rgb * framePS.lightDirectionIntensity.w;
    float3 specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    float3 diffuseColor = diffuseWeight * baseColor.rgb * diffuseScale / PI;
    float3 direct = (diffuseColor + specular) * radiance * nDotL * shadow;

    uint lightCount = uint(lightsPS.counts.x + 0.5);
    for (uint index = 0; index < lightCount; ++index)
    {
        SceneLightPS light = lightsPS.lights[index];
        float3 punctualRadiance;
        float3 punctualToLight;
        if (light.directionType.w < 0.5)
        {
            punctualToLight = normalize(-light.directionType.xyz);
            punctualRadiance = light.colorIntensity.rgb * light.colorIntensity.w;
        }
        else
        {
            float3 offset = light.positionRange.xyz - input.worldPosition;
            float distanceToLight = length(offset);
            punctualToLight = offset / max(distanceToLight, 1.0e-4);
            punctualRadiance = light.colorIntensity.rgb * (light.colorIntensity.w *
                punctualDistanceAttenuation(distanceToLight, light.positionRange.w));
            if (light.directionType.w > 1.5)
            {
                punctualRadiance *= punctualSpotAttenuation(
                    dot(light.directionType.xyz, -punctualToLight),
                    light.cone.x,
                    light.cone.y);
            }
        }
        if (extendedShading)
        {
            direct += shadeDirectLightExtended(
                shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                baseColor.rgb * diffuseScale, metallic, roughness, f0, f90);
        }
        else
        {
            direct += shadeDirectLight(
                shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                baseColor.rgb * diffuseScale, metallic, roughness, f0);
        }
    }

#if MR_FORWARD_PLUS
    // Finite-range point/spot lights come from this pixel's tile instead of the
    // eight global slots; overflow tiles walk the whole clustered pool.
    if (clusterParams[0].tilesX > 0u && clusterParams[0].tilesY > 0u)
    {
        const uint clusterTile =
            clusterTileIndex(input.position.xy, clusterParams[0]);
        const uint packed = clusterCounts[clusterTile];
        const bool overflow = (packed & kClusterOverflowBit) != 0u;
        const uint clusteredCount = overflow
            ? clusterParams[0].lightCount
            : (packed & kClusterCountMask);
        for (uint entry = 0; entry < clusteredCount; ++entry)
        {
            const uint lightIndex = overflow
                ? entry
                : clusterIndices[clusterTile * kClusterMaxIndicesPerTile + entry];
            ClusterLightGPU light = clusterLights[lightIndex];
            float3 offset = light.positionRange.xyz - input.worldPosition;
            float distanceToLight = length(offset);
            float3 punctualToLight = offset / max(distanceToLight, 1.0e-4);
            float3 punctualRadiance = light.colorIntensity.rgb *
                (light.colorIntensity.w *
                    punctualDistanceAttenuation(distanceToLight, light.positionRange.w));
            if (light.directionType.w > 1.5)
            {
                punctualRadiance *= punctualSpotAttenuation(
                    dot(light.directionType.xyz, -punctualToLight),
                    light.cone.x,
                    light.cone.y);
            }
            if (extendedShading)
            {
                direct += shadeDirectLightExtended(
                    shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                    baseColor.rgb * diffuseScale, metallic, roughness, f0, f90);
            }
            else
            {
                direct += shadeDirectLight(
                    shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                    baseColor.rgb * diffuseScale, metallic, roughness, f0);
            }
        }
    }
#endif

    float3 ambientDiffuse;
    float3 ambientSpecular;
    if (framePS.iblParams.x > 0.5)
    {
        float viewCosine = saturate(dot(shadingNormal, toView));
        float3 irradiance = MR_SAMPLE(irradianceCube, irradianceSampler, shadingNormal).rgb;
        float3 reflection = reflect(-toView, shadingNormal);
        float3 prefiltered = MR_SAMPLE_LEVEL(
            prefilteredCube, prefilteredSampler, reflection,
            roughness * framePS.iblParams.y).rgb;
        float2 brdf = MR_SAMPLE(brdfLut, brdfLutSampler, float2(viewCosine, roughness)).rg;

        if (extendedShading)
        {
            float3 ambientFresnel =
                fresnelSchlickRoughnessF90(viewCosine, f0, f90, roughness);
            ambientDiffuse = (1.0 - maxComponent(ambientFresnel)) * (1.0 - metallic) *
                baseColor.rgb * diffuseScale * irradiance;
            ambientSpecular = prefiltered * (f0 * brdf.x + f90 * brdf.y);
        }
        else
        {
            float3 ambientFresnel = fresnelSchlickRoughness(viewCosine, f0, roughness);
            ambientDiffuse = (1.0 - ambientFresnel) * (1.0 - metallic) *
                baseColor.rgb * diffuseScale * irradiance;
            ambientSpecular = prefiltered * (f0 * brdf.x + brdf.y);
        }
    }
    else
    {
        float3 ambientIrradiance = lerp(framePS.groundAmbient.rgb, framePS.skyAmbient.rgb,
            0.5 + 0.5 * shadingNormal.y);
        ambientDiffuse = diffuseWeight * baseColor.rgb * diffuseScale *
            ambientIrradiance;
        ambientSpecular = f0 * ambientIrradiance * (1.0 - roughness) * (1.0 - roughness);
    }
    // The transmitted background is not occluded: it is what lies behind the
    // surface, so the surface's own ambient occlusion must not darken it.
    float3 ambient = (ambientDiffuse + ambientSpecular) * occlusion;
#if defined(MR_SCREEN_AO)
    // The prepass holds opaque surfaces only, so this pixel's texel describes
    // the occlusion of whatever opaque geometry the transmissive surface covers.
    // That is the intended approximation; the transmitted background above stays
    // unoccluded because it is what lies behind the surface.
    ambient *= screenSpaceAo(input.position.xy);
#endif

    float3 emissive = MR_SAMPLE(emissiveTexture, emissiveSampler, emissiveUv).rgb *
        materialPS.emissiveFactor.rgb;

    // M23 unified fog evaluation on the shaded result (mode 0 is exact no-op).
    if (framePS.debugParams.x > 3.5 && framePS.debugParams.x < 4.5)
    {
        const float fogAmount = mrFogAmount(
            framePS.cameraPosition.xyz, input.worldPosition, framePS.fogWeather);
        return float4(fogAmount, fogAmount, fogAmount, 1.0);
    }
    const float3 lit = direct + ambient + transmitted + emissive;
    return float4(mrApplyFog(lit, framePS.cameraPosition.xyz,
        input.worldPosition, framePS.fogWeather), 1.0);
}
