#include "render/renderer.h"

#include "asset/texture.h"
#include "core/log.h"
#include "platform/window.h"
#include "render/shader_types.h"

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_surface.h>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cstddef>
#include <cstring>
#include <string>

namespace mr {
namespace {

constexpr SDL_GPUTextureFormat kHdrFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
constexpr SDL_GPUTextureFormat kScreenshotFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

struct Vertex
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
};

static_assert(sizeof(Vertex) == 32);

bool isSrgbFormat(SDL_GPUTextureFormat format)
{
    switch (format) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
        return true;
    default:
        return false;
    }
}

gpu::Texture createTexture(
    gpu::Device& device,
    SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage,
    Uint32 width,
    Uint32 height,
    Uint32 numLevels,
    SDL_GPUSampleCount sampleCount,
    const char* debugName,
    std::string& error)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = 1;
    info.num_levels = numLevels;
    info.sample_count = sampleCount;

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

SDL_PropertiesID createPipelineProperties(const char* debugName)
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

}

Renderer::~Renderer()
{
    shutdown();
}

bool Renderer::initialize(
    gpu::Device& device,
    SDL_Window* window,
    const RendererConfig& config,
    std::string& error)
{
    shutdown();

    device_ = &device;
    window_ = window;
    config_ = config;

    if (!loadShaders(error) || !createPipelines(error) || !createGeometry(error) || !createMaterial(error)) {
        shutdown();
        return false;
    }

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    if (!ensureTargets(width, height, error)) {
        shutdown();
        return false;
    }

    logInfo("Renderer initialized: %d draw calls per frame, shader format %s",
        2,
        device_->shaderFormatName());
    return true;
}

void Renderer::shutdown()
{
    if (device_) {
        SDL_WaitForGPUIdle(device_->handle());
    }

    screenshotTarget_.reset();
    depthTarget_.reset();
    hdrColorTarget_.reset();
    linearClampSampler_.reset();
    checkerTexture_.reset();
    indexBuffer_.reset();
    vertexBuffer_.reset();
    tonemapScreenshotPipeline_.reset();
    tonemapSwapchainPipeline_.reset();
    scenePipeline_.reset();
    tonemapFragmentShader_.reset();
    tonemapVertexShader_.reset();
    sceneFragmentShader_.reset();
    sceneVertexShader_.reset();

    targetWidth_ = 0;
    targetHeight_ = 0;
    screenshotWidth_ = 0;
    screenshotHeight_ = 0;
    lastDrawCalls_ = 0;
    lastFrameSkipped_ = false;
    window_ = nullptr;
    device_ = nullptr;
}

bool Renderer::loadShaders(std::string& error)
{
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }

    const std::string sceneVertexPath = joinPath(config_.shaderDir, "scene.vert." + extension);
    const std::string sceneFragmentPath = joinPath(config_.shaderDir, "scene.frag." + extension);
    const std::string tonemapVertexPath = joinPath(config_.shaderDir, "tonemap.vert." + extension);
    const std::string tonemapFragmentPath = joinPath(config_.shaderDir, "tonemap.frag." + extension);

    return device_->createShader(
               sceneVertexPath,
               SDL_GPU_SHADERSTAGE_VERTEX,
               "VSMain",
               0,
               1,
               sceneVertexShader_,
               error)
        && device_->createShader(
            sceneFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            sceneFragmentShader_,
            error)
        && device_->createShader(
            tonemapVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            tonemapVertexShader_,
            error)
        && device_->createShader(
            tonemapFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            tonemapFragmentShader_,
            error);
}

bool Renderer::createPipelines(std::string& error)
{
    SDL_GPUVertexBufferDescription vertexBufferDescription{};
    vertexBufferDescription.slot = 0;
    vertexBufferDescription.pitch = sizeof(Vertex);
    vertexBufferDescription.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attributes[3]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset = static_cast<Uint32>(offsetof(Vertex, position));

    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[1].offset = static_cast<Uint32>(offsetof(Vertex, normal));

    attributes[2].location = 2;
    attributes[2].buffer_slot = 0;
    attributes[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[2].offset = static_cast<Uint32>(offsetof(Vertex, uv));

    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = &vertexBufferDescription;
    vertexInputState.num_vertex_buffers = 1;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes = 3;

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = sceneVertexShader_.get();
    pipelineInfo.fragment_shader = sceneFragmentShader_.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
    // glTF uses CCW front faces; the NDC-to-viewport transform preserves that
    // orientation, so front faces stay counter-clockwise on the render target.
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = true;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties("scene");
    pipelineInfo.props = properties;
    SDL_GPUGraphicsPipeline* scenePipeline = SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!scenePipeline) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for the scene pipeline: ") + SDL_GetError();
        return false;
    }
    scenePipeline_ = gpu::GraphicsPipeline(device_->handle(), scenePipeline);

    if (!createTonemapPipeline(
            device_->swapchainFormat(),
            "tonemap-swapchain",
            tonemapSwapchainPipeline_,
            error)) {
        return false;
    }

    if (!createTonemapPipeline(kScreenshotFormat, "tonemap-screenshot", tonemapScreenshotPipeline_, error)) {
        return false;
    }

    logInfo("Pipelines created: scene (HDR %s, depth %s), tonemap (swapchain + screenshot)",
        "R16G16B16A16_FLOAT",
        "D32_FLOAT");
    return true;
}

bool Renderer::createTonemapPipeline(
    SDL_GPUTextureFormat format,
    const char* debugName,
    gpu::GraphicsPipeline& pipeline,
    std::string& error)
{
    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = format;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    targetInfo.has_depth_stencil_target = false;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = tonemapVertexShader_.get();
    pipelineInfo.fragment_shader = tonemapFragmentShader_.get();
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties(debugName);
    pipelineInfo.props = properties;
    SDL_GPUGraphicsPipeline* handle = SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }

    if (!handle) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") + debugName + ": " + SDL_GetError();
        return false;
    }

    pipeline = gpu::GraphicsPipeline(device_->handle(), handle);
    return true;
}

bool Renderer::createGeometry(std::string& error)
{
    constexpr float n = -1.0f;
    constexpr float p = 1.0f;

    const std::array<Vertex, 24> vertices = { {
        // +Z
        { { n, n, p }, { 0, 0, 1 }, { 0, 1 } },
        { { p, n, p }, { 0, 0, 1 }, { 1, 1 } },
        { { p, p, p }, { 0, 0, 1 }, { 1, 0 } },
        { { n, p, p }, { 0, 0, 1 }, { 0, 0 } },
        // -Z
        { { p, n, n }, { 0, 0, -1 }, { 0, 1 } },
        { { n, n, n }, { 0, 0, -1 }, { 1, 1 } },
        { { n, p, n }, { 0, 0, -1 }, { 1, 0 } },
        { { p, p, n }, { 0, 0, -1 }, { 0, 0 } },
        // +X
        { { p, n, p }, { 1, 0, 0 }, { 0, 1 } },
        { { p, n, n }, { 1, 0, 0 }, { 1, 1 } },
        { { p, p, n }, { 1, 0, 0 }, { 1, 0 } },
        { { p, p, p }, { 1, 0, 0 }, { 0, 0 } },
        // -X
        { { n, n, n }, { -1, 0, 0 }, { 0, 1 } },
        { { n, n, p }, { -1, 0, 0 }, { 1, 1 } },
        { { n, p, p }, { -1, 0, 0 }, { 1, 0 } },
        { { n, p, n }, { -1, 0, 0 }, { 0, 0 } },
        // +Y
        { { n, p, p }, { 0, 1, 0 }, { 0, 1 } },
        { { p, p, p }, { 0, 1, 0 }, { 1, 1 } },
        { { p, p, n }, { 0, 1, 0 }, { 1, 0 } },
        { { n, p, n }, { 0, 1, 0 }, { 0, 0 } },
        // -Y
        { { n, n, n }, { 0, -1, 0 }, { 0, 1 } },
        { { p, n, n }, { 0, -1, 0 }, { 1, 1 } },
        { { p, n, p }, { 0, -1, 0 }, { 1, 0 } },
        { { n, n, p }, { 0, -1, 0 }, { 0, 0 } },
    } };

    std::array<std::uint32_t, 36> indices{};
    for (std::uint32_t face = 0; face < 6; ++face) {
        const std::uint32_t base = face * 4;
        const std::uint32_t offset = face * 6;
        indices[offset + 0] = base + 0;
        indices[offset + 1] = base + 1;
        indices[offset + 2] = base + 2;
        indices[offset + 3] = base + 0;
        indices[offset + 4] = base + 2;
        indices[offset + 5] = base + 3;
    }

    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_VERTEX,
            vertices.data(),
            static_cast<Uint32>(sizeof(vertices)),
            vertexBuffer_,
            error)) {
        return false;
    }

    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_INDEX,
            indices.data(),
            static_cast<Uint32>(sizeof(indices)),
            indexBuffer_,
            error)) {
        return false;
    }

    indexCount_ = static_cast<std::uint32_t>(indices.size());
    logInfo("Cube geometry uploaded: %zu vertices, %u indices, vertex stride %zu bytes",
        vertices.size(),
        indexCount_,
        sizeof(Vertex));
    return true;
}

bool Renderer::createMaterial(std::string& error)
{
    const std::string path = joinPath(config_.assetRoot, "assets/textures/checker.bmp");

    asset::TextureData texture;
    if (!asset::loadBmp(path, texture, error)) {
        return false;
    }

    if (!device_->createTextureWithPixels(
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            texture.width,
            texture.height,
            texture.rgba.data(),
            checkerTexture_,
            error)) {
        return false;
    }

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.min_lod = 0.0f;
    samplerInfo.max_lod = 1.0f;

    SDL_GPUSampler* sampler = SDL_CreateGPUSampler(device_->handle(), &samplerInfo);
    if (!sampler) {
        error = std::string("SDL_CreateGPUSampler failed: ") + SDL_GetError();
        return false;
    }
    linearClampSampler_ = gpu::Sampler(device_->handle(), sampler);

    logInfo("Loaded sRGB checker texture: %s (%ux%u)", path.c_str(), texture.width, texture.height);
    return true;
}

bool Renderer::ensureTargets(int width, int height, std::string& error)
{
    if (width <= 0 || height <= 0) {
        return true;
    }

    if (width == targetWidth_ && height == targetHeight_ && hdrColorTarget_ && depthTarget_) {
        return true;
    }

    SDL_WaitForGPUIdle(device_->handle());
    hdrColorTarget_.reset();
    depthTarget_.reset();
    screenshotTarget_.reset();
    screenshotWidth_ = 0;
    screenshotHeight_ = 0;

    hdrColorTarget_ = createTexture(
        *device_,
        kHdrFormat,
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
        static_cast<Uint32>(width),
        static_cast<Uint32>(height),
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "hdr-color",
        error);
    if (!hdrColorTarget_) {
        return false;
    }

    depthTarget_ = createTexture(
        *device_,
        kDepthFormat,
        SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
        static_cast<Uint32>(width),
        static_cast<Uint32>(height),
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "depth",
        error);
    if (!depthTarget_) {
        return false;
    }

    targetWidth_ = width;
    targetHeight_ = height;
    logInfo("Render targets recreated: %dx%d (HDR + depth)", width, height);
    return true;
}

bool Renderer::ensureScreenshotTarget(int width, int height, std::string& error)
{
    if (width == screenshotWidth_ && height == screenshotHeight_ && screenshotTarget_) {
        return true;
    }

    screenshotTarget_.reset();
    screenshotTarget_ = createTexture(
        *device_,
        kScreenshotFormat,
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
        static_cast<Uint32>(width),
        static_cast<Uint32>(height),
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "screenshot-color",
        error);
    if (!screenshotTarget_) {
        return false;
    }

    screenshotWidth_ = width;
    screenshotHeight_ = height;
    return true;
}

bool Renderer::renderFrame(float timeSeconds, std::string& error)
{
    lastDrawCalls_ = 0;
    lastFrameSkipped_ = false;

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    if (width <= 0 || height <= 0) {
        lastFrameSkipped_ = true;
        return true;
    }

    if (!ensureTargets(width, height, error)) {
        return false;
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    SDL_GPUTexture* swapchainTexture = nullptr;
    Uint32 swapchainWidth = 0;
    Uint32 swapchainHeight = 0;
    if (!device_->acquireSwapchain(command, &swapchainTexture, &swapchainWidth, &swapchainHeight)) {
        error = std::string("SDL_AcquireGPUSwapchainTexture failed: ") + SDL_GetError();
        SDL_CancelGPUCommandBuffer(command);
        return false;
    }

    if (!swapchainTexture) {
        SDL_CancelGPUCommandBuffer(command);
        lastFrameSkipped_ = true;
        return true;
    }

    renderScene(command, timeSeconds);
    renderTonemap(
        command,
        swapchainTexture,
        tonemapSwapchainPipeline_.get(),
        !isSrgbFormat(device_->swapchainFormat()));

    if (!SDL_SubmitGPUCommandBuffer(command)) {
        error = std::string("SDL_SubmitGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }
    return true;
}

bool Renderer::captureScreenshot(const std::string& path, float timeSeconds, std::string& error)
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    if (width <= 0 || height <= 0) {
        error = "Cannot capture a screenshot: the window has no drawable pixels.";
        return false;
    }

    if (!ensureTargets(width, height, error) || !ensureScreenshotTarget(width, height, error)) {
        return false;
    }

    const Uint32 rowBytes = static_cast<Uint32>(width) * 4;
    const Uint32 byteSize = rowBytes * static_cast<Uint32>(height);

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = byteSize;
    gpu::TransferBuffer transfer(
        device_->handle(),
        SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo));
    if (!transfer) {
        error = std::string("SDL_CreateGPUTransferBuffer failed: ") + SDL_GetError();
        return false;
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    lastDrawCalls_ = 0;
    renderScene(command, timeSeconds);
    renderTonemap(command, screenshotTarget_.get(), tonemapScreenshotPipeline_.get(), true);

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);

    SDL_GPUTextureRegion source{};
    source.texture = screenshotTarget_.get();
    source.mip_level = 0;
    source.layer = 0;
    source.x = 0;
    source.y = 0;
    source.z = 0;
    source.w = static_cast<Uint32>(width);
    source.h = static_cast<Uint32>(height);
    source.d = 1;

    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer.get();
    destination.offset = 0;
    destination.pixels_per_row = static_cast<Uint32>(width);
    destination.rows_per_layer = static_cast<Uint32>(height);

    SDL_DownloadFromGPUTexture(copyPass, &source, &destination);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* rawFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!rawFence) {
        error = std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError();
        return false;
    }
    gpu::Fence fence(device_->handle(), rawFence);

    if (!SDL_WaitForGPUFences(device_->handle(), true, &rawFence, 1)) {
        error = std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError();
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_->handle(), transfer.get(), false);
    if (!mapped) {
        error = std::string("SDL_MapGPUTransferBuffer failed: ") + SDL_GetError();
        return false;
    }

    SDL_Surface* surface = SDL_CreateSurfaceFrom(
        width,
        height,
        SDL_PIXELFORMAT_RGBA32,
        mapped,
        static_cast<int>(rowBytes));
    bool saved = false;
    std::string saveError;
    if (!surface) {
        saveError = SDL_GetError();
    } else {
        saved = SDL_SaveBMP(surface, path.c_str());
        if (!saved) {
            saveError = SDL_GetError();
        }
        SDL_DestroySurface(surface);
    }

    SDL_UnmapGPUTransferBuffer(device_->handle(), transfer.get());

    if (!saved) {
        error = "SDL_SaveBMP failed for " + path + ": " + saveError;
        return false;
    }

    logInfo("Screenshot saved: %s (%dx%d)", path.c_str(), width, height);
    return true;
}

void Renderer::renderScene(SDL_GPUCommandBuffer* command, float timeSeconds)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = hdrColorTarget_.get();
    colorTarget.clear_color = SDL_FColor{ 0.015f, 0.02f, 0.03f, 1.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = depthTarget_.get();
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass(command, &colorTarget, 1, &depthTarget);
    SDL_BindGPUGraphicsPipeline(renderPass, scenePipeline_.get());

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = vertexBuffer_.get();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);

    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = indexBuffer_.get();
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    SDL_GPUTextureSamplerBinding textureBinding{};
    textureBinding.texture = checkerTexture_.get();
    textureBinding.sampler = linearClampSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, &textureBinding, 1);

    const glm::vec3 cameraPosition(2.8f, 2.1f, 3.4f);
    const glm::mat4 view = glm::lookAtRH(cameraPosition, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 projection = glm::perspectiveRH_ZO(
        glm::radians(60.0f),
        static_cast<float>(targetWidth_) / static_cast<float>(targetHeight_),
        0.1f,
        100.0f);
    glm::mat4 model = glm::rotate(
        glm::mat4(1.0f),
        glm::radians(20.0f) + timeSeconds * 0.35f,
        glm::vec3(0.0f, 1.0f, 0.0f));
    model = glm::rotate(model, glm::radians(15.0f), glm::vec3(1.0f, 0.0f, 0.0f));

    shader::SceneVSUniforms vertexUniforms{};
    vertexUniforms.modelViewProjection = projection * view * model;
    vertexUniforms.model = model;

    shader::ScenePSUniforms fragmentUniforms{};
    fragmentUniforms.baseColorFactor = glm::vec4(1.0f);
    fragmentUniforms.cameraPositionExposure = glm::vec4(cameraPosition, 1.1f);
    fragmentUniforms.lightDirectionIntensity =
        glm::vec4(glm::normalize(glm::vec3(-0.4f, -0.75f, -0.55f)), 1.0f);

    SDL_PushGPUVertexUniformData(command, 0, &vertexUniforms, sizeof(vertexUniforms));
    SDL_PushGPUFragmentUniformData(command, 0, &fragmentUniforms, sizeof(fragmentUniforms));

    SDL_DrawGPUIndexedPrimitives(renderPass, indexCount_, 1, 0, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

void Renderer::renderTonemap(
    SDL_GPUCommandBuffer* command,
    SDL_GPUTexture* target,
    SDL_GPUGraphicsPipeline* pipeline,
    bool encodeSrgb)
{
    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = target;
    colorTarget.clear_color = SDL_FColor{ 0.0f, 0.0f, 0.0f, 1.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass(command, &colorTarget, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);

    SDL_GPUTextureSamplerBinding textureBinding{};
    textureBinding.texture = hdrColorTarget_.get();
    textureBinding.sampler = linearClampSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, &textureBinding, 1);

    shader::TonemapPSUniforms uniforms{};
    uniforms.exposure = 1.1f;
    uniforms.outputSrgb = encodeSrgb ? 1u : 0u;
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));

    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

}
