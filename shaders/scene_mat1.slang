// Material-tier fragment variant (M6-04): the one-texture ladder rung, which
// covers the 80 baseColor-only materials the corpus census counts (89.6% of
// 337 materials together with the rung below).
// scene.slang stays untouched so the shipped entries keep declaring all twelve
// material slots; this wrapper declares baseColor at binding 0 and starts the
// shadow map and the three IBL views right after it, for five samplers instead
// of sixteen. Maps beyond the prefix are sampled as the renderer's fallback
// constant, so a material that references only baseColor shades identically.
#define MR_MAT_SLOTS 1
#include "scene.slang"
