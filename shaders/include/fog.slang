#pragma once

// M23 shared fog and weather evaluation. Included by mr_shared.slang so every
// stage that declares SceneFramePS / SkyPSUniforms or its own frame block also
// sees FogWeatherBlock. All lighting families (scene, OIT, transmission,
// terrain, sky, particle) call the same functions; the compiler drops them from
// stages that never reference them.
//
// Keep the FogWeatherBlock layout in sync with mr::shader::FogWeatherBlock in
// src/render/shader_types.h.

struct FogWeatherBlock
{
    float4 modeDensity;    // x: mode, y: density, z: height_falloff, w: base_height
    float4 startOpacity;   // x: start_distance, y: max_opacity, z: sun_scatter, w: unused
    float4 color;          // rgb: fog colour
    float4 sunDirection;   // xyz: direction the key light travels, w: 1 when active
    float4 sunColor;       // rgb: key light colour
    float4 windWetness;    // x: wind_x, y: wind_z, z: wetness, w: snow_cover
    float4 rainSnow;       // x: rain, y: snow, z/w: unused
};

// Fog amount for the current view segment. mode 1 is exponential extinction,
// mode 2 exponential squared, mode 3 height fog with
// density(y) = density * exp(-falloff * (y - base_height)) integrated along the
// view segment from start_distance to the distance of worldPosition. The amount
// is 1 - exp(-opticalDepth), capped by max_opacity; mode 0 returns the colour
// untouched below.
float3 mrApplyFog(float3 color, float3 cameraPosition, float3 worldPosition,
    FogWeatherBlock fog)
{
    const int mode = int(fog.modeDensity.x + 0.5);
    if (mode == 0)
    {
        return color;
    }
    const float maxOpacity = clamp(fog.startOpacity.y, 0.0, 1.0);
    if (maxOpacity <= 0.0)
    {
        return color;
    }
    const float3 delta = worldPosition - cameraPosition;
    const float dist = length(delta);
    const float startDistance = max(fog.startOpacity.x, 0.0);
    const float effective = max(dist - startDistance, 0.0);
    if (effective <= 0.0 || dist <= 1.0e-5)
    {
        return color;
    }
    const float density = max(fog.modeDensity.y, 0.0);
    float opticalDepth = 0.0;
    if (mode == 2)
    {
        const float densityDistance = density * effective;
        opticalDepth = densityDistance * densityDistance;
    }
    else if (mode == 3)
    {
        const float falloff = max(fog.modeDensity.z, 0.0);
        const float baseHeight = fog.modeDensity.w;
        const float dirY = delta.y / dist;
        if (falloff <= 1.0e-6)
        {
            opticalDepth = density * effective;
        }
        else
        {
            const float a = -falloff * dirY;
            const float camTerm = density * exp(-falloff * (cameraPosition.y - baseHeight));
            if (abs(a) < 1.0e-5)
            {
                const float midY = cameraPosition.y + dirY * (startDistance + dist) * 0.5;
                opticalDepth = density * exp(-falloff * (midY - baseHeight)) * effective;
            }
            else
            {
                opticalDepth = camTerm * (exp(a * startDistance) - exp(a * dist)) / a;
            }
        }
    }
    else
    {
        opticalDepth = density * effective;
    }
    const float amount = min(1.0 - exp(-max(opticalDepth, 0.0)), maxOpacity);
    if (amount <= 0.0)
    {
        return color;
    }
    float3 fogColor = max(fog.color.rgb, 0.0);
    const float scatter = clamp(fog.startOpacity.z, 0.0, 1.0);
    if (scatter > 0.0 && fog.sunDirection.w > 0.5)
    {
        const float3 sunTravel = normalize(fog.sunDirection.xyz + float3(1.0e-6, 0.0, 0.0));
        const float facing = saturate(dot(delta / dist, -sunTravel));
        const float phase = facing * facing * facing * facing;
        fogColor += max(fog.sunColor.rgb, 0.0) * (scatter * phase);
    }
    return lerp(color, fogColor, amount);
}

// Fog coverage in [0, 1] for one view segment: the same optical depth the
// colour blend below uses, without the colour. mode 0 and a zero cap return
// exactly zero, which is what --debug-view fog renders as black.
float mrFogAmount(float3 cameraPosition, float3 worldPosition, FogWeatherBlock fog)
{
    const int mode = int(fog.modeDensity.x + 0.5);
    if (mode == 0)
    {
        return 0.0;
    }
    const float maxOpacity = clamp(fog.startOpacity.y, 0.0, 1.0);
    if (maxOpacity <= 0.0)
    {
        return 0.0;
    }
    const float3 delta = worldPosition - cameraPosition;
    const float dist = length(delta);
    const float startDistance = max(fog.startOpacity.x, 0.0);
    const float effective = max(dist - startDistance, 0.0);
    if (effective <= 0.0 || dist <= 1.0e-5)
    {
        return 0.0;
    }
    const float density = max(fog.modeDensity.y, 0.0);
    float opticalDepth = 0.0;
    if (mode == 2)
    {
        const float densityDistance = density * effective;
        opticalDepth = densityDistance * densityDistance;
    }
    else if (mode == 3)
    {
        const float falloff = max(fog.modeDensity.z, 0.0);
        const float baseHeight = fog.modeDensity.w;
        const float dirY = delta.y / dist;
        if (falloff <= 1.0e-6)
        {
            opticalDepth = density * effective;
        }
        else
        {
            const float a = -falloff * dirY;
            const float camTerm = density * exp(-falloff * (cameraPosition.y - baseHeight));
            if (abs(a) < 1.0e-5)
            {
                const float midY = cameraPosition.y + dirY * (startDistance + dist) * 0.5;
                opticalDepth = density * exp(-falloff * (midY - baseHeight)) * effective;
            }
            else
            {
                opticalDepth = camTerm * (exp(a * startDistance) - exp(a * dist)) / a;
            }
        }
    }
    else
    {
        opticalDepth = density * effective;
    }
    return min(1.0 - exp(-max(opticalDepth, 0.0)), maxOpacity);
}

// Surface response to weather: wetness lowers roughness and darkens albedo;
// snow_cover blends upward-facing surfaces toward snow colour and roughness.
// Both channels at 0 leave every value untouched.
void mrApplyWeatherSurface(inout float3 albedo, inout float roughness,
    float3 geometricNormal, FogWeatherBlock weather)
{
    const float wetness = saturate(weather.windWetness.z);
    const float snowCover = saturate(weather.windWetness.w);
    if (wetness <= 0.0 && snowCover <= 0.0)
    {
        return;
    }
    if (wetness > 0.0)
    {
        albedo *= (1.0 - 0.35 * wetness);
        roughness = clamp(roughness * (1.0 - 0.60 * wetness), 0.04, 1.0);
    }
    if (snowCover > 0.0)
    {
        const float upFacing = smoothstep(0.15, 0.75, saturate(geometricNormal.y));
        const float cover = upFacing * snowCover;
        const float3 snowColor = float3(0.86, 0.89, 0.94);
        albedo = lerp(albedo, snowColor, cover);
        roughness = lerp(roughness, 0.75, cover);
    }
}
