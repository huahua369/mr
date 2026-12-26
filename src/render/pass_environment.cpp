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

    shader::SkyCubePSUniforms uniforms = makeSkyCubeUniforms();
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
                activeEnv_.skyCube.get(),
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
    skyBinding.texture = activeEnv_.skyCube.get();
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
                activeEnv_.irradianceCube.get(),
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
                    activeEnv_.prefilteredCube.get(),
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

// ---------------------------------------------------------------------------
// M26: runtime sky and amortised double-buffered IBL rebake.
// ---------------------------------------------------------------------------

// Fixed internal slice budget: at most this many cubemap face passes are
// recorded per frame. A full rebake is 102 passes, so it spreads over 9 frames
// without holding the main thread on a fence.
constexpr std::uint32_t kSkyBakeSlicePasses = 12;
// The runtime sun multiplies this base irradiance; it matches the default
// imported key light so --sky does not double-scale with light tuning.
constexpr float kRuntimeSkySunIntensity = 4.4f;

gpu::Texture createBakeCubeTexture(gpu::Device& device, Uint32 size, Uint32 mips, const char* debugName, std::string& error)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_CUBE;
    info.format = kHdrFormat;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = size;
    info.height = size;
    info.layer_count_or_depth = kCubeFaceCount;
    info.num_levels = mips;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(properties, SDL_PROP_GPU_TEXTURE_CREATE_NAME_STRING, debugName);
        info.props = properties;
    }
    SDL_GPUTexture* handle = SDL_CreateGPUTexture(device.handle(), &info);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUTexture failed for ") + debugName + ": " + SDL_GetError();
        return {};
    }
    return gpu::Texture(device.handle(), handle);
}

shader::SkyCubePSUniforms Renderer::makeSkyCubeUniforms() const
{
    shader::SkyCubePSUniforms uniforms{};
    if (sky_.mode == SkyMode::Runtime) {
        uniforms.lightDirectionIntensity = glm::vec4(-sky_.sunDirection, kRuntimeSkySunIntensity);
        uniforms.lightColor = glm::vec4(sky_.sunColor, 0.0f);
        uniforms.skyZenith = glm::vec4(sky_.zenithColor, 0.0f);
        uniforms.skyHorizon = glm::vec4(sky_.horizonColor, 0.0f);
        uniforms.groundColor = glm::vec4(sky_.groundColor, 0.0f);
    } else {
        uniforms.lightDirectionIntensity = glm::vec4(keyLightDirection_, keyLightIntensity_);
        uniforms.lightColor = glm::vec4(keyLightColor_, 0.0f);
        uniforms.skyZenith = glm::vec4(kSkyZenith, 0.0f);
        uniforms.skyHorizon = glm::vec4(kSkyHorizon, 0.0f);
        uniforms.groundColor = glm::vec4(kGroundColor, 0.0f);
    }
    return uniforms;
}

void Renderer::applyRuntimeSun(bool forceShadowRefresh)
{
    if (sky_.mode != SkyMode::Runtime) {
        return;
    }
    const glm::vec3 direction = -sky_.sunDirection;
    const glm::vec3 color = sky_.sunColor;
    const bool changed = direction != keyLightDirection_ ||
        color != keyLightColor_ ||
        kRuntimeSkySunIntensity != keyLightIntensity_;
    if (!changed && !forceShadowRefresh) {
        return;
    }
    keyLightDirection_ = direction;
    keyLightColor_ = color;
    keyLightIntensity_ = kRuntimeSkySunIntensity;
    updateShadowMatrix(false);
}

void Renderer::abandonSkyBake()
{
    if (!skyBakeJob_) {
        return;
    }
    SkyBakeJob& job = *skyBakeJob_;
    if (!job.fences.empty() || static_cast<bool>(job.target.skyCube) ||
        static_cast<bool>(job.target.irradianceCube) ||
        static_cast<bool>(job.target.prefilteredCube)) {
        retiredSkyBakes_.push_back(RetiredSkyBake{
            std::move(job.fences), std::move(job.target) });
    }
    skyBakeJob_.reset();
}

void Renderer::drainRetiredSkyBakes()
{
    if (!device_) {
        retiredSkyBakes_.clear();
        return;
    }
    std::erase_if(retiredSkyBakes_, [this](RetiredSkyBake& group) {
        std::erase_if(group.fences, [this](gpu::Fence& fence) {
            return SDL_QueryGPUFence(device_->handle(), fence.get());
        });
        return group.fences.empty();
    });
}

void Renderer::restoreLegacySky()
{
    abandonSkyBake();
    if (static_cast<bool>(legacyEnv_.skyCube)) {
        std::vector<gpu::Texture> retired;
        if (static_cast<bool>(activeEnv_.skyCube)) {
            retired.push_back(std::move(activeEnv_.skyCube));
        }
        if (static_cast<bool>(activeEnv_.irradianceCube)) {
            retired.push_back(std::move(activeEnv_.irradianceCube));
        }
        if (static_cast<bool>(activeEnv_.prefilteredCube)) {
            retired.push_back(std::move(activeEnv_.prefilteredCube));
        }
        retireTargets(std::move(retired), {}, {});
        activeEnv_ = std::move(legacyEnv_);
        iblEnabled_ = legacyIblEnabled_;
        skyCubeEnabled_ = static_cast<bool>(activeEnv_.skyCube);
        iblPrefilterMaxMip_ = iblEnabled_
            ? static_cast<float>(activeEnv_.prefilterMips - 1)
            : 0.0f;
    }
    legacyEnvIsActive_ = false;
    // The stored glTF key light is the one resolveLights produces from the
    // imported light table and the current light scale.
    if (config_.gltfLights) {
        resolveLights(false);
    }
    lightsDirty_ = false;
    updateShadowMatrix(false);
    environmentLightDirection_ = keyLightDirection_;
    environmentLightColor_ = keyLightColor_;
    environmentLightIntensity_ = keyLightIntensity_;
    skyBakedGeneration_ = skyGeneration_;
}

bool Renderer::startSkyBake(SkyBakeMode mode, std::string& error)
{
    abandonSkyBake();
    if (!device_ || !skyCubeEnabled_ || !skyCubePipeline_ || !cubeSampler_) {
        error = "Runtime sky baking is unavailable (no sky pipeline).";
        return false;
    }
    const bool full = mode == SkyBakeMode::Full;
    const bool skyOnly = !iblEnabled_;
    if (!skyOnly && (!iblFilterPipeline_ || !brdfLut_)) {
        error = "Runtime IBL baking is unavailable (no IBL pipeline).";
        return false;
    }

    EnvironmentSet spec;
    spec.skyCubeSize = full ? kSkyCubeSize : kSkyCubeSize / 2;
    spec.skyCubeMips = full ? kSkyCubeMipLevels : kSkyCubeMipLevels - 2;
    spec.irradianceSize = full ? kIrradianceCubeSize : kIrradianceCubeSize / 2;
    spec.prefilterSize = full ? kPrefilterSize : kPrefilterSize / 2;
    spec.prefilterMips = full ? kPrefilterMipLevels : kPrefilterMipLevels - 4;

    EnvironmentSet target;
    target.skyCubeSize = spec.skyCubeSize;
    target.skyCubeMips = spec.skyCubeMips;
    target.irradianceSize = spec.irradianceSize;
    target.prefilterSize = spec.prefilterSize;
    target.prefilterMips = spec.prefilterMips;
    target.skyCube = createBakeCubeTexture(*device_, spec.skyCubeSize, spec.skyCubeMips, "sky-runtime-cube", error);
    if (!target.skyCube) {
        return false;
    }
    if (skyOnly) {
        // A sky-only bake still swaps the whole EnvironmentSet, so the target
        // carries 1x1 IBL placeholders to keep every sampler slot bound when
        // IBL is disabled.
        target.irradianceCube = createBakeCubeTexture(*device_, 1, 1, "ibl-runtime-irradiance-fallback", error);
        target.prefilteredCube = createBakeCubeTexture(*device_, 1, 1, "ibl-runtime-prefilter-fallback", error);
        target.irradianceSize = 1;
        target.prefilterSize = 1;
        target.prefilterMips = 1;
    } else {
        target.irradianceCube = createBakeCubeTexture(*device_, spec.irradianceSize, 1, "ibl-runtime-irradiance", error);
        target.prefilteredCube = createBakeCubeTexture(*device_, spec.prefilterSize, spec.prefilterMips, "ibl-runtime-prefilter", error);
        target.irradianceSize = spec.irradianceSize;
        target.prefilterSize = spec.prefilterSize;
        target.prefilterMips = spec.prefilterMips;
    }
    if (!target.irradianceCube || !target.prefilteredCube) {
        retiredSkyBakes_.push_back(RetiredSkyBake{ {}, std::move(target) });
        return false;
    }

    SkyBakeJob job;
    job.mode = mode;
    job.generation = skyGeneration_;
    job.target = std::move(target);
    job.skyOnly = skyOnly;
    job.skyUniforms = makeSkyCubeUniforms();
    job.filterUniforms.sourceParams = glm::vec4(0.0f);
    job.startedAt = std::chrono::steady_clock::now();

    for (Uint32 level = 0; level < spec.skyCubeMips; ++level) {
        for (Uint32 face = 0; face < kCubeFaceCount; ++face) {
            job.steps.push_back(SkyBakeStep{
                SkyBakeStep::Kind::SkyFace, face, level,
                spec.skyCubeSize >> level, 0.0f, 0.0f });
        }
    }
    if (!skyOnly) {
        const float irradianceSourceMip = full
            ? static_cast<float>(kIrradianceSourceMip)
            : static_cast<float>(kIrradianceSourceMip - 1);
        for (Uint32 face = 0; face < kCubeFaceCount; ++face) {
            job.steps.push_back(SkyBakeStep{
                SkyBakeStep::Kind::IrradianceFace, face, 0,
                spec.irradianceSize, 0.0f, irradianceSourceMip });
        }
        for (Uint32 level = 0; level < spec.prefilterMips; ++level) {
            const float roughness =
                static_cast<float>(level) / static_cast<float>(spec.prefilterMips - 1);
            const float sourceMip = roughness * static_cast<float>(spec.skyCubeMips - 1);
            for (Uint32 face = 0; face < kCubeFaceCount; ++face) {
                job.steps.push_back(SkyBakeStep{
                    SkyBakeStep::Kind::PrefilterFace, face, level,
                    spec.prefilterSize >> level, roughness, sourceMip });
            }
        }
    }

    skyBakeJob_ = std::move(job);
    // With IBL disabled there is no environment generation to wait for: the
    // visible sky cube still rebakes in slices, but status.pending stays 0.
    if (skyOnly) {
        skyBakedGeneration_ = skyGeneration_;
    }
    logInfo("Sky bake queued: generation %u, %s, %zu passes, slice budget %u passes/frame",
        skyGeneration_, full ? "FULL" : "QUICK",
        skyBakeJob_->steps.size(), kSkyBakeSlicePasses);
    return true;
}

bool Renderer::setSkyParams(const SkyParams& params, std::string& error)
{
    const bool enteringRuntime = params.mode == SkyMode::Runtime &&
        sky_.mode == SkyMode::Legacy;
    const bool leavingRuntime = params.mode == SkyMode::Legacy &&
        sky_.mode == SkyMode::Runtime;
    const bool changed = params != sky_;

    if (enteringRuntime) {
        // The legacy set stays bound while the first runtime bake runs.
        legacyEnvIsActive_ = true;
        legacyIblEnabled_ = iblEnabled_;
    }
    sky_ = params;
    if (leavingRuntime) {
        if (changed) {
            ++skyGeneration_;
        }
        restoreLegacySky();
        logInfo("Sky mode: legacy (generation %u)", skyGeneration_);
        return true;
    }
    if (sky_.mode == SkyMode::Legacy) {
        if (changed) {
            ++skyGeneration_;
            skyBakedGeneration_ = skyGeneration_;
        }
        return true;
    }

    applyRuntimeSun();
    if (changed) {
        ++skyGeneration_;
        return startSkyBake(SkyBakeMode::Quick, error);
    }
    return true;
}

bool Renderer::skyBake(SkyBakeMode mode, std::string& error)
{
    if (sky_.mode != SkyMode::Runtime) {
        error = "Explicit sky bake requires MR_SKY_MODE_RUNTIME.";
        return false;
    }
    ++skyGeneration_;
    applyRuntimeSun();
    return startSkyBake(mode, error);
}

Renderer::SkyStatus Renderer::skyStatus() const
{
    SkyStatus status;
    status.pending = (sky_.mode == SkyMode::Runtime &&
        skyBakedGeneration_ != skyGeneration_) ? 1u : 0u;
    status.generation = skyGeneration_;
    status.bakedGeneration = skyBakedGeneration_;
    status.lastBakeMs = skyLastBakeMs_;
    return status;
}

bool Renderer::stepSkyBake(std::string& error)
{
    drainRetiredSkyBakes();
    if (!skyBakeJob_ || !device_) {
        return true;
    }
    SkyBakeJob& job = *skyBakeJob_;
    if (job.nextStep < job.steps.size()) {
        const auto sliceStart = std::chrono::steady_clock::now();
        SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
        if (!command) {
            error = std::string("SDL_AcquireGPUCommandBuffer failed for sky bake: ") +
                SDL_GetError();
            abandonSkyBake();
            return false;
        }
        std::uint32_t recorded = 0;
        bool failed = false;
        while (job.nextStep < job.steps.size() && recorded < kSkyBakeSlicePasses) {
            const SkyBakeStep& step = job.steps[job.nextStep++];
            shader::SkyCubePSUniforms skyUniforms = job.skyUniforms;
            shader::IblFilterPSUniforms filterUniforms = job.filterUniforms;
            SDL_GPUTexture* target = nullptr;
            SDL_GPUGraphicsPipeline* pipeline = nullptr;
            const SDL_GPUTextureSamplerBinding* bindings = nullptr;
            Uint32 bindingCount = 0;
            SDL_GPUTextureSamplerBinding skyBinding{};
            if (step.kind == SkyBakeStep::Kind::SkyFace) {
                target = job.target.skyCube.get();
                pipeline = skyCubePipeline_.get();
                skyUniforms.face = glm::vec4(static_cast<float>(step.face), 0.0f, 0.0f, 0.0f);
            } else {
                skyBinding.texture = job.target.skyCube.get();
                skyBinding.sampler = cubeSampler_.get();
                bindings = &skyBinding;
                bindingCount = 1;
                pipeline = iblFilterPipeline_.get();
                filterUniforms.faceParams = glm::vec4(
                    static_cast<float>(step.face),
                    step.roughness,
                    step.sourceMip,
                    0.0f);
                filterUniforms.sourceParams = glm::vec4(
                    step.kind == SkyBakeStep::Kind::IrradianceFace ? 0.0f : 1.0f,
                    0.0f, 0.0f, 0.0f);
                target = step.kind == SkyBakeStep::Kind::IrradianceFace
                    ? job.target.irradianceCube.get()
                    : job.target.prefilteredCube.get();
            }
            failed = !runCubeFacePass(
                command, target, step.face, step.level, step.size,
                pipeline,
                step.kind == SkyBakeStep::Kind::SkyFace
                    ? static_cast<const void*>(&skyUniforms)
                    : static_cast<const void*>(&filterUniforms),
                step.kind == SkyBakeStep::Kind::SkyFace
                    ? sizeof(skyUniforms) : sizeof(filterUniforms),
                bindings, bindingCount, error);
            if (failed) {
                break;
            }
            ++recorded;
        }
        if (failed) {
            SDL_CancelGPUCommandBuffer(command);
            abandonSkyBake();
            return false;
        }
        SDL_GPUFence* rawFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (rawFence) {
            job.fences.emplace_back(device_->handle(), rawFence);
        }
        skyBakeLastSliceMs_ = static_cast<float>(
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - sliceStart).count());
    }

    std::erase_if(job.fences, [this](gpu::Fence& fence) {
        return SDL_QueryGPUFence(device_->handle(), fence.get());
    });
    if (job.nextStep != job.steps.size() || !job.fences.empty()) {
        return true;
    }

    // Every submitted slice has retired: swap the completed environment set at
    // a frame boundary, keeping the old set alive until in-flight frames pass.
    const double elapsedMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - job.startedAt).count();
    const std::uint32_t generation = job.generation;
    const bool quick = job.mode == SkyBakeMode::Quick;
    if (legacyEnvIsActive_) {
        legacyEnv_ = std::move(activeEnv_);
        legacyEnvIsActive_ = false;
    } else {
        std::vector<gpu::Texture> retired;
        if (static_cast<bool>(activeEnv_.skyCube)) {
            retired.push_back(std::move(activeEnv_.skyCube));
        }
        if (static_cast<bool>(activeEnv_.irradianceCube)) {
            retired.push_back(std::move(activeEnv_.irradianceCube));
        }
        if (static_cast<bool>(activeEnv_.prefilteredCube)) {
            retired.push_back(std::move(activeEnv_.prefilteredCube));
        }
        retireTargets(std::move(retired), {}, {});
    }
    activeEnv_ = std::move(job.target);
    skyCubeEnabled_ = static_cast<bool>(activeEnv_.skyCube);
    iblEnabled_ = !job.skyOnly && static_cast<bool>(activeEnv_.irradianceCube) &&
        static_cast<bool>(activeEnv_.prefilteredCube);
    iblPrefilterMaxMip_ = iblEnabled_
        ? static_cast<float>(activeEnv_.prefilterMips - 1)
        : 0.0f;
    skyBakedGeneration_ = generation;
    skyLastBakeMs_ = static_cast<float>(elapsedMs);
    skyBakeJob_.reset();
    logInfo("Sky bake committed: generation %u, %s, %.1f ms total, last slice %.2f ms, budget %u passes/frame",
        generation, quick ? "QUICK" : "FULL",
        elapsedMs, skyBakeLastSliceMs_, kSkyBakeSlicePasses);
    return true;
}

}
