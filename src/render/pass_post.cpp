#include "render/renderer.h"

#include <glm/glm.hpp>

namespace mr {

void Renderer::renderTonemap(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* sourceColor,
    SDL_GPUTexture* target,
    SDL_GPUGraphicsPipeline* pipeline,
    bool encodeSrgb,
    const FrameResources& frame)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    colorTarget.clear_color = SDL_FColor{ 0.0f, 0.0f, 0.0f, 1.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);

    const bool resolveOit = oitComposited(frame);
    SDL_GPUTextureSamplerBinding textureBindings[5]{};
    textureBindings[0].texture = sourceColor;
    textureBindings[0].sampler = samplerEntries_[defaultSamplerIndex_].sampler.get();
    textureBindings[1].texture =
        resolveOit ? frame.oitAccum.get() : oitPlaceholderAccum_.get();
    textureBindings[1].sampler = textureBindings[0].sampler;
    textureBindings[2].texture =
        resolveOit ? frame.oitWeights.get() : oitPlaceholderWeights_.get();
    textureBindings[2].sampler = textureBindings[0].sampler;
    const bool bloomComposite = bloomEnabled_ && frame.bloomMips[0];
    textureBindings[3].texture =
        bloomComposite ? frame.bloomMips[0].get() : bloomPlaceholder_.get();
    textureBindings[3].sampler = postSampler_.get();
    const bool particleComposite = frame.particleLayerValid && frame.particleColor;
    textureBindings[4].texture =
        particleComposite ? frame.particleColor.get() : bloomPlaceholder_.get();
    textureBindings[4].sampler = postSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, textureBindings, 5);

    shader::TonemapPSUniforms uniforms{};
    uniforms.exposure = exposure_;
    uniforms.outputSrgb = encodeSrgb ? 1u : 0u;
    uniforms.oitEnabled = resolveOit ? 1u : 0u;
    uniforms.bloomEnabled = bloomComposite ? 1u : 0u;
    uniforms.bloomIntensity = bloomIntensity_;
    uniforms.debugView = debugShadingCode(config_.debugView);
    uniforms.particleEnabled = particleComposite ? 1u : 0u;
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));

    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

void Renderer::runBloomPass(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* source,
    SDL_GPUTexture* target,
    SDL_GPUGraphicsPipeline* pipeline,
    const shader::BloomPSUniforms& uniforms,
    bool prefilter,
    const FrameResources& frame)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    // The upsample pass draws onto the parent level additively, so the stored
    // value is what matters; every pass writes the whole target.
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);

    if (prefilter) {
        // The prefilter shader declares all three sampler slots, so a disabled
        // OIT still needs live descriptors; the uniform's .w then tells the
        // shader to skip the resolve and keep the raw HDR colour.
        const bool resolveOit = oitComposited(frame);
        SDL_GPUTextureSamplerBinding bindings[4]{};
        bindings[0].texture = source;
        bindings[0].sampler = postSampler_.get();
        bindings[1].texture = resolveOit ? frame.oitAccum.get() : oitPlaceholderAccum_.get();
        bindings[1].sampler = postSampler_.get();
        bindings[2].texture =
            resolveOit ? frame.oitWeights.get() : oitPlaceholderWeights_.get();
        bindings[2].sampler = postSampler_.get();
        bindings[3].texture = frame.particleLayerValid && frame.particleColor
            ? frame.particleColor.get()
            : bloomPlaceholder_.get();
        bindings[3].sampler = postSampler_.get();
        SDL_BindGPUFragmentSamplers(renderPass, 0, bindings, 4);
    } else {
        SDL_GPUTextureSamplerBinding binding{};
        binding.texture = source;
        binding.sampler = postSampler_.get();
        SDL_BindGPUFragmentSamplers(renderPass, 0, &binding, 1);
    }

    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

void Renderer::renderBloom(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* sourceColor,
    const FrameResources& frame)
{
    const bool resolveOit = oitComposited(frame);

    shader::BloomPSUniforms uniforms{};
    uniforms.thresholdKnee = glm::vec4(
        bloomThreshold_,
        bloom::kneeFor(bloomThreshold_),
        exposure_,
        resolveOit ? 1.0f : 0.0f);

    // Level 0: half-resolution threshold of the composited 1x HDR target. The
    // box taps sit half a source texel off the level-0 centre, which lands on
    // the four source texel centres of the 2x2 block each level-0 texel covers.
    uniforms.texelSize = glm::vec4(
        1.0f / static_cast<float>(targetWidth_),
        1.0f / static_cast<float>(targetHeight_),
        frame.particleLayerValid && frame.particleColor ? 1.0f : 0.0f,
        0.0f);
    runBloomPass(
        command,
        sourceColor,
        frame.bloomMips[0].get(),
        bloomPrefilterPipeline_.get(),
        uniforms,
        true,
        frame);

    for (std::uint32_t level = 1; level < kBloomLevelCount; ++level) {
        const std::uint32_t sourceWidth = bloom::levelSize(
            static_cast<std::uint32_t>(targetWidth_), level - 1);
        const std::uint32_t sourceHeight = bloom::levelSize(
            static_cast<std::uint32_t>(targetHeight_), level - 1);
        uniforms.texelSize = glm::vec4(
            1.0f / static_cast<float>(sourceWidth),
            1.0f / static_cast<float>(sourceHeight),
            0.0f,
            0.0f);
        runBloomPass(
            command,
            frame.bloomMips[level - 1].get(),
            frame.bloomMips[level].get(),
            bloomDownsamplePipeline_.get(),
            uniforms,
            false,
            frame);
    }

    // Upsample from the smallest level back to level 0, each step tent-filtered
    // and added onto the level below (the pipeline carries ONE/ONE blending).
    for (std::uint32_t level = kBloomLevelCount - 1; level >= 1; --level) {
        const std::uint32_t sourceWidth = bloom::levelSize(
            static_cast<std::uint32_t>(targetWidth_), level);
        const std::uint32_t sourceHeight = bloom::levelSize(
            static_cast<std::uint32_t>(targetHeight_), level);
        uniforms.texelSize = glm::vec4(
            1.0f / static_cast<float>(sourceWidth),
            1.0f / static_cast<float>(sourceHeight),
            0.0f,
            0.0f);
        runBloomPass(
            command,
            frame.bloomMips[level].get(),
            frame.bloomMips[level - 1].get(),
            bloomUpsamplePipeline_.get(),
            uniforms,
            false,
            frame);
    }
}

void Renderer::renderFxaa(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* source,
    SDL_GPUTexture* target,
    SDL_GPUGraphicsPipeline* pipeline,
    bool targetSrgb)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);

    SDL_GPUTextureSamplerBinding binding{};
    binding.texture = source;
    binding.sampler = postSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, &binding, 1);

    shader::FxaaPSUniforms uniforms{};
    uniforms.rcpFrame = glm::vec2(
        1.0f / static_cast<float>(targetWidth_),
        1.0f / static_cast<float>(targetHeight_));
    uniforms.targetSrgb = targetSrgb ? 1.0f : 0.0f;
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));

    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

void Renderer::renderTaa(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    SDL_GPUTexture* sourceColor,
    SDL_GPUTexture* target,
    SDL_GPUTexture* motionTarget)
{
    const std::uint32_t historyIndex = 1u - frame.taaIndex;

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    // Every texel is written, so the old content is irrelevant.
    colorTarget.load_op = SDL_GPU_LOADOP_DONT_CARE;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, taaPipeline_.get());

    SDL_GPUTextureSamplerBinding bindings[4]{};
    bindings[0].texture = sourceColor;
    bindings[0].sampler = postSampler_.get();
    bindings[1].texture = frame.depth.get();
    bindings[1].sampler = taaDepthSampler_.get();
    bindings[2].texture = frame.taaColor[historyIndex].get();
    bindings[2].sampler = postSampler_.get();
    bindings[3].texture = motionTarget;
    bindings[3].sampler = postSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, bindings, 4);

    shader::TaaPSUniforms uniforms{};
    uniforms.inverseViewProjection = glm::inverse(frame.taaViewProjection);
    uniforms.previousViewProjection = prevUnjitteredViewProjection_;
    uniforms.params = glm::vec4(
        1.0f / static_cast<float>(targetWidth_),
        1.0f / static_cast<float>(targetHeight_),
        taaHistoryWeight_,
        frame.taaHistoryValid ? 1.0f : 0.0f);
    uniforms.knobs = glm::vec4(
        taaSharpening_,
        motionTarget && motionHistoryValid_ ? 1.0f : 0.0f,
        prevJitterUv_.x - jitterUv_.x,
        prevJitterUv_.y - jitterUv_.y);
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));

    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;

    // The frame just resolved becomes the history the next use of this slot
    // reads, and the slot's write target flips to the one it just left.
    frame.taaPrevViewProjection = prevUnjitteredViewProjection_;
    frame.taaHistoryValid = true;
    frame.taaIndex = historyIndex;
}

void Renderer::resetTaaHistory()
{
    for (FrameResources& frame : frames_) {
        frame.taaHistoryValid = false;
        frame.taaPrevViewProjection = glm::mat4(1.0f);
    }
    // Restarting the cycle makes a capture after a swap follow the same jitter
    // sequence as the first capture of the run.
    taaPhase_ = 0;
}

}
