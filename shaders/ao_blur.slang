// M6-03 SSAO blur: one 4x4 box over the raw visibility buffer, plus the
// intensity fold that turns visibility into the ambient factor the shading path
// multiplies in. A separate pass exists because the raw buffer is the compute
// stage's write target and the fragment stages need a read-only one; folding
// intensity here (and nowhere earlier) is what makes --ssao-intensity 0 write a
// constant 1.0, so the shading multiply stays an exact identity and the positive
// control compares byte-for-byte against --no-ssao.
//
// SDL_GPU binding contract (D3D12 registers), per SDL_CreateGPUComputePipeline:
//   (t[n], space0) = sampled textures then read-only storage buffers; the stage
//   declares no sampled texture, so the input takes t0. (u[n], space1) =
//   read-write storage textures then read-write storage buffers, so the output
//   takes u0. (b[n], space2) = uniform buffers.
//
// Buffer layout matches ssao.slang: a four-element float header (width, height,
// reserved, reserved) followed by width*height texels.
struct AoBlurParams
{
    // x: target width, y: target height, z: intensity in [0, 1], w: reserved.
    float4 blurParams;
};

// SDL's Metal layout charges the uniform buffer first, so the read-only storage
// buffer follows it at buffer(1) instead of sharing t0's index.
#if defined(MR_METAL)
[[vk::binding(0, 0)]]
StructuredBuffer<float> sourceBuffer : register(t1, space0);
#else
[[vk::binding(0, 0)]]
StructuredBuffer<float> sourceBuffer : register(t0, space0);
#endif

[[vk::binding(0, 2)]]
ConstantBuffer<AoBlurParams> params : register(b0, space2);

// RWBuffer lowers to an image on Vulkan while SDL binds the slot as a storage
// buffer, so the Vulkan form is RWStructuredBuffer (same split as ssao.slang).
// Metal binds the same slot as a storage buffer too, so RWBuffer's
// texture_buffer lowering would target the wrong argument table there as well.
#if defined(MR_VULKAN)
[[vk::binding(0, 1)]]
RWStructuredBuffer<float> destinationBuffer;
#elif defined(MR_METAL)
[[vk::binding(0, 1)]]
RWStructuredBuffer<float> destinationBuffer : register(u2, space1);
#else
[[vk::binding(0, 1)]]
RWBuffer<float> destinationBuffer : register(u0, space1);
#endif

static const uint kAoBlurTaps = 4u;
static const uint kAoHeaderElements = 4u;

[numthreads(8, 8, 1)]
[shader("compute")]
void CSMain(uint3 threadID : SV_DispatchThreadID)
{
    const uint width = uint(params.blurParams.x);
    const uint height = uint(params.blurParams.y);

    if (threadID.x == 0u && threadID.y == 0u) {
        destinationBuffer[0] = float(width);
        destinationBuffer[1] = float(height);
        destinationBuffer[2] = 0.0;
        destinationBuffer[3] = 0.0;
    }

    if (threadID.x >= width || threadID.y >= height) {
        return;
    }

    const float intensity = params.blurParams.z;
    const uint texel = kAoHeaderElements + threadID.y * width + threadID.x;
    if (width == 0u || height == 0u || intensity <= 0.0) {
        // Off and unreadable frames both mean "no change to ambient".
        destinationBuffer[texel] = 1.0;
        return;
    }

    // Fixed tap order, so the sum is the same on every backend and every frame.
    // The box reaches one texel left and up from the pixel and two right and
    // down, which centres it within half a texel; edges clamp instead of
    // wrapping, so border pixels average a repeated row or column.
    float sum = 0.0;
    for (uint tapY = 0u; tapY < kAoBlurTaps; ++tapY) {
        const int sy = int(min(max(int(threadID.y) + int(tapY) - 1, 0), int(height) - 1));
        for (uint tapX = 0u; tapX < kAoBlurTaps; ++tapX) {
            const int sx = int(min(max(int(threadID.x) + int(tapX) - 1, 0), int(width) - 1));
            sum += sourceBuffer[kAoHeaderElements + uint(sy) * width + uint(sx)];
        }
    }

    destinationBuffer[texel] = lerp(1.0, sum / float(kAoBlurTaps * kAoBlurTaps), intensity);
}
