#pragma once

#include "gpu/resources.h"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mr::gpu {

struct DeviceConfig
{
    bool debug = false;
    bool vsync = true;
    const char* driver = nullptr;
};

// One upload submitted without waiting. The staging buffer must outlive the
// copy, so it travels with the fence that signals completion; Device owns the
// release through releaseUpload(). `retained` keeps an auxiliary texture (the
// mip generation scratch) alive until the same fence passes.
struct PendingUpload
{
    TransferBuffer transfer;
    Fence fence;
    Uint32 bytes = 0;
    Texture retained;

    explicit operator bool() const { return static_cast<bool>(fence); }
};

class Device
{
public:
    Device() = default;
    ~Device();

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    bool create(SDL_Window* window, const DeviceConfig& config, std::string& error);
    // Adopts a device the host created (the libmr C ABI interop path): claims
    // the window for it and configures the swapchain exactly as create() does,
    // but destroy() releases the claim without destroying what the host owns.
    bool adopt(
        SDL_GPUDevice* device,
        SDL_Window* window,
        const DeviceConfig& config,
        std::string& error);
    void destroy();

    SDL_GPUDevice* handle() const { return device_; }
    // Live resources owned by gpu::UniqueResource wrappers; see ledger.h for
    // the counting scope.
    int liveResourceCount() const;
    SDL_GPUShaderFormat shaderFormat() const { return shaderFormat_; }
    const char* shaderExtension() const;
    const char* shaderFormatName() const;
    // False on devices without BC formats (Apple Silicon); the KTX2 decode is
    // forced to RGBA8 so load options match what the device can sample (M4-03).
    bool supportsBc7() const { return supportsBc7_; }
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

    // Compute pipelines embed their bytecode instead of referencing a shader
    // object, so the create call takes the file directly. SDL matches bindings
    // by count, so every storage resource the stage declares has to be spelled
    // out here.
    bool createComputePipeline(
        const std::string& path,
        const char* entrypoint,
        Uint32 numSamplers,
        Uint32 numUniformBuffers,
        Uint32 numReadwriteStorageTextures,
        Uint32 numReadonlyStorageBuffers,
        Uint32 numReadwriteStorageBuffers,
        Uint32 threadcountX,
        Uint32 threadcountY,
        Uint32 threadcountZ,
        ComputePipeline& pipeline,
        std::string& error) const;

    bool createBufferWithData(
        SDL_GPUBufferUsageFlags usage,
        const void* data,
        Uint32 size,
        Buffer& buffer,
        std::string& error) const;

    // Creates an empty buffer whose contents arrive through uploadBufferRange.
    bool createBuffer(
        SDL_GPUBufferUsageFlags usage,
        Uint32 size,
        Buffer& buffer,
        std::string& error) const;

    // Copies one byte range and submits without waiting. `upload` is replaced
    // with the new staging handle and fence.
    bool uploadBufferRange(
        const Buffer& buffer,
        Uint32 destinationOffset,
        const void* data,
        Uint32 size,
        PendingUpload& upload,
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
        // Zero means the RGBA8 default of width * height * 4; compressed
        // levels set their tightly packed byte count instead.
        Uint32 byteSize = 0;
    };

    bool createTextureWithRgba8Mips(
        SDL_GPUTextureFormat format,
        SDL_GPUTextureUsageFlags usage,
        const TextureMipData* mips,
        Uint32 mipCount,
        Texture& texture,
        std::string& error) const;

    // Creates an empty texture with the whole mip chain; levels are filled by
    // uploadTextureMipLevels, so a large texture can cross several frames.
    bool createTextureWithMipLevels(
        SDL_GPUTextureFormat format,
        SDL_GPUTextureUsageFlags usage,
        Uint32 width,
        Uint32 height,
        Uint32 mipCount,
        Texture& texture,
        std::string& error) const;

    // Uploads `mipCount` consecutive levels into the texture starting at
    // destination level `firstMip`; `mips` is that window, not the whole chain.
    bool uploadTextureMipLevels(
        const Texture& texture,
        const TextureMipData* mips,
        Uint32 firstMip,
        Uint32 mipCount,
        PendingUpload& upload,
        std::string& error) const;

    // Non-blocking: true once the copy no longer needs its staging buffer.
    bool uploadComplete(const PendingUpload& upload) const;

    // Waits if the copy is still in flight, then releases staging buffer+fence.
    bool releaseUpload(PendingUpload& upload, std::string& error) const;

    // Copies one mip level back to the CPU and blocks until it is readable.
    // Used by --mip-probe; not on any frame path.
    bool downloadTextureLevel(
        const Texture& texture,
        Uint32 mipLevel,
        Uint32 width,
        Uint32 height,
        std::vector<std::uint8_t>& pixels,
        std::string& error) const;

    // Copies one byte range of a buffer back to the CPU and blocks until it is
    // readable. Used by --cull-probe; not on any frame path.
    bool downloadBufferRange(
        const Buffer& buffer,
        Uint32 offset,
        Uint32 size,
        std::vector<std::uint8_t>& bytes,
        std::string& error) const;

private:
    // Everything from the shader format selection onwards: both create() and
    // adopt() run it once a device pointer exists.
    bool configure(SDL_Window* window, const DeviceConfig& config, std::string& error);

    SDL_GPUDevice* device_ = nullptr;
    SDL_Window* window_ = nullptr;
    SDL_GPUShaderFormat shaderFormat_ = SDL_GPU_SHADERFORMAT_INVALID;
    SDL_GPUTextureFormat swapchainFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool supportsBc7_ = false;
    bool windowClaimed_ = false;
    bool deviceOwned_ = false;
};

}
