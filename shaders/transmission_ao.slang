// Screen-space ambient occlusion variant of the transmission pass (M6-03). The
// surface's own ambient gets the factor while the refracted background does
// not, which is why the guard sits in transmission.slang rather than in a
// shared include.
#define MR_SCREEN_AO 1
#define MR_METAL_PS_SB_BASE 4
#include "transmission.slang"
