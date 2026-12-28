// Forward+ variant of the screen-space transmission pass (M6-01 P2). The
// sixteen-sampler budget is already spent here, which is why the cluster data
// arrives as the four storage buffers at t16..t19 rather than more samplers.
#define MR_FORWARD_PLUS 1
#define MR_METAL_PS_SB_BASE 4
#include "transmission.slang"
