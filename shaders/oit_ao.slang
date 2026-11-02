// Screen-space ambient occlusion variant of the weighted-blended OIT
// accumulation pass (M6-03). oit.slang shades through scene_shade.slang, so the
// wrapper alone picks up the AO read while the original oit.frag stays
// byte-identical. The factor lands inside shadeScene, before the layer is
// accumulated, so every blended layer is occluded by its own pixel.
#define MR_SCREEN_AO 1
#include "oit.slang"
