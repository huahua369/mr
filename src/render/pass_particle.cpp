#include "render/renderer.h"

#include "asset/texture.h"
#include "core/log.h"
#include "platform/window.h"
#include "render/mip.h"
#include "render/particle_cull.h"
#include "render/pass_common.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace mr {

// Mirrors the free constants in renderer.cpp so the pass modules share the
// exact target formats and pipeline debug-name properties.
constexpr SDL_GPUTextureFormat kParticleHdrFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kParticleDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
SDL_PropertiesID particlePipelineProperties(const char* debugName)
{
    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(
            properties,
            SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_NAME_STRING,
            debugName);
    }
    return properties;
}

shader::FogWeatherBlock Renderer::makeFogWeatherBlock() const
{
    shader::FogWeatherBlock block{};
    block.modeDensity = glm::vec4(
        static_cast<float>(fog_.mode),
        fog_.density,
        fog_.heightFalloff,
        fog_.baseHeight);
    block.startOpacity = glm::vec4(fog_.startDistance, fog_.maxOpacity, fog_.sunScatter, 0.0f);
    block.color = glm::vec4(fog_.color, 0.0f);
    block.sunDirection = glm::vec4(keyLightDirection_, shadowsEnabled_ ? 1.0f : 0.0f);
    block.sunColor = glm::vec4(keyLightColor_ * keyLightIntensity_, 0.0f);
    block.windWetness = glm::vec4(
        weather_.windX, weather_.windZ, weather_.wetness, weather_.snowCover);
    block.rainSnow = glm::vec4(weather_.rain, weather_.snow, 0.0f, 0.0f);
    return block;
}

bool Renderer::createParticleEmitter(
    const particle::EmitterDesc& desc,
    std::uint32_t& outId,
    std::string& error)
{
    if (!sceneReady_ || pendingLoad()) {
        error = "mr_particle_emitter_create requires a ready scene with no load pending.";
        return false;
    }
    return particleSim_.create(desc, outId, error);
}

bool Renderer::setParticleEmitterParams(
    std::uint32_t id,
    const particle::EmitterDesc& desc,
    std::string& error)
{
    return particleSim_.setParams(id, desc, error);
}

bool Renderer::destroyParticleEmitter(std::uint32_t id, std::string& error)
{
    if (!particleSim_.destroy(id)) {
        error = "Unknown particle emitter id.";
        return false;
    }
    retireParticleEmitterTexture(id);
    return true;
}

bool Renderer::emitParticles(std::uint32_t id, std::uint32_t count, std::string& error)
{
    return particleSim_.emit(id, count, error);
}

void Renderer::advanceParticles(float dt, std::uint64_t seed, std::uint64_t tickIndex)
{
    const float step = std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.1f) : 0.0f;
    particleSim_.step(step, seed, tickIndex, weather_.windX, weather_.windZ);
    particleClock_ += static_cast<float>(step);
    if (particleClock_ > 3600.0f) {
        particleClock_ = std::fmod(particleClock_, 3600.0f);
    }
}

bool Renderer::particleLayerActive() const
{
    if (weather_.rain > 0.0f || weather_.snow > 0.0f) {
        return true;
    }
    for (const particle::Emitter& emitter : particleSim_.emitters()) {
        if (!emitter.particles.empty()) {
            return true;
        }
    }
    return false;
}

std::uint32_t Renderer::weatherRainCount() const
{
    if (weather_.rain <= 0.0f) {
        return 0u;
    }
    return std::clamp(
        static_cast<std::uint32_t>(std::lround(
            static_cast<double>(weather_.rain) * 2048.0)),
        1u,
        2048u);
}

std::uint32_t Renderer::weatherSnowCount() const
{
    if (weather_.snow <= 0.0f) {
        return 0u;
    }
    return std::clamp(
        static_cast<std::uint32_t>(std::lround(
            static_cast<double>(weather_.snow) * 1024.0)),
        1u,
        1024u);
}

bool Renderer::ensureParticleResources(std::string& error)
{
    if (particleAdditivePipeline_ && particleAlphaPipeline_ &&
        particleSampler_ && particleDepthSampler_) {
        return true;
    }
    if (!particleVertexShader_ || !particleFragmentShader_) {
        const std::string extension = device_->shaderExtension();
        if (extension.empty()) {
            error = "The GPU device does not expose a usable shader format.";
            return false;
        }
        if (!device_->createShader(
                joinPath(config_.shaderDir, "particle.vert." + extension),
                SDL_GPU_SHADERSTAGE_VERTEX,
                "VSMain",
                0,
                1,
                particleVertexShader_,
                error)
            || !device_->createShader(
                joinPath(config_.shaderDir, "particle.frag." + extension),
                SDL_GPU_SHADERSTAGE_FRAGMENT,
                "PSMain",
                2,
                1,
                particleFragmentShader_,
                error)) {
            return false;
        }
    }

    if (!particleSampler_) {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = SDL_GPU_FILTER_LINEAR;
        info.mag_filter = SDL_GPU_FILTER_LINEAR;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.max_anisotropy = 1.0f;
        info.min_lod = 0.0f;
        info.max_lod = 1000.0f;
        SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties) {
            SDL_SetStringProperty(
                properties,
                SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
                "particle-atlas-linear");
            info.props = properties;
        }
        SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = "SDL_CreateGPUSampler failed for particle-atlas-linear: " +
                std::string(SDL_GetError());
            return false;
        }
        particleSampler_ = gpu::Sampler(device_->handle(), handle);
    }

    if (!particleDepthSampler_) {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = SDL_GPU_FILTER_NEAREST;
        info.mag_filter = SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.max_anisotropy = 1.0f;
        info.min_lod = 0.0f;
        info.max_lod = 0.0f;
        SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties) {
            SDL_SetStringProperty(
                properties,
                SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
                "particle-depth-nearest");
            info.props = properties;
        }
        SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = "SDL_CreateGPUSampler failed for particle-depth-nearest: " +
                std::string(SDL_GetError());
            return false;
        }
        particleDepthSampler_ = gpu::Sampler(device_->handle(), handle);
    }

    if (!particleAdditivePipeline_ || !particleAlphaPipeline_) {
        static_assert(sizeof(shader::ParticleInstance) == 80, "ParticleInstance drifted from 80 B");
        SDL_GPUVertexBufferDescription bufferDescription{};
        bufferDescription.slot = 0;
        bufferDescription.pitch = sizeof(shader::ParticleInstance);
        bufferDescription.input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;

        SDL_GPUVertexAttribute attributes[shader::kParticleInstanceAttributes]{};
        for (std::uint32_t index = 0; index < shader::kParticleInstanceAttributes; ++index) {
            attributes[index].location = index;
            attributes[index].buffer_slot = 0;
            attributes[index].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
            attributes[index].offset = index * 16u;
        }

        SDL_GPUVertexInputState vertexInputState{};
        vertexInputState.vertex_buffer_descriptions = &bufferDescription;
        vertexInputState.num_vertex_buffers = 1;
        vertexInputState.vertex_attributes = attributes;
        vertexInputState.num_vertex_attributes = shader::kParticleInstanceAttributes;

        SDL_GPUColorTargetDescription colorTarget{};
        colorTarget.format = kParticleHdrFormat;
        colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        colorTarget.blend_state.enable_blend = true;

        SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
        targetInfo.color_target_descriptions = &colorTarget;
        targetInfo.num_color_targets = 1;

        SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.vertex_shader = particleVertexShader_.get();
        pipelineInfo.fragment_shader = particleFragmentShader_.get();
        pipelineInfo.vertex_input_state = vertexInputState;
        pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        pipelineInfo.rasterizer_state.enable_depth_clip = true;
        pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pipelineInfo.target_info = targetInfo;

        // Depth occlusion and soft fade happen in the fragment shader against
        // the sampled single-sample depth, so the pipeline keeps depth test off.
        auto createVariant = [&](const char* name, bool additive,
                                 gpu::GraphicsPipeline& out) -> bool {
            colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            colorTarget.blend_state.dst_color_blendfactor = additive
                ? SDL_GPU_BLENDFACTOR_ONE
                : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            SDL_PropertiesID properties = particlePipelineProperties(name);
            pipelineInfo.props = properties;
            SDL_GPUGraphicsPipeline* handle =
                SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
            if (properties) {
                SDL_DestroyProperties(properties);
            }
            if (!handle) {
                error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") + name + ": " +
                    SDL_GetError();
                return false;
            }
            out = gpu::GraphicsPipeline(device_->handle(), handle);
            return true;
        };
        if (!createVariant("particle-additive", true, particleAdditivePipeline_)
            || !createVariant("particle-alpha", false, particleAlphaPipeline_)) {
            return false;
        }
    }
    return true;
}

void Renderer::retireParticleEmitterTexture(std::uint32_t emitterId)
{
    auto found = particleTextures_.find(emitterId);
    if (found == particleTextures_.end()) {
        return;
    }
    if (found->second.texture) {
        retiredParticleTextures_.push_back(RetiredParticleTexture{
            std::move(found->second.texture),
            found->second.bytes,
            frameSubmits_ + kFramesInFlight,
        });
    }
    particleTextures_.erase(found);
}

void Renderer::retireAllParticleTextures()
{
    for (auto& entry : particleTextures_) {
        if (entry.second.texture) {
            retiredParticleTextures_.push_back(RetiredParticleTexture{
                std::move(entry.second.texture),
                entry.second.bytes,
                frameSubmits_ + kFramesInFlight,
            });
        }
    }
    particleTextures_.clear();
}

void Renderer::releaseRetiredParticleTextures()
{
    retiredParticleTextures_.erase(
        std::remove_if(
            retiredParticleTextures_.begin(),
            retiredParticleTextures_.end(),
            [this](const RetiredParticleTexture& retired) {
                return frameSubmits_ >= retired.releaseAfterSubmit;
            }),
        retiredParticleTextures_.end());
}

void Renderer::applyPendingParticleTextures()
{
    for (const particle::Emitter& emitter : particleSim_.emitters()) {
        ParticleEmitterTexture& slot = particleTextures_[emitter.id];
        if (slot.attempted && slot.path == emitter.desc.texturePath) {
            continue;
        }
        if (slot.texture) {
            retiredParticleTextures_.push_back(RetiredParticleTexture{
                std::move(slot.texture),
                slot.bytes,
                frameSubmits_ + kFramesInFlight,
            });
        }
        slot = ParticleEmitterTexture{};
        slot.attempted = true;
        slot.path = emitter.desc.texturePath;

        asset::ImageData image;
        std::string reason;
        if (!asset::loadImageFile(slot.path, image, reason)) {
            logWarn("Particle atlas '%s': %s.", slot.path.c_str(), reason.c_str());
            slot.failed = true;
            continue;
        }
        const std::vector<MipLevel> mips = buildMipChain(image, true, false);
        std::vector<gpu::Device::TextureMipData> uploads;
        uploads.reserve(mips.size());
        for (const MipLevel& mip : mips) {
            uploads.push_back(gpu::Device::TextureMipData{
                mip.pixels.data(),
                mip.width,
                mip.height,
                0,
            });
        }
        std::string error;
        if (!device_->createTextureWithRgba8Mips(
                SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
                SDL_GPU_TEXTUREUSAGE_SAMPLER,
                uploads.data(),
                static_cast<Uint32>(uploads.size()),
                slot.texture,
                error)) {
            logWarn("Particle atlas '%s': %s.", slot.path.c_str(), error.c_str());
            slot.failed = true;
            continue;
        }
        slot.bytes = mipChainBytes(mips);
    }

    // Drop cache entries whose emitter no longer exists.
    for (auto it = particleTextures_.begin(); it != particleTextures_.end();) {
        if (!particleSim_.hasEmitter(it->first)) {
            if (it->second.texture) {
                retiredParticleTextures_.push_back(RetiredParticleTexture{
                    std::move(it->second.texture),
                    it->second.bytes,
                    frameSubmits_ + kFramesInFlight,
                });
            }
            it = particleTextures_.erase(it);
        } else {
            ++it;
        }
    }
}

bool Renderer::ensureParticleInstanceBuffers(
    FrameResources& frame,
    std::uint32_t bytes,
    std::string& error)
{
    if (frame.particleInstanceBuffer && particleInstanceBytes_ >= bytes) {
        return true;
    }
    releaseParticleInstanceBuffers();
    for (FrameResources& slot : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size = bytes;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the particle batch: ") +
                SDL_GetError();
            return false;
        }
        slot.particleInstanceBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = bytes;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string("SDL_CreateGPUTransferBuffer failed for the particle batch: ") +
                SDL_GetError();
            return false;
        }
        slot.particleInstanceTransfer = gpu::TransferBuffer(device_->handle(), transfer);
    }
    particleInstanceBytes_ = bytes;
    return true;
}

void Renderer::releaseParticleInstanceBuffers()
{
    for (FrameResources& frame : frames_) {
        frame.particleInstanceBuffer.reset();
        frame.particleInstanceTransfer.reset();
    }
    particleInstanceBytes_ = 0;
}

bool Renderer::uploadParticleInstances(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const glm::mat4& view,
    const glm::mat4& viewProjection,
    const glm::vec3& cameraPosition)
{
    (void)view;
    particleInstanceScratch_.clear();
    particleBatches_.clear();

    auto pushWeather = [&](std::uint32_t weatherMode, std::uint32_t count) {
        if (count == 0u) {
            return;
        }
        const std::size_t first = particleInstanceScratch_.size();
        particleInstanceScratch_.resize(first + count);
        std::memset(particleInstanceScratch_.data() + first, 0,
            count * sizeof(shader::ParticleInstance));
        particleBatches_.push_back(ParticleBatch{
            static_cast<std::uint32_t>(first),
            count,
            0u,
            0u,
            weatherMode,
        });
    };
    pushWeather(1u, weatherRainCount());
    pushWeather(2u, weatherSnowCount());

    // M23 follow-up: emitters outside the camera frustum are skipped whole --
    // no sort, no instance append, no upload, no batch and no draw call.
    Frustum frustum;
    frustum.fromViewProjection(viewProjection);

    const bool alphaSort = true;
    std::vector<const particle::Emitter*> ordered;
    ordered.reserve(particleSim_.emitters().size());
    std::uint32_t activeEmitters = 0u;
    std::uint32_t culledEmitters = 0u;
    std::uint32_t culledParticles = 0u;
    for (const particle::Emitter& emitter : particleSim_.emitters()) {
        if (emitter.particles.empty()) {
            continue;
        }
        ++activeEmitters;
        if (!particle::emitterVisible(emitter, frustum)) {
            ++culledEmitters;
            culledParticles += static_cast<std::uint32_t>(emitter.particles.size());
            continue;
        }
        ordered.push_back(&emitter);
    }
    if (activeEmitters == 0u) {
        lastParticleCullActive_ = 0xffffffffu;
        lastParticleCullCulled_ = 0xffffffffu;
    } else if (activeEmitters != lastParticleCullActive_ ||
        culledEmitters != lastParticleCullCulled_) {
        if (culledEmitters > 0u) {
            logInfo("Particles: frustum culled %u of %u emitter(s), %u particle(s) skipped",
                culledEmitters, activeEmitters, culledParticles);
        } else if (lastParticleCullCulled_ != 0xffffffffu && lastParticleCullCulled_ > 0u) {
            logInfo("Particles: frustum culled 0 of %u emitter(s), 0 particle(s) skipped",
                activeEmitters);
        }
        lastParticleCullActive_ = activeEmitters;
        lastParticleCullCulled_ = culledEmitters;
    }
    const auto distanceSquared = [&cameraPosition](const glm::vec3& position) {
        const glm::vec3 delta = position - cameraPosition;
        return glm::dot(delta, delta);
    };
    if (alphaSort) {
        std::stable_sort(
            ordered.begin(),
            ordered.end(),
            [&distanceSquared](const particle::Emitter* left, const particle::Emitter* right) {
                return distanceSquared(left->desc.position) >
                    distanceSquared(right->desc.position);
            });
    }

    for (const particle::Emitter* emitter : ordered) {
        const std::uint32_t columns = std::max(1u, emitter->desc.atlasColumns);
        const std::uint32_t rows = std::max(1u, emitter->desc.atlasRows);
        const float invColumns = 1.0f / static_cast<float>(columns);
        const float invRows = 1.0f / static_cast<float>(rows);
        const std::uint32_t cells = columns * rows;

        std::vector<const particle::Particle*> sorted;
        if (alphaSort && (emitter->desc.flags & particle::kFlagAdditive) == 0u) {
            sorted.reserve(emitter->particles.size());
            for (const particle::Particle& item : emitter->particles) {
                sorted.push_back(&item);
            }
            std::stable_sort(
                sorted.begin(),
                sorted.end(),
                [&distanceSquared](const particle::Particle* left,
                    const particle::Particle* right) {
                    return distanceSquared(left->position) > distanceSquared(right->position);
                });
        }

        const std::size_t first = particleInstanceScratch_.size();
        auto append = [&](const particle::Particle& item) {
            const float t = glm::clamp(item.age / std::max(item.lifetime, 1.0e-5f), 0.0f, 1.0f);
            const std::uint32_t cell = item.cell % cells;
            shader::ParticleInstance instance{};
            instance.positionSize = glm::vec4(
                item.position,
                glm::mix(item.sizeStart, item.sizeEnd, t));
            instance.color = glm::mix(item.colorStart, item.colorEnd, t);
            instance.misc = glm::vec4(item.rotation, static_cast<float>(emitter->desc.flags), 0.0f, 0.0f);
            instance.uvRect = glm::vec4(
                static_cast<float>(cell % columns) * invColumns,
                static_cast<float>(cell / columns) * invRows,
                invColumns,
                invRows);
            instance.velocity = glm::vec4(item.velocity, 0.0f);
            particleInstanceScratch_.push_back(instance);
        };
        if (sorted.empty()) {
            for (const particle::Particle& item : emitter->particles) {
                append(item);
            }
        } else {
            for (const particle::Particle* item : sorted) {
                append(*item);
            }
        }
        particleBatches_.push_back(ParticleBatch{
            static_cast<std::uint32_t>(first),
            static_cast<std::uint32_t>(particleInstanceScratch_.size() - first),
            emitter->id,
            emitter->desc.flags,
            0u,
        });
    }

    if (particleInstanceScratch_.empty()) {
        return true;
    }
    const Uint32 byteSize = static_cast<Uint32>(
        particleInstanceScratch_.size() * sizeof(shader::ParticleInstance));
    std::string error;
    if (!ensureParticleInstanceBuffers(frame, byteSize, error)) {
        logError("%s", error.empty() ? "The particle batch buffers could not be created."
                                     : error.c_str());
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.particleInstanceTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the particle batch: %s", SDL_GetError());
        return false;
    }
    std::memcpy(mapped, particleInstanceScratch_.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.particleInstanceTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the particle batch: %s", SDL_GetError());
        return false;
    }
    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = frame.particleInstanceTransfer.get();
    source.offset = 0;
    SDL_GPUBufferRegion destination{};
    destination.buffer = frame.particleInstanceBuffer.get();
    destination.offset = 0;
    destination.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    return true;
}

void Renderer::renderParticleDepthPass(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const glm::mat4& viewProjection)
{
    if (!frame.particleDepth || !shadowPipelines_[static_cast<std::size_t>(VertexVariant::Static)]) {
        return;
    }
    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = frame.particleDepth.get();
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op = SDL_GPU_STOREOP_STORE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, nullptr, 0, &depthTarget);
    if (!renderPass) {
        return;
    }
    shader::SceneFrameVS frameVS{};
    frameVS.viewProjection = viewProjection;
    SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

    if (!opaqueBatches_.empty()) {
        SDL_GPUBufferBinding vertexBindings[2]{};
        vertexBindings[0].buffer = vertexBuffer_;
        vertexBindings[1].buffer = sceneInstances_.buffer.get();
        SDL_GPUBuffer* boundInstances = sceneInstances_.buffer.get();
        SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);
        SDL_GPUBufferBinding indexBinding{};
        indexBinding.buffer = indexBuffer_;
        indexBinding.offset = 0;
        SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

        SDL_GPUGraphicsPipeline* currentPipeline = nullptr;
        std::uint8_t boundVariant = kNoVariantBound;
        for (const InstanceBatch& batch : opaqueBatches_) {
            const VertexVariant variant = variantFor(batch.key.skinned, batch.key.morphed);
            SDL_GPUGraphicsPipeline* pipeline =
                shadowPipelines_[static_cast<std::size_t>(variant)];
            if (!pipeline) {
                continue;
            }
            SDL_GPUBuffer* wanted = batch.group != 0u
                ? frame.groupInstanceBuffer.get()
                : sceneInstances_.buffer.get();
            if (!wanted) {
                continue;
            }
            if (wanted != boundInstances) {
                SDL_GPUBufferBinding rebind[2]{};
                rebind[0].buffer = vertexBuffer_;
                rebind[1].buffer = wanted;
                SDL_BindGPUVertexBuffers(renderPass, 0, rebind, 2);
                boundInstances = wanted;
            }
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
        }
    }
    if (terrain_ && terrain_->visible && terrain_->castShadows &&
        terrain_->vertexBuffer && terrain_->indexBuffer && terrain_->indexCount > 0u) {
        drawTerrainShadow(command, renderPass, viewProjection);
    }
    SDL_EndGPURenderPass(renderPass);
}

void Renderer::renderParticlePass(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const glm::mat4& view,
    const glm::mat4& viewProjection,
    const glm::vec3& cameraPosition,
    float nearZ,
    float farZ,
    bool perspective)
{
    if (particleBatches_.empty() || !frame.particleColor ||
        !frame.particleInstanceBuffer || !particleAdditivePipeline_ ||
        !particleAlphaPipeline_) {
        return;
    }

    if (msaaEnabled()) {
        renderParticleDepthPass(command, frame, viewProjection);
    }

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = frame.particleColor.get();
    colorTarget.clear_color = SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!renderPass) {
        return;
    }

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = frame.particleInstanceBuffer.get();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);

    const glm::vec3 cameraRight = glm::normalize(glm::vec3(view[0][0], view[1][0], view[2][0]));
    const glm::vec3 cameraUp = glm::normalize(glm::vec3(view[0][1], view[1][1], view[2][1]));
    const shader::FogWeatherBlock fogWeather = makeFogWeatherBlock();
    SDL_GPUTexture* depthTexture =
        msaaEnabled() ? frame.particleDepth.get() : frame.depth.get();

    for (const ParticleBatch& batch : particleBatches_) {
        shader::ParticleFrameVS frameVS{};
        frameVS.viewProjection = viewProjection;
        frameVS.cameraPosition = glm::vec4(cameraPosition, 0.0f);
        frameVS.cameraRight = glm::vec4(cameraRight, 0.0f);
        frameVS.cameraUp = glm::vec4(cameraUp, 0.0f);
        frameVS.timing = glm::vec4(
            static_cast<float>(particleClock_),
            static_cast<float>(batch.weatherMode),
            0.0f,
            0.0f);
        frameVS.wind = glm::vec4(weather_.windX, weather_.windZ, 0.0f, 0.0f);

        shader::ParticleFramePS framePS{};
        framePS.fogWeather = fogWeather;
        framePS.params = glm::vec4(static_cast<float>(batch.weatherMode), nearZ, farZ, 0.5f);
        framePS.screen = glm::vec4(
            1.0f / static_cast<float>(std::max(1, targetWidth_)),
            1.0f / static_cast<float>(std::max(1, targetHeight_)),
            static_cast<float>(std::max(1, targetWidth_)),
            static_cast<float>(std::max(1, targetHeight_)));
        framePS.cameraPosition = glm::vec4(cameraPosition, perspective ? 1.0f : 0.0f);

        SDL_GPUGraphicsPipeline* pipeline =
            (batch.flags & particle::kFlagAdditive) != 0u
                ? particleAdditivePipeline_.get()
                : particleAlphaPipeline_.get();
        SDL_BindGPUGraphicsPipeline(renderPass, pipeline);
        SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));
        SDL_PushGPUFragmentUniformData(command, 0, &framePS, sizeof(framePS));

        SDL_GPUTexture* atlas = defaultWhiteSrgb_.get();
        if (batch.weatherMode == 0u && batch.emitterId != 0u) {
            auto found = particleTextures_.find(batch.emitterId);
            if (found != particleTextures_.end() && found->second.texture) {
                atlas = found->second.texture.get();
            }
        }
        SDL_GPUTextureSamplerBinding bindings[2]{};
        bindings[0].texture = atlas;
        bindings[0].sampler = particleSampler_.get();
        bindings[1].texture = depthTexture;
        bindings[1].sampler = particleDepthSampler_.get();
        SDL_BindGPUFragmentSamplers(renderPass, 0, bindings, 2);

        SDL_DrawGPUPrimitives(renderPass, 6, batch.instanceCount, 0, batch.firstInstance);
        ++lastDrawCalls_;
    }
    SDL_EndGPURenderPass(renderPass);
}

} // namespace mr
