#pragma once

#include <SDL3/SDL_gpu.h>

#include <utility>

namespace mr::gpu {

template <typename Handle, void (SDLCALL* Release)(SDL_GPUDevice*, Handle*)>
class UniqueResource
{
public:
    UniqueResource() = default;

    UniqueResource(SDL_GPUDevice* device, Handle* handle)
        : device_(device)
        , handle_(handle)
    {
    }

    ~UniqueResource()
    {
        reset();
    }

    UniqueResource(const UniqueResource&) = delete;
    UniqueResource& operator=(const UniqueResource&) = delete;

    UniqueResource(UniqueResource&& other) noexcept
        : device_(std::exchange(other.device_, nullptr))
        , handle_(std::exchange(other.handle_, nullptr))
    {
    }

    UniqueResource& operator=(UniqueResource&& other) noexcept
    {
        if (this != &other) {
            reset();
            device_ = std::exchange(other.device_, nullptr);
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }

    void reset()
    {
        if (handle_) {
            Release(device_, handle_);
        }
        device_ = nullptr;
        handle_ = nullptr;
    }

    Handle* release()
    {
        device_ = nullptr;
        return std::exchange(handle_, nullptr);
    }

    Handle* get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    SDL_GPUDevice* device_ = nullptr;
    Handle* handle_ = nullptr;
};

using Buffer = UniqueResource<SDL_GPUBuffer, &SDL_ReleaseGPUBuffer>;
using Texture = UniqueResource<SDL_GPUTexture, &SDL_ReleaseGPUTexture>;
using Sampler = UniqueResource<SDL_GPUSampler, &SDL_ReleaseGPUSampler>;
using Shader = UniqueResource<SDL_GPUShader, &SDL_ReleaseGPUShader>;
using GraphicsPipeline = UniqueResource<SDL_GPUGraphicsPipeline, &SDL_ReleaseGPUGraphicsPipeline>;
using ComputePipeline = UniqueResource<SDL_GPUComputePipeline, &SDL_ReleaseGPUComputePipeline>;
using TransferBuffer = UniqueResource<SDL_GPUTransferBuffer, &SDL_ReleaseGPUTransferBuffer>;
using Fence = UniqueResource<SDL_GPUFence, &SDL_ReleaseGPUFence>;

}
