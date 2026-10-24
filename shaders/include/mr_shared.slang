#pragma once

// Keep these layouts in sync with src/render/shader_types.h.
// All members are 16-byte aligned so std140/D3D cbuffer packing matches.

struct SceneFrameVS
{
    float4x4 viewProjection;
};

struct SceneDrawVS
{
    float4x4 model;
    float4x4 normalMatrix;
};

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
};

struct SceneMaterialPS
{
    float4 baseColorFactor;
    float4 emissiveFactor;          // rgb: emissive multiplier
    float4 factors;                 // x: metallic, y: roughness, z: alpha cutoff, w: alpha mode
    float4 textureParams;           // x: normal scale, y: occlusion strength
};

struct SkyPSUniforms
{
    float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 lightDirectionIntensity; // xyz: direction the light travels, w: intensity
    float4 lightColor;
    float4 skyZenith;
    float4 skyHorizon;
    float4 groundColor;
};

struct TonemapPSUniforms
{
    float exposure;
    uint outputSrgb;
    float2 padding;
};

struct ShadowDebugPSUniforms
{
    float4 params; // x: encode sRGB
};

struct IblEnvPSUniforms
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
