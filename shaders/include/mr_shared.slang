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
