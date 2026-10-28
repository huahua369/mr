// Copies the filtered scratch into one final mip level. The destination is a
// render target so the hardware applies the sRGB encode, which compute cannot
// do on D3D12 (sRGB formats have no UAV. SDL_BlitGPUTexture would be the
// natural tool, but its default scissor collapses to zero on 1-texel levels,
// so the caller sets both the viewport and the scissor itself and issues this
// fullscreen triangle.
//
// SDL_GPU binding contract (D3D12 spaces): space2 = fragment sampled
// textures + samplers. SDL binds them through one table, so a sampler must
// exist even though Load bypasses filtering entirely; on Vulkan that table slot
// is one combined sampler, and Sampler2D still offers Load.
#if defined(MR_VULKAN)
[[vk::binding(0, 2)]]
Sampler2D<float4> sourceTexture;
#else
[[vk::binding(0, 2)]]
Texture2D<float4> sourceTexture : register(t0, space2);

[[vk::binding(1, 2)]]
SamplerState pointSampler : register(s0, space2);
#endif

[shader("vertex")]
float4 VSMain(uint vertexID : SV_VertexID) : SV_Position
{
    // Oversized triangle; the scissor confines it to the destination level.
    float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    float2 position = uv * 2.0 - 1.0;

    // SDL_GPU NDC is +Y up; the scratch's v=0 row is the top row.
    position.y = -position.y;
    return float4(position, 0.0, 1.0);
}

[shader("fragment")]
float4 FSMain(float4 position : SV_Position) : SV_Target
{
    // The viewport starts at the target mip's origin, so the fragment's pixel
    // coordinate is also the scratch texel the compute pass wrote.
    return sourceTexture.Load(int3(int2(position.xy), 0));
}
