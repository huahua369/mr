// Forward+ terrain fragment variant (M22): turns on the per-tile clustered
// light loop and the four storage bindings at t14..t17. The base terrain
// product keeps the legacy eight-light loop and no storage buffers.
#define MR_TERRAIN_FP 1
#include "terrain.slang"
