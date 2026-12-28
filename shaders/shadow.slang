#include "mr_shared.slang"

// Depth-only directional shadow pass. Alpha-masked casters discard against the
// base color texture so their cutout silhouette is preserved.
// SDL's Metal layout charges the uniform buffer at buffer(0) first, so every
// vertex storage buffer below moves up one register there; the palette also
// switches to float4 columns for the Metal matrix workaround (MR_SKIN_MATRIX).
#if MR_SKINNING
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<float4> skinPalette : register(t1, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<float4x4> skinPalette : register(t0, space0);
#endif
#endif
#if MR_MORPH
// Vertex storage buffers bind densely from slot 0, so the morph registers move
// up one slot when the palette is present.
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
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(4)]] float4 color : TEXCOORD4;

#if MR_SKINNING
    [[vk::location(5)]] uint4 joints : TEXCOORD5;
    [[vk::location(6)]] float4 weights : TEXCOORD6;
#if !MR_MORPH
    [[vk::location(7)]] uint skinOffset : TEXCOORD7;
#endif
#else
    // Instance-rate slot 1: the model matrix columns. The depth-only pass needs
    // no shading basis, so the normal matrix stays on the CPU side.
    [[vk::location(5)]] float4 modelColumn0 : TEXCOORD5;
    [[vk::location(6)]] float4 modelColumn1 : TEXCOORD6;
    [[vk::location(7)]] float4 modelColumn2 : TEXCOORD7;
    [[vk::location(8)]] float4 modelColumn3 : TEXCOORD8;
#endif
#if MR_MORPH
    // skinOffset (skinned variants only) and morphOffset, in float4 units.
    [[vk::location(13)]] uint2 morphBlock : TEXCOORD13;
    uint vertexId : SV_VertexID;
#endif
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
#if MR_MORPH
    // Depth-only casting needs the displaced position alone; the delta layout
    // puts POSITION first, so the stride only moves the entry start.
    float3 localPosition = input.position;
    if (input.morphBlock.y != 0xffffffffu)
    {
        uint4 header = asuint(morphState[input.morphBlock.y]);
        uint targetCount = header.z & 0xffffu;
        uint strideInFloat4 = (header.z >> 16u) + 1u;
        uint entry = (input.vertexId - header.y) * targetCount;
        float3 displaced = localPosition;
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
                displaced += weight *
                    morphDeltas[header.x + (entry + target) * strideInFloat4].xyz;
            }
        }
        localPosition = displaced;
    }
#else
    float3 localPosition = input.position;
#endif
#if MR_SKINNING
#if MR_MORPH
    uint skinOffset = input.morphBlock.x;
#else
    uint skinOffset = input.skinOffset;
#endif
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
#else
    float4x4 model = columnsToMatrix(
        input.modelColumn0, input.modelColumn1, input.modelColumn2, input.modelColumn3);
    float4 worldPosition = mul(model, float4(localPosition, 1.0));
#endif
    output.position = mul(frameVS.viewProjection, worldPosition);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

[shader("fragment")]
void PSMain(VSOutput input)
{
    float alphaMode = materialPS.factors.w;
    if (alphaMode > 0.5 && alphaMode < 1.5)
    {
        // Match the main pass alpha cutout, including KHR_texture_transform.
        float2 baseColorUv = applyMaterialUvTransform(
            input.uv, materialPS.uvTransformA[0], materialPS.uvTransformB[0]);
        float alpha = MR_SAMPLE(baseColorTexture, baseColorSampler, baseColorUv).a *
            materialPS.baseColorFactor.a * input.color.a;
        if (alpha < materialPS.factors.z)
        {
            discard;
        }
    }
}
