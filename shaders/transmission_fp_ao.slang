// Forward+ screen-space ambient occlusion variant of the transmission pass
// (M6-03): both guards, so the AO buffer reads at t20 behind the cluster
// bindings this stage already occupies.
#define MR_FORWARD_PLUS 1
#define MR_SCREEN_AO 1
#define MR_METAL_PS_SB_BASE 4
#include "transmission.slang"
