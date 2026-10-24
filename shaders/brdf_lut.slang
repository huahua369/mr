#include "ibl_common.slang"

// SDL_GPU binding contract (D3D12 spaces): the integration only reads the
// analytic GGX BRDF, so this shader binds neither textures nor uniform buffers.

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOutput VSMain(uint vertexID : SV_VertexID)
{
    VSOutput output;
    float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    float2 position = uv * 2.0 - 1.0;

    position.y = -position.y;
    output.position = float4(position, 0.0, 1.0);
    output.uv = uv;
    return output;
}

static const uint BRDF_LUT_SAMPLES = 256u;

[shader("fragment")]
float4 PSMain(VSOutput input) : SV_Target
{
    // uv.x = NdotV, uv.y = roughness (v=0 is the top row).
    float nDotV = clamp(input.uv.x, 1.0e-3, 1.0);
    float roughness = clamp(input.uv.y, 0.02, 1.0);

    float3 view = float3(sqrt(saturate(1.0 - nDotV * nDotV)), 0.0, nDotV);
    float3 normal = float3(0.0, 0.0, 1.0);

    float scaleA = 0.0;
    float scaleB = 0.0;

    [loop] for (uint i = 0u; i < BRDF_LUT_SAMPLES; ++i)
    {
        float3 halfVector = iblImportanceSampleGGX(iblHammersley(i, BRDF_LUT_SAMPLES), normal, roughness);
        float3 light = 2.0 * dot(view, halfVector) * halfVector - view;
        float nDotL = light.z;

        if (nDotL > 0.0)
        {
            float nDotH = saturate(halfVector.z);
            float vDotH = saturate(dot(view, halfVector));
            float geometry = iblGeometrySchlickGGX(nDotV, roughness) * iblGeometrySchlickGGX(nDotL, roughness);
            float geometryVisibility = geometry * vDotH / max(nDotH * nDotV, 1.0e-7);
            float fresnel = pow(1.0 - vDotH, 5.0);

            scaleA += (1.0 - fresnel) * geometryVisibility;
            scaleB += fresnel * geometryVisibility;
        }
    }

    return float4(scaleA / float(BRDF_LUT_SAMPLES), scaleB / float(BRDF_LUT_SAMPLES), 0.0, 1.0);
}
