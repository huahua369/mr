// Forward+ fragment variant (M6-01 P2). scene.slang stays untouched for the
// pre-M6-01 products; this wrapper only turns on the per-tile clustered loop
// and the four t16..t19 storage bindings scene_shade.slang adds under the same
// guard.
#define MR_FORWARD_PLUS 1
#include "scene.slang"
