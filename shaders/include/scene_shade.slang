#pragma once

#include "mr_shared.slang"
#if MR_FORWARD_PLUS
#include "cluster_shade.slang"
#endif

// Shared between scene.slang (opaque/alpha-blended batch) and oit.slang
// (per-triangle accumulation pass). Both declare the same resource bindings so
// the renderer can bind one sampler table and three fragment buffers once per
// batch regardless of which pass draws.

// --- M6-04 material sampler tiers ----------------------------------------
// MR_MAT_SLOTS is how many material texture slots this entry declares. The
// shadow map and the three IBL views follow that prefix densely instead of
// keeping their full-configuration registers, because the stage is charged by
// the highest slot it declares: renumbering is what actually frees samplers.
// Undefined selects the shipped twelve-slot configuration, so the entries that
// existed before M6-04 declare exactly what they used to.
#if !defined(MR_MAT_SLOTS)
#define MR_MAT_SLOTS 12
#endif
#if MR_MAT_SLOTS > 0
#define MR_HAS_BASECOLOR 1
#else
#define MR_HAS_BASECOLOR 0
#endif
#if MR_MAT_SLOTS > 1
#define MR_HAS_METALLICROUGHNESS 1
#else
#define MR_HAS_METALLICROUGHNESS 0
#endif
#if MR_MAT_SLOTS > 2
#define MR_HAS_NORMAL 1
#else
#define MR_HAS_NORMAL 0
#endif
#if MR_MAT_SLOTS > 3
#define MR_HAS_OCCLUSION 1
#else
#define MR_HAS_OCCLUSION 0
#endif
#if MR_MAT_SLOTS > 4
#define MR_HAS_EMISSIVE 1
#else
#define MR_HAS_EMISSIVE 0
#endif
#if MR_MAT_SLOTS > 5
#define MR_HAS_SPECULAR 1
#else
#define MR_HAS_SPECULAR 0
#endif
#if MR_MAT_SLOTS > 6
#define MR_HAS_SPECULARCOLOR 1
#else
#define MR_HAS_SPECULARCOLOR 0
#endif
#if MR_MAT_SLOTS > 7
#define MR_HAS_CLEARCOAT 1
#else
#define MR_HAS_CLEARCOAT 0
#endif
#if MR_MAT_SLOTS > 8
#define MR_HAS_CLEARCOATNORMAL 1
#else
#define MR_HAS_CLEARCOATNORMAL 0
#endif
#if MR_MAT_SLOTS > 9
#define MR_HAS_SHEENCOLOR 1
#else
#define MR_HAS_SHEENCOLOR 0
#endif
#if MR_MAT_SLOTS > 10
#define MR_HAS_ANISOTROPY 1
#else
#define MR_HAS_ANISOTROPY 0
#endif
#if MR_MAT_SLOTS > 11
#define MR_HAS_IRIDESCENCETHICKNESS 1
#else
#define MR_HAS_IRIDESCENCETHICKNESS 0
#endif

// The twelve-map stage fills an absent normal-family slot with the CPU's 1x1
// R8G8B8A8 placeholder, whose texel is 128/255 and not the ideal 0.5, so its
// decode leaves every shading normal tilted a little. A narrow stage standing in
// for that sample has to reproduce the placeholder texel exactly, or the two
// paths differ by a stored pixel step on every map-free material.
#define MR_FLAT_NORMAL_TEXEL float3(128.0, 128.0, 255.0) / 255.0
#define MR_FLAT_NORMAL_TEXEL4 float4(128.0, 128.0, 255.0, 255.0) / 255.0

[[vk::binding(0, 3)]]
ConstantBuffer<SceneFramePS> framePS : register(b0, space3);

[[vk::binding(1, 3)]]
ConstantBuffer<SceneMaterialPS> materialPS : register(b1, space3);

[[vk::binding(2, 3)]]
ConstantBuffer<SceneLightsPS> lightsPS : register(b2, space3);

// The Vulkan branch keeps one combined sampler per material slot, numbered in
// the order src/render/renderer.cpp binds them: the material prefix this entry
// declares, then the shadow map, then the three IBL views.
#if defined(MR_VULKAN)
#if MR_MAT_SLOTS == 0
[[vk::binding(0, 2)]]
Sampler2DArray<float> shadowMap;
[[vk::binding(1, 2)]]
SamplerCube<float4> irradianceCube;
[[vk::binding(2, 2)]]
SamplerCube<float4> prefilteredCube;
[[vk::binding(3, 2)]]
Sampler2D<float4> brdfLut;
#elif MR_MAT_SLOTS == 1
[[vk::binding(0, 2)]]
Sampler2D<float4> baseColorTexture;
[[vk::binding(1, 2)]]
Sampler2DArray<float> shadowMap;
[[vk::binding(2, 2)]]
SamplerCube<float4> irradianceCube;
[[vk::binding(3, 2)]]
SamplerCube<float4> prefilteredCube;
[[vk::binding(4, 2)]]
Sampler2D<float4> brdfLut;
#elif MR_MAT_SLOTS == 12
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
Sampler2D<float4> clearcoatTexture;
[[vk::binding(8, 2)]]
Sampler2D<float4> clearcoatNormalTexture;
[[vk::binding(9, 2)]]
Sampler2D<float4> sheenColorTexture;
[[vk::binding(10, 2)]]
Sampler2D<float4> anisotropyTexture;
[[vk::binding(11, 2)]]
Sampler2D<float4> iridescenceThicknessTexture;
[[vk::binding(12, 2)]]
Sampler2DArray<float> shadowMap;
[[vk::binding(13, 2)]]
SamplerCube<float4> irradianceCube;
[[vk::binding(14, 2)]]
SamplerCube<float4> prefilteredCube;
[[vk::binding(15, 2)]]
Sampler2D<float4> brdfLut;
#else
#error "MR_MAT_SLOTS must be 0, 1 or 12 (the M6-04 ladder)"
#endif
#else
#if MR_MAT_SLOTS == 0
[[vk::binding(0, 2)]]
Texture2DArray<float> shadowMap : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState shadowSampler : register(s0, space2);

[[vk::binding(2, 2)]]
TextureCube<float4> irradianceCube : register(t1, space2);
[[vk::binding(3, 2)]]
SamplerState irradianceSampler : register(s1, space2);

[[vk::binding(4, 2)]]
TextureCube<float4> prefilteredCube : register(t2, space2);
[[vk::binding(5, 2)]]
SamplerState prefilteredSampler : register(s2, space2);

[[vk::binding(6, 2)]]
Texture2D<float4> brdfLut : register(t3, space2);
[[vk::binding(7, 2)]]
SamplerState brdfLutSampler : register(s3, space2);
#elif MR_MAT_SLOTS == 1
[[vk::binding(0, 2)]]
Texture2D<float4> baseColorTexture : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState baseColorSampler : register(s0, space2);

[[vk::binding(2, 2)]]
Texture2DArray<float> shadowMap : register(t1, space2);
[[vk::binding(3, 2)]]
SamplerState shadowSampler : register(s1, space2);

[[vk::binding(4, 2)]]
TextureCube<float4> irradianceCube : register(t2, space2);
[[vk::binding(5, 2)]]
SamplerState irradianceSampler : register(s2, space2);

[[vk::binding(6, 2)]]
TextureCube<float4> prefilteredCube : register(t3, space2);
[[vk::binding(7, 2)]]
SamplerState prefilteredSampler : register(s3, space2);

[[vk::binding(8, 2)]]
Texture2D<float4> brdfLut : register(t4, space2);
[[vk::binding(9, 2)]]
SamplerState brdfLutSampler : register(s4, space2);
#elif MR_MAT_SLOTS == 12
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
Texture2D<float4> clearcoatTexture : register(t7, space2);
[[vk::binding(15, 2)]]
SamplerState clearcoatSampler : register(s7, space2);

[[vk::binding(16, 2)]]
Texture2D<float4> clearcoatNormalTexture : register(t8, space2);
[[vk::binding(17, 2)]]
SamplerState clearcoatNormalSampler : register(s8, space2);

[[vk::binding(18, 2)]]
Texture2D<float4> sheenColorTexture : register(t9, space2);
[[vk::binding(19, 2)]]
SamplerState sheenColorSampler : register(s9, space2);

[[vk::binding(20, 2)]]
Texture2D<float4> anisotropyTexture : register(t10, space2);
[[vk::binding(21, 2)]]
SamplerState anisotropySampler : register(s10, space2);

[[vk::binding(22, 2)]]
Texture2D<float4> iridescenceThicknessTexture : register(t11, space2);
[[vk::binding(23, 2)]]
SamplerState iridescenceThicknessSampler : register(s11, space2);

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
#else
#error "MR_MAT_SLOTS must be 0, 1 or 12 (the M6-04 ladder)"
#endif
#endif

// --- M6-03 screen-space ambient occlusion --------------------------------
// MR_SCREEN_AO is defined only by the AO twins, so every product that existed
// before M6-03 keeps its preprocessed text and its bytecode. The factor reaches
// the pixel stage as a read-only storage buffer rather than a texture because
// all sixteen sampler slots are already spent. SDL charges pixel storage
// buffers right behind the sampler block, so the buffer is slot 16 for the
// twelve-map stages and slot 20 once the four cluster buffers take 16..19.
// Narrow tiers never compile with AO: the renderer keeps every material on the
// full tier while the pass is on, which is what makes the single base below
// always right. A short-prefix stage would charge the same buffer at its own
// shortened base and no wrapper could say so.
#if defined(MR_SCREEN_AO)
#if MR_MAT_SLOTS != 12
#error "MR_SCREEN_AO requires the twelve-map tier"
#endif

// A float array with a four-element header (width, height, reserved, reserved)
// followed by one visibility texel per pixel. The header is what lets this
// stage index the buffer without a screen-size uniform: the scene stages hold
// four uniform slots and none of them carries the target resolution.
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

// Nearest texel, no filtering: the factor is already blurred on the GPU side
// and a sampled read would need a sampler this stage does not have.
float screenSpaceAo(float2 pixel)
{
    const uint aoWidth = uint(screenAOBuffer[0]);
    const uint aoHeight = uint(screenAOBuffer[1]);
    if (aoWidth == 0u || aoHeight == 0u) {
        return 1.0;
    }
    // SV_Position is framebuffer coordinates with y down on both backends, the
    // same order ssao.slang wrote its texels in.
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

// KHR_materials_specular turns the grazing reflectance into a per-material
// value and permits an RGB f0, so the Schlick tail uses f90 instead of 1.
float3 fresnelSchlickF90(float cosTheta, float3 f0, float f90)
{
    return f0 + (f90 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 fresnelSchlickRoughnessF90(float cosTheta, float3 f0, float f90, float roughness)
{
    return f0 + (max(float3(f90 * (1.0 - roughness)), f0) - f0) *
        pow(1.0 - cosTheta, 5.0);
}

// Energy conservation for an RGB Fresnel term uses the largest channel.
float maxComponent(float3 value)
{
    return max(value.r, max(value.g, value.b));
}

// Reference copy of punctualDistanceAttenuation() in
// src/render/punctual_light.h. Point/spot intensity is candela, so irradiance
// falls off as 1/d^2; a positive range fades the light to exactly zero there.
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

// Reference copy of punctualSpotAttenuation() in src/render/punctual_light.h.
// The explicit smoothstep keeps a degenerate cone (inner == outer) defined.
float punctualSpotAttenuation(float cosAngle, float innerConeCos, float outerConeCos)
{
    float span = max(innerConeCos - outerConeCos, 1.0e-4);
    float t = saturate((cosAngle - outerConeCos) / span);
    return t * t * (3.0 - 2.0 * t);
}

// Cook-Torrance direct lighting shared by every punctual light in the loop
// below. The key directional keeps its original inline sequence so the
// no-light baseline stays byte-identical.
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

// Same lobe as shadeDirectLight, but for materials that set KHR_materials_ior
// and/or KHR_materials_specular. The diffuse weight uses the largest Fresnel
// channel so an RGB f0 cannot add energy.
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

struct TangentFrame
{
    float3 tangent;
    float3 bitangent;
};

TangentFrame derivativeTangentFrame(float3 normal, float3 worldPosition, float2 uv)
{    float3 dpdx = ddx(worldPosition);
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

// KHR_texture_transform rotates and scales the normal-map UV axes, so the
// vertex tangent frame has to follow the inverse linear part or the decoded
// normal points along the wrong world direction. The frame is re-orthonormalised
// afterwards; non-uniform scale therefore stays an approximation. A zero-area
// transform keeps the untransformed basis, matching the importer's warning.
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

// KHR_materials_iridescence: Airy reflectance of one thin film (air -> film ->
// base) at the viewing cosine. Three wavelengths approximate the visible
// spectrum. The base index comes from f0, clamped so f0 = 1 cannot divide by
// zero; sin^2 above one falls to cos = 0, which is the total-internal-
// reflection approximation the material model accepts.
float3 thinFilmReflectance(float3 f0, float cosView, float filmIor, float thicknessNm)
{
    float cosViewClamped = clamp(cosView, 0.0, 1.0);
    float sinSquareView = max(1.0 - cosViewClamped * cosViewClamped, 0.0);

    float3 sqrtF0 = sqrt(clamp(f0, float3(0.0), float3(0.99)));
    float3 baseIor = (1.0 + sqrtF0) / (1.0 - sqrtF0);

    float sinSquareFilm = sinSquareView / (filmIor * filmIor);
    float cosFilm = sqrt(max(1.0 - sinSquareFilm, 0.0));
    float3 sinSquareBase = sinSquareView / (baseIor * baseIor);
    float3 cosBase = sqrt(max(1.0 - sinSquareBase, float3(0.0)));

    // Fresnel amplitudes at the air/film and film/base interfaces.
    float r01s = (cosViewClamped - filmIor * cosFilm) /
        max(cosViewClamped + filmIor * cosFilm, 1.0e-6);
    float r01p = (filmIor * cosViewClamped - cosFilm) /
        max(filmIor * cosViewClamped + cosFilm, 1.0e-6);
    float3 r12s = (filmIor * cosFilm - baseIor * cosBase) /
        max(filmIor * cosFilm + baseIor * cosBase, 1.0e-6);
    float3 r12p = (baseIor * cosFilm - filmIor * cosBase) /
        max(baseIor * cosFilm + filmIor * cosBase, 1.0e-6);

    float3 delta = 2.0 * PI * filmIor * thicknessNm * cosFilm / float3(610.0, 550.0, 460.0);
    float3 cosTwoDelta = cos(2.0 * delta);

    float3 rsNumerator = r01s * r01s + r12s * r12s + 2.0 * r01s * r12s * cosTwoDelta;
    float3 rsDenominator = 1.0 + r01s * r01s * r12s * r12s + 2.0 * r01s * r12s * cosTwoDelta;
    float3 rpNumerator = r01p * r01p + r12p * r12p + 2.0 * r01p * r12p * cosTwoDelta;
    float3 rpDenominator = 1.0 + r01p * r01p * r12p * r12p + 2.0 * r01p * r12p * cosTwoDelta;
    return 0.5 * (rsNumerator / max(rsDenominator, 1.0e-6) +
        rpNumerator / max(rpDenominator, 1.0e-6));
}

// Estevez-Kulla sheen uses the Charlie distribution. roughness is clamped to
// 0.07 by the caller because the lobe diverges as roughness goes to zero.
float sheenDistribution(float nDotH, float roughness)
{
    float inverseRoughness = 1.0 / roughness;
    return (2.0 + inverseRoughness) *
        pow(max(1.0 - nDotH * nDotH, 0.0), 0.5 * inverseRoughness) / (2.0 * PI);
}

float3 shadeSheen(float3 shadingNormal, float3 toView, float3 toLight, float3 color,
    float roughness)
{
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);
    float nDotH = saturate(dot(shadingNormal, halfVector));
    float lDotH = saturate(dot(toLight, halfVector));

    float distribution = sheenDistribution(nDotH, roughness);
    float visibility = 1.0 / max(4.0 * (nDotL + nDotV - nDotL * nDotV), 1.0e-4);
    float3 fresnel = color + (1.0 - color) * pow(1.0 - lDotH, 5.0);
    return distribution * visibility * fresnel;
}

// Clearcoat is an independent dielectric lobe: fixed f0 = 0.04, its own normal
// and roughness. The caller applies the factor and the radiance.
float3 clearcoatSpecular(float3 coatNormal, float3 toView, float3 toLight, float roughness)
{
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(coatNormal, toLight));
    float nDotV = max(dot(coatNormal, toView), 1.0e-5);

    float3 fresnel = 0.04 + 0.96 * pow(1.0 - saturate(dot(halfVector, toView)), 5.0);
    float ndf = distributionGGX(coatNormal, halfVector, roughness);
    float geometry = geometrySmith(coatNormal, toView, toLight, roughness);
    return (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
}

// KHR_materials_anisotropy stretches the GGX lobe along the tangent frame. The
// visibility term is Filament's height-correlated form, so it already contains
// the 1 / (4 NdotV NdotL) factor and must not be divided by it again.
float3 anisotropicSpecular(
    float3 shadingNormal,
    float3 toView,
    float3 toLight,
    float3 halfVector,
    float3 anisotropyTangent,
    float3 anisotropyBitangent,
    float alphaT,
    float alphaB,
    float3 fresnel)
{
    float3 halfTangent = float3(
        dot(halfVector, anisotropyTangent),
        dot(halfVector, anisotropyBitangent),
        dot(halfVector, shadingNormal));
    float3 viewTangent = float3(
        dot(toView, anisotropyTangent),
        dot(toView, anisotropyBitangent),
        dot(toView, shadingNormal));
    float3 lightTangent = float3(
        dot(toLight, anisotropyTangent),
        dot(toLight, anisotropyBitangent),
        dot(toLight, shadingNormal));

    float denominator = halfTangent.x * halfTangent.x / (alphaT * alphaT) +
        halfTangent.y * halfTangent.y / (alphaB * alphaB) +
        halfTangent.z * halfTangent.z;
    float distribution =
        1.0 / max(PI * alphaT * alphaB * denominator * denominator, 1.0e-7);

    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);
    float lambdaView = nDotL * length(float3(
        alphaT * viewTangent.x, alphaB * viewTangent.y, viewTangent.z));
    float lambdaLight = nDotV * length(float3(
        alphaT * lightTangent.x, alphaB * lightTangent.y, lightTangent.z));
    float visibility = 0.5 / max(lambdaView + lambdaLight, 1.0e-7);

    return distribution * visibility * fresnel;
}

// Punctual-light path for materials whose iridescence and/or anisotropy layers
// are active. The key directional keeps its inline sequence; this helper only
// serves the point/spot loop, where the base helpers would ignore the layers.
float3 shadeDirectLightLayered(
    float3 shadingNormal,
    float3 toView,
    float3 toLight,
    float3 radiance,
    float shadow,
    float3 baseColor,
    float metallic,
    float roughness,
    float3 f0,
    float f90,
    bool extendedShading,
    bool iridescenceActive,
    float3 iridescenceFresnel,
    float iridescenceFactor,
    bool anisotropyActive,
    float3 anisotropyTangent,
    float3 anisotropyBitangent,
    float alphaT,
    float alphaB)
{
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    float3 fresnel = extendedShading
        ? fresnelSchlickF90(saturate(dot(halfVector, toView)), f0, f90)
        : fresnelSchlick(saturate(dot(halfVector, toView)), f0);
    if (iridescenceActive)
    {
        fresnel = lerp(fresnel, iridescenceFresnel, iridescenceFactor);
    }
    float diffuseWeight = (1.0 - maxComponent(fresnel)) * (1.0 - metallic);

    float3 specular;
    if (anisotropyActive)
    {
        specular = anisotropicSpecular(shadingNormal, toView, toLight, halfVector,
            anisotropyTangent, anisotropyBitangent, alphaT, alphaB, fresnel);
    }
    else
    {
        float ndf = distributionGGX(shadingNormal, halfVector, roughness);
        float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);
        specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    }
    return (diffuseWeight * baseColor / PI + specular) * radiance * nDotL * shadow;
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

    // Offset toward the light so back faces of double-sided geometry do not
    // sample their own depth.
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

    // NDC xy spans [-1, 1]; texture u grows right, v grows downward.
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

// M5-02 layered materials: clearcoat, sheen, anisotropy and iridescence shade
// here instead of inside shadeScene. Routing happens before the default path's
// arithmetic so assets without these extensions stay byte-identical to M5-01.
float4 shadeSceneLayered(PSInput input, float4 baseColor, uint extensionFlags)
{
    float2 metallicRoughnessUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[1], materialPS.uvTransformB[1]);
    float2 normalUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[2], materialPS.uvTransformB[2]);
    float2 occlusionUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[3], materialPS.uvTransformB[3]);
    float2 emissiveUv = applyMaterialUvTransform(
        input.uv, materialPS.uvTransformA[4], materialPS.uvTransformB[4]);

#if MR_HAS_METALLICROUGHNESS
    float3 metallicRoughness =
        MR_SAMPLE(metallicRoughnessTexture, metallicRoughnessSampler, metallicRoughnessUv).rgb;
#else
    float3 metallicRoughness = float3(1.0, 1.0, 1.0);
#endif
    float metallic = saturate(metallicRoughness.b * materialPS.factors.x);
    float roughness = clamp(metallicRoughness.g * materialPS.factors.y, 0.04, 1.0);
#if MR_HAS_OCCLUSION
    float occlusion = lerp(1.0, MR_SAMPLE(occlusionTexture, occlusionSampler, occlusionUv).r,
        materialPS.textureParams.y);
#else
    float occlusion = 1.0;
#endif

    float3 normal = normalize(input.worldNormal);
    if (!input.frontFace)
    {
        normal = -normal;
    }

    float3 tangent = input.worldTangent;
    float3 bitangent;
    // The coat normal map and the anisotropy direction map are authored in their
    // own spaces, so their frames start from this pre-correction basis; applying
    // their transforms on top of the base normal's corrected frame would stack
    // two rotations. Without vertex tangents the derivative frame is already in
    // base-normal UV space, which the showcase avoids by exporting tangents.
    float3 rawTangent;
    float3 rawBitangent;
    if (dot(tangent, tangent) > 1.0e-8)
    {
        tangent = normalize(tangent - normal * dot(normal, tangent));
        bitangent = cross(normal, tangent) * (input.tangentSign < 0.0 ? -1.0 : 1.0);
        rawTangent = tangent;
        rawBitangent = bitangent;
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
        rawTangent = frame.tangent;
        rawBitangent = frame.bitangent;
    }

#if MR_HAS_NORMAL
    float3 tangentNormal = MR_SAMPLE(normalTexture, normalSampler, normalUv).xyz * 2.0 - 1.0;
#else
    float3 tangentNormal = MR_FLAT_NORMAL_TEXEL * 2.0 - 1.0;
#endif
    tangentNormal.xy *= materialPS.textureParams.x;
    float3 shadingNormal = normalize(
        tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z);
    // M23 weather surface response: wetness darkens albedo / lowers roughness,
    // snow_cover blends upward-facing surfaces. All-zero block is a no-op.
    mrApplyWeatherSurface(baseColor.rgb, roughness, shadingNormal, framePS.fogWeather);

#if defined(MR_SCREEN_AO)
    // Fetched once per layer: --debug-view ao and the ambient multiply below
    // share one read of the buffer.
    const float aoFactor = screenSpaceAo(input.position.xy);
#endif

    // --debug-view normals/material/ao: return unlit values the tonemap pass
    // copies straight to the swapchain. Alpha-mask discard above still applies.
    if (framePS.debugParams.x > 0.5)
    {
        if (framePS.debugParams.x < 1.5)
        {
            return float4(shadingNormal * 0.5 + 0.5, 1.0);
        }
        if (framePS.debugParams.x > 3.5 && framePS.debugParams.x < 4.5)
        {
            const float fogAmount = mrFogAmount(
                framePS.cameraPosition.xyz, input.worldPosition, framePS.fogWeather);
            return float4(fogAmount, fogAmount, fogAmount, 1.0);
        }
#if defined(MR_SCREEN_AO)
        if (framePS.debugParams.x > 2.5)
        {
            return float4(aoFactor, aoFactor, aoFactor, 1.0);
        }
#endif
        return float4(baseColor.rgb, 1.0);
    }

    // KHR_materials_unlit: base color and coverage only. Lighting, emissive and
    // every other PBR property are ignored. Debug views above still resolve.
    if ((extensionFlags & kMaterialFlagUnlit) != 0)
    {
        return float4(baseColor.rgb, baseColor.a);
    }

    float3 toView = normalize(framePS.cameraPosition.xyz - input.worldPosition);
    float3 toLight = normalize(-framePS.lightDirectionIntensity.xyz);
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    // The default metallic-roughness dielectric keeps f0 = 0.04 and f90 = 1.
    // KHR_materials_ior replaces f0, and KHR_materials_specular scales both
    // ends of the Fresnel curve (and may tint f0). Metals keep their own f0
    // and f90 = 1, so neither extension changes the metal BRDF.
    bool extendedShading =
        (extensionFlags & (kMaterialFlagIor | kMaterialFlagSpecular)) != 0;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float f90 = 1.0;
    if (extendedShading)
    {
        float dielectricIor = 0.04;
        if ((extensionFlags & kMaterialFlagIor) != 0)
        {
            // ior = 0 is the legacy specular-glossiness mode: the ratio is -1,
            // so the square below evaluates to 1 as the spec requires.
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
#if MR_HAS_SPECULAR
            float specularStrength = materialPS.extensionParams.y *
                MR_SAMPLE(specularTexture, specularSampler, specularUv).a;
#else
            float specularStrength = materialPS.extensionParams.y;
#endif
#if MR_HAS_SPECULARCOLOR
            float3 specularColor = materialPS.specularColorFactor.rgb *
                MR_SAMPLE(specularColorTexture, specularColorSampler, specularColorUv).rgb;
#else
            float3 specularColor = materialPS.specularColorFactor.rgb;
#endif
            // The clamp precedes the strength multiply so specularColorFactor
            // above one cannot reflect more than the incident light.
            dielectricF0 = min(dielectricF0 * specularColor, float3(1.0)) *
                specularStrength;
            dielectricF90 = specularStrength;
        }

        f0 = lerp(dielectricF0, baseColor.rgb, metallic);
        f90 = lerp(dielectricF90, 1.0, metallic);
    }

    // ---- M5-02 layered materials -------------------------------------------
    // Each layer is guarded by its activation boolean: an extension flag with a
    // zero factor (or a black map) leaves every M5-01 expression untouched, so
    // such a material renders byte-identically to one without the extension.
    bool clearcoatActive = false;
    float clearcoatFactor = 0.0;
    float clearcoatRoughness = 1.0;
    float coatViewFresnel = 0.0;
    float3 coatNormal = normal;
    if ((extensionFlags & kMaterialFlagClearcoat) != 0)
    {
        float2 clearcoatUv = applyMaterialUvTransform(
            input.uv, materialPS.uvTransformA[7], materialPS.uvTransformB[7]);
#if MR_HAS_CLEARCOAT
        clearcoatFactor = materialPS.clearcoatParams.x *
            MR_SAMPLE(clearcoatTexture, clearcoatSampler, clearcoatUv).r;
#else
        clearcoatFactor = materialPS.clearcoatParams.x;
#endif
        clearcoatRoughness = clamp(materialPS.clearcoatParams.y, 0.04, 1.0);
        clearcoatActive = clearcoatFactor > 0.0;
        if (clearcoatActive)
        {
            float3 coatTangent = rawTangent;
            float3 coatBitangent = rawBitangent;
            if (materialPS.clearcoatParams.w > 0.5)
            {
                applyNormalUvTransform(
                    materialPS.uvTransformA[8], normal, coatTangent, coatBitangent);
            }
            float2 coatNormalUv = applyMaterialUvTransform(
                input.uv, materialPS.uvTransformA[8], materialPS.uvTransformB[8]);
#if MR_HAS_CLEARCOATNORMAL
            float3 coatTangentNormal = MR_SAMPLE(
                clearcoatNormalTexture, clearcoatNormalSampler, coatNormalUv).xyz * 2.0 - 1.0;
#else
            float3 coatTangentNormal = MR_FLAT_NORMAL_TEXEL * 2.0 - 1.0;
#endif
            coatTangentNormal.xy *= materialPS.clearcoatParams.z;
            coatNormal = normalize(coatTangent * coatTangentNormal.x +
                coatBitangent * coatTangentNormal.y + normal * coatTangentNormal.z);
            coatViewFresnel =
                0.04 + 0.96 * pow(1.0 - saturate(dot(coatNormal, toView)), 5.0);
        }
    }

    bool sheenActive = false;
    float3 sheenColor = float3(0.0, 0.0, 0.0);
    float sheenRoughness = 1.0;
    if ((extensionFlags & kMaterialFlagSheen) != 0)
    {
        float2 sheenUv = applyMaterialUvTransform(
            input.uv, materialPS.uvTransformA[9], materialPS.uvTransformB[9]);
#if MR_HAS_SHEENCOLOR
        sheenColor = materialPS.sheenParams.rgb *
            MR_SAMPLE(sheenColorTexture, sheenColorSampler, sheenUv).rgb;
#else
        sheenColor = materialPS.sheenParams.rgb;
#endif
        sheenRoughness = clamp(materialPS.sheenParams.a, 0.07, 1.0);
        sheenActive = maxComponent(sheenColor) > 0.0;
    }

    bool anisotropyActive = false;
    float3 anisotropyTangent = float3(0.0, 0.0, 0.0);
    float3 anisotropyBitangent = float3(0.0, 0.0, 0.0);
    float anisotropyAlphaT = 1.0;
    float anisotropyAlphaB = 1.0;
    if ((extensionFlags & kMaterialFlagAnisotropy) != 0)
    {
        float textureStrength = 1.0;
        float2 direction = float2(1.0, 0.0);
        if (materialPS.anisotropyParams.z > 0.5)
        {
            float2 anisotropyUv = applyMaterialUvTransform(
                input.uv, materialPS.uvTransformA[10], materialPS.uvTransformB[10]);
#if MR_HAS_ANISOTROPY
            float4 anisotropySample =
                MR_SAMPLE(anisotropyTexture, anisotropySampler, anisotropyUv);
#else
            float4 anisotropySample = MR_FLAT_NORMAL_TEXEL4;
#endif
            textureStrength = anisotropySample.b;
            float2 mapDirection = anisotropySample.rg * 2.0 - 1.0;
            float mapLengthSquared = dot(mapDirection, mapDirection);
            if (mapLengthSquared > 1.0e-12)
            {
                direction = mapDirection * rsqrt(mapLengthSquared);
            }
        }
        float strength = saturate(materialPS.anisotropyParams.x * textureStrength);
        anisotropyActive = strength > 0.0;
        if (anisotropyActive)
        {
            float rotation = materialPS.anisotropyParams.y;
            float cosine = cos(rotation);
            float sine = sin(rotation);
            float2 rotated = float2(
                cosine * direction.x - sine * direction.y,
                sine * direction.x + cosine * direction.y);

            float3 frameTangent = rawTangent;
            float3 frameBitangent = rawBitangent;
            if (materialPS.anisotropyParams.w > 0.5)
            {
                applyNormalUvTransform(
                    materialPS.uvTransformA[10], normal, frameTangent, frameBitangent);
            }
            anisotropyTangent = normalize(
                frameTangent * rotated.x + frameBitangent * rotated.y);
            anisotropyBitangent = cross(normal, anisotropyTangent);

            float alpha = roughness * roughness;
            float aspect = sqrt(1.0 - 0.9 * strength);
            anisotropyAlphaT = max(alpha / aspect, 1.0e-4);
            anisotropyAlphaB = max(alpha * aspect, 1.0e-4);
        }
    }

    bool iridescenceActive = false;
    float3 iridescenceFresnel = float3(0.0, 0.0, 0.0);
    if ((extensionFlags & kMaterialFlagIridescence) != 0)
    {
        iridescenceActive = materialPS.iridescenceParams.x > 0.0;
        if (iridescenceActive)
        {
            float2 thicknessUv = applyMaterialUvTransform(
                input.uv, materialPS.uvTransformA[11], materialPS.uvTransformB[11]);
#if MR_HAS_IRIDESCENCETHICKNESS
            float thickness = lerp(materialPS.iridescenceParams.z,
                materialPS.iridescenceParams.w,
                MR_SAMPLE(iridescenceThicknessTexture, iridescenceThicknessSampler,
                    thicknessUv).g);
#else
            float thickness = lerp(materialPS.iridescenceParams.z,
                materialPS.iridescenceParams.w, 1.0);
#endif
            iridescenceFresnel = thinFilmReflectance(
                f0, nDotV, max(materialPS.iridescenceParams.y, 1.0), thickness);
        }
    }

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
    if (iridescenceActive)
    {
        fresnel = lerp(fresnel, iridescenceFresnel, materialPS.iridescenceParams.x);
        diffuseWeight = (1.0 - maxComponent(fresnel)) * (1.0 - metallic);
    }
    float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);

    float shadow = sampleDirectionalShadow(input.worldPosition, normal);
    if (framePS.shadowParams.w > 1.5)
    {
        return float4(shadow, shadow, shadow, 1.0);
    }

    float3 radiance = framePS.lightColor.rgb * framePS.lightDirectionIntensity.w;
    float3 specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    if (anisotropyActive)
    {
        specular = anisotropicSpecular(shadingNormal, toView, toLight, halfVector,
            anisotropyTangent, anisotropyBitangent, anisotropyAlphaT, anisotropyAlphaB, fresnel);
    }
    float3 direct = (diffuseWeight * baseColor.rgb / PI + specular) * radiance * nDotL * shadow;

    float3 sheenDirect = float3(0.0, 0.0, 0.0);
    float3 coatDirect = float3(0.0, 0.0, 0.0);
    if (sheenActive)
    {
        sheenDirect += shadeSheen(shadingNormal, toView, toLight, sheenColor, sheenRoughness) *
            radiance * nDotL * shadow;
    }
    if (clearcoatActive)
    {
        coatDirect += clearcoatSpecular(coatNormal, toView, toLight, clearcoatRoughness) *
            radiance * saturate(dot(coatNormal, toLight)) * shadow;
    }

    // Imported point/spot lights are unshadowed for now; the key directional
    // above owns the single shadow map. The count is 0 for assets without
    // KHR_lights_punctual, which leaves the previous lighting untouched.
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
        if (anisotropyActive || iridescenceActive)
        {
            direct += shadeDirectLightLayered(
                shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                baseColor.rgb, metallic, roughness, f0, f90, extendedShading,
                iridescenceActive, iridescenceFresnel, materialPS.iridescenceParams.x,
                anisotropyActive, anisotropyTangent, anisotropyBitangent,
                anisotropyAlphaT, anisotropyAlphaB);
        }
        else if (extendedShading)
        {
            direct += shadeDirectLightExtended(
                shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                baseColor.rgb, metallic, roughness, f0, f90);
        }
        else
        {
            direct += shadeDirectLight(
                shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                baseColor.rgb, metallic, roughness, f0);
        }
        if (sheenActive)
        {
            sheenDirect += shadeSheen(shadingNormal, toView, punctualToLight, sheenColor,
                sheenRoughness) * punctualRadiance *
                saturate(dot(shadingNormal, punctualToLight));
        }
        if (clearcoatActive)
        {
            coatDirect += clearcoatSpecular(coatNormal, toView, punctualToLight,
                clearcoatRoughness) * punctualRadiance *
                saturate(dot(coatNormal, punctualToLight));
        }
    }

#if MR_FORWARD_PLUS
    // Finite-range point/spot lights live in the 2D cluster lists instead of the
    // eight global slots. The tile covers this pixel; an over-full tile walks
    // the whole clustered pool rather than its truncated index list.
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
            if (anisotropyActive || iridescenceActive)
            {
                direct += shadeDirectLightLayered(
                    shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                    baseColor.rgb, metallic, roughness, f0, f90, extendedShading,
                    iridescenceActive, iridescenceFresnel, materialPS.iridescenceParams.x,
                    anisotropyActive, anisotropyTangent, anisotropyBitangent,
                    anisotropyAlphaT, anisotropyAlphaB);
            }
            else if (extendedShading)
            {
                direct += shadeDirectLightExtended(
                    shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                    baseColor.rgb, metallic, roughness, f0, f90);
            }
            else
            {
                direct += shadeDirectLight(
                    shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                    baseColor.rgb, metallic, roughness, f0);
            }
            if (sheenActive)
            {
                sheenDirect += shadeSheen(shadingNormal, toView, punctualToLight,
                    sheenColor, sheenRoughness) * punctualRadiance *
                    saturate(dot(shadingNormal, punctualToLight));
            }
            if (clearcoatActive)
            {
                coatDirect += clearcoatSpecular(coatNormal, toView, punctualToLight,
                    clearcoatRoughness) * punctualRadiance *
                    saturate(dot(coatNormal, punctualToLight));
            }
        }
    }
#endif

    float3 ambientDiffuse;
    float3 ambientSpecular;
    if (framePS.iblParams.x > 0.5)
    {
        // Split-sum approximation: the environment is convolved offline into a
        // cosine-weighted irradiance cube, a GGX-prefiltered radiance cube and
        // the residual GGX/Smith Fresnel integral in the BRDF LUT.
        float viewCosine = saturate(dot(shadingNormal, toView));
        float3 irradiance = MR_SAMPLE(irradianceCube, irradianceSampler, shadingNormal).rgb;
        float3 reflection = reflect(-toView, shadingNormal);
        float3 prefiltered = MR_SAMPLE_LEVEL(
            prefilteredCube, prefilteredSampler, reflection,
            roughness * framePS.iblParams.y).rgb;
        float2 brdf = MR_SAMPLE(brdfLut, brdfLutSampler, float2(viewCosine, roughness)).rg;

        if (extendedShading || iridescenceActive)
        {
            float3 ambientFresnel;
            if (extendedShading)
            {
                ambientFresnel = fresnelSchlickRoughnessF90(viewCosine, f0, f90, roughness);
            }
            else
            {
                ambientFresnel = fresnelSchlickRoughness(viewCosine, f0, roughness);
            }
            if (iridescenceActive)
            {
                ambientFresnel = lerp(
                    ambientFresnel, iridescenceFresnel, materialPS.iridescenceParams.x);
            }
            ambientDiffuse = (1.0 - maxComponent(ambientFresnel)) * (1.0 - metallic) *
                baseColor.rgb * irradiance;

            float3 ambientSpecularFresnel = f0 * brdf.x + f90 * brdf.y;
            if (iridescenceActive)
            {
                ambientSpecularFresnel = lerp(ambientSpecularFresnel, iridescenceFresnel,
                    materialPS.iridescenceParams.x);
            }
            ambientSpecular = prefiltered * ambientSpecularFresnel;
        }
        else
        {
            float3 ambientFresnel = fresnelSchlickRoughness(viewCosine, f0, roughness);
            ambientDiffuse = (1.0 - ambientFresnel) * (1.0 - metallic) *
                baseColor.rgb * irradiance;
            ambientSpecular = prefiltered * (f0 * brdf.x + brdf.y);
        }
    }
    else
    {
        float3 ambientIrradiance = lerp(framePS.groundAmbient.rgb, framePS.skyAmbient.rgb,
            0.5 + 0.5 * shadingNormal.y);
        ambientDiffuse = diffuseWeight * baseColor.rgb * ambientIrradiance;
        ambientSpecular = f0 * ambientIrradiance * (1.0 - roughness) * (1.0 - roughness);
    }

    float3 sheenAmbient = float3(0.0, 0.0, 0.0);
    if (sheenActive)
    {
        if (framePS.iblParams.x > 0.5)
        {
            float3 sheenReflection = reflect(-toView, shadingNormal);
            float3 sheenPrefiltered = MR_SAMPLE_LEVEL(prefilteredCube, prefilteredSampler,
                sheenReflection, sheenRoughness * framePS.iblParams.y).rgb;
            float2 sheenBrdf = MR_SAMPLE(brdfLut, brdfLutSampler,
                float2(saturate(dot(shadingNormal, toView)), sheenRoughness)).rg;
            sheenAmbient = sheenPrefiltered * (sheenColor * sheenBrdf.x + sheenBrdf.y);
        }
        else
        {
            float3 sheenIrradiance = lerp(framePS.groundAmbient.rgb, framePS.skyAmbient.rgb,
                0.5 + 0.5 * shadingNormal.y);
            sheenAmbient = sheenColor * sheenIrradiance * (1.0 - sheenRoughness) *
                (1.0 - sheenRoughness);
        }
    }

    float3 coatAmbient = float3(0.0, 0.0, 0.0);
    if (clearcoatActive)
    {
        if (framePS.iblParams.x > 0.5)
        {
            float3 coatReflection = reflect(-toView, coatNormal);
            float3 coatPrefiltered = MR_SAMPLE_LEVEL(prefilteredCube, prefilteredSampler,
                coatReflection, clearcoatRoughness * framePS.iblParams.y).rgb;
            float2 coatBrdf = MR_SAMPLE(brdfLut, brdfLutSampler,
                float2(saturate(dot(coatNormal, toView)), clearcoatRoughness)).rg;
            coatAmbient = coatPrefiltered * (0.04 * coatBrdf.x + coatBrdf.y);
        }
        else
        {
            float3 coatIrradiance = lerp(framePS.groundAmbient.rgb, framePS.skyAmbient.rgb,
                0.5 + 0.5 * coatNormal.y);
            coatAmbient = float3(0.04, 0.04, 0.04) * coatIrradiance *
                (1.0 - clearcoatRoughness) * (1.0 - clearcoatRoughness);
        }
    }

    // Base layer (with sheen) under the coat attenuation, then the coat's own
    // ambient. Occlusion applies last to the assembled ambient, as before.
    float3 ambient = ambientDiffuse + ambientSpecular;
    if (sheenActive)
    {
        ambient += sheenAmbient;
    }
    if (clearcoatActive)
    {
        ambient = ambient * (1.0 - clearcoatFactor * coatViewFresnel) + coatAmbient;
    }
    ambient *= occlusion;
#if defined(MR_SCREEN_AO)
    // Screen-space occlusion sits on top of the baked texture occlusion: the map
    // is per-surface and this is per-pixel geometry, so both multiply.
    ambient *= aoFactor;
#endif

    if (sheenActive)
    {
        direct += sheenDirect;
    }
    if (clearcoatActive)
    {
        direct = direct * (1.0 - clearcoatFactor * coatViewFresnel) + coatDirect;
    }

#if MR_HAS_EMISSIVE
    float3 emissive = MR_SAMPLE(emissiveTexture, emissiveSampler, emissiveUv).rgb *
        materialPS.emissiveFactor.rgb;
#else
    float3 emissive = float3(0.0, 0.0, 0.0);
#endif

    return float4(direct + ambient + emissive, baseColor.a);
}

// Linear HDR radiance plus coverage, before any blending. The alphaMask discard
// happens here so both passes cut the same holes.
float4 shadeScene(PSInput input)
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

#if MR_HAS_BASECOLOR
    float4 baseColor = MR_SAMPLE(baseColorTexture, baseColorSampler, baseColorUv) *
        materialPS.baseColorFactor * input.color;
#else
    float4 baseColor = float4(1.0, 1.0, 1.0, 1.0) *
        materialPS.baseColorFactor * input.color;
#endif

    float alphaMode = materialPS.factors.w;
    if (alphaMode > 0.5 && alphaMode < 1.5 && baseColor.a < materialPS.factors.z)
    {
        discard;
    }

    uint extensionFlags = uint(materialPS.extensionParams.z + 0.5);
    // M5-02 layered materials. The four extra models are shaded in their own
    // function: inline layer statements reorder this path's DXIL arithmetic and
    // flip pixels in the frozen D3D12 baseline, so flagged materials route here
    // before any M5-01 shading runs and unflagged materials keep the M5-01
    // instruction stream untouched.
    if ((extensionFlags & (kMaterialFlagClearcoat | kMaterialFlagSheen |
            kMaterialFlagAnisotropy | kMaterialFlagIridescence)) != 0)
    {
        return shadeSceneLayered(input, baseColor, extensionFlags);
    }

#if MR_HAS_METALLICROUGHNESS
    float3 metallicRoughness =
        MR_SAMPLE(metallicRoughnessTexture, metallicRoughnessSampler, metallicRoughnessUv).rgb;
#else
    float3 metallicRoughness = float3(1.0, 1.0, 1.0);
#endif
    float metallic = saturate(metallicRoughness.b * materialPS.factors.x);
    float roughness = clamp(metallicRoughness.g * materialPS.factors.y, 0.04, 1.0);
#if MR_HAS_OCCLUSION
    float occlusion = lerp(1.0, MR_SAMPLE(occlusionTexture, occlusionSampler, occlusionUv).r,
        materialPS.textureParams.y);
#else
    float occlusion = 1.0;
#endif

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

#if MR_HAS_NORMAL
    float3 tangentNormal = MR_SAMPLE(normalTexture, normalSampler, normalUv).xyz * 2.0 - 1.0;
#else
    float3 tangentNormal = MR_FLAT_NORMAL_TEXEL * 2.0 - 1.0;
#endif
    tangentNormal.xy *= materialPS.textureParams.x;
    float3 shadingNormal = normalize(
        tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z);
    // M23 weather surface response: wetness darkens albedo / lowers roughness,
    // snow_cover blends upward-facing surfaces. All-zero block is a no-op.
    mrApplyWeatherSurface(baseColor.rgb, roughness, shadingNormal, framePS.fogWeather);

#if defined(MR_SCREEN_AO)
    // Fetched once per layer: --debug-view ao and the ambient multiply below
    // share one read of the buffer.
    const float aoFactor = screenSpaceAo(input.position.xy);
#endif

    // --debug-view normals/material/ao: return unlit values the tonemap pass
    // copies straight to the swapchain. Alpha-mask discard above still applies.
    if (framePS.debugParams.x > 0.5)
    {
        if (framePS.debugParams.x < 1.5)
        {
            return float4(shadingNormal * 0.5 + 0.5, 1.0);
        }
        if (framePS.debugParams.x > 3.5 && framePS.debugParams.x < 4.5)
        {
            const float fogAmount = mrFogAmount(
                framePS.cameraPosition.xyz, input.worldPosition, framePS.fogWeather);
            return float4(fogAmount, fogAmount, fogAmount, 1.0);
        }
#if defined(MR_SCREEN_AO)
        if (framePS.debugParams.x > 2.5)
        {
            return float4(aoFactor, aoFactor, aoFactor, 1.0);
        }
#endif
        return float4(baseColor.rgb, 1.0);
    }

    // KHR_materials_unlit: base color and coverage only. Lighting, emissive and
    // every other PBR property are ignored. Debug views above still resolve.
    if ((extensionFlags & kMaterialFlagUnlit) != 0)
    {
        return float4(baseColor.rgb, baseColor.a);
    }

    float3 toView = normalize(framePS.cameraPosition.xyz - input.worldPosition);
    float3 toLight = normalize(-framePS.lightDirectionIntensity.xyz);
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    // The default metallic-roughness dielectric keeps f0 = 0.04 and f90 = 1.
    // KHR_materials_ior replaces f0, and KHR_materials_specular scales both
    // ends of the Fresnel curve (and may tint f0). Metals keep their own f0
    // and f90 = 1, so neither extension changes the metal BRDF.
    bool extendedShading =
        (extensionFlags & (kMaterialFlagIor | kMaterialFlagSpecular)) != 0;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float f90 = 1.0;
    if (extendedShading)
    {
        float dielectricIor = 0.04;
        if ((extensionFlags & kMaterialFlagIor) != 0)
        {
            // ior = 0 is the legacy specular-glossiness mode: the ratio is -1,
            // so the square below evaluates to 1 as the spec requires.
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
#if MR_HAS_SPECULAR
            float specularStrength = materialPS.extensionParams.y *
                MR_SAMPLE(specularTexture, specularSampler, specularUv).a;
#else
            float specularStrength = materialPS.extensionParams.y;
#endif
#if MR_HAS_SPECULARCOLOR
            float3 specularColor = materialPS.specularColorFactor.rgb *
                MR_SAMPLE(specularColorTexture, specularColorSampler, specularColorUv).rgb;
#else
            float3 specularColor = materialPS.specularColorFactor.rgb;
#endif
            // The clamp precedes the strength multiply so specularColorFactor
            // above one cannot reflect more than the incident light.
            dielectricF0 = min(dielectricF0 * specularColor, float3(1.0)) *
                specularStrength;
            dielectricF90 = specularStrength;
        }

        f0 = lerp(dielectricF0, baseColor.rgb, metallic);
        f90 = lerp(dielectricF90, 1.0, metallic);
    }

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
    float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);

    float shadow = sampleDirectionalShadow(input.worldPosition, normal);
    if (framePS.shadowParams.w > 1.5)
    {
        return float4(shadow, shadow, shadow, 1.0);
    }

    float3 radiance = framePS.lightColor.rgb * framePS.lightDirectionIntensity.w;
    float3 specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    float3 direct = (diffuseWeight * baseColor.rgb / PI + specular) * radiance * nDotL * shadow;

    // Imported point/spot lights are unshadowed for now; the key directional
    // above owns the single shadow map. The count is 0 for assets without
    // KHR_lights_punctual, which leaves the previous lighting untouched.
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
                baseColor.rgb, metallic, roughness, f0, f90);
        }
        else
        {
            direct += shadeDirectLight(
                shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                baseColor.rgb, metallic, roughness, f0);
        }
    }

#if MR_FORWARD_PLUS
    // Same per-tile clustered loop as the layered path above.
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
                    baseColor.rgb, metallic, roughness, f0, f90);
            }
            else
            {
                direct += shadeDirectLight(
                    shadingNormal, toView, punctualToLight, punctualRadiance, 1.0,
                    baseColor.rgb, metallic, roughness, f0);
            }
        }
    }
#endif

    float3 ambientDiffuse;
    float3 ambientSpecular;
    if (framePS.iblParams.x > 0.5)
    {
        // Split-sum approximation: the environment is convolved offline into a
        // cosine-weighted irradiance cube, a GGX-prefiltered radiance cube and
        // the residual GGX/Smith Fresnel integral in the BRDF LUT.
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
                baseColor.rgb * irradiance;
            ambientSpecular = prefiltered * (f0 * brdf.x + f90 * brdf.y);
        }
        else
        {
            float3 ambientFresnel = fresnelSchlickRoughness(viewCosine, f0, roughness);
            ambientDiffuse = (1.0 - ambientFresnel) * (1.0 - metallic) *
                baseColor.rgb * irradiance;
            ambientSpecular = prefiltered * (f0 * brdf.x + brdf.y);
        }
    }
    else
    {
        float3 ambientIrradiance = lerp(framePS.groundAmbient.rgb, framePS.skyAmbient.rgb,
            0.5 + 0.5 * shadingNormal.y);
        ambientDiffuse = diffuseWeight * baseColor.rgb * ambientIrradiance;
        ambientSpecular = f0 * ambientIrradiance * (1.0 - roughness) * (1.0 - roughness);
    }
    float3 ambient = (ambientDiffuse + ambientSpecular) * occlusion;
#if defined(MR_SCREEN_AO)
    // Screen-space occlusion sits on top of the baked texture occlusion: the map
    // is per-surface and this is per-pixel geometry, so both multiply.
    ambient *= aoFactor;
#endif

#if MR_HAS_EMISSIVE
    float3 emissive = MR_SAMPLE(emissiveTexture, emissiveSampler, emissiveUv).rgb *
        materialPS.emissiveFactor.rgb;
#else
    float3 emissive = float3(0.0, 0.0, 0.0);
#endif

    return float4(direct + ambient + emissive, baseColor.a);
}

// Weighted-blended OIT layer weight (McGuire & Bavoil 2013 shape). Depth enters
// as a world-space distance instead of SV_Position.z because the projected
// depth convention differs per backend while view distance does not. The
// resolution divides by the same weight sum everywhere, so only the ratios of
// these weights matter: near layers must outweigh far ones, and opaque layers
// must outweigh thin ones. Clamping to 1 keeps the fp16 accumulation targets
// overflow-free no matter how many layers stack up.
float oitWeight(float alpha, float viewDistance, float depthRange)
{
    float zb = clamp(viewDistance / max(depthRange, 1.0e-3), 0.0, 1.0);
    float alphaTerm = pow(clamp(alpha, 0.0, 1.0) * 0.9 + 0.1, 3.0);
    float depthTerm = 1.0 / (0.1 + zb * zb);
    return clamp(alphaTerm * depthTerm * 0.1, 2.0e-4, 1.0);
}
