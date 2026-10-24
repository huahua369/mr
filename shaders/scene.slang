#include "mr_shared.slang"

// SDL_GPU binding contract (D3D12 spaces):
//   space1 = vertex uniform buffers, space2 = pixel textures/samplers,
//   space3 = pixel uniform buffers.
[[vk::binding(0, 1)]]
ConstantBuffer<SceneFrameVS> frameVS : register(b0, space1);

[[vk::binding(1, 1)]]
ConstantBuffer<SceneDrawVS> drawVS : register(b1, space1);

[[vk::binding(0, 3)]]
ConstantBuffer<SceneFramePS> framePS : register(b0, space3);

[[vk::binding(1, 3)]]
ConstantBuffer<SceneMaterialPS> materialPS : register(b1, space3);

[[vk::binding(0, 2)]]
Texture2D<float4> baseColorTexture : register(t0, space2);
[[vk::binding(1, 2)]]
SamplerState baseColorSampler : register(s0, space2);

[[vk::binding(2, 2)]]
Texture2D<float4> metallicRoughnessTexture : register(t1, space2);
[[vk::binding(3, 2)]]
SamplerState metallicRoughnessSampler : register(s1, space2);

[[vk::binding(4, 2)]]
Texture2D<float4> normalTexture : register(t2, space2);
[[vk::binding(5, 2)]]
SamplerState normalSampler : register(s2, space2);

[[vk::binding(6, 2)]]
Texture2D<float4> occlusionTexture : register(t3, space2);
[[vk::binding(7, 2)]]
SamplerState occlusionSampler : register(s3, space2);

[[vk::binding(8, 2)]]
Texture2D<float4> emissiveTexture : register(t4, space2);
[[vk::binding(9, 2)]]
SamplerState emissiveSampler : register(s4, space2);

[[vk::binding(10, 2)]]
Texture2D<float> shadowMap : register(t5, space2);
[[vk::binding(11, 2)]]
SamplerState shadowSampler : register(s5, space2);

[[vk::binding(12, 2)]]
TextureCube<float4> irradianceCube : register(t6, space2);
[[vk::binding(13, 2)]]
SamplerState irradianceSampler : register(s6, space2);

[[vk::binding(14, 2)]]
TextureCube<float4> prefilteredCube : register(t7, space2);
[[vk::binding(15, 2)]]
SamplerState prefilteredSampler : register(s7, space2);

[[vk::binding(16, 2)]]
Texture2D<float4> brdfLut : register(t8, space2);
[[vk::binding(17, 2)]]
SamplerState brdfLutSampler : register(s8, space2);

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float4 tangent : TEXCOORD3;
    [[vk::location(4)]] float4 color : TEXCOORD4;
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

struct PSInput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldNormal : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldTangent : TEXCOORD3;
    [[vk::location(4)]] float tangentSign : TEXCOORD4;
    [[vk::location(5)]] float4 color : TEXCOORD5;
    bool frontFace : SV_IsFrontFace;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    float4 worldPosition = mul(drawVS.model, float4(input.position, 1.0));

    output.position = mul(frameVS.viewProjection, worldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = mul((float3x3)drawVS.normalMatrix, input.normal);
    output.worldTangent = mul((float3x3)drawVS.model, input.tangent.xyz);
    output.tangentSign = input.tangent.w;
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

static const float PI = 3.14159265359;

float distributionGGX(float3 normal, float3 halfVector, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float nDotH = saturate(dot(normal, halfVector));
    float denominator = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denominator * denominator, 1.0e-7);
}

float geometrySchlickGGX(float nDotV, float roughness)
{
    float k = roughness * roughness * 0.5;
    return nDotV / max(nDotV * (1.0 - k) + k, 1.0e-7);
}

float geometrySmith(float3 normal, float3 toView, float3 toLight, float roughness)
{
    return geometrySchlickGGX(saturate(dot(normal, toView)), roughness) *
        geometrySchlickGGX(saturate(dot(normal, toLight)), roughness);
}

float3 fresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 fresnelSchlickRoughness(float cosTheta, float3 f0, float roughness)
{
    return f0 + (max(float3(1.0 - roughness), f0) - f0) * pow(1.0 - cosTheta, 5.0);
}

struct TangentFrame
{
    float3 tangent;
    float3 bitangent;
};

TangentFrame derivativeTangentFrame(float3 normal, float3 worldPosition, float2 uv)
{
    float3 dpdx = ddx(worldPosition);
    float3 dpdy = ddy(worldPosition);
    float2 duvdx = ddx(uv);
    float2 duvdy = ddy(uv);

    float3 dp2perp = cross(dpdy, normal);
    float3 dp1perp = cross(normal, dpdx);
    float3 tangent = dp2perp * duvdx.x + dp1perp * duvdy.x;
    float3 bitangent = dp2perp * duvdx.y + dp1perp * duvdy.y;
    float lengthSquared = max(dot(tangent, tangent), dot(bitangent, bitangent));

    TangentFrame frame;
    if (lengthSquared < 1.0e-12)
    {
        float3 up = abs(normal.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        frame.tangent = normalize(cross(up, normal));
        frame.bitangent = cross(normal, frame.tangent);
    }
    else
    {
        float invLength = rsqrt(lengthSquared);
        frame.tangent = tangent * invLength;
        frame.bitangent = bitangent * invLength;
    }

    return frame;
}

float sampleDirectionalShadow(float3 worldPosition, float3 geometricNormal)
{
    if (framePS.shadowParams.w < 0.5)
    {
        return 1.0;
    }

    // Offset toward the light so back faces of double-sided geometry do not
    // sample their own depth.
    float3 toLight = -framePS.lightDirectionIntensity.xyz;
    float3 offsetDirection = dot(geometricNormal, toLight) < 0.0
        ? -geometricNormal
        : geometricNormal;
    float3 offsetPosition = worldPosition + offsetDirection * framePS.shadowParams.y;
    float4 shadowClip = mul(framePS.lightViewProjection, float4(offsetPosition, 1.0));
    float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    if (shadowNdc.x < -1.0 || shadowNdc.x > 1.0 ||
        shadowNdc.y < -1.0 || shadowNdc.y > 1.0 ||
        shadowNdc.z < 0.0 || shadowNdc.z > 1.0)
    {
        return 1.0;
    }

    // NDC xy spans [-1, 1]; texture u grows right, v grows downward.
    float2 shadowUv = float2(shadowNdc.x * 0.5 + 0.5, 0.5 - shadowNdc.y * 0.5);
    float receiverDepth = shadowNdc.z - framePS.shadowParams.x;
    float radius = framePS.shadowParams.z;
    float2 texel = framePS.shadowTexel.xx;

    float visibility = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 uv = saturate(shadowUv + float2(x, y) * texel * radius);
            float storedDepth = shadowMap.SampleLevel(shadowSampler, uv, 0.0);
            visibility += receiverDepth <= storedDepth ? 1.0 : 0.0;
        }
    }
    return visibility * (1.0 / 9.0);
}

[shader("fragment")]
float4 PSMain(PSInput input) : SV_Target
{
    float4 baseColor = baseColorTexture.Sample(baseColorSampler, input.uv) *
        materialPS.baseColorFactor * input.color;

    float alphaMode = materialPS.factors.w;
    if (alphaMode > 0.5 && alphaMode < 1.5 && baseColor.a < materialPS.factors.z)
    {
        discard;
    }

    float3 metallicRoughness = metallicRoughnessTexture.Sample(metallicRoughnessSampler, input.uv).rgb;
    float metallic = saturate(metallicRoughness.b * materialPS.factors.x);
    float roughness = clamp(metallicRoughness.g * materialPS.factors.y, 0.04, 1.0);
    float occlusion = lerp(1.0, occlusionTexture.Sample(occlusionSampler, input.uv).r,
        materialPS.textureParams.y);

    float3 normal = normalize(input.worldNormal);
    if (!input.frontFace)
    {
        normal = -normal;
    }

    float3 tangent = input.worldTangent;
    float3 bitangent;
    if (dot(tangent, tangent) > 1.0e-8)
    {
        tangent = normalize(tangent - normal * dot(normal, tangent));
        bitangent = cross(normal, tangent) * (input.tangentSign < 0.0 ? -1.0 : 1.0);
    }
    else
    {
        TangentFrame frame = derivativeTangentFrame(normal, input.worldPosition, input.uv);
        tangent = frame.tangent;
        bitangent = frame.bitangent;
    }

    float3 tangentNormal = normalTexture.Sample(normalSampler, input.uv).xyz * 2.0 - 1.0;
    tangentNormal.xy *= materialPS.textureParams.x;
    float3 shadingNormal = normalize(
        tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z);

    float3 toView = normalize(framePS.cameraPosition.xyz - input.worldPosition);
    float3 toLight = normalize(-framePS.lightDirectionIntensity.xyz);
    float3 halfVector = normalize(toView + toLight);
    float nDotL = saturate(dot(shadingNormal, toLight));
    float nDotV = max(dot(shadingNormal, toView), 1.0e-5);

    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float3 fresnel = fresnelSchlick(saturate(dot(halfVector, toView)), f0);
    float ndf = distributionGGX(shadingNormal, halfVector, roughness);
    float geometry = geometrySmith(shadingNormal, toView, toLight, roughness);

    float shadow = sampleDirectionalShadow(input.worldPosition, normal);
    if (framePS.shadowParams.w > 1.5)
    {
        return float4(shadow, shadow, shadow, 1.0);
    }

    float3 radiance = framePS.lightColor.rgb * framePS.lightDirectionIntensity.w;
    float3 specular = (ndf * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1.0e-4);
    float3 diffuseWeight = (1.0 - fresnel) * (1.0 - metallic);
    float3 direct = (diffuseWeight * baseColor.rgb / PI + specular) * radiance * nDotL * shadow;

    float3 ambientDiffuse;
    float3 ambientSpecular;
    if (framePS.iblParams.x > 0.5)
    {
        // Split-sum approximation: the environment is convolved offline into a
        // cosine-weighted irradiance cube, a GGX-prefiltered radiance cube and
        // the residual GGX/Smith Fresnel integral in the BRDF LUT.
        float viewCosine = saturate(dot(shadingNormal, toView));
        float3 irradiance = irradianceCube.Sample(irradianceSampler, shadingNormal).rgb;
        float3 ambientFresnel = fresnelSchlickRoughness(viewCosine, f0, roughness);
        float3 reflection = reflect(-toView, shadingNormal);
        float3 prefiltered = prefilteredCube.SampleLevel(
            prefilteredSampler, reflection, roughness * framePS.iblParams.y).rgb;
        float2 brdf = brdfLut.Sample(brdfLutSampler, float2(viewCosine, roughness)).rg;

        ambientDiffuse = (1.0 - ambientFresnel) * (1.0 - metallic) * baseColor.rgb * irradiance;
        ambientSpecular = prefiltered * (f0 * brdf.x + brdf.y);
    }
    else
    {
        float3 ambientIrradiance = lerp(framePS.groundAmbient.rgb, framePS.skyAmbient.rgb,
            0.5 + 0.5 * shadingNormal.y);
        ambientDiffuse = diffuseWeight * baseColor.rgb * ambientIrradiance;
        ambientSpecular = f0 * ambientIrradiance * (1.0 - roughness) * (1.0 - roughness);
    }
    float3 ambient = (ambientDiffuse + ambientSpecular) * occlusion;

    float3 emissive = emissiveTexture.Sample(emissiveSampler, input.uv).rgb *
        materialPS.emissiveFactor.rgb;

    return float4(direct + ambient + emissive, baseColor.a);
}
