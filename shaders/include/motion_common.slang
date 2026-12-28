#pragma once

#include "mr_shared.slang"

// M24 motion-vector pass. The vertex input mirrors scene.slang exactly (five
// vertex attributes plus eight instance-rate matrix columns) while the current
// and previous instance blocks are read from a vertex storage buffer indexed
// by SV_InstanceID. That keeps the input layout identical for every variant
// and lets rigid, skinned and morphed draws share the same instance stream.
//
// SDL_GPU binding contract (D3D12 spaces):
//   space0 = vertex storage buffers (draw block, palette / morph state),
//   space1 = vertex uniform buffer (b0),
//   space2 = fragment sampled texture + sampler,
//   space3 = fragment uniform buffer (b0).

struct MotionFrameVS
{
    float4x4 viewProjection;
    float4x4 previousViewProjection;
};

struct MotionDrawVS
{
    float4x4 model;
    float4x4 previousModel;
    uint4 offsets; // x/y = skin palette, z/w = morph state
};

[[vk::binding(0, 1)]]
ConstantBuffer<MotionFrameVS> motionFrameVS : register(b0, space1);

// SDL's Metal layout charges the uniform buffer at buffer(0) first, so every
// vertex storage buffer here moves up one register; the palette buffers also
// switch to float4 columns for the Metal matrix workaround (MR_SKIN_MATRIX).
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<MotionDrawVS> motionDraws : register(t1, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<MotionDrawVS> motionDraws : register(t0, space0);
#endif

#if MR_SKINNING
#if defined(MR_METAL)
[[vk::binding(1, 0)]]
StructuredBuffer<float4> skinPalette : register(t2, space0);
[[vk::binding(2, 0)]]
StructuredBuffer<float4> prevSkinPalette : register(t3, space0);
#else
[[vk::binding(1, 0)]]
StructuredBuffer<float4x4> skinPalette : register(t1, space0);
[[vk::binding(2, 0)]]
StructuredBuffer<float4x4> prevSkinPalette : register(t2, space0);
#endif
#if MR_MORPH
#if defined(MR_METAL)
[[vk::binding(3, 0)]]
StructuredBuffer<float4> morphDeltas : register(t4, space0);
[[vk::binding(4, 0)]]
StructuredBuffer<float4> morphState : register(t5, space0);
[[vk::binding(5, 0)]]
StructuredBuffer<float4> prevMorphState : register(t6, space0);
#else
[[vk::binding(3, 0)]]
StructuredBuffer<float4> morphDeltas : register(t3, space0);
[[vk::binding(4, 0)]]
StructuredBuffer<float4> morphState : register(t4, space0);
[[vk::binding(5, 0)]]
StructuredBuffer<float4> prevMorphState : register(t5, space0);
#endif
#endif
#elif MR_MORPH
#if defined(MR_METAL)
[[vk::binding(1, 0)]]
StructuredBuffer<float4> morphDeltas : register(t2, space0);
[[vk::binding(2, 0)]]
StructuredBuffer<float4> morphState : register(t3, space0);
[[vk::binding(3, 0)]]
StructuredBuffer<float4> prevMorphState : register(t4, space0);
#else
[[vk::binding(1, 0)]]
StructuredBuffer<float4> morphDeltas : register(t1, space0);
[[vk::binding(2, 0)]]
StructuredBuffer<float4> morphState : register(t2, space0);
[[vk::binding(3, 0)]]
StructuredBuffer<float4> prevMorphState : register(t3, space0);
#endif
#endif

[[vk::binding(0, 3)]]
ConstantBuffer<SceneMaterialPS> materialPS : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> baseColorTexture;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> baseColorTexture : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState baseColorSampler : register(s0, space2);
#endif

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float4 tangent : TEXCOORD3;
    [[vk::location(4)]] float4 color : TEXCOORD4;

#if MR_SKINNING
    [[vk::location(5)]] uint4 joints : TEXCOORD5;
    [[vk::location(6)]] float4 weights : TEXCOORD6;
#else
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
    uint vertexId : SV_VertexID;
#endif
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 previousPosition : TEXCOORD0;
    [[vk::location(1)]] float2 uv : TEXCOORD1;
    [[vk::location(2)]] float4 color : TEXCOORD2;
};

#if MR_MORPH
float3 morphPosition(float3 base, StructuredBuffer<float4> state,
    uint stateOffset, uint vertexIndex)
{
    if (stateOffset == 0xffffffffu)
    {
        return base;
    }
    uint4 header = asuint(state[stateOffset]);
    uint targetCount = header.z & 0xffffu;
    uint strideInFloat4 = (header.z >> 16u) + 1u;
    uint entry = (vertexIndex - header.y) * targetCount;
    float3 displaced = base;
    for (uint target = 0u; target < targetCount; ++target)
    {
        float4 words = state[stateOffset + 1u + target / 4u];
        uint lane = target & 3u;
        float weight = lane == 0u ? words.x
            : lane == 1u ? words.y
            : lane == 2u ? words.z
            : words.w;
        if (weight > 0.0)
        {
            displaced += weight * morphDeltas[header.x +
                (entry + target) * strideInFloat4].xyz;
        }
    }
    return displaced;
}
#endif

[shader("vertex")]
VSOutput VSMain(VSInput input, uint instanceId : SV_InstanceID)
{
    VSOutput output;
    MotionDrawVS draw = motionDraws[instanceId];
    float3 localPosition = input.position;
#if MR_MORPH
    localPosition = morphPosition(localPosition, morphState,
        draw.offsets.z, input.vertexId);
    float3 prevLocal = morphPosition(input.position, prevMorphState,
        draw.offsets.w, input.vertexId);
#else
    float3 prevLocal = localPosition;
#endif

    float4 current;
    float4 previous;
#if MR_SKINNING
    float4x4 skin = (float4x4)0.0;
    float4x4 prevSkin = (float4x4)0.0;
    for (int influence = 0; influence < 4; ++influence)
    {
        if (input.weights[influence] > 0.0)
        {
            skin += input.weights[influence] *
                MR_SKIN_MATRIX(skinPalette, draw.offsets.x + input.joints[influence]);
            prevSkin += input.weights[influence] *
                MR_SKIN_MATRIX(prevSkinPalette, draw.offsets.y + input.joints[influence]);
        }
    }
    current = mul(skin, float4(localPosition, 1.0));
    previous = mul(prevSkin, float4(prevLocal, 1.0));
#else
    current = mul(draw.model, float4(localPosition, 1.0));
    previous = mul(draw.previousModel, float4(prevLocal, 1.0));
#endif
    output.position = mul(motionFrameVS.viewProjection, current);
    output.previousPosition = mul(motionFrameVS.previousViewProjection, previous);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    // Same alphaMask cutout as the opaque scene / prepass.
    float alphaMode = materialPS.factors.w;
    if (alphaMode > 0.5 && alphaMode < 1.5)
    {
        float2 baseColorUv = applyMaterialUvTransform(
            input.uv, materialPS.uvTransformA[0], materialPS.uvTransformB[0]);
        float alpha = MR_SAMPLE(baseColorTexture, baseColorSampler, baseColorUv).a *
            materialPS.baseColorFactor.a * input.color.a;
        if (alpha < materialPS.factors.z)
        {
            discard;
        }
    }
    if (input.position.w <= 1.0e-6 || input.previousPosition.w <= 1.0e-6)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float2 currentUv = float2(
        input.position.x / input.position.w * 0.5 + 0.5,
        0.5 - input.position.y / input.position.w * 0.5);
    float2 previousUv = float2(
        input.previousPosition.x / input.previousPosition.w * 0.5 + 0.5,
        0.5 - input.previousPosition.y / input.previousPosition.w * 0.5);
    return float4(previousUv - currentUv, 0.0, 1.0);
}
