#include "render/renderer.h"

#include "render/pass_common.h"
#include "platform/window.h"

#include <SDL3/SDL_properties.h>

#include <algorithm>
#include <cstring>
#include <map>

namespace mr {

namespace {

const char* kMotionVertexFiles[4] = {
    "motion", "motion_morph", "motion_skin", "motion_skin_morph"
};
// motionDraws occupies t0 in every variant; the palette and morph blocks follow
// densely in the order motion_common.slang declares them.
constexpr std::uint32_t kMotionStorageBuffers[4] = { 1u, 4u, 3u, 6u };
constexpr SDL_GPUTextureFormat kMotionDepthFormat =
    SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

SDL_PropertiesID createMotionPipelineProperties(const char* debugName)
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

std::uint32_t fillMotionVertexInput(Renderer::VertexVariant variant,
    SDL_GPUVertexBufferDescription* buffers,
    SDL_GPUVertexAttribute* attributes,
    std::uint32_t& bufferCount)
{
    const bool skinned = Renderer::variantSkinned(variant);
    // SDL_GPUVertexAttribute is {location, buffer_slot, format, offset}.
    buffers[0].slot = 0;
    buffers[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    buffers[0].instance_step_rate = 0;
    buffers[0].pitch = static_cast<Uint32>(sizeof(asset::Vertex));

    attributes[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
        static_cast<Uint32>(offsetof(asset::Vertex, position)) };
    attributes[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
        static_cast<Uint32>(offsetof(asset::Vertex, normal)) };
    attributes[2] = { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
        static_cast<Uint32>(offsetof(asset::Vertex, uv)) };
    attributes[3] = { 3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
        static_cast<Uint32>(offsetof(asset::Vertex, tangent)) };
    attributes[4] = { 4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
        static_cast<Uint32>(offsetof(asset::Vertex, color)) };
    std::uint32_t count = 5u;
    bufferCount = 1u;

    if (skinned) {
        attributes[count++] = { 5, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT4,
            static_cast<Uint32>(offsetof(asset::Vertex, joints)) };
        attributes[count++] = { 6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
            static_cast<Uint32>(offsetof(asset::Vertex, weights)) };
        return count;
    }

    buffers[1].slot = 1;
    buffers[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
    buffers[1].instance_step_rate = 0;
    buffers[1].pitch = static_cast<Uint32>(sizeof(shader::SceneDrawVS));
    bufferCount = 2u;
    for (std::uint32_t column = 0; column < 4u; ++column) {
        attributes[count++] = { 5u + column, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
            column * 16u };
    }
    for (std::uint32_t column = 0; column < 4u; ++column) {
        attributes[count++] = { 9u + column, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
            64u + column * 16u };
    }
    return count;
}

} // namespace

bool Renderer::ensureMotionResources(std::string& error)
{
    if (!taaEnabled_) {
        return true;
    }
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }
    for (std::size_t index = 0; index < 4u; ++index) {
        if (!motionVertexShaders_[index] && !device_->createShader(
                joinPath(config_.shaderDir,
                    std::string(kMotionVertexFiles[index]) + ".vert." + extension),
                SDL_GPU_SHADERSTAGE_VERTEX,
                "VSMain",
                0,
                1,
                motionVertexShaders_[index],
                error,
                kMotionStorageBuffers[index])) {
            return false;
        }
    }
    if (!motionFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "motion.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            motionFragmentShader_,
            error)) {
        return false;
    }
    for (std::size_t variant = 0; variant < kVertexVariants; ++variant) {
        for (std::size_t side = 0; side < 2u; ++side) {
            SDL_GPUGraphicsPipeline*& pipeline =
                motionPipelines_[variant * 2u + side];
            if (pipeline) {
                continue;
            }
            const char* name = side ? "motion-double" : "motion-single";
            if (!createMotionPipeline(name, static_cast<VertexVariant>(variant),
                    side != 0u, pipeline, error)) {
                return false;
            }
        }
    }
    return true;
}

bool Renderer::createMotionPipeline(const char* debugName, VertexVariant variant,
    bool doubleSided, SDL_GPUGraphicsPipeline*& pipeline, std::string& error)
{
    SDL_GPUVertexBufferDescription buffers[2]{};
    SDL_GPUVertexAttribute attributes[14]{};
    SDL_GPUVertexInputState vertexInputState{};
    std::uint32_t bufferCount = 1u;
    vertexInputState.vertex_buffer_descriptions = buffers;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes =
        fillMotionVertexInput(variant, buffers, attributes, bufferCount);
    vertexInputState.num_vertex_buffers = bufferCount;

    SDL_GPUColorTargetDescription target{};
    target.format = kHdrFormat;
    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &target;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kMotionDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader =
        motionVertexShaders_[static_cast<std::size_t>(variant)].get();
    info.fragment_shader = motionFragmentShader_.get();
    info.vertex_input_state = vertexInputState;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode =
        doubleSided ? SDL_GPU_CULLMODE_NONE : SDL_GPU_CULLMODE_BACK;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.rasterizer_state.enable_depth_clip = true;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = true;
    info.target_info = targetInfo;

    SDL_PropertiesID properties = createMotionPipelineProperties(debugName);
    info.props = properties;

    gpu::GraphicsPipelineKey key{};
    key.vertexShader = info.vertex_shader;
    key.fragmentShader = info.fragment_shader;
    key.vertexLayout = static_cast<std::uint8_t>(variant);
    key.kind = gpu::PipelineKind::Motion;
    key.doubleSided = doubleSided;
    key.colorTargetCount = 1;
    key.colorFormats[0] = target.format;
    key.depthFormat = targetInfo.depth_stencil_format;
    key.depthCompare = info.depth_stencil_state.compare_op;
    key.depthWrite = true;
    key.depthTest = true;
    key.sampleCount = SDL_GPU_SAMPLECOUNT_1;

    std::string factoryError;
    gpu::GraphicsPipeline& cached = pipelineCache_.acquire(key, [&] {
        SDL_GPUGraphicsPipeline* handle =
            SDL_CreateGPUGraphicsPipeline(device_->handle(), &info);
        if (!handle) {
            factoryError = std::string("SDL_CreateGPUGraphicsPipeline failed for ")
                + debugName + ": " + SDL_GetError();
            return gpu::GraphicsPipeline{};
        }
        return gpu::GraphicsPipeline(device_->handle(), handle);
    });
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!cached) {
        error = factoryError;
        return false;
    }
    pipeline = cached.get();
    return true;
}

void Renderer::recordMotionPass(SDL_GPUCommandBuffer* command,
    FrameResources& frame, const glm::mat4& unjitteredViewProjection,
    const std::vector<InstanceBatch>& opaqueBatches)
{
    if (!taaEnabled_ || !frame.motionTarget || !frame.motionDrawBuffer ||
        !frame.motionDrawTransfer || !motionFragmentShader_ ||
        frame.motionDrawCapacity == 0u || opaqueBatches.empty()) {
        motionHistoryValid_ = false;
        return;
    }
    if (!ensureMotionResources(motionError_)) {
        motionHistoryValid_ = false;
        return;
    }

    // Reconstruct the primitive index for every opaque instance by matching
    // the same key order buildDrawList used, then pair its current transform
    // with the previous frame's recorded world transform. Slots are addressed
    // absolutely: static instances live in instanceScratch_, groups start at
    // their ring base, so motionDraws[SV_InstanceID] lines up with both vertex
    // streams.
    const std::uint32_t motionLimit = frame.motionDrawCapacity;
    std::uint32_t maxSlot = 0u;
    for (const InstanceBatch& batch : opaqueBatches) {
        if (batch.instanceCount == 0u) {
            continue;
        }
        if (batch.group != 0u) {
            const instances::Group* group = instanceGroups_.find(batch.group);
            if (!group || group->transforms.empty()) {
                continue;
            }
            maxSlot = std::max(maxSlot, batch.firstInstance +
                static_cast<std::uint32_t>(group->transforms.size()));
        } else {
            maxSlot = std::max(maxSlot, batch.firstInstance + batch.instanceCount);
        }
    }
    if (maxSlot == 0u || maxSlot > motionLimit) {
        motionHistoryValid_ = false;
        return;
    }
    std::vector<shader::MotionDrawVS> motionScratch(maxSlot);
    for (const InstanceBatch& batch : opaqueBatches) {
        std::vector<std::uint32_t> primitives;
        for (const DrawItem& item : opaqueDraws_) {
            const asset::Primitive& primitive = scene_.primitives[item.primitive];
            const VertexVariant variant = primitiveVariant(item.primitive);
            if (primitive.firstIndex == batch.key.firstIndex &&
                primitive.indexCount == batch.key.indexCount &&
                primitive.material == static_cast<int>(batch.key.material) &&
                primitive.doubleSided == batch.key.doubleSided &&
                variantSkinned(variant) == batch.key.skinned &&
                variantMorphed(variant) == batch.key.morphed) {
                primitives.push_back(item.primitive);
            }
        }
        if (batch.group != 0u) {
            // Instance groups carry their own transforms; primitives are never
            // skinned or morphed, so only the model block is rebuilt here.
            const instances::Group* group = instanceGroups_.find(batch.group);
            if (!group) {
                continue;
            }
            const std::uint32_t count = std::min<std::uint32_t>(
                batch.instanceCount,
                static_cast<std::uint32_t>(group->transforms.size()));
            for (std::uint32_t index = 0; index < count; ++index) {
                const std::uint32_t slot = batch.firstInstance + index;
                if (slot >= motionLimit) {
                    break;
                }
                const shader::SceneDrawVS current =
                    makeInstancePayload(group->transforms[index]);
                shader::MotionDrawVS draw{};
                draw.model = current.model;
                draw.previousModel = current.model;
                draw.skinOffset = 0u;
                draw.previousSkinOffset = 0u;
                draw.morphOffset = 0xffffffffu;
                draw.previousMorphOffset = 0xffffffffu;
                if (motionHistoryValid_ && index < primitives.size() &&
                    primitives[index] < prevPrimitiveWorlds_.size()) {
                    draw.previousModel = prevPrimitiveWorlds_[primitives[index]];
                }
                motionScratch[slot] = draw;
            }
            continue;
        }
        for (std::uint32_t index = 0; index < batch.instanceCount; ++index) {
            const std::uint32_t slot = batch.firstInstance + index;
            if (slot >= instanceScratch_.size() || slot >= motionLimit) {
                continue;
            }
            const shader::SceneDrawVS& current = instanceScratch_[slot];
            shader::MotionDrawVS draw{};
            draw.model = current.model;
            draw.previousModel = current.model;
            draw.skinOffset = 0u;
            draw.previousSkinOffset = 0u;
            draw.morphOffset = 0xffffffffu;
            draw.previousMorphOffset = 0xffffffffu;
            if (index < primitives.size()) {
                const std::uint32_t primitive = primitives[index];
                draw.previousModel = (motionHistoryValid_ &&
                    primitive < prevPrimitiveWorlds_.size())
                    ? prevPrimitiveWorlds_[primitive] : current.model;
                draw.skinOffset = current.skinOffset;
                draw.previousSkinOffset = current.skinOffset;
                draw.morphOffset = current.morphOffset;
                draw.previousMorphOffset = current.morphOffset;
            }
            motionScratch[slot] = draw;
        }
    }
    if (prevSkinPaletteScratch_.size() > skinPaletteMatrixCount_ ||
        prevMorphStateScratch_.size() > morphStateFloat4Count_) {
        motionHistoryValid_ = false;
        return;
    }
    const Uint32 byteSize =
        static_cast<Uint32>(motionScratch.size() * sizeof(shader::MotionDrawVS));
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(), frame.motionDrawTransfer.get(), false);
    if (!mapped) {
        motionHistoryValid_ = false;
        return;
    }
    std::memcpy(mapped, motionScratch.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.motionDrawTransfer.get());

    // Upload the previous-frame palette and morph state before the pass.
    bool uploadedPrev = true;
    if (frame.prevSkinPaletteBuffer && frame.skinPaletteTransfer &&
        !prevSkinPaletteScratch_.empty()) {
        const Uint32 prevBytes = static_cast<Uint32>(
            prevSkinPaletteScratch_.size() * sizeof(glm::mat4));
        void* prevMap = SDL_MapGPUTransferBuffer(
            device_->handle(), frame.skinPaletteTransfer.get(), false);
        if (!prevMap) {
            uploadedPrev = false;
        } else {
            std::memcpy(prevMap, prevSkinPaletteScratch_.data(), prevBytes);
            SDL_UnmapGPUTransferBuffer(
                device_->handle(), frame.skinPaletteTransfer.get());
            SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
            if (!copyPass) {
                uploadedPrev = false;
            } else {
                SDL_GPUTransferBufferLocation src{};
                src.transfer_buffer = frame.skinPaletteTransfer.get();
                SDL_GPUBufferRegion dst{};
                dst.buffer = frame.prevSkinPaletteBuffer.get();
                dst.size = prevBytes;
                SDL_UploadToGPUBuffer(copyPass, &src, &dst, false);
                SDL_EndGPUCopyPass(copyPass);
            }
        }
    }
    if (frame.prevMorphStateBuffer && frame.morphStateTransfer &&
        !prevMorphStateScratch_.empty()) {
        const Uint32 prevBytes = static_cast<Uint32>(
            prevMorphStateScratch_.size() * sizeof(glm::vec4));
        void* prevMap = SDL_MapGPUTransferBuffer(
            device_->handle(), frame.morphStateTransfer.get(), false);
        if (!prevMap) {
            uploadedPrev = false;
        } else {
            std::memcpy(prevMap, prevMorphStateScratch_.data(), prevBytes);
            SDL_UnmapGPUTransferBuffer(
                device_->handle(), frame.morphStateTransfer.get());
            SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
            if (!copyPass) {
                uploadedPrev = false;
            } else {
                SDL_GPUTransferBufferLocation src{};
                src.transfer_buffer = frame.morphStateTransfer.get();
                SDL_GPUBufferRegion dst{};
                dst.buffer = frame.prevMorphStateBuffer.get();
                dst.size = prevBytes;
                SDL_UploadToGPUBuffer(copyPass, &src, &dst, false);
                SDL_EndGPUCopyPass(copyPass);
            }
        }
    }
    if (!uploadedPrev) {
        motionHistoryValid_ = false;
        return;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        motionHistoryValid_ = false;
        return;
    }
    SDL_GPUTransferBufferLocation src{};
    src.transfer_buffer = frame.motionDrawTransfer.get();
    SDL_GPUBufferRegion dst{};
    dst.buffer = frame.motionDrawBuffer.get();
    dst.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &src, &dst, false);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = frame.motionTarget.get();
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.clear_color = { 0.0f, 0.0f, 0.0f, 0.0f };
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = frame.depth.get();
    depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    depthTarget.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_LOAD;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.cycle = false;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(
        command, &colorTarget, 1, &depthTarget);
    if (!pass) {
        motionHistoryValid_ = false;
        return;
    }

    shader::MotionFrameVS uniforms{};
    uniforms.viewProjection = unjitteredViewProjection;
    uniforms.previousViewProjection = prevUnjitteredViewProjection_;

    SDL_GPUBufferBinding vertexBuffers[2]{};
    vertexBuffers[0].buffer = vertexBuffer_;
    for (const InstanceBatch& batch : opaqueBatches) {
        const VertexVariant variant =
            variantFor(batch.key.skinned, batch.key.morphed);
        SDL_GPUGraphicsPipeline* pipeline =
            motionPipelines_[static_cast<std::size_t>(variant) * 2u +
                (batch.key.doubleSided ? 1u : 0u)];
        if (!pipeline) {
            continue;
        }
        SDL_GPUBuffer* instanceStream = batch.group != 0u
            ? frame.groupInstanceBuffer.get()
            : sceneInstances_.buffer.get();
        if (!variantSkinned(variant) && !instanceStream) {
            continue;
        }
        vertexBuffers[1].buffer = instanceStream;
        vertexBuffers[1].offset = 0;
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
        vertexBuffers[0].offset = 0;
        SDL_BindGPUVertexBuffers(
            pass, 0, vertexBuffers, variantSkinned(variant) ? 1u : 2u);

        SDL_GPUBufferBinding indexBinding{};
        indexBinding.buffer = indexBuffer_;
        indexBinding.offset = 0;
        SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

        SDL_GPUBuffer* storage[6]{};
        Uint32 storageCount = 0;
        storage[storageCount++] = frame.motionDrawBuffer.get();
        if (variantSkinned(variant)) {
            storage[storageCount++] = frame.skinPaletteBuffer.get();
            storage[storageCount++] = frame.prevSkinPaletteBuffer.get();
        }
        if (variantMorphed(variant)) {
            storage[storageCount++] = morphDeltasBuffer_;
            storage[storageCount++] = frame.morphStateBuffer.get();
            storage[storageCount++] = frame.prevMorphStateBuffer.get();
        }
        if (storageCount > 0u) {
            SDL_BindGPUVertexStorageBuffers(pass, 0, storage, storageCount);
        }

        const int materialIndex = static_cast<int>(batch.key.material);
        const asset::Material& material = materialIndex >= 0 &&
            static_cast<std::size_t>(materialIndex) < scene_.materials.size()
            ? scene_.materials[static_cast<std::size_t>(materialIndex)]
            : asset::Material{};
        shader::SceneMaterialPS materialPS = makeMaterialUniform(material);
        SDL_PushGPUFragmentUniformData(command, 0, &materialPS, sizeof(materialPS));

        SDL_GPUTextureSamplerBinding sampler{};
        sampler.texture = resolveTexture(
            material.baseColorTexture, false, defaultWhiteLinear_.get());
        sampler.sampler = resolveSampler(material.baseColorTexture);
        SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
        SDL_DrawGPUIndexedPrimitives(pass, batch.key.indexCount,
            batch.instanceCount, batch.key.firstIndex, 0, batch.firstInstance);
        ++lastDrawCalls_;
    }
    SDL_EndGPURenderPass(pass);
}

} // namespace mr
