#include "mr_shared.slang"

// M6-03 SSAO depth-normal prepass. The file holds a fragment stage only: the
// pass reuses the four shipped scene vertex shaders, so its input signature
// repeats scene.slang's VSOutput field for field and no new vertex product
// exists. The same trick the transmission pass uses (shared scene.vert family,
// its own pixel side) is what keeps the prepass off the variant-count budget.
//
// The gbuffer is one RGBA16F texel per pixel:
//   x  - distance in front of the camera, positive (the projection is RH/ZO, so
//        clip.w is -z_view and the value grows away from the eye).
//   yzw- the unit view-space shading normal.
// SV_Position carries no w in SPIR-V, so the view transform cannot be recovered
// from the interpolated position and arrives as its own uniform instead.
//
// SDL_GPU binding contract (D3D12 spaces):
//   space1 = vertex uniform buffers, space2 = pixel textures/samplers,
//   space3 = pixel uniform buffers. One sampler and two fragment buffers, so the
//   pass binds the base colour map and pushes two slots per batch.

struct PrepassPS
{
    float4x4 view;
};

[[vk::binding(0, 3)]]
ConstantBuffer<PrepassPS> prepassPS : register(b0, space3);

[[vk::binding(1, 3)]]
ConstantBuffer<SceneMaterialPS> materialPS : register(b1, space3);

#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> baseColorTexture;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> baseColorTexture : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState baseColorSampler : register(s0, space2);
#endif

struct PSInput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldNormal : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldTangent : TEXCOORD3;
    [[vk::location(4)]] float tangentSign : TEXCOORD4;
    [[vk::location(5)]] float4 color : TEXCOORD5;
};

// D3D12 links the shared scene vertex shader to this stage by signature, and it
// rejects a pixel input that reads past an interpolant the stage never touches,
// while the compiler drops any input no expression reads. So the tangent basis
// is kept live through a guard real geometry cannot satisfy: the tangent is a
// mesh-basis vector and the handedness is +-1, so a sum near 1e10 never happens.
// Without this the prepass would have to carry its own vertex shaders.
static bool tangentBasisOutOfRange(float3 tangent, float tangentSign)
{
    return tangent.x + tangent.y + tangent.z + tangentSign > 1.0e9;
}

[shader("fragment")]
float4 PSMain(PSInput input) : SV_Target
{
    if (tangentBasisOutOfRange(input.worldTangent, input.tangentSign))
    {
        discard;
    }

    // The cutout has to match the main pass hole for hole, or the gbuffer would
    // hold depth for pixels the scene later leaves transparent. Both the
    // KHR_texture_transform and the vertex-colour factors are part of coverage.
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

    float3 viewPosition = mul(prepassPS.view, float4(input.worldPosition, 1.0)).xyz;
    float3 viewNormal = normalize(mul((float3x3)prepassPS.view, input.worldNormal));
    return float4(-viewPosition.z, viewNormal);
}
