#include "terrain_common.slang"

// M22 terrain depth-only shadow caster. The vertex stage samples the same
// height map and applies the same ring morph as the main terrain stage, then
// projects through the cascade's light view-projection. The fragment stage
// writes nothing, matching shadow.slang's depth-only pipeline contract.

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

float shadowSampleHeight(float x, float z)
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
    return lerp(lerp(h00, h10, fx), lerp(h01, h11, fx), fz);
}

struct ShadowVSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
ShadowVSOutput VSMain(TerrainVSInput input)
{
    const float2 cell = terrainMorphedCell(input.cell, input.level.y);
    const float2 worldXZ = frameVS.center.xy + cell * (input.level.x * frameVS.center.z);
    const float height = shadowSampleHeight(worldXZ.x, worldXZ.y);
    ShadowVSOutput output;
    output.position = mul(frameVS.viewProjection,
        float4(worldXZ.x, height, worldXZ.y, 1.0));
    return output;
}

[shader("fragment")]
void PSMain(ShadowVSOutput input)
{
}
