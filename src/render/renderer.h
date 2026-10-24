#pragma once

#include "gpu/device.h"
#include "gpu/resources.h"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <string>

namespace mr {

struct RendererConfig
{
    std::string shaderDir;
    std::string assetRoot;
};

class Renderer
{
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool initialize(
        gpu::Device& device,
        SDL_Window* window,
        const RendererConfig& config,
        std::string& error);
    void shutdown();

    bool renderFrame(float timeSeconds, std::string& error);
    bool captureScreenshot(const std::string& path, float timeSeconds, std::string& error);

    std::uint32_t lastDrawCalls() const { return lastDrawCalls_; }
    bool lastFrameSkipped() const { return lastFrameSkipped_; }

private:
    bool loadShaders(std::string& error);
    bool createPipelines(std::string& error);
    bool createTonemapPipeline(
        SDL_GPUTextureFormat format,
        const char* debugName,
        gpu::GraphicsPipeline& pipeline,
        std::string& error);
    bool createGeometry(std::string& error);
    bool createMaterial(std::string& error);
    bool ensureTargets(int width, int height, std::string& error);
    bool ensureScreenshotTarget(int width, int height, std::string& error);
    void renderScene(SDL_GPUCommandBuffer* command, float timeSeconds);
    void renderTonemap(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* target,
        SDL_GPUGraphicsPipeline* pipeline,
        bool targetSrgb);

    gpu::Device* device_ = nullptr;
    SDL_Window* window_ = nullptr;
    RendererConfig config_;

    gpu::Shader sceneVertexShader_;
    gpu::Shader sceneFragmentShader_;
    gpu::Shader tonemapVertexShader_;
    gpu::Shader tonemapFragmentShader_;

    gpu::GraphicsPipeline scenePipeline_;
    gpu::GraphicsPipeline tonemapSwapchainPipeline_;
    gpu::GraphicsPipeline tonemapScreenshotPipeline_;

    gpu::Buffer vertexBuffer_;
    gpu::Buffer indexBuffer_;
    std::uint32_t indexCount_ = 0;

    gpu::Texture checkerTexture_;
    gpu::Sampler linearClampSampler_;

    gpu::Texture hdrColorTarget_;
    gpu::Texture depthTarget_;
    gpu::Texture screenshotTarget_;

    int targetWidth_ = 0;
    int targetHeight_ = 0;
    int screenshotWidth_ = 0;
    int screenshotHeight_ = 0;

    std::uint32_t lastDrawCalls_ = 0;
    bool lastFrameSkipped_ = false;
};

}
