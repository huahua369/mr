#pragma once

// Shared by the M22 terrain stages: the vertex uniforms, the clipmap vertex
// layout and the cell morph that closes the seam between two ring levels.

#include "mr_shared.slang"

struct TerrainFrameVS
{
    float4x4 viewProjection;
    float4 center;      // xy: snapped world centre (matching cell grid)
    float4 heightInfo;  // x: width, y: height, z: 1 / width, w: 1 / height
    float4 heightWorld; // x: originX, y: originZ, z: 1 / spacing, w: spacing
};

struct TerrainVSInput
{
    [[vk::location(0)]] float2 cell : TEXCOORD0;
    [[vk::location(1)]] float2 level : TEXCOORD1;
};

struct TerrainVSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float3 worldNormal : TEXCOORD1;
};

// Pull odd cell coordinates toward the coarser grid inside a two-cell band at
// the outer boundary. At the boundary itself every odd coordinate lands on its
// even neighbour, the seam vertices and heights then match the coarser ring
// vertex for vertex and no T-junction crack opens between the two levels.
float2 terrainMorphedCell(float2 cell, float outerCells)
{
    if (outerCells <= 0.0)
    {
        return cell;
    }
    const float distanceToEdge = outerCells - max(abs(cell.x), abs(cell.y));
    const float blend = saturate(1.0 - distanceToEdge * 0.5);
    return lerp(cell, 2.0 * round(cell * 0.5), blend);
}
