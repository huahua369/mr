#include "mr_shared.slang"
#include "scene_shade.slang"

// Weighted-blended order-independent transparency accumulation. The vertex
// stage is scene.vert (same instance-rate transform stream), so this file only
// contributes the fragment side. Both render targets blend additively, which is
// what makes the result independent of draw order:
//
//   target 0  rgb = color * alpha * w,  a = alpha * w
//   target 1  r   = w,                 g = ln(1 - alpha)
//
// The second channel of target 1 is the trick that keeps the glass from looking
// washed out: ln turns the front-to-back product prod(1 - alpha) into a sum, so
// the exact revealage survives additive, order-free accumulation. The tonemap
// pass resolves with
//
//   color    = sum(color * alpha * w) / sum(w)          (premultiplied average)
//   alphaEst = sum(alpha * w) / sum(w)
//   coverage = 1 - exp(sum(ln(1 - alpha)))
//   result   = color * (coverage / alphaEst) + background * (1 - coverage)
//
// A single layer collapses to color * alpha + background * (1 - alpha), and a
// stack of equal-coloured layers reproduces sorted blending exactly. See
// src/render/oit.h for the C++ reference.
struct PSOutput
{
    float4 accum : SV_Target0;
    float4 weights : SV_Target1;
};

[shader("fragment")]
PSOutput PSMain(PSInput input)
{
    float4 shaded = shadeScene(input);
    // M23 unified fog evaluation before the weighted accumulation (mode 0 is
    // an exact no-op, leaving every historical OIT pixel unchanged).
    if (framePS.debugParams.x < 3.5)
    {
        shaded.rgb = mrApplyFog(shaded.rgb, framePS.cameraPosition.xyz,
            input.worldPosition, framePS.fogWeather);
    }
    float alpha = saturate(shaded.a);
    float viewDistance = distance(framePS.cameraPosition.xyz, input.worldPosition);
    float weight = oitWeight(alpha, viewDistance, framePS.oitParams.x);

    PSOutput output;
    output.accum = float4(shaded.rgb * alpha * weight, alpha * weight);
    // 0.999 floor keeps ln(1 - alpha) finite for fully opaque blend layers.
    output.weights = float4(weight, log(1.0 - min(alpha, 0.999)), 0.0, 0.0);
    return output;
}
