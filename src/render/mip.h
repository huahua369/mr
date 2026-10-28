#pragma once

#include "asset/gltf.h"
#include "gpu/device.h"
#include "gpu/resources.h"

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mr {

// One CPU-side RGBA8 mip level. The synchronous CPU path and the reference used
// by --mip-probe share this type; the amortised path only keeps a band of the
// level currently being filtered.
struct MipLevel
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

std::uint32_t mipLevelCount(std::uint32_t width, std::uint32_t height);
std::size_t mipChainBytes(const std::vector<MipLevel>& mips);
// Full-chain byte count without materialising the levels.
std::size_t mipChainByteCount(std::uint32_t width, std::uint32_t height);

// One box-filtered 2x step over destination rows [firstRow, firstRow + rows).
bool downsampleMipBand(
    const std::uint8_t* source,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t firstRow,
    std::uint32_t rows,
    bool srgb,
    bool normalMap,
    MipLevel& destination);

bool downsampleMip(
    const std::uint8_t* source,
    std::uint32_t width,
    std::uint32_t height,
    bool srgb,
    bool normalMap,
    MipLevel& destination);

std::vector<MipLevel> buildMipChain(
    const asset::ImageData& image,
    bool srgb,
    bool normalMap);

// Generates levels 1..N of one image view with a compute shader: level L reads
// four texels of level L-1 and writes a linear scratch, then a copy pass draws
// that scratch into level L (which is also where sRGB is encoded). Level 0 must
// be staged by the caller; the chain is submitted as one command buffer.
class MipGenerator
{
public:
    bool initialize(
        const gpu::Device& device,
        const std::string& shaderPath,
        std::string& error);

    bool ready() const
    {
        return static_cast<bool>(pipeline_) &&
            static_cast<bool>(copyPipelineSrgb_) &&
            static_cast<bool>(copyPipelineLinear_);
    }

    bool generate(
        const gpu::Texture& texture,
        SDL_GPUTextureFormat format,
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t mipCount,
        bool normalMap,
        gpu::PendingUpload& completion,
        std::string& error) const;

    // False when a level of this chain has a dimension that SDL's Vulkan backend
    // shifts down to zero: it sizes a level's framebuffer as info.width >>
    // mip_level with no floor of 1 (SDL_gpu_vulkan.c:7912-7913), so the copy pass
    // of a 1024x1-style chain asks for a zero-height framebuffer and is rejected.
    // The CPU filter reaches those levels, so such chains take the CPU path.
    bool chainIsRenderable(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t mipCount) const;

private:
    const gpu::Device* device_ = nullptr;
    bool vkZeroExtentLevelsInvalid_ = false;
    gpu::ComputePipeline pipeline_;
    // One copy pipeline per destination encoding: the RTV applies the sRGB
    // transfer curve, so the target format has to match the image view.
    gpu::GraphicsPipeline copyPipelineSrgb_;
    gpu::GraphicsPipeline copyPipelineLinear_;
    // SDL requires a sampler for every sampled-texture binding slot even though
    // the shaders use Load; NEAREST/clamp keeps it honest if that ever changes.
    gpu::Sampler sampler_;
};

// Runs the six synthetic cases of --mip-probe: every GPU level is compared with
// buildMipChain, and one case is generated twice to prove determinism. Logs a
// per-level table and returns false when a threshold or the repeat fails.
bool runMipProbe(
    const gpu::Device& device,
    const std::string& shaderPath,
    std::string& error);

}
