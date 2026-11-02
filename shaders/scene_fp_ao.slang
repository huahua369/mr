// Forward+ screen-space ambient occlusion fragment variant (M6-03). The
// clustered loop occupies t16..t19, so the AO buffer follows it at t20; the
// slot is picked inside scene_shade.slang from the same MR_FORWARD_PLUS that
// this wrapper defines.
#define MR_FORWARD_PLUS 1
#define MR_SCREEN_AO 1
#include "scene.slang"
