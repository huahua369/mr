#pragma once

#include "gpu/resources.h"

#include <SDL3/SDL_gpu.h>

#include <string>

namespace mr::gpu {

struct DeviceConfig
{
    bool debug = false;
    bool vsync = true;
    const char* driver = nullptr;
};

class Device
{
public:
    Device() = default;
    ~Device();

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    bool create(SDL_Window* window, const DeviceConfig& config, std::string& error);
    void destroy();

    SDL_GPUDevice* handle() const { return device_; }
    SDL_GPUShaderFormat shaderFormat() const { return shaderFormat_; }
    const char* shaderExtension() const;
    const char* shaderFormatName() const;
    SDL_GPUTextureFormat swapchainFormat() const { return swapchainFormat_; }

    bool acquireSwapchain(
        SDL_GPUCommandBuffer* commandBuffer,
        SDL_GPUTexture** texture,
        Uint32* width,
        Uint32* height) const;

    bool createShader(
        const std::string& path,
        SDL_GPUShaderStage stage,
        const char* entrypoint,
        Uint32 numSamplers,
        Uint32 numUniformBuffers,
        Shader& shader,
        std::string& error,
        Uint32 numStorageBuffers = 0) const;

    bool createBufferWithData(
        SDL_GPUBufferUsageFlags usage,
        const void* data,
        Uint32 size,
        Buffer& buffer,
        std::string& error) const;

    bool createTextureWithPixels(
        SDL_GPUTextureFormat format,
        SDL_GPUTextureUsageFlags usage,
        Uint32 width,
        Uint32 height,
        const void* rgbaPixels,
        Texture& texture,
        std::string& error) const;

    struct TextureMipData
    {
        const void* pixels = nullptr;
        Uint32 width = 0;
        Uint32 height = 0;
    };

    bool createTextureWithRgba8Mips(
        SDL_GPUTextureFormat format,
        SDL_GPUTextureUsageFlags usage,
        const TextureMipData* mips,
        Uint32 mipCount,
        Texture& texture,
        std::string& error) const;

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_Window* window_ = nullptr;
    SDL_GPUShaderFormat shaderFormat_ = SDL_GPU_SHADERFORMAT_INVALID;
    SDL_GPUTextureFormat swapchainFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool windowClaimed_ = false;
};

}
