// M27 water depth copy: D32_FLOAT scene depth -> R32F linear view depth.
// SDL_BlitGPUTexture requires matching formats and cannot resolve depth, so
// this fullscreen copy pass writes waterDepthCopy before the water pass begins.
// The pass is recorded only when at least one water body is visible.

#include "mr_shared.slang"

struct WaterDepthCopyParams
{
    float4 params; // x: near, y: far, z: perspective (1) or orthographic (0), w: unused
};

[[vk::binding(0, 3)]]
ConstantBuffer<WaterDepthCopyParams> copyParams : register(b0, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float> texSceneDepth;
#else
[[vk::binding(0, 2)]]
Texture2D<float> texSceneDepth : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState sampSceneDepth : register(s0, space2);
#endif

struct DepthCopyVSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
DepthCopyVSOutput VSMain(uint vertexID : SV_VertexID)
{
    DepthCopyVSOutput output;
    const float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    float2 position = uv * 2.0 - 1.0;
    position.y = -position.y;
    output.position = float4(position, 0.0, 1.0);
    output.uv = uv;
    return output;
}

[shader("fragment")]
float PSMain(DepthCopyVSOutput input) : SV_Target
{
    const float raw = MR_SAMPLE_LEVEL(texSceneDepth, sampSceneDepth, input.uv, 0.0).x;
    const float nearPlane = copyParams.params.x;
    const float farPlane = copyParams.params.y;
    // Matches particle.slang: perspective ZO depth is reciprocal, ortho is linear.
    return copyParams.params.z > 0.5
        ? (farPlane * nearPlane) /
            max(farPlane - raw * (farPlane - nearPlane), 1.0e-4)
        : nearPlane + raw * (farPlane - nearPlane);
}
