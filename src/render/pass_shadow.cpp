#include "render/renderer.h"

#include "render/pass_common.h"
namespace mr {

void Renderer::renderShadowPass(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    lastShadowDrawCalls_ = 0;
    lastShadowInstances_ = 0;
    if (!shadowsEnabled_ || !shadowMap_ ||
        !shadowPipelines_[static_cast<std::size_t>(VertexVariant::Static)]) {
        return;
    }
    // M22: a terrain with cast_shadows still owns layers the scene batches leave
    // empty, so the pass may not return early on an empty caster list.
    const bool terrainCasts = terrain_ && terrain_->visible && terrain_->castShadows &&
        terrain_->vertexBuffer && terrain_->indexBuffer &&
        terrain_->indexCount > 0u && terrainShadowPipeline_;
    if (!shadowCascadeMode_ && shadowBatches_.empty() && !terrainCasts) {
        return;
    }

    auto recordLayer = [&](
        std::uint32_t layer,
        const glm::mat4& lightViewProjection,
        const std::vector<InstanceBatch>& batches) -> bool {
        const bool drawScene = !batches.empty();
        SDL_GPUDepthStencilTargetInfo depthTarget{};
        depthTarget.texture = shadowMap_.get();
        depthTarget.layer = static_cast<Uint8>(layer);
        depthTarget.clear_depth = 1.0f;
        depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
        depthTarget.store_op = SDL_GPU_STOREOP_STORE;
        depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

        SDL_GPURenderPass* renderPass =
            SDL_BeginGPURenderPass(command, nullptr, 0, &depthTarget);
        if (!renderPass) {
            return false;
        }

        if (drawScene) {
            SDL_GPUBufferBinding vertexBindings[2]{};
            vertexBindings[0].buffer = vertexBuffer_;
            vertexBindings[1].buffer = sceneInstances_.buffer.get();
            SDL_GPUBuffer* boundInstances = sceneInstances_.buffer.get();
            SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);

            SDL_GPUBufferBinding indexBinding{};
            indexBinding.buffer = indexBuffer_;
            indexBinding.offset = 0;
            SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

            shader::SceneFrameVS frameVS{};
            frameVS.viewProjection = lightViewProjection;
            SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

            SDL_GPUGraphicsPipeline* currentPipeline = nullptr;
            std::uint8_t boundVariant = kNoVariantBound;
            for (const InstanceBatch& batch : batches) {
                SDL_GPUBuffer* wanted = batch.group != 0u
                    ? frame.groupInstanceBuffer.get()
                    : sceneInstances_.buffer.get();
                if (!wanted) {
                    continue;
                }
                if (wanted != boundInstances) {
                    vertexBindings[1].buffer = wanted;
                    SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);
                    boundInstances = wanted;
                }
                const VertexVariant variant = variantFor(batch.key.skinned, batch.key.morphed);
                SDL_GPUGraphicsPipeline* pipeline =
                    shadowPipelines_[static_cast<std::size_t>(variant)];
                if (pipeline != currentPipeline) {
                    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);
                    currentPipeline = pipeline;
                }
                bindVariantStorage(renderPass, frame, variant, boundVariant);

                const shader::SceneMaterialPS materialPS =
                    makeMaterialUniform(scene_.materials[batch.key.material]);
                SDL_PushGPUFragmentUniformData(command, 0, &materialPS, sizeof(materialPS));

                const MaterialBinding& binding = materialBindings_[batch.key.material];
                SDL_GPUTextureSamplerBinding textureBinding{};
                textureBinding.texture = binding.slots[0].texture;
                textureBinding.sampler = binding.slots[0].sampler;
                SDL_BindGPUFragmentSamplers(renderPass, 0, &textureBinding, 1);

                SDL_DrawGPUIndexedPrimitives(
                    renderPass,
                    batch.key.indexCount,
                    batch.instanceCount,
                    batch.key.firstIndex,
                    0,
                    batch.firstInstance);
                ++lastShadowDrawCalls_;
                lastShadowInstances_ += batch.instanceCount;
            }
        }
        if (terrainCasts) {
            drawTerrainShadow(command, renderPass, lightViewProjection);
        }

        SDL_EndGPURenderPass(renderPass);
        return true;
    };

    if (!shadowCascadeMode_) {
        recordLayer(0, shadowViewProjection_, shadowBatches_);
        return;
    }

    bool anyLayer = terrainCasts;
    if (!anyLayer) {
        for (std::uint32_t cascade = 0; cascade < shadowCascadeCount_; ++cascade) {
            if (!shadowCascadeEmpty_[cascade] && !shadowCascadeBatches_[cascade].empty()) {
                anyLayer = true;
                break;
            }
        }
    }
    if (!anyLayer) {
        return;
    }
    for (std::uint32_t cascade = 0; cascade < shadowCascadeCount_; ++cascade) {
        // An empty cascade skips its render pass entirely; the fragment shader
        // sees its layer marked invalid and returns full visibility. A terrain
        // caster keeps every cascade layer alive even with no scene batches.
        const bool emptyScene = shadowCascadeEmpty_[cascade] ||
            shadowCascadeBatches_[cascade].empty();
        if (emptyScene && !terrainCasts) {
            continue;
        }
        if (!recordLayer(
                cascade,
                shadowCascades_[cascade].fit.viewProjection,
                shadowCascadeBatches_[cascade])) {
            return;
        }
    }
}

void Renderer::renderShadowMapDebug(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* target,
    SDL_GPUGraphicsPipeline* pipeline,
    float targetAspect,
    bool encodeSrgb)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    colorTarget.clear_color = SDL_FColor{ 0.02f, 0.035f, 0.07f, 1.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);

    SDL_GPUTextureSamplerBinding textureBinding{};
    textureBinding.texture = shadowMap_.get();
    textureBinding.sampler = shadowSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, &textureBinding, 1);

    shader::ShadowDebugPSUniforms uniforms{};
    uniforms.params = glm::vec4(
        encodeSrgb ? 1.0f : 0.0f,
        targetAspect,
        static_cast<float>(shadowCascadeCount_),
        0.0f);
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));

    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

}
