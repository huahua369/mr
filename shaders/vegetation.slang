#include "mr_shared.slang"

// Vegetation channel for TreeGenStudio: carries the original TreeGen wind
// contract (sway / flutter / _hang) and the baked bark + leaf atlases in mr's
// GPU pipeline without touching any existing scene shader variant. The vertex
// uniform mirrors mr::shader::VegetationFrameVS in render/shader_types.h.
struct VegetationFrameVS
{
    float4x4 viewProjection;
    float4 windParams;     // x: time, y: force, z: height, w: isLeaf
    float4 breeze;         // xy: wind direction, z: leaf flutter scale, w: flutter offset (Hz)
    float4 sunDir;         // xyz: normalized light direction
    float4 sunColor;       // rgb
    float4 skyColor;       // rgb
    float4 groundColor;    // rgb
    float4 fogColor;       // rgb
    float4 fogParams;      // x: density, y: useBark, z: origin offset, w: unused
    float4 cameraPosition; // xyz
    float4 cameraDir;      // xyz: horizontal camera direction, w: vertical component (octahedral impostor)
};

[[vk::binding(0, 1)]]
ConstantBuffer<VegetationFrameVS> frameVS : register(b0, space1);

struct VegetationFramePS
{
    float4 sunDir;
    float4 sunColor;
    float4 skyColor;
    float4 groundColor;
    float4 fogColor;
    float4 fogParams;      // x: density, y: useBark, z: useLeaf, w: isLeaf
    float4 cameraPosition;
    float4 underColour;    // rgb: underside colour, w: undersideMix
    float4 materialParams; // x: leafOpacity, y: leafRoughness, z: transmission, w: barkRoughness
    float4 channelFlags;   // x: useCut (third atlas band: cut-end ring pictures)
};

[[vk::binding(0, 3)]]
ConstantBuffer<VegetationFramePS> framePS : register(b0, space3);

// Combined 512x1536 atlas in three bands: band 0 (v 0..1/3) is the leaf /
// plant atlas albedo+alpha, band 1 (v 1/3..2/3) is the baked bark albedo with
// the POM height in its alpha channel, band 2 (v 2/3..1) holds the sawn /
// broken limb-end ring pictures. Companion aux atlas (same layout) holds bark
// normal.xy / roughness / AO in band 1.
#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> atlasTex;

[[vk::binding(1, 2)]]
Sampler2D<float4> auxTex;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> atlasTex : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState atlasSampler : register(s0, space2);

[[vk::binding(2, 2)]]
Texture2D<float4> auxTex : register(t1, space2);

[[vk::binding(3, 2)]]
SamplerState auxSampler : register(s1, space2);
#endif

float4 sampleAtlas(float2 uv)
{
#if defined(MR_VULKAN)
    return atlasTex.Sample(uv);
#else
    return atlasTex.Sample(atlasSampler, uv);
#endif
}

float4 sampleAux(float2 uv)
{
#if defined(MR_VULKAN)
    return auxTex.Sample(uv);
#else
    return auxTex.Sample(auxSampler, uv);
#endif
}

// Bark tile space (input.uv, repeating every 1 unit) -> middle band (v 1/3..2/3).
// Inset by half a texel so bilinear never bleeds into the neighbouring bands.
float2 barkAtlasUV(float2 tile)
{
    const float v = frac(tile.y);
    return float2(tile.x, clamp(1.0 / 3.0 + v / 3.0, 0.334, 0.666));
}

float4 sampleBarkTile(float2 tile)
{
    return sampleAtlas(barkAtlasUV(tile));
}

// Inverse of mr's Narkowicz ACES fit so that the final display-referred result
// matches the original Three.js MeshStandardMaterial output (no tone curve).
float3 inverseAcesFilm(float3 y)
{
    const float3 a = 2.43 * y - 2.51;
    const float3 b = 0.59 * y - 0.03;
    const float3 c = 0.14 * y;
    const float3 disc = sqrt(max(b * b - 4.0 * a * c, float3(0.0, 0.0, 0.0)));
    return max((-b - disc) / (2.0 * a), float3(0.0, 0.0, 0.0));
}

struct VSInput
{
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float3 normal : TEXCOORD1;
    [[vk::location(2)]] float4 color : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD3;
    [[vk::location(4)]] float4 wind : TEXCOORD4;
    [[vk::location(5)]] float4 hang : TEXCOORD5;
};

struct VSOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float3 worldPosition : TEXCOORD3;
};

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    const float time = frameVS.windParams.x;
    const float force = frameVS.windParams.y;
    const float height = frameVS.windParams.z;
    const float isLeaf = frameVS.windParams.w;
    const float2 breeze = frameVS.breeze.xy;
    const float offset = frameVS.fogParams.z;

    float3 transformed = input.position;
    float3 n = input.normal;
    float2 impostorUV = input.uv;
    if (frameVS.fogParams.w > 0.5)
    {
        // 8-face octahedral impostor: wind.xy = (quadrant q, vertex role),
        // hang.xy = (halfWidth, height), hang.zw = (cellW, cellH).
        // Pick the quadrant facing the camera, expand its upper/lower pair into
        // a camera-facing rectangle, and collapse the other 6 faces to a point.
        const float3 fwd = normalize(float3(frameVS.cameraDir.x, 0.0,
            frameVS.cameraDir.z) + float3(1e-5, 0.0, 1e-5));
        const float3 right = normalize(float3(fwd.z, 0.0, -fwd.x));
        const float qSel = (fwd.x >= 0.0) ? ((fwd.z >= 0.0) ? 0.0 : 3.0)
                                          : ((fwd.z >= 0.0) ? 1.0 : 2.0);
        const float rowSel = frameVS.cameraDir.w >= 0.0 ? 0.0 : 1.0;
        if (abs(input.wind.x - qSel) > 0.25)
        {
            transformed = float3(0.0, 0.0, 0.0);
        }
        else
        {
            const float w = input.hang.x;
            const float h = input.hang.y;
            const float3 center = float3(0.0, h * 0.5, 0.0);
            const float3 up = float3(0.0, 1.0, 0.0);
            const int role = int(input.wind.y + 0.5);
            float2 localUV;
            if (role == 0)      { transformed = center - right * w + up * (h * 0.5); localUV = float2(0.0, 0.0); }
            else if (role == 1) { transformed = center + right * w - up * (h * 0.5); localUV = float2(1.0, 1.0); }
            else if (role == 2) { transformed = center + right * w + up * (h * 0.5); localUV = float2(1.0, 0.0); }
            else                { transformed = center - right * w - up * (h * 0.5); localUV = float2(0.0, 1.0); }
            // Half-texel inset inside the 128x256 cell to avoid bleeding from
            // neighbouring views or atlas bands under repeat sampling.
            const float epsU = 0.5 / max(input.hang.z, 1.0);
            const float epsV = 0.5 / max(input.hang.w, 1.0);
            const float u = lerp(epsU, 1.0 - epsU, localUV.x);
            const float v = lerp(epsV, 1.0 - epsV, localUV.y);
            impostorUV = float2((qSel + u) * 0.25, (rowSel + v) * 0.5);
        }
        n = float3(-fwd.z, 0.0, fwd.x);
    }
    else if (force > 0.0001)
    {
        const float gust = sin(1.72 * time + offset +
            dot(input.position.xz, float2(0.35, 0.22)));
        // Original trunk sway: force * weight^2 * min(1, height * 0.55),
        // modulated by 0.084 + 0.112 * gust (0.274 Hz) + 0.047 * sin(2.45t + y).
        const float weight = clamp(input.position.y / max(0.001, height), 0.0, 1.0);
        const float sway = force * weight * weight * min(1.0, height * 0.55);
        transformed.xz += breeze * sway * (0.084 + 0.112 * gust +
            0.047 * sin(2.45 * time + input.position.y + offset));

        // Leaf flutter (leaf cards only,枝干网格无此属性).
        // breeze.z scales the flutter amplitude; breeze.w shifts every
        // card's flutter frequency by that many hertz (0 keeps the original
        // 8..15 rad/s rate, i.e. 1.27..2.39 Hz).
        const float flutter = max(frameVS.breeze.z, 0.0);
        const float phase = 6.283185 * input.wind.y + offset;
        const float rate = 8.0 + input.wind.z * 7.0 + frameVS.breeze.w * 6.283185;
        const float t = time * rate + phase;
        const float tip = isLeaf > 0.5 ? input.wind.x * input.wind.x *
            input.wind.w * force * flutter * (0.055 + 0.13 * input.wind.z) : 0.0;
        // Second harmonic at 1.71 * rate; phase is NOT scaled by the harmonic.
        const float wave = sin(t) + 0.34 * sin(1.71 * rate * time + 2.71 * phase);
        transformed += tip * (0.78 + 0.27 * gust) *
            (n * wave + float3(breeze.x, 0.35, breeze.y) * 0.48 * cos(t));

        // Original _hang swing for drooping twigs and hanging plant stems.
        if (input.hang.x > 0.001)
        {
            const float freeLen = input.hang.x * 4.0;
            const float swing = freeLen * min(1.0, 0.35 + 0.4 * freeLen) *
                min(2.0, force);
            const float beat = 6.283185 * input.hang.y + offset;
            transformed.xz += breeze * swing *
                (0.035 + 0.05 * gust + 0.028 * sin(2.3 * time + beat));
            transformed.xz += float2(-breeze.y, breeze.x) * swing * 0.022 *
                sin(1.37 * time + beat * 1.7);
        }
    }

    output.worldPosition = transformed;
    output.position = mul(frameVS.viewProjection, float4(transformed, 1.0));
    output.normal = n;
    output.color = input.color;
    output.uv = impostorUV;
    return output;
}

[shader("fragment")]
float4 PSMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    float3 N = normalize(input.normal);
    if (!isFrontFace)
        N = -N;
    const float3 L = normalize(framePS.sunDir.xyz);
    const float3 camPos = framePS.cameraPosition.xyz;
    const float isLeaf = framePS.fogParams.w;
    const float3 V = normalize(camPos - input.worldPosition);

    if (framePS.channelFlags.y > 0.5)
    {
        // Baked octahedral impostor: the atlas stores the lit colour
        // in sRGB (baked with the same sun/sky palette as the meshes); decode
        // it and keep fog and pre-invert ACES like the regular branches.
        const float4 imp = sampleAtlas(float2(input.uv.x, input.uv.y * (1.0 / 3.0)));
        if (imp.a < 0.35)
            discard;
        const float3 baked = pow(max(imp.rgb, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2));
        const float dist = length(camPos - input.worldPosition);
        const float fog = 1.0 - exp(-pow(dist * framePS.fogParams.x, 1.6));
        const float3 fogLinear = pow(max(framePS.fogColor.rgb, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2));
        const float3 linear = lerp(baked, fogLinear, clamp(fog, 0.0, 1.0));
        return float4(inverseAcesFilm(linear), 1.0);
    }

    float3 baseCol = input.color.rgb;
    if (framePS.channelFlags.x > 0.5)
    {
        // Sawn / broken limb ends carry their own ring picture in band 2.
        const float2 cutUV = float2(input.uv.x, 2.0 / 3.0 + input.uv.y * (1.0 / 3.0));
        const float4 cut = sampleAtlas(cutUV);
        baseCol = pow(cut.rgb, float3(2.2, 2.2, 2.2)) * input.color.rgb;
    }
    else if (framePS.fogParams.z > 0.5)
    {
        // Original TreeGen bakes the 4-quadrant leaf atlas in sRGB and cuts
        // holes at alpha < 0.43; vertex colour carries only the brightness
        // multiplier, so the leaf silhouette, veins, teeth and spots come
        // straight from the atlas. Band 0 occupies the first third of the atlas.
#if defined(MR_VULKAN)
        const float4 leaf = atlasTex.Sample(input.uv * float2(1.0, 1.0 / 3.0));
#else
        const float4 leaf = atlasTex.Sample(atlasSampler, input.uv * float2(1.0, 1.0 / 3.0));
#endif
        if (leaf.a * framePS.materialParams.x < 0.43)
            discard;
        baseCol *= pow(leaf.rgb, float3(2.2, 2.2, 2.2));
        const float undersideMix = framePS.underColour.w;
        if (!isFrontFace && undersideMix > 0.001)
        {
            const float brightness = dot(baseCol, float3(0.2126, 0.7152, 0.0722));
            const float3 under = framePS.underColour.rgb *
                pow(max(0.0, brightness), 0.5 - 0.24 * undersideMix * undersideMix);
            baseCol = lerp(baseCol, under, undersideMix);
        }
    }
    else if (framePS.fogParams.y > 0.5)
    {
        // Original bark material: MeshStandardMaterial(map=sRGB albedo,
        // normalMap, roughnessMap=ORM.g, aoMap=ORM.r, metalness=0) with the
        // original ue/bark shader on top: POM over ORM.a (height) with the
        // light-direction fissure shadow, then standard GGX shading.
        const float2 barkTile = input.uv;
        const float2 dTileX = ddx(barkTile);
        const float2 dTileY = ddy(barkTile);
        const float3 dpdxW = ddx(input.worldPosition);
        const float3 dpdyW = ddy(input.worldPosition);
        const float barkDepth = max(framePS.materialParams.w, 0.0);
        const float vSkin = saturate(input.color.a);

        // Tangent frame from screen-space derivatives (three's getTangentFrame).
        const float3 dp2perp = cross(dpdyW, N);
        const float3 dp1perp = cross(N, dpdxW);
        float3 T = dp2perp * dTileX.x + dp1perp * dTileY.x;
        float3 B = dp2perp * dTileX.y + dp1perp * dTileY.y;
        const float invMax = rsqrt(max(dot(T, T), dot(B, B)) + 1e-12);
        T *= invMax;
        B *= invMax;
        if (!isFrontFace)
        {
            T = -T;
            B = -B;
        }

        // POM: same 12-step crest-down trace over height = ORM.a.
        const float footprint = max(length(dTileX), length(dTileY));
        const float detail = (1.0 - vSkin) * (1.0 - smoothstep(0.0025, 0.009, footprint));
        float2 barkUV = barkTile;
        float barkShadow = 1.0;
        if (detail > 0.0 && barkDepth > 0.0 && isFrontFace)
        {
            const float3 toCam = normalize(camPos - input.worldPosition);
            const float3 viewRay = float3(dot(toCam, T), dot(toCam, B), dot(toCam, N));
            const float depth = barkDepth * detail * smoothstep(0.08, 0.38, viewRay.z);
            const float2 slope = viewRay.xy * depth / max(viewRay.z, 0.32);
            const float2 start = barkUV + 0.45 * slope;
            float prev = 1.0 - sampleBarkTile(start).a;
            float hit = 1.0;
            for (int i = 1; i <= 12; ++i)
            {
                const float layer = float(i) / 12.0;
                const float gap = 1.0 - layer - sampleBarkTile(start - slope * layer).a;
                if (gap <= 0.0)
                {
                    hit = layer + (gap / max(prev - gap, 0.0001)) / 12.0;
                    break;
                }
                prev = gap;
            }
            barkUV = start - slope * hit;
            const float3 lightTangent = float3(dot(L, T), dot(L, B), dot(L, N));
            if (lightTangent.z > 0.0)
            {
                float blocked = 0.0;
                for (int j = 1; j <= 5; ++j)
                {
                    const float d = float(j * j) * 0.052;
                    const float2 uv = barkUV + lightTangent.xy * (depth * d);
                    const float blocker = sampleBarkTile(uv).a;
                    blocked = max(blocked, (blocker - (1.0 - hit) - lightTangent.z * d - 0.045) / (d + 0.08));
                }
                barkShadow = 1.0 - 0.78 * detail * smoothstep(0.0, 0.48, blocked);
            }
        }

        const float4 albedoRaw = sampleBarkTile(barkUV);
        const float4 aux = sampleAux(barkAtlasUV(barkUV));
        // sRGB albedo -> linear, multiplied by the linear wood vertex colour
        // (brightness / weathering warm-cool split / young bark blend).
        baseCol = pow(max(albedoRaw.rgb, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2)) * input.color.rgb;

        // Tangent-space normal map (encoded 128 + 127*n, z reconstructed).
        const float2 mapXY = aux.rg * 2.0 - 1.0;
        const float3 mapN = float3(mapXY, sqrt(saturate(1.0 - dot(mapXY, mapXY))));
        N = normalize(T * mapN.x + B * mapN.y + N * mapN.z);

        const float roughness = clamp(aux.b, 0.045, 1.0);
        const float ao = aux.a;
        const float ndlBark = max(dot(N, L), 0.0);
        const float ndvBark = max(dot(N, V), 1e-4);
        const float3 H = normalize(L + V);
        const float ndh = max(dot(N, H), 0.0);
        const float vdh = max(dot(V, H), 0.0);
        const float alpha = roughness * roughness;
        const float a2 = alpha * alpha;
        const float dTerm = ndh * ndh * (a2 - 1.0) + 1.0;
        const float D = a2 / max(3.14159265 * dTerm * dTerm, 1e-6);
        const float Vis = 0.5 / max(ndlBark * sqrt(ndvBark * ndvBark * (1.0 - a2) + a2) +
                                    ndvBark * sqrt(ndlBark * ndlBark * (1.0 - a2) + a2), 1e-5);
        const float3 F0 = float3(0.04, 0.04, 0.04);
        const float3 F = F0 + (1.0 - F0) * pow(1.0 - vdh, 5.0);
        const float3 specBRDF = D * Vis * F;
        const float3 direct = framePS.sunColor.rgb * barkShadow * ndlBark *
            (baseCol + 3.14159265 * specBRDF);
        const float hemiBark = 0.5 + 0.5 * N.y;
        const float3 ambientBark = lerp(framePS.groundColor.rgb, framePS.skyColor.rgb, hemiBark) * 0.45;
        // Calibrated against the original viewer (Three.js hemisphere + sun +
        // cast foliage shadows): slightly darker, warm-biased direct/ambient.
        const float3 lightCal = float3(0.68, 0.58, 0.47);
        float3 barkLinear = (baseCol * ambientBark * ao + direct) * lightCal;

        const float dist = length(camPos - input.worldPosition);
        const float fog = 1.0 - exp(-pow(dist * framePS.fogParams.x, 1.6));
        const float3 fogLinear = pow(max(framePS.fogColor.rgb, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2));
        barkLinear = lerp(barkLinear, fogLinear, clamp(fog, 0.0, 1.0));
        return float4(inverseAcesFilm(barkLinear), 1.0);
    }

    const float ndl = dot(N, L);
    const float diffuse = max(0.0, ndl);
    const float wrap = max(0.0, (ndl + 0.35) / 1.35);
    const float hemi = 0.5 + 0.5 * N.y;
    const float3 ambient = lerp(framePS.groundColor.rgb, framePS.skyColor.rgb, hemi) * 0.45;
    float3 lit = baseCol * (ambient + framePS.sunColor.rgb * lerp(diffuse, wrap, isLeaf));
    if (isLeaf > 0.5)
    {
        // Original i1e leaf transmission: mix with sqrt luminance for the
        // soft backlit glow, combining back-face sun and view-aligned rim.
        // transmission slider scales the glow around the species default 1.26.
        const float3 transmitted = lerp(baseCol, sqrt(max(float3(0.0, 0.0, 0.0), baseCol)), 0.33);
        const float back = (0.098 * max(0.0, -ndl) +
                            0.024 * pow(max(0.0, -dot(V, L)), 4.0)) *
                           (framePS.materialParams.z / 1.26);
        lit += transmitted * framePS.sunColor.rgb * max(0.0, back);
    }
    // Roughness drives a sun specular lobe: smooth bark / waxy leaves catch a
    // highlight, rough bark and matte leaves stay diffuse.
    {
        const float roughness = saturate(isLeaf > 0.5 ? framePS.materialParams.y : framePS.materialParams.w);
        const float3 H = normalize(L + V);
        const float specPow = lerp(64.0, 4.0, roughness);
        const float specInt = (isLeaf > 0.5 ? 0.05 : 0.12) * (1.0 - 0.85 * roughness);
        lit += framePS.sunColor.rgb * (pow(max(0.0, dot(N, H)), specPow) * specInt);
    }

    const float dist = length(camPos - input.worldPosition);
    const float fog = 1.0 - exp(-pow(dist * framePS.fogParams.x, 1.6));
    // lit is scene-linear here (the leaf atlas was decoded with pow 2.2 above).
    // Like the bark branch, the original viewer drew the lit colour without a
    // tone curve, so pre-invert mr's ACES fit instead of feeding it through the
    // tone curve's dark toe (which crushed shaded leaves to near black).
    const float3 fogLinear = pow(max(framePS.fogColor.rgb, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2));
    const float3 linear = lerp(lit, fogLinear, clamp(fog, 0.0, 1.0));
    return float4(inverseAcesFilm(linear), input.color.a);
}
