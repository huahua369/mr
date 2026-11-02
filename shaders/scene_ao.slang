// Screen-space ambient occlusion fragment variant (M6-03). scene.slang stays
// untouched so the shipped entries declare no AO buffer; this wrapper turns on
// the t16 read-only storage buffer and the ambient multiply in
// scene_shade.slang, which is the whole difference between the two products.
#define MR_SCREEN_AO 1
#include "scene.slang"
