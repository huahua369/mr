// Forward+ variant of the weighted-blended OIT accumulation pass (M6-01 P2).
// oit.slang shades through scene_shade.slang, so the wrapper is all it takes to
// pick up the clustered loop while the original oit.frag stays byte-identical.
#define MR_FORWARD_PLUS 1
#include "oit.slang"
