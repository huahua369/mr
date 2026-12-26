#include "render/renderer.h"

#include "core/log.h"
#include "render/pass_common.h"

#include <chrono>
#include <string>

namespace mr {

bool Renderer::generateSkyCube(std::string& error)
{
    const auto start = std::chrono::steady_clock::now();

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    shader::SkyCubePSUniforms uniforms{};
    uniforms.lightDirectionIntensity = glm::vec4(keyLightDirection_, keyLightIntensity_);
    uniforms.lightColor = glm::vec4(keyLightColor_, 0.0f);
    uniforms.skyZenith = glm::vec4(kSkyZenith, 0.0f);
    uniforms.skyHorizon = glm::vec4(kSkyHorizon, 0.0f);
    uniforms.groundColor = glm::vec4(kGroundColor, 0.0f);
    environmentLightDirection_ = keyLightDirection_;
    environmentLightColor_ = keyLightColor_;
    environmentLightIntensity_ = keyLightIntensity_;

    std::uint32_t passCount = 0;
    bool failed = false;

    for (Uint32 level = 0; level < kSkyCubeMipLevels && !failed; ++level) {
        const Uint32 levelSize = kSkyCubeSize >> level;
        for (Uint32 face = 0; face < kCubeFaceCount; ++face) {
            uniforms.face = glm::vec4(static_cast<float>(face), 0.0f, 0.0f, 0.0f);
            failed = !runCubeFacePass(
                command,
                skyCube_.get(),
                face,
                level,
                levelSize,
                skyCubePipeline_.get(),
                &uniforms,
                sizeof(uniforms),
                nullptr,
                0,
                error);
            if (failed) {
                break;
            }
            ++passCount;
        }
    }

    if (failed) {
        SDL_CancelGPUCommandBuffer(command);
        return false;
    }

    if (!submitAndAwait(command, error)) {
        return false;
    }

    const double elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    std::size_t texels = 0;
    for (Uint32 level = 0; level < kSkyCubeMipLevels; ++level) {
        const std::size_t levelSize = kSkyCubeSize >> level;
        texels += levelSize * levelSize;
    }

    logInfo("Sky cubemap: %u per face (%u mips), %u passes | %.1f ms | %.2f MiB resident",
        kSkyCubeSize,
        kSkyCubeMipLevels,
        passCount,
        elapsedMs,
        static_cast<double>(texels * kCubeFaceCount * 8) / (1024.0 * 1024.0));
    return true;
}

bool Renderer::runCubeFacePass(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* target,
    Uint32 face,
    Uint32 level,
    Uint32 levelSize,
    SDL_GPUGraphicsPipeline* pipeline,
    const void* uniforms,
    std::size_t uniformSize,
    const SDL_GPUTextureSamplerBinding* samplerBindings,
    Uint32 samplerBindingCount,
    std::string& error)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    colorTarget.mip_level = level;
    colorTarget.layer_or_depth_plane = face;
    // The fullscreen triangle covers every texel of this mip, so the previous
    // content is never read; DONT_CARE also keeps D3D12 on its fast clear path.
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        error = std::string("SDL_BeginGPURenderPass failed for a cubemap face: ") + SDL_GetError();
        return false;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);
    if (samplerBindingCount > 0) {
        SDL_BindGPUFragmentSamplers(renderPass, 0, samplerBindings, samplerBindingCount);
    }
    SDL_PushGPUFragmentUniformData(
        command,
        0,
        uniforms,
        static_cast<Uint32>(uniformSize));

    const SDL_GPUViewport viewport{ 0.0f, 0.0f, static_cast<float>(levelSize), static_cast<float>(levelSize), 0.0f, 1.0f };
    const SDL_Rect scissor{ 0, 0, static_cast<int>(levelSize), static_cast<int>(levelSize) };
    SDL_SetGPUViewport(renderPass, &viewport);
    SDL_SetGPUScissor(renderPass, &scissor);
    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    return true;
}

bool Renderer::runBrdfLutPass(SDL_GPUCommandBuffer* command, Uint32 size, std::string& error)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = brdfLut_.get();
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        error = std::string("SDL_BeginGPURenderPass failed for the BRDF LUT: ") + SDL_GetError();
        return false;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, brdfLutPipeline_.get());

    const SDL_GPUViewport viewport{ 0.0f, 0.0f, static_cast<float>(size), static_cast<float>(size), 0.0f, 1.0f };
    const SDL_Rect scissor{ 0, 0, static_cast<int>(size), static_cast<int>(size) };
    SDL_SetGPUViewport(renderPass, &viewport);
    SDL_SetGPUScissor(renderPass, &scissor);
    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    return true;
}

bool Renderer::precomputeIbl(std::string& error)
{
    const auto start = std::chrono::steady_clock::now();

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    std::uint32_t passCount = 0;
    bool failed = false;

    // The filter reads the same cubemap that is drawn as the background.
    SDL_GPUTextureSamplerBinding skyBinding{};
    skyBinding.texture = skyCube_.get();
    skyBinding.sampler = cubeSampler_.get();

    shader::IblFilterPSUniforms filterUniforms{};
    if (!failed) {
        filterUniforms.sourceParams = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
        for (Uint32 face = 0; face < kCubeFaceCount; ++face) {
            filterUniforms.faceParams = glm::vec4(
                static_cast<float>(face),
                0.0f,
                static_cast<float>(kIrradianceSourceMip),
                0.0f);
            failed = !runCubeFacePass(
                command,
                irradianceCube_.get(),
                face,
                0,
                kIrradianceCubeSize,
                iblFilterPipeline_.get(),
                &filterUniforms,
                sizeof(filterUniforms),
                &skyBinding,
                1,
                error);
            if (failed) {
                break;
            }
            ++passCount;
        }
    }

    if (!failed) {
        filterUniforms.sourceParams = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        for (Uint32 level = 0; level < kPrefilterMipLevels; ++level) {
            const Uint32 levelSize = kPrefilterSize >> level;
            const float roughness = static_cast<float>(level) / static_cast<float>(kPrefilterMipLevels - 1);
            const float sourceMip =
                roughness * static_cast<float>(kSkyCubeMipLevels - 1);

            filterUniforms.faceParams = glm::vec4(
                0.0f,
                roughness,
                sourceMip,
                0.0f);

            for (Uint32 face = 0; face < kCubeFaceCount; ++face) {
                filterUniforms.faceParams.x = static_cast<float>(face);
                failed = !runCubeFacePass(
                    command,
                    prefilteredCube_.get(),
                    face,
                    level,
                    levelSize,
                    iblFilterPipeline_.get(),
                    &filterUniforms,
                    sizeof(filterUniforms),
                    &skyBinding,
                    1,
                    error);
                if (failed) {
                    break;
                }
                ++passCount;
            }

            if (failed) {
                break;
            }
        }
    }

    if (!failed) {
        failed = !runBrdfLutPass(command, kBrdfLutSize, error);
        ++passCount;
    }

    if (failed) {
        SDL_CancelGPUCommandBuffer(command);
        return false;
    }

    if (!submitAndAwait(command, error)) {
        return false;
    }

    const double elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    std::size_t prefilterTexels = 0;
    for (Uint32 level = 0; level < kPrefilterMipLevels; ++level) {
        const std::size_t levelSize = kPrefilterSize >> level;
        prefilterTexels += levelSize * levelSize;
    }

    const std::size_t residentBytes =
        static_cast<std::size_t>(kIrradianceCubeSize) * kIrradianceCubeSize * kCubeFaceCount * 8
        + prefilterTexels * kCubeFaceCount * 8
        + static_cast<std::size_t>(kBrdfLutSize) * kBrdfLutSize * 4;
    logInfo("Image-based lighting: irradiance %u, prefilter %u (%u mips) from sky mip chain %u, BRDF LUT %u | %u passes | %.1f ms | %.2f MiB resident",
        kIrradianceCubeSize,
        kPrefilterSize,
        kPrefilterMipLevels,
        kSkyCubeMipLevels,
        kBrdfLutSize,
        passCount,
        elapsedMs,
        static_cast<double>(residentBytes) / (1024.0 * 1024.0));
    return true;
}

}
