#include "mr_shared.slang"
#include "scene_shade.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space1 = vertex uniform buffers, space2 = pixel textures/samplers,
//   space3 = pixel uniform buffers. The pixel-side declarations live in
//   scene_shade.slang so oit.slang shades identically.
// SDL's Metal layout charges the uniform buffer at buffer(0) first, so every
// vertex storage buffer below moves up one register there; the palette also
// switches to float4 columns for the Metal matrix workaround (MR_SKIN_MATRIX).
#if MR_SKINNING
// World-space joint palette for linear blend skinning. Each matrix is
// world(joint) * inverseBind, so the mesh node transform is not applied.
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<float4> skinPalette : register(t1, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<float4x4> skinPalette : register(t0, space0);
#endif
#endif
#if MR_MORPH
// Additive morph deltas and the per-draw weight block. The renderer binds
// vertex storage buffers densely from slot 0, so the morph registers follow
// the palette when skinning is enabled and shift down by one when it is not.
#if MR_SKINNING
#if defined(MR_METAL)
[[vk::binding(1, 0)]]
StructuredBuffer<float4> morphDeltas : register(t2, space0);
[[vk::binding(2, 0)]]
StructuredBuffer<float4> morphState : register(t3, space0);
#else
[[vk::binding(1, 0)]]
StructuredBuffer<float4> morphDeltas : register(t1, space0);
[[vk::binding(2, 0)]]
StructuredBuffer<float4> morphState : register(t2, space0);
#endif
#else
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<float4> morphDeltas : register(t1, space0);
[[vk::binding(1, 0)]]
StructuredBuffer<float4> morphState : register(t2, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<float4> morphDeltas : register(t0, space0);
[[vk::binding(1, 0)]]
StructuredBuffer<float4> morphState : register(t1, space0);
#endif
#endif
#endif

[[vk::binding(0, 1)]]
ConstantBuffer<SceneFrameVS> frameVS : register(b0, space1);

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float4 tangent : TEXCOORD3;
    [[vk::location(4)]] float4 color : TEXCOORD4;

#if MR_SKINNING
    // Vertex-rate joint influences and the instance-rate palette offset.
    [[vk::location(5)]] uint4 joints : TEXCOORD5;
    [[vk::location(6)]] float4 weights : TEXCOORD6;
#if !MR_MORPH
    [[vk::location(7)]] uint skinOffset : TEXCOORD7;
#endif
#else
    // Instance-rate slot 1: the model matrix columns, then the normal matrix
    // columns. SDL_GPU requires TEXCOORD semantics for the D3D12 vertex layout.
    [[vk::location(5)]] float4 modelColumn0 : TEXCOORD5;
    [[vk::location(6)]] float4 modelColumn1 : TEXCOORD6;
    [[vk::location(7)]] float4 modelColumn2 : TEXCOORD7;
    [[vk::location(8)]] float4 modelColumn3 : TEXCOORD8;
    [[vk::location(9)]] float4 normalColumn0 : TEXCOORD9;
    [[vk::location(10)]] float4 normalColumn1 : TEXCOORD10;
    [[vk::location(11)]] float4 normalColumn2 : TEXCOORD11;
    [[vk::location(12)]] float4 normalColumn3 : TEXCOORD12;
#endif
#if MR_MORPH
    // skinOffset and morphOffset, both in float4 units: the skinned morph
    // variant reads .x, every morph variant reads .y. SV_VertexID is a system
    // value, so it costs no input slot and only the morph variants ask for it.
    [[vk::location(13)]] uint2 morphBlock : TEXCOORD13;
    uint vertexId : SV_VertexID;
#endif
    // M25 instance-group linear RGBA tint; legacy draws pass (1,1,1,1).
    [[vk::location(14)]] float4 instanceColor : TEXCOORD14;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldNormal : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldTangent : TEXCOORD3;
    [[vk::location(4)]] float tangentSign : TEXCOORD4;
    [[vk::location(5)]] float4 color : TEXCOORD5;
};

#if MR_MORPH
// Mirrors asset::applyMorphNormal / applyMorphTangent: a delta sum that cancels
// the base vector keeps the original direction instead of producing a NaN.
float3 normalizeMorphed(float3 displaced, float3 original)
{
    float lengthSquared = dot(displaced, displaced);
    return lengthSquared > 1.0e-20 ? displaced / sqrt(lengthSquared) : original;
}
#endif

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
#if MR_MORPH
    // Relative morph, applied before skinning as glTF requires. The header
    // word holds the raw bits of (deltaBase, vertexBase, targetCount |
    // layout << 16, reserved) and weights follow in ceil(targetCount / 4)
    // float4 words. Skipping non-positive weights leaves unused targets
    // unread, so they cost no bandwidth.
    float3 localPosition = input.position;
    float3 localNormal = input.normal;
    float3 localTangent = input.tangent.xyz;
    if (input.morphBlock.y != 0xffffffffu)
    {
        uint4 header = asuint(morphState[input.morphBlock.y]);
        uint targetCount = header.z & 0xffffu;
        uint strideInFloat4 = (header.z >> 16u) + 1u;
        uint entry = (input.vertexId - header.y) * targetCount;
        float3 displacedPosition = localPosition;
        float3 displacedNormal = localNormal;
        float3 displacedTangent = localTangent;
        for (uint target = 0u; target < targetCount; ++target)
        {
            float4 words = morphState[input.morphBlock.y + 1u + target / 4u];
            uint lane = target & 3u;
            float weight = lane == 0u ? words.x
                : lane == 1u ? words.y
                : lane == 2u ? words.z
                : words.w;
            if (weight > 0.0)
            {
                uint delta = header.x + (entry + target) * strideInFloat4;
                displacedPosition += weight * morphDeltas[delta].xyz;
                if (strideInFloat4 >= 2u)
                {
                    displacedNormal += weight * morphDeltas[delta + 1u].xyz;
                }
                if (strideInFloat4 >= 3u)
                {
                    displacedTangent += weight * morphDeltas[delta + 2u].xyz;
                }
            }
        }
        localPosition = displacedPosition;
        localNormal = normalizeMorphed(displacedNormal, localNormal);
        localTangent = normalizeMorphed(displacedTangent, localTangent);
    }
#else
    float3 localPosition = input.position;
    float3 localNormal = input.normal;
    float3 localTangent = input.tangent.xyz;
#endif
#if MR_SKINNING
#if MR_MORPH
    uint skinOffset = input.morphBlock.x;
#else
    uint skinOffset = input.skinOffset;
#endif
    // Weights are normalized at import, so the palette matrices can be mixed
    // directly. Non-uniform joint scale is not corrected per joint: the
    // blended linear part is normalized after the transform.
    float4x4 skin = (float4x4)0.0;
    for (int influence = 0; influence < 4; ++influence)
    {
        if (input.weights[influence] > 0.0)
        {
            skin += input.weights[influence] *
                MR_SKIN_MATRIX(skinPalette, skinOffset + input.joints[influence]);
        }
    }

    float4 worldPosition = mul(skin, float4(localPosition, 1.0));
    float3x3 skinLinear = (float3x3)skin;
#else
    float4x4 model = columnsToMatrix(
        input.modelColumn0, input.modelColumn1, input.modelColumn2, input.modelColumn3);
    float4x4 normalMatrix = columnsToMatrix(
        input.normalColumn0, input.normalColumn1, input.normalColumn2, input.normalColumn3);

    float4 worldPosition = mul(model, float4(localPosition, 1.0));
    float3x3 skinLinear = (float3x3)normalMatrix;
    float3x3 tangentLinear = (float3x3)model;
#endif

    output.position = mul(frameVS.viewProjection, worldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = mul(skinLinear, localNormal);
#if MR_SKINNING
    output.worldTangent = mul(skinLinear, localTangent);
#else
    output.worldTangent = mul(tangentLinear, localTangent);
#endif
    output.tangentSign = input.tangent.w;
    output.uv = input.uv;
    output.color = input.color * input.instanceColor;
    return output;
}

[shader("fragment")]
float4 PSMain(PSInput input) : SV_Target
{
    float4 shaded = shadeScene(input);
    // M23 unified fog evaluation (mode 0 returns shaded.rgb bit for bit; the
    // fog debug view already returned its grayscale coverage).
    if (framePS.debugParams.x < 3.5)
    {
        shaded.rgb = mrApplyFog(shaded.rgb, framePS.cameraPosition.xyz,
            input.worldPosition, framePS.fogWeather);
    }
    return shaded;
}
