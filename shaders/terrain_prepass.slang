#include "terrain_common.slang"

// M22 terrain depth-normal prepass fragment stage. It reuses terrain.vert so
// the displaced clipmap grid, heights and normals are identical to the main
// terrain draw; this stage turns the view-space normal and distance into the
// gbuffer texel the SSAO compute stage reads, so terrain occludes the scene
// and can itself be occluded.
struct PrepassPS
{
    float4x4 view;
};

[[vk::binding(0, 3)]]
ConstantBuffer<PrepassPS> prepassPS : register(b0, space3);

struct TerrainPrepassInput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float3 worldNormal : TEXCOORD1;
};

[shader("fragment")]
float4 PSMain(TerrainPrepassInput input) : SV_Target
{
    const float3 viewPosition = mul(prepassPS.view, float4(input.worldPosition, 1.0)).xyz;
    const float3 viewNormal = normalize(mul((float3x3)prepassPS.view, input.worldNormal));
    return float4(-viewPosition.z, viewNormal);
}
