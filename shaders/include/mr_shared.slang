#pragma once

// Keep these layouts in sync with src/render/shader_types.h.
// All members are 16-byte aligned so std140/D3D cbuffer packing matches.

#include "fog.slang"

struct SceneFrameVS
{
    float4x4 viewProjection;
};

// Per-instance transforms arrive as eight float4 vertex attributes holding the
// column-major C++ matrices byte for byte, so each attribute is one matrix
// column. float4x4() builds from rows, so transposing the constructed matrix
// restores the value the per-draw constant buffer carried before instancing.
float4x4 columnsToMatrix(float4 c0, float4 c1, float4 c2, float4 c3)
{
    return transpose(float4x4(c0, c1, c2, c3));
}

struct SceneFramePS
{
    float4 cameraPosition;         // xyz: camera position
    float4 lightDirectionIntensity; // xyz: direction the light travels, w: intensity
    float4 lightColor;              // rgb: light color
    float4 skyAmbient;              // rgb: ambient irradiance from above
    float4 groundAmbient;           // rgb: ambient irradiance from below
    float4x4 lightViewProjection;   // world -> directional shadow clip space
    float4 shadowParams;            // x: depth bias, y: normal offset (world), z: PCF radius (texels), w: enabled
    float4 shadowTexel;             // x: 1 / shadow map size, y: world units per texel
    float4 iblParams;               // x: enabled, y: prefiltered cubemap max mip
    float4 oitParams;               // x: weight depth range in world units
    float4 debugParams;             // x: 0 off, 1 world normals, 2 base color
    // M21-01/02 cascaded directional shadows. Old fields above keep their
    // frozen offsets; the cascade block is only read while cascadeParams.x > 1.
    float4x4 cascadeLightViewProjection[4];
    float4x4 cascadeCameraView;
    float4 cascadeShadowParams[4];  // x bias, y normal offset world, z PCF radius, w valid
    float4 cascadeTexel[4];         // x 1/map size, y world/texel, z split far, w split near
    float4 cascadeParams;           // x count, y blend, z camera near, w camera far
    // M23 fog and weather block, appended after every frozen field. Zero
    // values keep mrApplyFog / mrApplyWeatherSurface exact no-ops.
    FogWeatherBlock fogWeather;
};

// Keep in sync with mr::shader::kMaterialTextureSlots. Slots follow the
// scene_shade.slang binding order: baseColor, metallicRoughness, normal,
// occlusion, emissive, specular, specularColor, clearcoat, clearcoatNormal,
// sheenColor, anisotropy, iridescenceThickness. A holds (m00, m01, m10, m11)
// for uv' = A.xy * uv.x + A.zw * uv.y + offset, B holds the offset in xy.
static const uint kMaterialTextureSlots = 12;

// Mirrors mr::shader::kMaterialFlag* in src/render/shader_types.h.
static const uint kMaterialFlagUnlit = 1u << 0;
static const uint kMaterialFlagIor = 1u << 1;
static const uint kMaterialFlagSpecular = 1u << 2;
static const uint kMaterialFlagClearcoat = 1u << 3;
static const uint kMaterialFlagSheen = 1u << 4;
static const uint kMaterialFlagAnisotropy = 1u << 5;
static const uint kMaterialFlagIridescence = 1u << 6;

struct SceneMaterialPS
{
    float4 baseColorFactor;
    float4 emissiveFactor;          // rgb: emissive multiplier
    float4 factors;                 // x: metallic, y: roughness, z: alpha cutoff, w: alpha mode
    float4 textureParams;           // x: normal scale, y: occlusion strength, z: 1 when the normal UV transform is non-identity
    float4 specularColorFactor;     // rgb: KHR_materials_specular color factor
    float4 extensionParams;         // x: ior, y: specular factor, z: kMaterialFlag* bits
    float4 clearcoatParams;         // x: factor, y: roughness, z: normal scale, w: coat-normal UV transform
    float4 sheenParams;             // rgb: color factor, a: roughness
    float4 anisotropyParams;        // x: strength, y: rotation, z: has direction map, w: direction-map UV transform
    float4 iridescenceParams;       // x: factor, y: film ior, z/w: thickness min/max (nm)
    float4 uvTransformA[kMaterialTextureSlots];
    float4 uvTransformB[kMaterialTextureSlots];
};

float2 applyMaterialUvTransform(float2 uv, float4 transformA, float4 transformB)
{
    return float2(
        transformA.x * uv.x + transformA.y * uv.y,
        transformA.z * uv.x + transformA.w * uv.y) + transformB.xy;
}

// Keep the count in sync with mr::light::kMaxPunctualLights in
// src/render/punctual_light.h; SceneLightsPS is 16 + 64 * count bytes.
static const uint kMaxPunctualLights = 8;

struct SceneLightPS
{
    float4 positionRange;   // xyz: world position, w: range (0 = infinite)
    float4 directionType;   // xyz: direction the light travels, w: 0 directional / 1 point / 2 spot
    float4 colorIntensity;  // rgb: color, w: candela (point/spot) or lux (directional)
    float4 cone;            // x: inner cone cosine, y: outer cone cosine
};

struct SceneLightsPS
{
    float4 counts;          // x: active light count (<= kMaxPunctualLights)
    SceneLightPS lights[kMaxPunctualLights];
};

struct SkyPSUniforms
{
    float4x4 inverseViewProjection;
    float4 cameraPosition;          // M23: xyz camera position
    FogWeatherBlock fogWeather;     // M23: same block the surface stages read
    float4 debugParams;             // x: 0 off, 4 fog coverage view
};

struct TonemapPSUniforms
{
    float exposure;
    uint outputSrgb;
    uint oitEnabled;
    uint bloomEnabled;
    float bloomIntensity;
    uint debugView;         // 0 off, otherwise skip exposure/bloom/ACES
    uint particleEnabled;   // M23: composite the premultiplied particle layer
    float padding;
};

// Shared by the three bloom passes. thresholdKnee.z carries the exposure so
// the prefilter thresholds display-referred values without a second uniform.
struct BloomPSUniforms
{
    float4 thresholdKnee; // x: threshold, y: knee, z: exposure, w: oitEnabled
    float4 texelSize;     // xy: 1 / source texture size
};

struct FxaaPSUniforms
{
    float2 rcpFrame;   // 1 / target size
    float targetSrgb;  // 1 when the target format is sRGB (write linear back)
    float padding;
};

// M16-01 / M24 TAA resolve. Keep in sync with src/render/shader_types.h.
struct TaaPSUniforms
{
    float4x4 inverseViewProjection;
    float4x4 previousViewProjection;
    float4 params; // xy 1/size, z history weight, w history valid
    float4 knobs;  // x sharpening, y motion enabled, zw jitter delta in UV
};

struct ShadowDebugPSUniforms
{
    float4 params; // x: encode sRGB
};

struct SkyCubePSUniforms
{
    float4 face;                    // x: cubemap face index (0..5)
    float4 lightDirectionIntensity; // xyz: direction the light travels, w: intensity
    float4 lightColor;
    float4 skyZenith;
    float4 skyHorizon;
    float4 groundColor;
};

struct IblFilterPSUniforms
{
    float4 faceParams;   // x: face, y: roughness, z: environment mip to sample
    float4 sourceParams; // x: mode (0 irradiance, 1 prefiltered specular), y: unused
};

// SDL_gpu's Vulkan backend never reflects SPIR-V: it builds each descriptor
// layout from the pipeline's create-info counts, and every sampler slot it
// creates is a VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER. The D3D12-style
// "texture + SamplerState" pairs therefore describe a layout that does not
// exist, so the SPIR-V target declares combined types at compact bindings and
// keeps the separate pairs for DXIL, whose bytes the pixel gates froze.
//
// One call site serves both targets: on Vulkan the sampler argument disappears
// from the expanded text, so the sampler variables never have to exist.
#if defined(MR_VULKAN)
#define MR_SAMPLE(texture, sampler, coords) (texture).Sample(coords)
#define MR_SAMPLE_LEVEL(texture, sampler, coords, lod) (texture).SampleLevel(coords, lod)
#else
#define MR_SAMPLE(texture, sampler, coords) (texture).Sample(sampler, coords)
#define MR_SAMPLE_LEVEL(texture, sampler, coords, lod) (texture).SampleLevel(sampler, coords, lod)
#endif

// SDL's Metal layout places fragment storage buffers immediately after the
// fragment uniform buffers, while D3D12/Vulkan keep them at t14..t20 to avoid
// the sampler slots. The number of fragment uniform buffers differs per family
// (terrain 2, scene/oit/water 3, transmission 4), so MR_METAL_PS_SB_BASE picks
// the right compact register aliases for the Metal-only declarations below;
// non-Metal targets never expand these macros and keep their exact bytecode.
#if defined(MR_METAL)
#ifndef MR_METAL_PS_SB_BASE
#define MR_METAL_PS_SB_BASE 3
#endif
#if MR_METAL_PS_SB_BASE == 2
#define MR_METAL_PS_REG0 register(t2, space2)
#define MR_METAL_PS_REG1 register(t3, space2)
#define MR_METAL_PS_REG2 register(t4, space2)
#define MR_METAL_PS_REG3 register(t5, space2)
#define MR_METAL_PS_REG4 register(t6, space2)
#define MR_METAL_PS_REG5 register(t7, space2)
#elif MR_METAL_PS_SB_BASE == 4
#define MR_METAL_PS_REG0 register(t4, space2)
#define MR_METAL_PS_REG1 register(t5, space2)
#define MR_METAL_PS_REG2 register(t6, space2)
#define MR_METAL_PS_REG3 register(t7, space2)
#define MR_METAL_PS_REG4 register(t8, space2)
#define MR_METAL_PS_REG5 register(t9, space2)
#else
#define MR_METAL_PS_REG0 register(t3, space2)
#define MR_METAL_PS_REG1 register(t4, space2)
#define MR_METAL_PS_REG2 register(t5, space2)
#define MR_METAL_PS_REG3 register(t6, space2)
#define MR_METAL_PS_REG4 register(t7, space2)
#define MR_METAL_PS_REG5 register(t8, space2)
#endif
#endif

// Slang's Metal backend aborts on a matrix element type in a StructuredBuffer
// ("Unknown addressspace encountered"), so the Metal branch declares the
// skinning palettes as float4 columns. A column-major float4x4 in memory holds
// one float4 per column, so the matrix comes back with a transpose; the other
// targets keep the matrix element and read it directly.
#if defined(MR_METAL)
#define MR_SKIN_MATRIX(buffer, index) \
    transpose(float4x4((buffer)[(index) * 4u], (buffer)[(index) * 4u + 1u], \
        (buffer)[(index) * 4u + 2u], (buffer)[(index) * 4u + 3u]))
#else
#define MR_SKIN_MATRIX(buffer, index) (buffer)[(index)]
#endif
