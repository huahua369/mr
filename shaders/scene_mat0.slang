// Material-tier fragment variant (M6-04): the zero-texture ladder rung.
// scene.slang stays untouched so the shipped entries keep declaring all twelve
// material slots; this wrapper drops the material prefix entirely and lets the
// shadow map and the three IBL views start at binding 0, which is what takes
// the fragment stage from sixteen samplers down to four. Every map the entry no
// longer declares is sampled as the constant the renderer binds for its absent
// texture, so a material that references no maps shades identically here.
#define MR_MAT_SLOTS 0
#include "scene.slang"
