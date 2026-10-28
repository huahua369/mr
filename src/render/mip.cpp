#include "render/mip.h"

#include "core/log.h"

#include <SDL3/SDL_error.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace mr {
namespace {

float srgbToLinear(float value)
{
    return value <= 0.04045f
        ? value / 12.92f
        : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

// The box filter decodes four byte samples per output pixel, so the transfer
// curve only ever sees 256 inputs. Table entries are computed with the
// expression above, which keeps the filtered mips bit-identical while taking
// the per-sample power out of the inner loop; the encode side has no such
// shortcut because its input is the average of four linear values.
const std::array<float, 256>& srgbByteToLinear()
{
    static const std::array<float, 256> table = [] {
        std::array<float, 256> values{};
        for (std::size_t byte = 0; byte < values.size(); ++byte) {
            values[byte] = srgbToLinear(static_cast<float>(byte) / 255.0f);
        }
        return values;
    }();
    return table;
}

float linearToSrgb(float value)
{
    return value <= 0.0031308f
        ? value * 12.92f
        : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

std::uint8_t toByte(float value)
{
    return static_cast<std::uint8_t>(
        std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

struct MipFilterParams
{
    std::uint32_t destinationWidth;
    std::uint32_t destinationHeight;
    std::uint32_t sourceWidth;
    std::uint32_t sourceHeight;
    std::uint32_t sourceLevel;
    std::uint32_t normalMap;
    std::uint32_t linearTarget;
    std::uint32_t pad0;
};
static_assert(sizeof(MipFilterParams) == 32, "compute uniform layout must match the shader");

bool isSrgbFormat(SDL_GPUTextureFormat format)
{
    return format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
}

}

std::uint32_t mipLevelCount(std::uint32_t width, std::uint32_t height)
{
    std::uint32_t levels = 1;
    while (width > 1 || height > 1) {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
        ++levels;
    }
    return levels;
}

std::size_t mipChainBytes(const std::vector<MipLevel>& mips)
{
    std::size_t bytes = 0;
    for (const MipLevel& mip : mips) {
        bytes += static_cast<std::size_t>(mip.width) * mip.height * 4;
    }
    return bytes;
}

std::size_t mipChainByteCount(std::uint32_t width, std::uint32_t height)
{
    const std::uint32_t levels = mipLevelCount(width, height);
    std::size_t bytes = 0;
    for (std::uint32_t level = 0; level < levels; ++level) {
        bytes += static_cast<std::size_t>(std::max(1u, width >> level)) *
            std::max(1u, height >> level) * 4u;
    }
    return bytes;
}

// One box-filtered 2x step over destination rows [firstRow, firstRow + rows).
// Every output pixel only reads its own four source texels, so cutting the
// loop by rows cannot change a byte of the result; it is what lets the
// amortised upload pay for one band of filtering per frame instead of a whole
// 2048px level.
bool downsampleMipBand(
    const std::uint8_t* source,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t firstRow,
    std::uint32_t rows,
    bool srgb,
    bool normalMap,
    MipLevel& destination)
{
    if (!source || width == 0 || height == 0) {
        return false;
    }
    if (destination.pixels.size() <
        static_cast<std::size_t>(destination.width) * destination.height * 4) {
        return false;
    }
    if (firstRow >= destination.height) {
        return true;
    }
    rows = std::min(rows, destination.height - firstRow);

    const std::array<float, 256>& srgbTable = srgbByteToLinear();

    for (std::uint32_t y = firstRow; y < firstRow + rows; ++y) {
        for (std::uint32_t x = 0; x < destination.width; ++x) {
            const std::uint32_t x0 = std::min(x * 2, width - 1);
            const std::uint32_t x1 = std::min(x * 2 + 1, width - 1);
            const std::uint32_t y0 = std::min(y * 2, height - 1);
            const std::uint32_t y1 = std::min(y * 2 + 1, height - 1);

            const std::uint32_t offsets[4] = {
                (y0 * width + x0) * 4,
                (y0 * width + x1) * 4,
                (y1 * width + x0) * 4,
                (y1 * width + x1) * 4,
            };

            float channels[4] = {};
            float linearColor[3] = {};
            float normal[3] = {};
            for (const std::uint32_t offset : offsets) {
                for (int channel = 0; channel < 4; ++channel) {
                    channels[channel] +=
                        static_cast<float>(source[offset + channel]) / 255.0f;
                }
                if (srgb) {
                    for (int channel = 0; channel < 3; ++channel) {
                        linearColor[channel] += srgbTable[source[offset + channel]];
                    }
                }
                if (normalMap) {
                    for (int channel = 0; channel < 3; ++channel) {
                        normal[channel] +=
                            static_cast<float>(source[offset + channel]) / 255.0f * 2.0f - 1.0f;
                    }
                }
            }
            for (float& channel : channels) {
                channel *= 0.25f;
            }
            for (float& channel : linearColor) {
                channel *= 0.25f;
            }

            std::uint8_t* output = destination.pixels.data() +
                (static_cast<std::size_t>(y) * destination.width + x) * 4;

            if (normalMap) {
                glm::vec3 vector(normal[0] * 0.25f, normal[1] * 0.25f, normal[2] * 0.25f);
                const float length = glm::length(vector);
                if (length > 1.0e-6f) {
                    vector /= length;
                } else {
                    vector = glm::vec3(0.0f, 0.0f, 1.0f);
                }
                output[0] = toByte(vector.x * 0.5f + 0.5f);
                output[1] = toByte(vector.y * 0.5f + 0.5f);
                output[2] = toByte(vector.z * 0.5f + 0.5f);
                output[3] = toByte(channels[3]);
            } else if (srgb) {
                for (int channel = 0; channel < 3; ++channel) {
                    output[channel] = toByte(linearToSrgb(linearColor[channel]));
                }
                output[3] = toByte(channels[3]);
            } else {
                for (int channel = 0; channel < 4; ++channel) {
                    output[channel] = toByte(channels[channel]);
                }
            }
        }
    }
    return true;
}

bool downsampleMip(
    const std::uint8_t* source,
    std::uint32_t width,
    std::uint32_t height,
    bool srgb,
    bool normalMap,
    MipLevel& destination)
{
    if (!source || width == 0 || height == 0) {
        return false;
    }
    destination.width = std::max(1u, width / 2);
    destination.height = std::max(1u, height / 2);
    destination.pixels.resize(
        static_cast<std::size_t>(destination.width) * destination.height * 4);
    return downsampleMipBand(
        source,
        width,
        height,
        0u,
        destination.height,
        srgb,
        normalMap,
        destination);
}

std::vector<MipLevel> buildMipChain(
    const asset::ImageData& image,
    bool srgb,
    bool normalMap)
{
    std::vector<MipLevel> mips;
    mips.push_back(MipLevel{ image.width, image.height, image.rgba });

    while (mips.back().width > 1 || mips.back().height > 1) {
        MipLevel destination;
        if (!downsampleMip(
                mips.back().pixels.data(),
                mips.back().width,
                mips.back().height,
                srgb,
                normalMap,
                destination)) {
            break;
        }
        mips.push_back(std::move(destination));
    }

    return mips;
}

bool MipGenerator::initialize(
    const gpu::Device& device,
    const std::string& shaderPath,
    std::string& error)
{
    device_ = &device;
    vkZeroExtentLevelsInvalid_ =
        SDL_strcmp(SDL_GetGPUDeviceDriver(device.handle()), "vulkan") == 0;

    if (!device.createComputePipeline(
            shaderPath,
            "CSMain",
            1u,
            1u,
            1u,
            0u,
            0u,
            8u,
            8u,
            1u,
            pipeline_,
            error)) {
        return false;
    }

    const std::size_t separator = shaderPath.find_last_of("/\\");
    const std::string directory = separator == std::string::npos
        ? std::string()
        : shaderPath.substr(0, separator + 1);
    const std::size_t extensionDot = shaderPath.find_last_of('.');
    const std::string extension = extensionDot == std::string::npos
        ? std::string()
        : shaderPath.substr(extensionDot + 1);
    gpu::Shader copyVertex;
    gpu::Shader copyFragment;
    if (!device.createShader(
            directory + "mip_copy.vert." + extension,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0u,
            0u,
            copyVertex,
            error) ||
        !device.createShader(
            directory + "mip_copy.frag." + extension,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "FSMain",
            1u,
            0u,
            copyFragment,
            error)) {
        pipeline_.reset();
        return false;
    }

    const auto createCopyPipeline = [&](SDL_GPUTextureFormat format,
                                        gpu::GraphicsPipeline& copyPipeline) {
        SDL_GPUColorTargetDescription colorTarget{};
        colorTarget.format = format;

        SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
        targetInfo.color_target_descriptions = &colorTarget;
        targetInfo.num_color_targets = 1;

        SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.vertex_shader = copyVertex.get();
        pipelineInfo.fragment_shader = copyFragment.get();
        pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        pipelineInfo.rasterizer_state.enable_depth_clip = true;
        pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pipelineInfo.target_info = targetInfo;

        SDL_GPUGraphicsPipeline* handle =
            SDL_CreateGPUGraphicsPipeline(device.handle(), &pipelineInfo);
        if (!handle) {
            error = std::string("SDL_CreateGPUGraphicsPipeline failed for mip copy: ") +
                SDL_GetError();
            return false;
        }
        copyPipeline = gpu::GraphicsPipeline(device.handle(), handle);
        return true;
    };

    if (!createCopyPipeline(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, copyPipelineSrgb_) ||
        !createCopyPipeline(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, copyPipelineLinear_)) {
        pipeline_.reset();
        copyPipelineSrgb_.reset();
        return false;
    }

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = SDL_GPU_FILTER_NEAREST;
    samplerInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.min_lod = 0.0f;
    samplerInfo.max_lod = 0.0f;
    SDL_GPUSampler* handle = SDL_CreateGPUSampler(device.handle(), &samplerInfo);
    if (!handle) {
        error = std::string("SDL_CreateGPUSampler failed for mip filtering: ") + SDL_GetError();
        pipeline_.reset();
        copyPipelineSrgb_.reset();
        copyPipelineLinear_.reset();
        return false;
    }
    sampler_ = gpu::Sampler(device.handle(), handle);
    return true;
}

bool MipGenerator::chainIsRenderable(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t mipCount) const
{
    if (!vkZeroExtentLevelsInvalid_ || mipCount <= 1u) {
        return true;
    }
    // The smallest level is the last one, so one shift covers the whole chain.
    return (std::min(width, height) >> (mipCount - 1u)) != 0u;
}

bool MipGenerator::generate(
    const gpu::Texture& texture,
    SDL_GPUTextureFormat format,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t mipCount,
    bool normalMap,
    gpu::PendingUpload& completion,
    std::string& error) const
{
    completion = gpu::PendingUpload{};
    if (mipCount <= 1) {
        return true;
    }
    if (!device_ || !pipeline_ || !sampler_) {
        error = "GPU mip generation is not initialized.";
        return false;
    }
    if (!texture.get()) {
        error = "GPU mip generation needs an existing texture.";
        return false;
    }
    if (format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB &&
        format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM) {
        error = "GPU mip generation only supports 8-bit RGBA asset textures.";
        return false;
    }
    if (!chainIsRenderable(width, height, mipCount)) {
        error = "a level of this chain has a zero-sized framebuffer on Vulkan";
        return false;
    }

    const bool srgb = isSrgbFormat(format);
    const Uint32 scratchWidth = std::max(1u, width / 2);
    const Uint32 scratchHeight = std::max(1u, height / 2);
    gpu::Texture scratch;
    if (!device_->createTextureWithMipLevels(
            srgb ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
                 : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            SDL_GPU_TEXTUREUSAGE_SAMPLER |
                SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE,
            scratchWidth,
            scratchHeight,
            1u,
            scratch,
            error)) {
        error = "Mip scratch texture: " + error;
        return false;
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed for mip generation: ") +
            SDL_GetError();
        return false;
    }

    for (Uint32 level = 1; level < mipCount; ++level) {
        const Uint32 destinationWidth = std::max(1u, width >> level);
        const Uint32 destinationHeight = std::max(1u, height >> level);
        const Uint32 sourceWidth = std::max(1u, width >> (level - 1));
        const Uint32 sourceHeight = std::max(1u, height >> (level - 1));

        // RWTexture2D is a read-write storage texture in SDL's binding model,
        // so it belongs to the pass itself; SDL_BindGPUComputeStorageTextures
        // only accepts read-only storage textures.
        const SDL_GPUStorageTextureReadWriteBinding storage{ scratch.get(), 0u, 0u, false };
        SDL_GPUComputePass* pass =
            SDL_BeginGPUComputePass(command, &storage, 1, nullptr, 0);
        if (!pass) {
            SDL_CancelGPUCommandBuffer(command);
            error = std::string("SDL_BeginGPUComputePass failed: ") + SDL_GetError();
            return false;
        }

        SDL_BindGPUComputePipeline(pass, pipeline_.get());
        const SDL_GPUTextureSamplerBinding sampled{ texture.get(), sampler_.get() };
        SDL_BindGPUComputeSamplers(pass, 0, &sampled, 1);

        const MipFilterParams params{
            destinationWidth,
            destinationHeight,
            sourceWidth,
            sourceHeight,
            level - 1u,
            normalMap ? 1u : 0u,
            srgb ? 0u : 1u,
            0u,
        };
        SDL_PushGPUComputeUniformData(command, 0, &params, sizeof(params));
        SDL_DispatchGPUCompute(
            pass,
            (destinationWidth + 7u) / 8u,
            (destinationHeight + 7u) / 8u,
            1u);
        SDL_EndGPUComputePass(pass);

        // SDL_BlitGPUTexture is unusable here: its render pass derives the
        // default scissor from an unclamped `size >> mip_level`, which is zero
        // on levels whose other axis is 1, so those levels silently stay empty.
        // Copy with an explicit viewport and scissor instead; the color target
        // performs the sRGB encode.
        SDL_GPUColorTargetInfo target{};
        target.texture = texture.get();
        target.mip_level = level;
        target.layer_or_depth_plane = 0;
        target.load_op = SDL_GPU_LOADOP_DONT_CARE;
        target.store_op = SDL_GPU_STOREOP_STORE;
        target.cycle = false;
        SDL_GPURenderPass* copyPass =
            SDL_BeginGPURenderPass(command, &target, 1, nullptr);
        if (!copyPass) {
            SDL_CancelGPUCommandBuffer(command);
            error = std::string("SDL_BeginGPURenderPass failed for mip copy: ") +
                SDL_GetError();
            return false;
        }
        SDL_BindGPUGraphicsPipeline(
            copyPass, srgb ? copyPipelineSrgb_.get() : copyPipelineLinear_.get());
        const SDL_GPUTextureSamplerBinding source{ scratch.get(), sampler_.get() };
        SDL_BindGPUFragmentSamplers(copyPass, 0, &source, 1);
        const SDL_GPUViewport viewport{
            0.0f,
            0.0f,
            static_cast<float>(destinationWidth),
            static_cast<float>(destinationHeight),
            0.0f,
            1.0f,
        };
        SDL_SetGPUViewport(copyPass, &viewport);
        const SDL_Rect scissor{
            0,
            0,
            static_cast<int>(destinationWidth),
            static_cast<int>(destinationHeight),
        };
        SDL_SetGPUScissor(copyPass, &scissor);
        SDL_DrawGPUPrimitives(copyPass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(copyPass);
    }

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        error = std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed for mips: ") +
            SDL_GetError();
        return false;
    }
    completion.fence = gpu::Fence(device_->handle(), fence);
    completion.retained = std::move(scratch);
    return true;
}

namespace {

enum class ProbePattern
{
    CheckerGradient,
    NormalField,
    GradientAlpha,
    VerticalStrip,
    HorizontalStrip,
    Solid
};

struct ProbeCase
{
    const char* name;
    std::uint32_t width;
    std::uint32_t height;
    ProbePattern pattern;
    bool srgb;
    bool normalMap;
    bool repeat;
};

const std::array<ProbeCase, 6> kProbeCases{ {
    { "checker-gradient-srgb", 2048, 2048, ProbePattern::CheckerGradient, true, false, false },
    { "normals-linear", 512, 512, ProbePattern::NormalField, false, true, false },
    { "gradient-alpha-srgb", 257, 129, ProbePattern::GradientAlpha, true, false, false },
    { "strip-1x1024-srgb", 1, 1024, ProbePattern::VerticalStrip, true, false, false },
    { "strip-1024x1-linear", 1024, 1, ProbePattern::HorizontalStrip, false, false, false },
    { "solid-16-linear", 16, 16, ProbePattern::Solid, false, false, true },
} };

void fillProbeImage(
    ProbePattern pattern,
    std::uint32_t width,
    std::uint32_t height,
    std::vector<std::uint8_t>& pixels)
{
    pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    const std::uint32_t xDenominator = width > 1 ? width - 1u : 1u;
    const std::uint32_t yDenominator = height > 1 ? height - 1u : 1u;

    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint8_t* out = pixels.data() +
                (static_cast<std::size_t>(y) * width + x) * 4u;
            switch (pattern) {
            case ProbePattern::CheckerGradient: {
                const std::uint32_t gradientX = x * 255u / xDenominator;
                const std::uint32_t gradientY = y * 255u / yDenominator;
                const bool dark = ((x / 16u) + (y / 16u)) & 1u;
                out[0] = static_cast<std::uint8_t>(dark ? gradientX : 255u - gradientX);
                out[1] = static_cast<std::uint8_t>(dark ? 255u - gradientY : gradientY);
                out[2] = static_cast<std::uint8_t>(dark ? 48u : 208u);
                out[3] = static_cast<std::uint8_t>(
                    (x + y) * 255u /
                    std::max(1u, xDenominator + yDenominator));
                break;
            }
            case ProbePattern::NormalField: {
                if (x < 2 && y < 2) {
                    // These four decoded normals cancel exactly, which forces
                    // the +Z fallback at level 1: +1, -1, -1, +1 along z.
                    const bool positive = (x + y) % 2u == 0;
                    out[0] = 128;
                    out[1] = 128;
                    out[2] = positive ? 255 : 0;
                    out[3] = 255;
                    break;
                }
                float nx = std::sin(static_cast<float>(x) * 0.07f) * 0.5f;
                float ny = std::cos(static_cast<float>(y) * 0.05f) * 0.5f;
                const float nz = 1.0f;
                const float length = std::sqrt(nx * nx + ny * ny + nz * nz);
                nx /= length;
                ny /= length;
                out[0] = toByte(nx * 0.5f + 0.5f);
                out[1] = toByte(ny * 0.5f + 0.5f);
                out[2] = toByte(nz / length * 0.5f + 0.5f);
                out[3] = 255;
                break;
            }
            case ProbePattern::GradientAlpha:
                out[0] = static_cast<std::uint8_t>(x * 255u / xDenominator);
                out[1] = static_cast<std::uint8_t>(y * 255u / yDenominator);
                out[2] = static_cast<std::uint8_t>((x * 7u + y * 13u) & 255u);
                out[3] = static_cast<std::uint8_t>((width - 1u - x) * 255u / xDenominator);
                break;
            case ProbePattern::VerticalStrip:
                out[0] = static_cast<std::uint8_t>(y & 255u);
                out[1] = static_cast<std::uint8_t>(255u - (y & 255u));
                out[2] = 128;
                out[3] = static_cast<std::uint8_t>(255u - ((y >> 2) & 255u));
                break;
            case ProbePattern::HorizontalStrip:
                out[0] = static_cast<std::uint8_t>(x & 255u);
                out[1] = static_cast<std::uint8_t>((x * 3u) & 255u);
                out[2] = static_cast<std::uint8_t>(255u - (x & 255u));
                out[3] = 255;
                break;
            case ProbePattern::Solid:
                out[0] = 123;
                out[1] = 77;
                out[2] = 201;
                out[3] = 255;
                break;
            }
        }
    }
}

}

bool runMipProbe(
    const gpu::Device& device,
    const std::string& shaderPath,
    std::string& error)
{
    MipGenerator generator;
    if (!generator.initialize(device, shaderPath, error)) {
        return false;
    }

    constexpr unsigned kMaxDiff = 2;
    constexpr double kMaxMean = 0.10;
    bool passed = true;

    for (std::size_t caseIndex = 0; caseIndex < kProbeCases.size(); ++caseIndex) {
        const ProbeCase& probe = kProbeCases[caseIndex];
        asset::ImageData image;
        image.width = probe.width;
        image.height = probe.height;
        fillProbeImage(probe.pattern, probe.width, probe.height, image.rgba);

        const auto cpuStart = std::chrono::steady_clock::now();
        const std::vector<MipLevel> reference =
            buildMipChain(image, probe.srgb, probe.normalMap);
        const double cpuMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - cpuStart).count();

        const std::uint32_t levels = mipLevelCount(probe.width, probe.height);
        if (reference.size() != levels) {
            error = std::string(probe.name) + ": the CPU reference has " +
                std::to_string(reference.size()) + " levels, expected " +
                std::to_string(levels) + ".";
            return false;
        }
        if (!generator.chainIsRenderable(probe.width, probe.height, levels)) {
            logInfo("Mip probe %zu/%zu: %s | %ux%u, %u level(s) | GPU case skipped:"
                " a level framebuffer would be zero-sized on Vulkan",
                caseIndex + 1,
                kProbeCases.size(),
                probe.name,
                probe.width,
                probe.height,
                levels);
            continue;
        }

        const SDL_GPUTextureFormat format = probe.srgb
            ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
            : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        const auto gpuStart = std::chrono::steady_clock::now();
        gpu::Texture texture;
        if (!device.createTextureWithMipLevels(
                format,
                SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                probe.width,
                probe.height,
                levels,
                texture,
                error)) {
            error = std::string(probe.name) + ": " + error;
            return false;
        }
        const gpu::Device::TextureMipData levelZero{
            image.rgba.data(), probe.width, probe.height,
        };
        gpu::PendingUpload levelZeroUpload;
        gpu::PendingUpload generation;
        if (!device.uploadTextureMipLevels(
                texture, &levelZero, 0u, 1u, levelZeroUpload, error)) {
            error = std::string(probe.name) + ": " + error;
            return false;
        }
        if (!generator.generate(
                texture,
                format,
                probe.width,
                probe.height,
                levels,
                probe.normalMap,
                generation,
                error)) {
            error = std::string(probe.name) + ": " + error;
            return false;
        }

        if (!device.releaseUpload(levelZeroUpload, error) ||
            !device.releaseUpload(generation, error)) {
            error = std::string(probe.name) + ": " + error;
            return false;
        }
        const double gpuMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - gpuStart).count();

        logInfo("Mip probe %zu/%zu: %s | %ux%u, %u level(s), %s%s",
            caseIndex + 1,
            kProbeCases.size(),
            probe.name,
            probe.width,
            probe.height,
            levels,
            probe.srgb ? "sRGB" : "linear",
            probe.normalMap ? ", normal map" : "");

        unsigned caseMax = 0;
        double caseSum = 0.0;
        std::size_t caseBytes = 0;
        std::size_t caseOver = 0;
        std::vector<std::vector<std::uint8_t>> firstPass;
        bool casePassed = true;

        for (std::uint32_t level = 0; level < levels; ++level) {
            const std::uint32_t levelWidth = std::max(1u, probe.width >> level);
            const std::uint32_t levelHeight = std::max(1u, probe.height >> level);
            std::vector<std::uint8_t> gpuPixels;
            if (!device.downloadTextureLevel(
                    texture, level, levelWidth, levelHeight, gpuPixels, error)) {
                error = std::string(probe.name) + " level " +
                    std::to_string(level) + ": " + error;
                return false;
            }
            const MipLevel& cpuPixels = reference[level];
            if (gpuPixels.size() != cpuPixels.pixels.size()) {
                error = std::string(probe.name) + " level " +
                    std::to_string(level) + " has an unexpected size.";
                return false;
            }

            unsigned levelMax = 0;
            double levelSum = 0.0;
            std::size_t levelOver = 0;
            for (std::size_t index = 0; index < gpuPixels.size(); ++index) {
                const unsigned diff = static_cast<unsigned>(std::abs(
                    static_cast<int>(gpuPixels[index]) -
                    static_cast<int>(cpuPixels.pixels[index])));
                levelMax = std::max(levelMax, diff);
                levelSum += static_cast<double>(diff);
                if (diff > kMaxDiff) {
                    ++levelOver;
                }
            }
            const double levelMean = gpuPixels.empty()
                ? 0.0
                : levelSum / static_cast<double>(gpuPixels.size());
            logInfo("  level %u (%ux%u): max %u, mean %.4f, %zu byte(s) over %u",
                level,
                levelWidth,
                levelHeight,
                levelMax,
                levelMean,
                levelOver,
                kMaxDiff);

            caseMax = std::max(caseMax, levelMax);
            caseSum += levelSum;
            caseBytes += gpuPixels.size();
            caseOver += levelOver;
            if (levelMax > kMaxDiff) {
                casePassed = false;
            }
            if (probe.repeat) {
                firstPass.push_back(std::move(gpuPixels));
            }
        }

        const double caseMean = caseBytes > 0
            ? caseSum / static_cast<double>(caseBytes)
            : 0.0;
        if (caseMean > kMaxMean) {
            casePassed = false;
        }
        logInfo("  %s: CPU %.2f ms, GPU %.2f ms | max %u, mean %.4f, %zu byte(s) over %u | %s",
            probe.name,
            cpuMs,
            gpuMs,
            caseMax,
            caseMean,
            caseOver,
            kMaxDiff,
            casePassed ? "pass" : "FAIL");

        if (probe.repeat) {
            gpu::PendingUpload repeat;
            if (!generator.generate(
                    texture,
                    format,
                    probe.width,
                    probe.height,
                    levels,
                    probe.normalMap,
                    repeat,
                    error) ||
                !device.releaseUpload(repeat, error)) {
                error = std::string(probe.name) + " repeat: " + error;
                return false;
            }
            std::size_t differingBytes = 0;
            for (std::uint32_t level = 0; level < levels; ++level) {
                const std::uint32_t levelWidth = std::max(1u, probe.width >> level);
                const std::uint32_t levelHeight = std::max(1u, probe.height >> level);
                std::vector<std::uint8_t> repeated;
                if (!device.downloadTextureLevel(
                        texture, level, levelWidth, levelHeight, repeated, error)) {
                    error = std::string(probe.name) + " repeat level " +
                        std::to_string(level) + ": " + error;
                    return false;
                }
                const std::vector<std::uint8_t>& first = firstPass[level];
                for (std::size_t index = 0; index < repeated.size(); ++index) {
                    if (repeated[index] != first[index]) {
                        ++differingBytes;
                    }
                }
            }
            logInfo("  repeat: %zu level(s), %zu differing byte(s) | %s",
                static_cast<std::size_t>(levels),
                differingBytes,
                differingBytes == 0 ? "pass" : "FAIL");
            if (differingBytes != 0) {
                casePassed = false;
            }
        }

        passed = passed && casePassed;
    }

    if (!passed) {
        error = "one or more mip probe cases exceeded the quality thresholds.";
    }
    logInfo("Mip probe: %s", passed ? "all cases passed" : "FAILED");
    return passed;
}

}
