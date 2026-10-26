#pragma once

// Weighted-blended OIT resolve shared by tonemap.slang and bloom_prefilter.slang
// so the bloom threshold sees exactly the composited image the final pass
// writes. The colour is a weight-averaged premultiplied value while the
// coverage comes from the summed ln(1 - alpha), which reproduces the sorted
// blending revealage exactly; scaling the averaged colour by coverage /
// alphaEst keeps a single layer identical to SRC_ALPHA blending. See
// shaders/oit.slang for the accumulation side.

float3 resolveOitAccum(float4 accum, float2 sums, float3 background)
{
    float weightSum = max(sums.x, 1.0e-6);
    float3 premul = accum.rgb / weightSum;
    float alphaEst = max(accum.a / weightSum, 1.0e-6);
    float revealage = exp(max(sums.y, -30.0));
    float coverage = 1.0 - revealage;
    return premul * (coverage / alphaEst) + background * revealage;
}