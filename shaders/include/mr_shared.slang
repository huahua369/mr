#pragma once

// Keep these layouts in sync with src/render/shader_types.h.
// All members are 16-byte aligned so std140/D3D cbuffer packing matches.

struct SceneVSUniforms
{
    float4x4 modelViewProjection;
    float4x4 model;
};

struct ScenePSUniforms
{
    float4 baseColorFactor;
    float4 cameraPositionExposure;   // xyz: camera position, w: exposure
    float4 lightDirectionIntensity;  // xyz: light travel direction, w: intensity
};

struct TonemapPSUniforms
{
    float exposure;
    uint outputSrgb;
    float2 padding;
};
