// M27 water: CPU body management, lazy pipeline/copy allocation and the two
// pass recordings inserted between the opaque and transmission stages. Every
// entry point is inert while no visible body exists, so the historical frame
// path allocates nothing extra and records no additional pass.

#include "render/renderer.h"

#include "core/log.h"
#include "platform/window.h"
#include "render/pass_common.h"

#include <SDL3/SDL_properties.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace mr {
namespace {

constexpr SDL_GPUTextureFormat kWaterDepthFormat =
    SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
constexpr SDL_GPUTextureFormat kWaterDepthCopyFormat =
    SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

SDL_PropertiesID createWaterPipelineProperties(const char* debugName)
{
    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(properties, SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_NAME_STRING,
            debugName);
    }
    return properties;
}

gpu::Texture createWaterTexture(gpu::Device& device, SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage, Uint32 width, Uint32 height,
    const char* debugName, std::string& error)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(properties, SDL_PROP_GPU_TEXTURE_CREATE_NAME_STRING,
            debugName);
        info.props = properties;
    }
    SDL_GPUTexture* handle = SDL_CreateGPUTexture(device.handle(), &info);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUTexture failed for ") + debugName +
            ": " + SDL_GetError();
        return {};
    }
    return gpu::Texture(device.handle(), handle);
}

SDL_GPUGraphicsPipeline* createWaterGraphicsPipeline(
    SDL_GPUDevice* device,
    SDL_GPUShader* vertexShader,
    SDL_GPUShader* fragmentShader,
    const SDL_GPUColorTargetDescription* colorTarget,
    bool alphaBlend,
    bool withDepth,
    const char* debugName,
    std::string& error)
{
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vertexShader;
    info.fragment_shader = fragmentShader;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.rasterizer_state.enable_depth_clip = true;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    info.depth_stencil_state.enable_depth_test = withDepth;
    info.depth_stencil_state.enable_depth_write = withDepth;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    SDL_GPUColorTargetDescription target{};
    if (colorTarget) {
        target = *colorTarget;
        if (alphaBlend) {
            target.blend_state.enable_blend = true;
            target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        targetInfo.color_target_descriptions = &target;
        targetInfo.num_color_targets = 1;
    }
    targetInfo.depth_stencil_format = withDepth
        ? kWaterDepthFormat : SDL_GPU_TEXTUREFORMAT_INVALID;
    targetInfo.has_depth_stencil_target = withDepth;
    info.target_info = targetInfo;

    SDL_PropertiesID properties = createWaterPipelineProperties(debugName);
    info.props = properties;
    SDL_GPUGraphicsPipeline* handle = SDL_CreateGPUGraphicsPipeline(device, &info);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") + debugName +
            ": " + SDL_GetError();
        return nullptr;
    }
    return handle;
}

glm::vec2 clampFlowVec(float x, float z)
{
    const float length = std::sqrt(x * x + z * z);
    if (!std::isfinite(length) || length <= water::kMaxFlow) {
        return glm::vec2(x, z);
    }
    return glm::vec2(x, z) * (water::kMaxFlow / length);
}

} // namespace

bool Renderer::setWaterSingleSample(bool active, std::string& error)
{
    const int desired = active ? 1 : configuredMsaa_;
    if (desired == msaaSamples_) {
        return true;
    }
    if (active) {
        configuredMsaa_ = msaaSamples_;
    }
    msaaSamples_ = desired;
    sampleCount_ = desired == 8 ? SDL_GPU_SAMPLECOUNT_8 : desired == 4 ? SDL_GPU_SAMPLECOUNT_4 : desired == 2 ? SDL_GPU_SAMPLECOUNT_2 : SDL_GPU_SAMPLECOUNT_1;
    for (FrameResources& frame : frames_) {
        if (!waitForFence(frame.fence, error)) {
            return false;
        }
    }
    pipelineCache_.clear();
    scenePipelines_.fill(nullptr);
    shadowPipelines_.fill(nullptr);
    prepassPipelines_.fill(nullptr);
    if (!createPipelines(error)) {
        return false;
    }
    // Force a full target rebuild so depth carries SAMPLER usage and every
    // target matches the new sample count.
    targetWidth_ = 0;
    releaseWaterCopyTargets();
    logInfo("Water single-sample path: MSAA %d -> %d", configuredMsaa_, desired);
    return true;
}

bool Renderer::ensureWaterResources(std::string& error)
{
    if (waterPipeline_ && waterDepthCopyPipeline_ && waterGridVertexBuffer_) {
        return true;
    }
    if (!device_) {
        error = "Renderer is not initialized.";
        return false;
    }
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }
    const auto shaderPath = [&](const char* name) {
        return joinPath(config_.shaderDir, std::string(name) + "." + extension);
    };
    const auto createStage = [&](const char* name, SDL_GPUShaderStage stage,
                                 const char* entry, Uint32 samplers, Uint32 uniforms,
                                 Uint32 storage, gpu::Shader& shader) {
        if (!device_->createShader(shaderPath(name), stage, entry, samplers,
                uniforms, shader, error, storage)) {
            error = std::string("Water shader '") + name + "': " + error;
            return false;
        }
        return true;
    };

    if (!createStage("water.vert", SDL_GPU_SHADERSTAGE_VERTEX, "VSMain",
            0, 1, 0, waterVertexShader_) ||
        !createStage("water.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, "PSMain",
            shader::kWaterFragmentSamplers, 3, 0, waterFragmentShader_) ||
        !createStage("water_fp.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, "PSMain",
            shader::kWaterFragmentSamplers, 3,
            shader::kClusterStorageBufferCount, waterFpFragmentShader_) ||
        !createStage("water_depth_copy.vert", SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain", 0, 0, 0, waterDepthCopyVertexShader_) ||
        !createStage("water_depth_copy.frag", SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain", 1, 1, 0, waterDepthCopyFragmentShader_)) {
        return false;
    }

    SDL_GPUVertexBufferDescription vertexBuffer{};
    vertexBuffer.slot = 0;
    vertexBuffer.pitch = sizeof(terrain::Vertex);
    vertexBuffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute attributes[2]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[0].offset = static_cast<Uint32>(offsetof(terrain::Vertex, cellX));
    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[1].offset = static_cast<Uint32>(offsetof(terrain::Vertex, cellSize));
    SDL_GPUVertexInputState vertexInput{};
    vertexInput.vertex_buffer_descriptions = &vertexBuffer;
    vertexInput.num_vertex_buffers = 1;
    vertexInput.vertex_attributes = attributes;
    vertexInput.num_vertex_attributes = 2;

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;

    const auto createWaterPipeline = [&](SDL_GPUShader* fs,
                                         const char* debugName,
                                         gpu::GraphicsPipeline& out) {
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = waterVertexShader_.get();
        info.fragment_shader = fs;
        info.vertex_input_state = vertexInput;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        info.rasterizer_state.enable_depth_clip = true;
        info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        SDL_GPUColorTargetDescription target = colorTarget;
        target.blend_state.enable_blend = true;
        target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
        targetInfo.color_target_descriptions = &target;
        targetInfo.num_color_targets = 1;
        targetInfo.depth_stencil_format = kWaterDepthFormat;
        targetInfo.has_depth_stencil_target = true;
        info.target_info = targetInfo;
        SDL_PropertiesID properties = createWaterPipelineProperties(debugName);
        info.props = properties;
        SDL_GPUGraphicsPipeline* handle =
            SDL_CreateGPUGraphicsPipeline(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") +
                debugName + ": " + SDL_GetError();
            return false;
        }
        out = gpu::GraphicsPipeline(device_->handle(), handle);
        return true;
    };

    // The depth copy is a fullscreen pass into R32F with no depth attachment;
    // it samples the single-sample scene depth produced by the opaque pass.
    SDL_GPUColorTargetDescription depthCopyTarget{};
    depthCopyTarget.format = kWaterDepthCopyFormat;
    SDL_GPUGraphicsPipeline* depthCopyHandle = createWaterGraphicsPipeline(
        device_->handle(),
        waterDepthCopyVertexShader_.get(),
        waterDepthCopyFragmentShader_.get(),
        &depthCopyTarget,
        false,
        false,
        "water-depth-copy",
        error);
    if (!depthCopyHandle) {
        return false;
    }
    waterDepthCopyPipeline_ =
        gpu::GraphicsPipeline(device_->handle(), depthCopyHandle);

    if (!createWaterPipeline(waterFragmentShader_.get(), "water", waterPipeline_) ||
        (forwardPlusActive_ &&
            !createWaterPipeline(waterFpFragmentShader_.get(), "water-fp",
                waterFpPipeline_))) {
        return false;
    }

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* sampler = SDL_CreateGPUSampler(device_->handle(), &samplerInfo);
    if (!sampler) {
        error = std::string("SDL_CreateGPUSampler failed for water: ") + SDL_GetError();
        return false;
    }
    waterClampSampler_ = gpu::Sampler(device_->handle(), sampler);

    const float zeroHeight[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (!device_->createTextureWithPixels(kWaterDepthCopyFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER, 1, 1, zeroHeight,
            waterHeightFallback_, error)) {
        error = "Water height fallback: " + error;
        return false;
    }

    // Reuse the terrain ring clipmap geometry at unit spacing; the per-body
    // grid scale in WaterFrameVS stretches it over each body's rectangle.
    terrain::Desc gridDesc;
    gridDesc.spacing = 1.0f;
    terrain::Geometry grid;
    terrain::buildGeometry(gridDesc, grid);
    const Uint32 vertexBytes =
        static_cast<Uint32>(grid.vertices.size() * sizeof(terrain::Vertex));
    const Uint32 indexBytes =
        static_cast<Uint32>(grid.indices.size() * sizeof(std::uint32_t));
    if (!device_->createBufferWithData(SDL_GPU_BUFFERUSAGE_VERTEX,
            grid.vertices.data(), vertexBytes, waterGridVertexBuffer_, error) ||
        !device_->createBufferWithData(SDL_GPU_BUFFERUSAGE_INDEX,
            grid.indices.data(), indexBytes, waterGridIndexBuffer_, error)) {
        error = "Water grid upload: " + error;
        return false;
    }
    waterGridIndexCount_ = static_cast<std::uint32_t>(grid.indices.size());
    waterGridBytes_ = vertexBytes + indexBytes;
    waterPipelineBytes_ = 0;
    return true;
}

void Renderer::releaseWaterCopyTargets()
{
    std::vector<gpu::Texture> old;
    for (FrameResources& frame : frames_) {
        if (frame.waterColorCopy) {
            old.push_back(std::move(frame.waterColorCopy));
        }
        if (frame.waterDepthCopy) {
            old.push_back(std::move(frame.waterDepthCopy));
        }
    }
    if (!old.empty()) {
        retireTargets(std::move(old));
    }
    waterCopyActive_ = false;
    waterCopyBytes_ = 0;
}

void Renderer::releaseWaterResources()
{
    releaseWaterCopyTargets();
    waterPipeline_.reset();
    waterFpPipeline_.reset();
    waterDepthCopyPipeline_.reset();
    waterClampSampler_.reset();
    waterHeightFallback_.reset();
    waterVertexShader_.reset();
    waterFragmentShader_.reset();
    waterFpFragmentShader_.reset();
    waterDepthCopyVertexShader_.reset();
    waterDepthCopyFragmentShader_.reset();
    waterGridVertexBuffer_.reset();
    waterGridIndexBuffer_.reset();
    waterGridIndexCount_ = 0;
    waterGridBytes_ = 0;
    waterPipelineBytes_ = 0;
}

void Renderer::invalidateWaterForSceneAdopt()
{
    waterBodies_.clear();
    if (waterCopyActive_) {
        releaseWaterCopyTargets();
        targetWidth_ = 0;
    }
    if (configuredMsaa_ > 0) {
        std::string error;
        setWaterSingleSample(false, error);
    }
}

bool Renderer::visibleWaterBodies(std::vector<const WaterBody*>& out) const
{
    out.clear();
    for (const WaterBody& body : waterBodies_) {
        if (body.params.visible != 0u) {
            out.push_back(&body);
        }
    }
    std::sort(out.begin(), out.end(), [](const WaterBody* a, const WaterBody* b) {
        return a->id < b->id;
    });
    return !out.empty();
}

bool Renderer::createWater(const water::Desc& desc, std::uint32_t& outId,
    std::string& error)
{
    if (!sceneReady_ || pendingLoad()) {
        error = "Water creation requires a ready scene with no pending load.";
        return false;
    }
    if (waterBodies_.size() >= water::kMaxBodies) {
        error = "At most 8 water bodies may exist at once.";
        return false;
    }
    if (!validateDesc(desc, error)) {
        return false;
    }
    WaterBody body;
    body.id = nextWaterId_++;
    body.desc = clampDesc(desc);
    body.params = initialParams(body.desc);
    waterBodies_.push_back(std::move(body));
    outId = waterBodies_.back().id;
    // Keep the invariant: an active water copy path always runs with a
    // single-sample, sampleable depth target, even if the previous bodies were
    // all hidden and the configured MSAA had been restored.
    if (msaaSamples_ != 1 && !setWaterSingleSample(true, error)) {
        waterBodies_.pop_back();
        --nextWaterId_;
        return false;
    }
    if (!waterCopyActive_) {
        waterCopyActive_ = true;
        targetWidth_ = 0;
    }
    return true;
}

bool Renderer::destroyWater(std::uint32_t id)
{
    const auto it = std::find_if(waterBodies_.begin(), waterBodies_.end(),
        [id](const WaterBody& body) { return body.id == id; });
    if (it == waterBodies_.end()) {
        return false;
    }
    waterBodies_.erase(it);
    if (waterBodies_.empty()) {
        releaseWaterCopyTargets();
        targetWidth_ = 0;
        if (configuredMsaa_ > 0) {
            std::string error;
            setWaterSingleSample(false, error);
        }
    }
    return true;
}

bool Renderer::waterExists(std::uint32_t id) const
{
    return std::any_of(waterBodies_.begin(), waterBodies_.end(),
        [id](const WaterBody& body) { return body.id == id; });
}

bool Renderer::waterSetParams(std::uint32_t id, const water::Params& params)
{
    std::string error;
    if (!validateParams(params, error)) {
        return false;
    }
    auto it = std::find_if(waterBodies_.begin(), waterBodies_.end(),
        [id](const WaterBody& body) { return body.id == id; });
    if (it == waterBodies_.end()) {
        return false;
    }
    it->params = clampParams(params);
    return true;
}

bool Renderer::waterGetParams(std::uint32_t id, water::Params& out) const
{
    const auto it = std::find_if(waterBodies_.begin(), waterBodies_.end(),
        [id](const WaterBody& body) { return body.id == id; });
    if (it == waterBodies_.end()) {
        return false;
    }
    out = it->params;
    return true;
}

bool Renderer::waterSample(std::uint32_t id, float x, float z,
    water::Sample& out) const
{
    const auto it = std::find_if(waterBodies_.begin(), waterBodies_.end(),
        [id](const WaterBody& body) { return body.id == id; });
    if (it == waterBodies_.end() || !std::isfinite(x) || !std::isfinite(z)) {
        return false;
    }
    float bed = it->desc.bedHeight;
    if (terrain_) {
        bed = terrain_->data.sampleHeightClamped(x, z);
    }
    out = water::sampleAt(it->desc, it->params, x, z, bed,
        particleClock_, glm::vec2(weather_.windX, weather_.windZ));
    return true;
}

void Renderer::computeWaterFrameUniforms(const shader::SceneFramePS& scenePS,
    shader::WaterFramePS& outPS) const
{
    outPS = shader::WaterFramePS{};
    outPS.cameraPosition = scenePS.cameraPosition;
    outPS.lightDirectionIntensity = scenePS.lightDirectionIntensity;
    outPS.lightColor = scenePS.lightColor;
    outPS.skyAmbient = scenePS.skyAmbient;
    outPS.groundAmbient = scenePS.groundAmbient;
    outPS.lightViewProjection = scenePS.lightViewProjection;
    outPS.shadowParams = scenePS.shadowParams;
    outPS.shadowTexel = scenePS.shadowTexel;
    outPS.iblParams = scenePS.iblParams;
    outPS.debugParams = glm::vec4(
        static_cast<float>(debugShadingCode(config_.debugView)), 0.0f, 0.0f, 0.0f);
    for (std::size_t i = 0; i < 4; ++i) {
        outPS.cascadeLightViewProjection[i] = scenePS.cascadeLightViewProjection[i];
        outPS.cascadeShadowParams[i] = scenePS.cascadeShadowParams[i];
        outPS.cascadeTexel[i] = scenePS.cascadeTexel[i];
    }
    outPS.cascadeCameraView = scenePS.cascadeCameraView;
    outPS.cascadeParams = scenePS.cascadeParams;
    outPS.fogWeather = scenePS.fogWeather;
}

void Renderer::recordWaterCopies(SDL_GPUCommandBuffer* command,
    FrameResources& frame, float nearZ, float farZ, bool perspective)
{
    // The capture path can draw the very first water frame without a preceding
    // renderFrame(), so the lazy water pipelines must be ready before the copy
    // pass rather than only inside drawWaterPass().
    std::string error;
    if (!ensureWaterResources(error)) {
        logError("Water resources failed: %s", error.c_str());
        return;
    }
    if (!frame.waterColorCopy || !frame.waterDepthCopy || !waterDepthCopyPipeline_) {
        return;
    }
    SDL_GPUBlitInfo blit{};
    blit.source.texture = frame.hdrColor.get();
    blit.source.w = static_cast<Uint32>(targetWidth_);
    blit.source.h = static_cast<Uint32>(targetHeight_);
    blit.destination.texture = frame.waterColorCopy.get();
    blit.destination.w = static_cast<Uint32>(targetWidth_);
    blit.destination.h = static_cast<Uint32>(targetHeight_);
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    blit.flip_mode = SDL_FLIP_NONE;
    SDL_BlitGPUTexture(command, &blit);

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = frame.waterDepthCopy.get();
    colorTarget.load_op = SDL_GPU_LOADOP_DONT_CARE;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    if (!pass) {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, waterDepthCopyPipeline_.get());
    struct CopyParams { glm::vec4 params; };
    CopyParams params{ glm::vec4(nearZ, farZ, perspective ? 1.0f : 0.0f, 0.0f) };
    SDL_PushGPUFragmentUniformData(command, 0, &params, sizeof(params));
    SDL_GPUTextureSamplerBinding binding{};
    binding.texture = frame.depth.get();
    binding.sampler = waterClampSampler_.get();
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    ++lastDrawCalls_;
}

void Renderer::drawWaterPass(SDL_GPUCommandBuffer* command, FrameResources& frame,
    const glm::mat4& viewProjection, const shader::SceneFramePS& scenePS,
    SDL_GPUTexture* depthTexture)
{
    std::vector<const WaterBody*> bodies;
    if (!visibleWaterBodies(bodies) || !depthTexture ||
        !frame.waterColorCopy || !frame.waterDepthCopy) {
        return;
    }
    std::string error;
    if (!ensureWaterResources(error)) {
        logError("Water resources failed: %s", error.c_str());
        return;
    }

    shader::WaterFramePS waterFramePS;
    computeWaterFrameUniforms(scenePS, waterFramePS);
    const bool waterForwardPlus = forwardPlusActive_ && waterFpPipeline_;
    waterFramePS.screenParams = glm::vec4(
        1.0f / static_cast<float>(targetWidth_),
        1.0f / static_cast<float>(targetHeight_),
        camera_.nearPlane(),
        camera_.farPlane());

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = msaaEnabled() ? frame.msaaColor.get() : frame.hdrColor.get();
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    if (msaaEnabled()) {
        colorTarget.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
        colorTarget.resolve_texture = frame.hdrColor.get();
    } else {
        colorTarget.store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = depthTexture;
    depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    depthTarget.store_op = (oitEnabled_ || particleLayerActive())
        ? SDL_GPU_STOREOP_STORE
        : SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* pass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, &depthTarget);
    if (!pass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(
        pass, waterForwardPlus ? waterFpPipeline_.get() : waterPipeline_.get());
    SDL_PushGPUFragmentUniformData(command, 0, &waterFramePS, sizeof(waterFramePS));
    SDL_PushGPUFragmentUniformData(command, 1, &lightsPS_, sizeof(lightsPS_));

    if (waterForwardPlus) {
        SDL_GPUBuffer* clusterBindings[shader::kClusterStorageBufferCount] = {
            frame.clusterLightsBuffer.get(),
            frame.clusterCountsBuffer.get(),
            frame.clusterIndicesBuffer.get(),
            frame.clusterParamsBuffer.get(),
        };
        SDL_BindGPUFragmentStorageBuffers(pass,
            shader::kWaterClusterStorageFirstSlot,
            clusterBindings,
            shader::kClusterStorageBufferCount);
    }

    SDL_GPUTexture* heightTexture = terrain_ && terrain_->heightTexture
        ? terrain_->heightTexture.get()
        : waterHeightFallback_.get();
    SDL_GPUTextureSamplerBinding samplers[shader::kWaterFragmentSamplers]{};
    samplers[shader::kWaterSlotColorCopy] = { frame.waterColorCopy.get(), waterClampSampler_.get() };
    samplers[shader::kWaterSlotDepthCopy] = { frame.waterDepthCopy.get(), waterClampSampler_.get() };
    samplers[shader::kWaterSlotShadow] = { shadowMap_.get(), shadowSampler_.get() };
    samplers[shader::kWaterSlotHeight] = { heightTexture, waterClampSampler_.get() };
    samplers[shader::kWaterSlotIblFirst] = { activeEnv_.irradianceCube.get(), cubeSampler_.get() };
    samplers[shader::kWaterSlotIblFirst + 1] = { activeEnv_.prefilteredCube.get(), cubeSampler_.get() };
    samplers[shader::kWaterSlotIblFirst + 2] = { brdfLut_.get(), cubeSampler_.get() };
    SDL_BindGPUFragmentSamplers(pass, 0, samplers, shader::kWaterFragmentSamplers);

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = waterGridVertexBuffer_.get();
    SDL_BindGPUVertexBuffers(pass, 0, &vertexBinding, 1);
    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = waterGridIndexBuffer_.get();
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    const glm::vec2 wind(weather_.windX, weather_.windZ);
    for (const WaterBody* body : bodies) {
        const water::Desc& desc = body->desc;
        const water::Params& params = body->params;
        const glm::vec2 flow = clampFlowVec(params.flowX, params.flowZ);
        const glm::vec2 advectionVec = flow + 0.25f * wind;
        const float advectionLength = glm::length(advectionVec);
        glm::vec2 dir(1.0f, 0.0f);
        if (advectionLength > 1.0e-5f) {
            dir = advectionVec / advectionLength;
        }
        const float speed = params.waveSpeed > 0.0f
            ? params.waveSpeed + ((desc.flags & water::kFlagFlow) != 0u
                ? glm::dot(flow, dir) : 0.0f) +
                0.25f * glm::dot(wind, dir)
            : 0.0f;

        const glm::vec2 center = glm::vec2(camera_.position().x, camera_.position().z);
        const float reach = std::max({
            std::abs(desc.minX - center.x), std::abs(desc.maxX - center.x),
            std::abs(desc.minZ - center.y), std::abs(desc.maxZ - center.y) });
        const float gridScale = std::max(0.25f, (reach + 8.0f) / 200.0f);
        const float snappedX = std::round(center.x / gridScale) * gridScale;
        const float snappedZ = std::round(center.y / gridScale) * gridScale;

        shader::WaterFrameVS vs{};
        vs.viewProjection = viewProjection;
        vs.center = glm::vec4(snappedX, snappedZ, gridScale, 0.0f);
        vs.bounds = glm::vec4(desc.minX, desc.minZ, desc.maxX, desc.maxZ);
        vs.waveA = glm::vec4(params.level,
            (desc.flags & water::kFlagWaves) != 0u ? params.waveHeight : 0.0f,
            desc.waveLength, params.waveSpeed);
        vs.advection = glm::vec4(dir.x, dir.y, speed, particleClock_);
        SDL_PushGPUVertexUniformData(command, 0, &vs, sizeof(vs));

        shader::WaterBodyPS bodyPS{};
        bodyPS.waterBounds = vs.bounds;
        bodyPS.waterLevel = glm::vec4(params.level, desc.absorption,
            params.roughness, static_cast<float>(desc.flags));
        bodyPS.waveParams = glm::vec4(
            (desc.flags & water::kFlagWaves) != 0u ? params.waveHeight : 0.0f,
            desc.waveLength, params.waveSpeed, particleClock_);
        bodyPS.waveAdvection = glm::vec4(dir.x, dir.y, speed,
            terrain_ ? 1.0f : 0.0f);
        bodyPS.shallowColor = glm::vec4(desc.shallowColor, 0.0f);
        bodyPS.deepColor = glm::vec4(desc.deepColor, 0.0f);
        bodyPS.waterExtra = glm::vec4(desc.refraction, desc.foamWidth,
            params.foamIntensity, desc.bedHeight);
        if (terrain_) {
            bodyPS.heightGrid = glm::vec4(
                static_cast<float>(terrain_->data.desc.heightWidth),
                static_cast<float>(terrain_->data.desc.heightHeight),
                1.0f / terrain_->data.desc.spacing,
                terrain_->data.desc.spacing);
            bodyPS.heightWorld = glm::vec4(
                terrain_->data.desc.originX, terrain_->data.desc.originZ,
                1.0f / static_cast<float>(terrain_->data.desc.heightWidth),
                1.0f / static_cast<float>(terrain_->data.desc.heightHeight));
        } else {
            bodyPS.heightGrid = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
            bodyPS.heightWorld = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        }
        // The per-body tail is pushed in its own uniform slot (b2) so the
        // shared b0 frame block can be pushed once for the whole water pass.
        SDL_PushGPUFragmentUniformData(command, 2, &bodyPS, sizeof(bodyPS));
        SDL_DrawGPUIndexedPrimitives(pass, waterGridIndexCount_, 1, 0, 0, 0);
        ++lastDrawCalls_;
    }
    SDL_EndGPURenderPass(pass);
}

} // namespace mr
