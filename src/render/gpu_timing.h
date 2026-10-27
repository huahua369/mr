#pragma once

namespace mr {

// Reserved for a backend timestamp-query path. SDL 3.4 exposes no timestamp
// query API, so the renderer never fills these values and reports the interface
// as unavailable instead of inventing GPU numbers.
struct GpuPassTiming
{
    const char* name = nullptr;
    double milliseconds = 0.0;
};

inline bool gpuPassTimingAvailable()
{
    return false;
}

}
