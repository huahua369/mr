// M6-03 SSAO: horizon-biased hemisphere occlusion from the depth-normal
// prepass gbuffer. One thread owns one full-resolution texel and writes the raw
// visibility term into a float storage buffer that the fragment stages read as a
// screen-space ambient factor. Intensity is deliberately not applied here: the
// blur pass folds it in, so --ssao-intensity 0 leaves the shading-path multiply
// an exact times-one and the positive control stays byte-identical to
// --no-ssao.
//
// The buffer layout is a four-element float header followed by width*height
// texels:
//   [0] width, [1] height, [2..3] reserved.
// The header is what lets a fragment stage index the buffer without knowing the
// target size: the scene stages have no screen-size uniform and no free slot in
// their UBO budget.
//
// SDL_GPU binding contract (D3D12 registers), per SDL_CreateGPUComputePipeline:
//   (t[n], space0) = sampled textures then read-only storage buffers, so the one
//   sampled gbuffer takes t0 and no read-only buffer follows it; (u[n], space1) =
//   read-write storage textures then read-write storage buffers, so the output
//   takes u0; (b[n], space2) = uniform buffers.
//
// Sample access is Load, not Sample: neighbour texels are fetched by index, so
// filtering and mip selection cannot drift between backends.
struct AoParams
{
    float4x4 projection;
    // x: target width, y: target height, zw: 1 / width, 1 / height.
    float4 viewport;
    // x: occlusion radius in view units, yz: reserved, w: 1 when this frame ran
    // the prepass and the gbuffer holds usable depth.
    float4 aoParams;
};

#if defined(MR_VULKAN)
// SDL's compute read set binds this slot as one combined sampler, and Sampler2D
// still offers the Load the filter uses (same arrangement as mip_filter.slang).
[[vk::binding(0, 0)]]
Sampler2D<float4> gbufferTexture;
#else
[[vk::binding(0, 0)]]
Texture2D<float4> gbufferTexture : register(t0, space0);

// SDL binds sampled textures and samplers through one table, so a sampler must
// exist even though Load bypasses filtering entirely.
[[vk::binding(1, 0)]]
SamplerState pointSampler : register(s0, space0);
#endif

[[vk::binding(0, 2)]]
ConstantBuffer<AoParams> params : register(b0, space2);

// Slang lowers RWBuffer to an OpTypeImage with Dim=Buffer on Vulkan while SDL
// binds the slot as a storage buffer, so the Vulkan form is RWStructuredBuffer
// (same split as cull.slang and cluster_build.slang).
#if defined(MR_VULKAN)
[[vk::binding(0, 1)]]
RWStructuredBuffer<float> destinationBuffer;
#elif defined(MR_METAL)
// SDL's Metal layout puts the uniform buffer at buffer(0), so the read-write
// storage buffer follows at buffer(1); RWBuffer would lower to texture_buffer.
[[vk::binding(0, 1)]]
RWStructuredBuffer<float> destinationBuffer : register(u1, space1);
#else
[[vk::binding(0, 1)]]
RWBuffer<float> destinationBuffer : register(u0, space1);
#endif

// Hemisphere directions: sixteen samples spread by the golden angle in azimuth
// and evenly in the axial coordinate, which needs no random texture and no
// per-frame upload. The spiral is rotated per pixel by an integer hash so the
// quantisation of sixteen samples does not turn into a screen-aligned pattern.
static const uint kAoSampleCount = 16u;
static const float kAoGoldenAngle = 2.399963229728653f;
static const float kAoTwoPi = 6.283185307179586f;

[numthreads(8, 8, 1)]
[shader("compute")]
void CSMain(uint3 threadID : SV_DispatchThreadID)
{
    const uint width = uint(params.viewport.x);
    const uint height = uint(params.viewport.y);

    if (threadID.x == 0u && threadID.y == 0u) {
        // One thread publishes the header so every other thread may return
        // early. A zero size makes the fragment stages bail to 1.0.
        destinationBuffer[0] = float(width);
        destinationBuffer[1] = float(height);
        destinationBuffer[2] = 0.0;
        destinationBuffer[3] = 0.0;
    }

    if (threadID.x >= width || threadID.y >= height) {
        return;
    }

    const float4 packed =
        gbufferTexture.Load(int3(int(threadID.x), int(threadID.y), 0));
    const float pixelDistance = packed.x;
    // Cleared gbuffer texels are sky: no geometry, so nothing occludes.
    if (pixelDistance <= 0.0 || params.aoParams.w < 0.5) {
        destinationBuffer[4u + threadID.y * width + threadID.x] = 1.0;
        return;
    }

    const float3 viewNormal = normalize(packed.yzw);
    // Rebuild the view-space position from the stored distance. With an RH/ZO
    // perspective, clip.w is -z_view, so x = ndc.x * d / P00 and the same for y;
    // the depth mapping never enters.
    const float ndcX = (2.0 * (float(threadID.x) + 0.5) / float(width)) - 1.0;
    const float ndcY = 1.0 - (2.0 * (float(threadID.y) + 0.5) / float(height));
    const float3 viewPosition = float3(
        ndcX * pixelDistance / params.projection[0][0],
        ndcY * pixelDistance / params.projection[1][1],
        -pixelDistance);

    const float radius = max(params.aoParams.x, 1.0e-4);
    // Depth-comparison slack in view units. RGBA16F carries roughly a
    // thousandth of the stored distance, so the slack has to grow with it or
    // distant flat surfaces speckle.
    const float bias = max(radius * 0.02, pixelDistance * 2.0e-3);
    const float rotation =
        float((threadID.x * 1973u + threadID.y * 9277u) % 1024u) * (kAoTwoPi / 1024.0);

    float occluded = 0.0;
    for (uint sampleIndex = 0u; sampleIndex < kAoSampleCount; ++sampleIndex) {
        const float axial = (float(sampleIndex) + 0.5) / float(kAoSampleCount);
        const float ring = sqrt(max(0.0, 1.0 - axial * axial));
        const float azimuth = float(sampleIndex) * kAoGoldenAngle + rotation;
        float3 direction = float3(
            ring * cos(azimuth),
            ring * sin(azimuth),
            axial);
        // Tangent-free hemisphere orientation: adding the normal biases the
        // axial dome toward the surface instead of requiring a per-pixel basis.
        direction = normalize(direction + viewNormal);
        // Inner samples sit close to the surface, so the average reads as
        // contact shading rather than a uniform wash.
        const float scale = 0.1 + 0.9 * axial * axial;
        const float3 offset = viewPosition + direction * radius * scale;
        const float offsetDistance = -offset.z;
        if (offsetDistance <= 0.0) {
            continue;
        }

        const float4 clip = mul(params.projection, float4(offset, 1.0));
        if (clip.w <= 0.0) {
            continue;
        }
        const float2 screen = float2(
            (clip.x / clip.w * 0.5 + 0.5) * float(width),
            (0.5 - clip.y / clip.w * 0.5) * float(height));
        if (screen.x < 0.0 || screen.y < 0.0 ||
            screen.x >= float(width) || screen.y >= float(height)) {
            continue;
        }

        const int3 neighbour = int3(int(screen.x), int(screen.y), 0);
        const float stored = gbufferTexture.Load(neighbour).x;
        if (stored <= 0.0) {
            continue;
        }
        // A sample counts only when the surface recorded at its pixel is closer
        // to the eye than the sample point itself. The range term fades samples
        // that landed on geometry far behind the surface, which is what keeps
        // depth discontinuities free of dark halos.
        const float rangeCheck =
            smoothstep(0.0, 1.0, radius / max(abs(stored - offsetDistance), 1.0e-5));
        occluded += (stored + bias < offsetDistance ? 1.0 : 0.0) * rangeCheck;
    }

    destinationBuffer[4u + threadID.y * width + threadID.x] =
        1.0 - occluded / float(kAoSampleCount);
}
