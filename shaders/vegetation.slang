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
    float4 fogParams;      // x: density, y: useBark, z: impostor radius, w: impostor
    float4 cameraPosition; // xyz
    float4 cameraDir;      // xyz: horizontal camera direction, w: vertical component (octahedral impostor)
    float4 modelColumn0;   // tree instance local -> world columns
    float4 modelColumn1;
    float4 modelColumn2;
    float4 modelColumn3;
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
    float4 channelFlags;   // x: useCut (third atlas band: cut-end ring pictures), y: impostor
    float4x4 viewProjection; // world -> clip, projects the reconstructed surface point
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
    [[vk::location(4)]] float4 impLocalEye : TEXCOORD4;   // xyz: eye in capture space, w: extent (scale * radius)
    [[vk::location(5)]] float4 impPoint : TEXCOORD5;      // xyz: dimensionless quad point in basis(towardEye), includes zoom
    [[vk::location(6)]] float4 impTowardEye : TEXCOORD6;  // xyz: capture-space eye direction
    [[vk::location(7)]] float4 impWorldCenter : TEXCOORD7; // xyz: world centre, w: radius
    [[vk::location(8)]] float4 impAxis0 : TEXCOORD8;      // local X axis in world, scaled by radius
    [[vk::location(9)]] float4 impAxis1 : TEXCOORD9;      // local Y axis in world, scaled by radius
    [[vk::location(10)]] float4 impAxis2 : TEXCOORD10;    // local Z axis in world, scaled by radius
};

// Multiplies by the inverse of the 3x3 matrix whose columns are c0, c1, c2.
// Equivalent to inverse(rotation) * d in the original shader, including
// non-uniform instance scale; Slang has no built-in matrix inverse.
float3 impInvMul(float3 c0, float3 c1, float3 c2, float3 d)
{
    const float3 a = cross(c1, c2);
    const float3 b = cross(c2, c0);
    const float3 c = cross(c0, c1);
    const float det = dot(c0, a);
    return float3(dot(d, a), dot(d, b), dot(d, c)) / (abs(det) > 1e-8 ? det : 1e-8);
}

float3 impRight(float3 d)
{
    return abs(d.y) > 0.99999 ? float3(1.0, 0.0, 0.0)
        : normalize(cross(float3(0.0, 1.0, 0.0), d));
}

float3 impBasis(float3 d)
{
    const float3 r = impRight(d);
    return cross(d, r);
}

float3 impUnfold(float2 e)
{
    const float2 p = e * 2.0 - 1.0;
    float3 n = float3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y);
    const float t = clamp(-n.y, 0.0, 1.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.z += n.z >= 0.0 ? -t : t;
    return normalize(n);
}

float4 impSample(float2 id, float2 local, bool aux)
{
    // 5x5 cells of 204 px inside the 1024x1024 band 0; inset half a texel.
    const float2 uv = (id + clamp(local, float2(0.015, 0.015), float2(0.985, 0.985))) *
        (204.0 / 1024.0) * float2(1.0, 1.0 / 3.0);
    return aux ? sampleAux(uv) : sampleAtlas(uv);
}

[shader("vertex")]
VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.impLocalEye = float4(0.0, 0.0, 0.0, 1.0);
    output.impPoint = float4(0.0, 0.0, 0.0, 0.0);
    output.impTowardEye = float4(0.0, 0.0, 1.0, 0.0);
    output.impWorldCenter = float4(0.0, 0.0, 0.0, 0.0);
    output.impAxis0 = float4(1.0, 0.0, 0.0, 0.0);
    output.impAxis1 = float4(0.0, 1.0, 0.0, 0.0);
    output.impAxis2 = float4(0.0, 0.0, 1.0, 0.0);
    const float time = frameVS.windParams.x;
    const float force = frameVS.windParams.y;
    const float height = frameVS.windParams.z;
    const float isLeaf = frameVS.windParams.w;
    const float2 breeze = frameVS.breeze.xy;
    const float offset = frameVS.fogParams.z;

    float3 transformed = input.position;
    float3 n = input.normal;
    float2 impostorUV = input.uv;

    // Tree instance local -> world basis (columns 0..2) and translation.
    const float3 C0 = frameVS.modelColumn0.xyz;
    const float3 C1 = frameVS.modelColumn1.xyz;
    const float3 C2 = frameVS.modelColumn2.xyz;
    const float3 T = frameVS.modelColumn3.xyz;
    const float scale = max(length(C0), 1e-6);

    if (frameVS.fogParams.w > 0.5)
    {
        // 25-view hemisphere impostor (original depth system): a 2-triangle
        // quad aligned to basis(towardEye) in the tree's capture space. The
        // instance transform's yaw and non-uniform scale are undone when
        // building localEye, exactly like the original depth impostor.
        const float radius = max(frameVS.fogParams.z, 1e-3);
        const float3 centerL = input.position;
        const float3 worldCenter = C0 * centerL.x + C1 * centerL.y + C2 * centerL.z + T;
        const float3 camWorld = frameVS.cameraPosition.xyz;
        const float extent = scale * radius;
        const float3 localEye = impInvMul(C0, C1, C2, camWorld - worldCenter) * scale;
        const float3 towardEye = normalize(localEye + float3(1e-5, 0.0, 1e-5));
        const float3 toCenter = worldCenter - camWorld;
        const float zoom = rsqrt(max(0.5, 1.0 - extent * extent /
            max(dot(toCenter, toCenter), 1e-4)));
        const float3 right = impRight(towardEye);
        const float3 up = impBasis(towardEye);
        const float3 point = (right * input.uv.x + up * input.uv.y) * zoom;
        transformed = worldCenter + (C0 * point.x + C1 * point.y + C2 * point.z) * radius;
        n = towardEye;
        output.impLocalEye = float4(localEye, extent);
        output.impPoint = float4(point, 0.0);
        output.impTowardEye = float4(towardEye, 0.0);
        output.impWorldCenter = float4(worldCenter, radius);
        output.impAxis0 = float4(C0 * radius, 0.0);
        output.impAxis1 = float4(C1 * radius, 0.0);
        output.impAxis2 = float4(C2 * radius, 0.0);
        output.worldPosition = transformed;
        output.position = mul(frameVS.viewProjection, float4(transformed, 1.0));
        output.normal = n;
        output.color = input.color;
        output.uv = input.uv;
        return output;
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

    // Non-impostor geometry: apply the tree instance transform to the wind-
    // animated local position and the inverse-transpose to the normal.
    const float3 localPos = transformed;
    transformed = C0 * localPos.x + C1 * localPos.y + C2 * localPos.z + T;
    const float3 nC0 = cross(C1, C2);
    const float3 nC1 = cross(C2, C0);
    const float3 nC2 = cross(C0, C1);
    n = normalize(nC0 * n.x + nC1 * n.y + nC2 * n.z);

    output.worldPosition = transformed;
    output.position = mul(frameVS.viewProjection, float4(transformed, 1.0));
    output.normal = n;
    output.color = input.color;
    output.uv = impostorUV;
    return output;
}

void impTap(float2 id, float weight, float3 ray, float3 point,
    inout float3 colorSum, inout float3 normalSum, inout float depthSum, inout float coverage)
{
    if (weight < 0.001) return;
    const float2 k = id * (1.0 / 4.0);
    const float2 h = float2(k.x + k.y - 1.0, k.x - k.y);
    const float3 d = normalize(float3(h.x, max(0.0, 1.0 - abs(h.x) - abs(h.y)), h.y) +
        float3(0.0, 1e-5, 0.0));
    const float3 r = impRight(d);
    const float3 u = impBasis(d);
    const float3 q = float3(dot(r, point), dot(u, point), dot(d, point));
    const float3 v = float3(dot(r, ray), dot(u, ray), dot(d, ray));
    const float2 local = float2(q.x * 0.5 + 0.5, 0.5 - q.y * 0.5);
    const float4 c0 = impSample(id, local, false);
    const float4 s0 = impSample(id, local, true);
    const float denom = max(0.35, v.z);
    float4 c = c0;
    float4 s = s0;
    // Single-step parallax along the eye ray through the captured depth field.
    // The offset is limited to 0.35 * 0.30 UV so glancing fringes on the
    // 102 px cells keep their base sample instead of smearing across a cell.
    const float z0 = c0.a > 0.06 ? 1.0 - 2.0 * s0.b : 0.0;
    const float2 parallax = clamp(v.xy * ((z0 - q.z) / denom),
        float2(-0.30, -0.30), float2(0.30, 0.30)) * 0.35;
    const float2 next = q.xy + parallax;
    const float2 local2 = float2(next.x * 0.5 + 0.5, 0.5 - next.y * 0.5);
    const float4 cc = impSample(id, local2, false);
    const float4 ss = impSample(id, local2, true);
    if (cc.a > 0.05)
    {
        c = cc;
        s = ss;
    }
    else
    {
        weight *= 0.72;
    }
    if (c.a < 0.004) return;
    const float w = c.a * weight;
    colorSum += c.rgb * w;
    normalSum += impUnfold(s.rg) * w;
    // Signed offset from the quad plane along the eye ray, in radius units.
    depthSum += clamp((1.0 - 2.0 * s.b - q.z) / denom, -1.0, 1.0) * w;
    coverage += w;
}

[shader("fragment")]
float4 PSMain(VSOutput input, bool isFrontFace : SV_IsFrontFace,
    out float fragDepth : SV_Depth) : SV_Target
{
    // Raster depth for regular geometry; the impostor branch replaces it with
    // the depth of the reconstructed surface point.
    fragDepth = input.position.z;
    float3 N = normalize(input.normal);
    if (!isFrontFace)
        N = -N;
    const float3 L = normalize(framePS.sunDir.xyz);
    const float3 camPos = framePS.cameraPosition.xyz;
    const float isLeaf = framePS.fogParams.w;
    const float3 V = normalize(camPos - input.worldPosition);

    if (framePS.channelFlags.y > 0.5)
    {
        // View-dependent 25-view hemisphere reconstruction: triangle-bilinear
        // blend of 3 neighbouring captures, one parallax step along the eye ray,
        // and relighting from the captured octahedral normals.
        const float3 local = input.impTowardEye.xyz;
        float3 d = normalize(float3(local.x, max(0.0, local.y), local.z) +
            float3(0.0, 1e-5, 0.0));
        d /= (abs(d.x) + abs(d.y) + abs(d.z));
        const float2 p = (0.5 + 0.5 * float2(d.x + d.z, d.x - d.z)) * 4.0;
        const float3 point = input.impPoint.xyz;
        const float3 ray = normalize(input.impLocalEye.xyz - point * input.impLocalEye.w);
        float3 colorSum = float3(0.0, 0.0, 0.0);
        float3 normalSum = float3(0.0, 0.0, 0.0);
        float depthSum = 0.0;
        float coverage = 0.0;
        const float2 a = min(floor(p), float2(3.0, 3.0));
        const float2 f = clamp(p - a, 0.0, 1.0);
        impTap(a, 1.0 - max(f.x, f.y), ray, point,
            colorSum, normalSum, depthSum, coverage);
        impTap(a + (f.x > f.y ? float2(1.0, 0.0) : float2(0.0, 1.0)),
            abs(f.x - f.y), ray, point,
            colorSum, normalSum, depthSum, coverage);
        impTap(a + 1.0, min(f.x, f.y), ray, point,
            colorSum, normalSum, depthSum, coverage);
        if (coverage < 0.004) discard;
        // Reconstructed surface point: the quad point pushed along the eye ray
        // by the coverage-weighted captured depth offset, then mapped back to
        // world through the instance transform (axes are column * radius).
        const float3 localHit = point + ray * (depthSum / coverage);
        const float3 worldHit = input.impWorldCenter.xyz +
            input.impAxis0.xyz * localHit.x +
            input.impAxis1.xyz * localHit.y +
            input.impAxis2.xyz * localHit.z;
        const float4 hitClip = mul(framePS.viewProjection, float4(worldHit, 1.0));
        fragDepth = clamp(hitClip.z / hitClip.w, 0.0, 1.0);
        const float3 base = colorSum / coverage;
        const float3 n = normalize(normalSum);
        const float nl = max(0.0, dot(n, L));
        const float3 light = framePS.sunColor.rgb * (0.125 + 0.74 * nl) +
            framePS.skyColor.rgb * (0.5 + 0.5 * n.y) * 0.42 +
            framePS.groundColor.rgb * (0.5 - 0.5 * n.y) * 0.18;
        const float3 baked = pow(max(base, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2)) *
            light * 0.85;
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
