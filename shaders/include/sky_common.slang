#pragma once

// Analytic sky used both by the visible sky pass and by the environment
// cubemap generator, so image-based lighting matches what is on screen.

float3 mrEvaluateSky(
    float3 direction,
    float3 lightDirection,
    float3 lightColor,
    float lightIntensity,
    float3 skyZenith,
    float3 skyHorizon,
    float3 groundColor)
{
    float up = saturate(direction.y);
    float3 color = lerp(skyHorizon, skyZenith, pow(up, 0.45));
    color = lerp(color, groundColor, smoothstep(0.0, 0.35, -direction.y));

    float3 toSun = -normalize(lightDirection);
    float sun = pow(saturate(dot(direction, toSun)), 512.0);
    return color + lightColor * (lightIntensity * sun * 2.0);
}
