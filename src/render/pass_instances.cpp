#include "render/renderer.h"

#include "render/pass_common.h"

#include <algorithm>
#include <limits>
#include <vector>

namespace mr {

// ---- M25: instance group CPU registry ------------------------------------

bool Renderer::createInstanceGroup(const instances::GroupDesc& desc,
    std::uint32_t& outGroup, std::string& error)
{
    if (!sceneReady_ || pendingLoad()) {
        error = "instance group creation requires a ready scene with no pending load.";
        return false;
    }
    if (desc.prototype >= scene_.nodes.size() ||
        !scene_.nodes[desc.prototype].inScene) {
        error = "prototype_entity is not part of the scene.";
        return false;
    }
    std::vector<std::uint32_t> primitives;
    glm::vec3 boundsMin(std::numeric_limits<float>::max());
    glm::vec3 boundsMax(-std::numeric_limits<float>::max());
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        if (!primitive.enabled || primitive.node < 0 ||
            static_cast<std::uint32_t>(primitive.node) != desc.prototype) {
            continue;
        }
        if (primitive.skin >= 0 || primitive.morph >= 0) {
            error = "a prototype with skinned or morphed primitives is refused.";
            return false;
        }
        primitives.push_back(static_cast<std::uint32_t>(index));
        boundsMin = glm::min(boundsMin, primitive.boundsMin);
        boundsMax = glm::max(boundsMax, primitive.boundsMax);
    }
    if (primitives.empty()) {
        error = "prototype_entity has no own static primitives.";
        return false;
    }
    return instanceGroups_.create(desc, primitives, boundsMin, boundsMax,
        outGroup, error);
}

bool Renderer::destroyInstanceGroup(std::uint32_t group, std::string& error)
{
    return instanceGroups_.destroy(group, error);
}

bool Renderer::setInstanceGroupTransforms(std::uint32_t group,
    const instances::Transform* instances, std::uint32_t count,
    std::string& error)
{
    return instanceGroups_.setTransforms(group, instances, count, error);
}

bool Renderer::updateInstanceGroupTransforms(std::uint32_t group,
    std::uint32_t first, const instances::Transform* instances,
    std::uint32_t count, std::string& error)
{
    return instanceGroups_.updateTransforms(group, first, instances, count,
        error);
}

bool Renderer::setInstanceGroupVisible(std::uint32_t group, bool visible,
    std::string& error)
{
    return instanceGroups_.setVisible(group, visible, error);
}

bool Renderer::ensureInstanceCapacity(std::uint32_t needed, std::string& error)
{
    if (needed <= instanceCapacity_) {
        return true;
    }
    const Uint32 byteSize =
        needed * static_cast<Uint32>(sizeof(shader::SceneDrawVS));
    const Uint32 motionBytes = std::max<std::uint32_t>(64u, needed) *
        static_cast<Uint32>(sizeof(shader::MotionDrawVS));
    std::vector<gpu::Buffer> oldBuffers;
    std::vector<gpu::TransferBuffer> oldTransfers;
    oldBuffers.reserve(frames_.size() * 2u);
    oldTransfers.reserve(frames_.size() * 2u);
    for (FrameResources& frame : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size = byteSize;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = "SDL_CreateGPUBuffer failed while growing the instance stream: " +
                std::string(SDL_GetError());
            return false;
        }
        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = byteSize;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            SDL_ReleaseGPUBuffer(device_->handle(), buffer);
            error = "SDL_CreateGPUTransferBuffer failed while growing the instance stream: " +
                std::string(SDL_GetError());
            return false;
        }
        SDL_GPUBufferCreateInfo motionBufferInfo{};
        motionBufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        motionBufferInfo.size = motionBytes;
        SDL_GPUBuffer* motionBuffer =
            SDL_CreateGPUBuffer(device_->handle(), &motionBufferInfo);
        if (!motionBuffer) {
            SDL_ReleaseGPUTransferBuffer(device_->handle(), transfer);
            SDL_ReleaseGPUBuffer(device_->handle(), buffer);
            error = "SDL_CreateGPUBuffer failed while growing the motion draw block: " +
                std::string(SDL_GetError());
            return false;
        }
        SDL_GPUTransferBufferCreateInfo motionTransferInfo{};
        motionTransferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        motionTransferInfo.size = motionBytes;
        SDL_GPUTransferBuffer* motionTransfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &motionTransferInfo);
        if (!motionTransfer) {
            SDL_ReleaseGPUBuffer(device_->handle(), motionBuffer);
            SDL_ReleaseGPUTransferBuffer(device_->handle(), transfer);
            SDL_ReleaseGPUBuffer(device_->handle(), buffer);
            error = "SDL_CreateGPUTransferBuffer failed while growing the motion draw block: " +
                std::string(SDL_GetError());
            return false;
        }
        oldBuffers.push_back(std::move(frame.instanceBuffer));
        oldBuffers.push_back(std::move(frame.motionDrawBuffer));
        oldTransfers.push_back(std::move(frame.instanceTransfer));
        oldTransfers.push_back(std::move(frame.motionDrawTransfer));
        frame.instanceBuffer = gpu::Buffer(device_->handle(), buffer);
        frame.instanceTransfer = gpu::TransferBuffer(device_->handle(), transfer);
        frame.motionDrawBuffer = gpu::Buffer(device_->handle(), motionBuffer);
        frame.motionDrawTransfer = gpu::TransferBuffer(device_->handle(), motionTransfer);
    }
    retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));
    instanceCapacity_ = needed;
    return true;
}

} // namespace mr
