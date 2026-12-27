#include "render/renderer.h"

#include "core/log.h"
#include "platform/window.h"
#include "render/pass_common.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace mr {

namespace {
constexpr std::uint32_t kHzbDivisor = 4u;
constexpr std::uint32_t kMaxHzbBoxes = 256u;
constexpr float kHzbDepthBias = 0.002f;
}

bool Renderer::setOcclusionCulling(bool enabled, std::string& error)
{
    if (enabled && msaaSamples_ != 1) {
        error = "occlusion culling requires MrDesc.msaa 1 "
            "(single-sample depth for the HZB pyramid).";
        return false;
    }
    if (occlusionCullingRequested_ == enabled) {
        return true;
    }
    occlusionCullingRequested_ = enabled;
    hzbDepthValid_ = false;
    if (!enabled) {
        for (FrameResources& frame : frames_) {
            frame.hzbTexture.reset();
        }
    }
    logInfo("Knob: occlusion culling request %s (pass %s)",
        enabled ? "on" : "off",
        enabled ? "on" : "off");
    return true;
}

bool Renderer::ensureHzbResources(std::string& error)
{
    if (!occlusionCullingRequested_ || !device_) {
        return true;
    }
    if (hzbBuildPipeline_ && hzbCullPipeline_ && hzbSampler_) {
        return true;
    }
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }
    if (!hzbSampler_) {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = SDL_GPU_FILTER_NEAREST;
        info.mag_filter = SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.min_lod = 0.0f;
        info.max_lod = 0.0f;
        SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties) {
            SDL_SetStringProperty(properties,
                SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING, "hzb-point-clamp");
            info.props = properties;
        }
        SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = std::string("SDL_CreateGPUSampler failed for HZB: ") + SDL_GetError();
            return false;
        }
        hzbSampler_ = gpu::Sampler(device_->handle(), handle);
    }
    if (!hzbBuildPipeline_ && !device_->createComputePipeline(
            joinPath(config_.shaderDir, "hzb_build.compute." + extension),
            "CSMain",
            1u, 1u, 1u, 0u, 0u,
            8u, 8u, 1u,
            hzbBuildPipeline_,
            error)) {
        return false;
    }
    if (!hzbCullPipeline_ && !device_->createComputePipeline(
            joinPath(config_.shaderDir, "hzb_cull.compute." + extension),
            "CSMain",
            1u, 1u, 0u, 1u, 1u,
            64u, 1u, 1u,
            hzbCullPipeline_,
            error)) {
        return false;
    }
    if (!hzbBoxBuffer_) {
        const Uint32 bytes = kMaxHzbBoxes * static_cast<Uint32>(sizeof(shader::HzbBox));
        if (!device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, bytes, hzbBoxBuffer_, error) ||
            !device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_INDIRECT |
                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
                kMaxHzbBoxes * static_cast<Uint32>(sizeof(shader::HzbDrawCommand)),
                hzbCommandBuffer_,
                error)) {
            return false;
        }
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = bytes;
        SDL_GPUTransferBuffer* boxTransfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &info);
        if (!boxTransfer) {
            error = std::string("SDL_CreateGPUTransferBuffer failed for HZB boxes: ") +
                SDL_GetError();
            return false;
        }
        hzbBoxTransfer_ = gpu::TransferBuffer(device_->handle(), boxTransfer);
        info.size = kMaxHzbBoxes * static_cast<Uint32>(sizeof(shader::HzbDrawCommand));
        SDL_GPUTransferBuffer* commandTransfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &info);
        if (!commandTransfer) {
            error = std::string("SDL_CreateGPUTransferBuffer failed for HZB commands: ") +
                SDL_GetError();
            return false;
        }
        hzbCommandTransfer_ = gpu::TransferBuffer(device_->handle(), commandTransfer);
    }
    return true;
}

void Renderer::recordHzbPass(SDL_GPUCommandBuffer* command, FrameResources& frame,
    const glm::mat4& viewProjection)
{
    if (!occlusionCullingRequested_ || !hzbDepthValid_ ||
        !frame.depth || !frame.hzbTexture || hzbBoxes_.empty()) {
        hzbCandidateGroups_ = static_cast<std::uint32_t>(hzbBoxes_.size());
        hzbOcclusionCulledGroups_ = 0u;
        return;
    }
    std::string error;
    if (!ensureHzbResources(error)) {
        logError("HZB resources: %s", error.c_str());
        hzbDepthValid_ = false;
        return;
    }
    const std::uint32_t count =
        std::min<std::uint32_t>(static_cast<std::uint32_t>(hzbBoxes_.size()), kMaxHzbBoxes);
    const Uint32 boxBytes = count * static_cast<Uint32>(sizeof(shader::HzbBox));
    const Uint32 commandBytes =
        count * static_cast<Uint32>(sizeof(shader::HzbDrawCommand));
    void* boxMapped =
        SDL_MapGPUTransferBuffer(device_->handle(), hzbBoxTransfer_.get(), false);
    void* commandMapped =
        SDL_MapGPUTransferBuffer(device_->handle(), hzbCommandTransfer_.get(), false);
    if (!boxMapped || !commandMapped) {
        if (boxMapped) {
            SDL_UnmapGPUTransferBuffer(device_->handle(), hzbBoxTransfer_.get());
        }
        logError("SDL_MapGPUTransferBuffer failed for HZB uploads: %s", SDL_GetError());
        hzbDepthValid_ = false;
        return;
    }
    std::vector<shader::HzbDrawCommand> initialCommands(count);
    hzbInitialInstances_.fill(0u);
    hzbInitialTriangles_.fill(0u);
    std::uint32_t slot = 0;
    for (const InstanceBatch& batch : opaqueBatches_) {
        if (batch.hzbSlot == 0xffffffffu || batch.hzbSlot >= count) {
            continue;
        }
        shader::HzbDrawCommand& cmd = initialCommands[batch.hzbSlot];
        cmd.header[0] = batch.key.indexCount;
        cmd.header[1] = batch.instanceCount;
        cmd.header[2] = batch.key.firstIndex;
        cmd.header[3] = 0u;
        cmd.tail[0] = batch.firstInstance;
        hzbInitialInstances_[batch.hzbSlot] = batch.instanceCount;
        hzbInitialTriangles_[batch.hzbSlot] =
            batch.instanceCount * (batch.key.indexCount / 3u);
        slot = batch.hzbSlot + 1u;
    }
    std::memcpy(boxMapped, hzbBoxes_.data(), boxBytes);
    std::memcpy(commandMapped, initialCommands.data(), commandBytes);
    SDL_UnmapGPUTransferBuffer(device_->handle(), hzbBoxTransfer_.get());
    SDL_UnmapGPUTransferBuffer(device_->handle(), hzbCommandTransfer_.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for HZB: %s", SDL_GetError());
        hzbDepthValid_ = false;
        return;
    }
    SDL_GPUTransferBufferLocation boxSource{ hzbBoxTransfer_.get(), 0u };
    SDL_GPUBufferRegion boxDestination{ hzbBoxBuffer_.get(), 0u, boxBytes };
    SDL_UploadToGPUBuffer(copyPass, &boxSource, &boxDestination, false);
    SDL_GPUTransferBufferLocation commandSource{ hzbCommandTransfer_.get(), 0u };
    SDL_GPUBufferRegion commandDestination{ hzbCommandBuffer_.get(), 0u, commandBytes };
    SDL_UploadToGPUBuffer(copyPass, &commandSource, &commandDestination, false);
    SDL_EndGPUCopyPass(copyPass);

    // Stage 1: 4x4 max reduction of this slot's previous-frame depth into HZB.
    const std::uint32_t hzbWidth =
        (static_cast<std::uint32_t>(targetWidth_) + kHzbDivisor - 1u) / kHzbDivisor;
    const std::uint32_t hzbHeight =
        (static_cast<std::uint32_t>(targetHeight_) + kHzbDivisor - 1u) / kHzbDivisor;
    const shader::HzbBuildParams buildParams{
        static_cast<std::uint32_t>(targetWidth_),
        static_cast<std::uint32_t>(targetHeight_),
        hzbWidth,
        hzbHeight };
    {
        SDL_GPUStorageTextureReadWriteBinding storage{ frame.hzbTexture.get(), 0u, 0u, false };
        SDL_GPUComputePass* pass =
            SDL_BeginGPUComputePass(command, &storage, 1u, nullptr, 0u);
        if (!pass) {
            logError("SDL_BeginGPUComputePass failed for HZB build: %s", SDL_GetError());
            hzbDepthValid_ = false;
            return;
        }
        SDL_BindGPUComputePipeline(pass, hzbBuildPipeline_.get());
        const SDL_GPUTextureSamplerBinding sampled{ frame.depth.get(), hzbSampler_.get() };
        SDL_BindGPUComputeSamplers(pass, 0u, &sampled, 1u);
        SDL_PushGPUComputeUniformData(command, 0u, &buildParams, sizeof(buildParams));
        SDL_DispatchGPUCompute(
            pass,
            (hzbWidth + 7u) / 8u,
            (hzbHeight + 7u) / 8u,
            1u);
        SDL_EndGPUComputePass(pass);
    }

    // Stage 2: conservative occlusion test, writing zero instanceCount into
    // the indirect argument of every fully occluded batch.
    const float biasBits = kHzbDepthBias;
    std::uint32_t bias = 0u;
    std::memcpy(&bias, &biasBits, sizeof(bias));
    const shader::HzbCullParams cullParams{
        viewProjection,
        glm::uvec4(
            static_cast<std::uint32_t>(targetWidth_),
            static_cast<std::uint32_t>(targetHeight_),
            hzbWidth,
            hzbHeight),
        glm::uvec4(count, 1u, bias, 0u) };
    {
        SDL_GPUStorageBufferReadWriteBinding write{ hzbCommandBuffer_.get(), false };
        SDL_GPUComputePass* pass =
            SDL_BeginGPUComputePass(command, nullptr, 0u, &write, 1u);
        if (!pass) {
            logError("SDL_BeginGPUComputePass failed for HZB cull: %s", SDL_GetError());
            hzbDepthValid_ = false;
            return;
        }
        SDL_BindGPUComputePipeline(pass, hzbCullPipeline_.get());
        const SDL_GPUTextureSamplerBinding sampled{ frame.hzbTexture.get(), hzbSampler_.get() };
        SDL_BindGPUComputeSamplers(pass, 0u, &sampled, 1u);
        SDL_GPUBuffer* readOnly = hzbBoxBuffer_.get();
        SDL_BindGPUComputeStorageBuffers(pass, 0u, &readOnly, 1u);
        SDL_PushGPUComputeUniformData(command, 0u, &cullParams, sizeof(cullParams));
        SDL_DispatchGPUCompute(pass, (count + 63u) / 64u, 1u, 1u);
        SDL_EndGPUComputePass(pass);
    }
    hzbCandidateGroups_ = count;
    ++hzbFramesSinceLog_;
    if (hzbFramesSinceLog_ >= 120u) {
        hzbFramesSinceLog_ = 0u;
        pollHzbStats();
    }
}

void Renderer::pollHzbStats()
{
    if (!device_ || !hzbCommandBuffer_) {
        return;
    }
    const std::uint32_t count = hzbCandidateGroups_;
    const Uint32 bytes = count * static_cast<Uint32>(sizeof(shader::HzbDrawCommand));
    if (bytes == 0u) {
        return;
    }
    std::vector<std::uint8_t> buffer;
    std::string error;
    if (!device_->downloadBufferRange(hzbCommandBuffer_, 0u, bytes, buffer, error)) {
        logWarn("M25 HZB counter readback skipped: %s", error.c_str());
        return;
    }
    std::uint32_t culled = 0u;
    std::uint32_t skippedInstances = 0u;
    std::uint32_t skippedTriangles = 0u;
    for (std::uint32_t index = 0; index < count; ++index) {
        const auto* cmd = reinterpret_cast<const shader::HzbDrawCommand*>(
            buffer.data() + index * sizeof(shader::HzbDrawCommand));
        if (cmd->header[1] == 0u && hzbInitialInstances_[index] != 0u) {
            ++culled;
            skippedInstances += hzbInitialInstances_[index];
            skippedTriangles += hzbInitialTriangles_[index];
        }
    }
    hzbOcclusionCulledGroups_ = culled;
    hzbSkippedInstances_ = skippedInstances;
    hzbSkippedTriangles_ = skippedTriangles;
    logInfo("M25 HZB: candidate=%u frustum-culled=%u occlusion-culled=%u "
            "skipped-instances=%u skipped-triangles=%u",
        hzbCandidateGroups_, hzbFrustumCulledGroups_, hzbOcclusionCulledGroups_,
        hzbSkippedInstances_, hzbSkippedTriangles_);
}

} // namespace mr
