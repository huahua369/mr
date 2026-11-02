// Forward+ screen-space ambient occlusion variant of the OIT pass (M6-03): both
// guards, so the AO buffer reads at t20 behind the four cluster bindings.
#define MR_FORWARD_PLUS 1
#define MR_SCREEN_AO 1
#include "oit.slang"
