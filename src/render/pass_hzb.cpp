#include "render/renderer.h"

#include "core/log.h"
#include "platform/window.h"
#include "render/pass_common.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace mr {

namespace {
constexpr std::uint32_t kHzbDivisor = 4u;
constexpr std::uint32_t kMaxHzbBoxes = 256u;
constexpr float kHzbDepthBias = 0.002f;
// M25-03 CPU fallback cadence. The HZB snapshot for this frame slot was built
// from depth rendered two frames earlier, and that depth from the slot's
// previous use four frames earlier, so the readback only runs once the state
// key has been stable long enough for all of those frames to share it.
constexpr std::uint32_t kCpuOcclusionInterval = 30u;
constexpr std::uint32_t kCpuOcclusionStableFrames = 5u;
constexpr std::uint32_t kCpuOcclusionLogFrames = 120u;

struct CpuCullOutcome
{
    std::uint32_t culled = 0;
    std::uint32_t inconclusive = 0;
};

// Mirrors shaders/hzb_cull.slang on the CPU: projects all eight corners of a
// group AABB, expands the covered UV rect by one HZB texel and culls the group
// only when its nearest depth is strictly behind the farthest depth across the
// whole covered footprint. Anything the projection cannot bound (near-plane
// crossing, degenerate footprint) stays drawn so a missed cull never hides
// visible geometry.
CpuCullOutcome cpuCullBoxes(
    const shader::HzbBox* boxes,
    std::uint32_t count,
    const glm::mat4& viewProjection,
    const float* hzb,
    std::uint32_t hzbWidth,
    std::uint32_t hzbHeight,
    std::uint8_t* culled)
{
    CpuCullOutcome outcome;
    const float hzbW = static_cast<float>(hzbWidth);
    const float hzbH = static_cast<float>(hzbHeight);
    for (std::uint32_t index = 0; index < count; ++index) {
        const shader::HzbBox& box = boxes[index];
        float minX = 1.0e30f;
        float minY = 1.0e30f;
        float minZ = 1.0e30f;
        float maxX = -1.0e30f;
        float maxY = -1.0e30f;
        bool behindCamera = false;
        for (std::uint32_t corner = 0u; corner < 8u; ++corner) {
            const glm::vec3 point(
                (corner & 1u) != 0u ? box.boundsMax.x : box.boundsMin.x,
                (corner & 2u) != 0u ? box.boundsMax.y : box.boundsMin.y,
                (corner & 4u) != 0u ? box.boundsMax.z : box.boundsMin.z);
            const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
            if (clip.w <= 1.0e-5f) {
                behindCamera = true;
                break;
            }
            const float ndcX = clip.x / clip.w;
            const float ndcY = clip.y / clip.w;
            minX = std::min(minX, ndcX);
            maxX = std::max(maxX, ndcX);
            minY = std::min(minY, ndcY);
            maxY = std::max(maxY, ndcY);
            minZ = std::min(minZ, clip.z / clip.w);
        }
        if (behindCamera) {
            ++outcome.inconclusive;
            continue;
        }
        if (minX > 1.0f || minY > 1.0f || maxX < -1.0f || maxY < -1.0f) {
            // Entirely outside the view; the GPU path zeroes these as well.
            culled[index] = 1u;
            ++outcome.culled;
            continue;
        }
        const float uvMinX = minX * 0.5f + 0.5f;
        const float uvMaxX = maxX * 0.5f + 0.5f;
        const float uvMinY = 0.5f - maxY * 0.5f;
        const float uvMaxY = 0.5f - minY * 0.5f;
        const int lowX = static_cast<int>(
            std::max(std::floor(uvMinX * hzbW) - 1.0f, 0.0f));
        const int lowY = static_cast<int>(
            std::max(std::floor(uvMinY * hzbH) - 1.0f, 0.0f));
        const int highX = static_cast<int>(
            std::min(std::ceil(uvMaxX * hzbW) + 1.0f, hzbW - 1.0f));
        const int highY = static_cast<int>(
            std::min(std::ceil(uvMaxY * hzbH) + 1.0f, hzbH - 1.0f));
        if (lowX > highX || lowY > highY) {
            ++outcome.inconclusive;
            continue;
        }
        float farthest = 0.0f;
        for (int y = lowY; y <= highY; ++y) {
            const float* row = hzb + static_cast<std::size_t>(y) * hzbWidth;
            for (int x = lowX; x <= highX; ++x) {
                farthest = std::max(farthest, row[x]);
            }
        }
        if (minZ > farthest + kHzbDepthBias) {
            culled[index] = 1u;
            ++outcome.culled;
        }
    }
    return outcome;
}
} // namespace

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
    if (!enabled && !occlusionCullingCpuRequested_) {
        for (FrameResources& frame : frames_) {
            frame.hzbTexture.reset();
        }
    }
    logInfo("Knob: occlusion culling request %s (pass %s)",
        enabled ? "on" : "off",
        enabled ? "on" : "off");
    return true;
}

bool Renderer::setOcclusionCullingCpu(bool enabled, std::string& error)
{
    if (enabled && msaaSamples_ != 1) {
        error = "occlusion culling CPU fallback requires MrDesc.msaa 1 "
            "(single-sample depth for the HZB snapshot).";
        return false;
    }
    if (occlusionCullingCpuRequested_ == enabled) {
        return true;
    }
    occlusionCullingCpuRequested_ = enabled;
    hzbDepthValid_ = false;
    hzbCpuKeyValid_ = false;
    hzbCpuStableFrames_ = 0u;
    hzbCpuFramesSinceReadback_ = 0u;
    clearCpuOcclusionResults();
    if (!enabled && !occlusionCullingRequested_) {
        for (FrameResources& frame : frames_) {
            frame.hzbTexture.reset();
        }
    }
    logInfo("Knob: occlusion culling CPU fallback request %s "
            "(no indirect draw, coarse group cull every %u frames)",
        enabled ? "on" : "off", kCpuOcclusionInterval);
    return true;
}

void Renderer::clearCpuOcclusionResults()
{
    hzbCpuResultsValid_ = false;
    hzbCpuCulled_.clear();
    hzbCpuCandidateGroups_ = 0u;
    hzbCpuCulledGroups_ = 0u;
    hzbCpuInconclusiveGroups_ = 0u;
    hzbCpuSkippedInstances_ = 0u;
    hzbCpuSkippedTriangles_ = 0u;
}

void Renderer::updateCpuOcclusion(FrameResources& frame,
    const glm::mat4& viewProjection, const glm::vec3& cameraPosition)
{
    if (!occlusionCullingCpuRequested_) {
        return;
    }
    const std::uint32_t boxCount = static_cast<std::uint32_t>(
        std::min<std::size_t>(hzbBoxes_.size(), kMaxHzbBoxes));
    HzbCpuKey key{};
    key.viewProjection = viewProjection;
    key.cameraPosition = cameraPosition;
    key.sceneVersion = drawListVersion_;
    key.visibilityStamp = visibilityStamp_;
    key.groupRevision = instanceGroups_.revision();
    key.width = static_cast<std::uint32_t>(std::max(targetWidth_, 0));
    key.height = static_cast<std::uint32_t>(std::max(targetHeight_, 0));
    key.boxCount = boxCount;

    bool sameKey = false;
    if (hzbCpuKeyValid_) {
        sameKey = hzbCpuKey_.sceneVersion == key.sceneVersion &&
            hzbCpuKey_.visibilityStamp == key.visibilityStamp &&
            hzbCpuKey_.groupRevision == key.groupRevision &&
            hzbCpuKey_.width == key.width &&
            hzbCpuKey_.height == key.height &&
            hzbCpuKey_.boxCount == key.boxCount &&
            std::memcmp(&hzbCpuKey_.viewProjection, &key.viewProjection,
                sizeof(glm::mat4)) == 0 &&
            std::memcmp(&hzbCpuKey_.cameraPosition, &key.cameraPosition,
                sizeof(glm::vec3)) == 0;
    }
    if (!sameKey) {
        hzbCpuKey_ = key;
        hzbCpuKeyValid_ = true;
        hzbCpuStableFrames_ = 1u;
        hzbCpuFramesSinceReadback_ = 0u;
        clearCpuOcclusionResults();
    } else if (hzbCpuStableFrames_ < 0xffffffffu) {
        ++hzbCpuStableFrames_;
    }

    const bool depthReady = hzbDepthValid_ && frame.depth && frame.hzbTexture &&
        boxCount > 0u;
    if (!depthReady) {
        clearCpuOcclusionResults();
    } else if (hzbCpuStableFrames_ >= kCpuOcclusionStableFrames &&
        hzbCpuFramesSinceReadback_ >= kCpuOcclusionInterval) {
        const std::uint32_t hzbWidth =
            (key.width + kHzbDivisor - 1u) / kHzbDivisor;
        const std::uint32_t hzbHeight =
            (key.height + kHzbDivisor - 1u) / kHzbDivisor;
        std::vector<std::uint8_t> pixels;
        std::string error;
        bool readbackOk = device_ && hzbWidth > 0u && hzbHeight > 0u &&
            device_->downloadTextureLevel(frame.hzbTexture, 0u, hzbWidth,
                hzbHeight, pixels, error) &&
            pixels.size() >=
                static_cast<std::size_t>(hzbWidth) * hzbHeight * sizeof(float);
        if (!readbackOk) {
            logWarn("M25 HZB CPU readback skipped: %s",
                error.empty() ? "empty snapshot" : error.c_str());
            clearCpuOcclusionResults();
        } else {
            hzbCpuCulled_.assign(boxCount, 0u);
            const auto outcome = cpuCullBoxes(hzbBoxes_.data(), boxCount,
                viewProjection,
                reinterpret_cast<const float*>(pixels.data()),
                hzbWidth, hzbHeight, hzbCpuCulled_.data());
            hzbCpuCandidateGroups_ = boxCount;
            hzbCpuCulledGroups_ = outcome.culled;
            hzbCpuInconclusiveGroups_ = outcome.inconclusive;
            hzbCpuSkippedInstances_ = 0u;
            hzbCpuSkippedTriangles_ = 0u;
            for (const InstanceBatch& batch : opaqueBatches_) {
                if (batch.hzbSlot < boxCount && hzbCpuCulled_[batch.hzbSlot] != 0u) {
                    hzbCpuSkippedInstances_ += batch.instanceCount;
                    hzbCpuSkippedTriangles_ +=
                        batch.instanceCount * (batch.key.indexCount / 3u);
                }
            }
            hzbCpuResultsValid_ = true;
            ++hzbCpuReadbacks_;
        }
        hzbCpuFramesSinceReadback_ = 0u;
    }

    if (hzbCpuResultsValid_) {
        ++hzbCpuAppliedFrames_;
    } else {
        // Every candidate group is drawn untested on this frame; that sum is the
        // explicit missed-cull metric the log reports.
        hzbCpuStaleFrames_ += 1u;
        hzbCpuMissedGroups_ += boxCount;
    }
    ++hzbCpuFramesSinceReadback_;
    if (boxCount > 0u || hzbCpuResultsValid_) {
        ++hzbCpuLogFrames_;
    }
    if (hzbCpuLogFrames_ >= kCpuOcclusionLogFrames) {
        hzbCpuLogFrames_ = 0u;
        logInfo("M25 HZB CPU: candidate=%u culled=%u skipped-instances=%u "
                "skipped-triangles=%u inconclusive=%u stale-frames=%u "
                "missed-groups=%u applied-frames=%u readbacks=%u",
            hzbCpuCandidateGroups_, hzbCpuCulledGroups_,
            hzbCpuSkippedInstances_, hzbCpuSkippedTriangles_,
            hzbCpuInconclusiveGroups_, hzbCpuStaleFrames_,
            hzbCpuMissedGroups_, hzbCpuAppliedFrames_, hzbCpuReadbacks_);
        hzbCpuStaleFrames_ = 0u;
        hzbCpuMissedGroups_ = 0u;
        hzbCpuAppliedFrames_ = 0u;
        hzbCpuReadbacks_ = 0u;
    }
}

bool Renderer::ensureHzbResources(std::string& error)
{
    if (!occlusionCullingActive() || !device_) {
        return true;
    }
    const bool needCull = occlusionCullingRequested_;
    if (hzbBuildPipeline_ && hzbSampler_ &&
        (!needCull ||
            (hzbCullPipeline_ && hzbBoxBuffer_ && hzbCommandBuffer_ &&
                hzbBoxTransfer_ && hzbCommandTransfer_))) {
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
    // The GPU cull stage is only created for the indirect-draw path; the CPU
    // fallback never dispatches it and never allocates the indirect buffer.
    if (needCull && !hzbCullPipeline_ &&
        !device_->createComputePipeline(
            joinPath(config_.shaderDir, "hzb_cull.compute." + extension),
            "CSMain",
            1u, 1u, 0u, 1u, 1u,
            64u, 1u, 1u,
            hzbCullPipeline_,
            error)) {
        return false;
    }
    if (needCull && !hzbBoxBuffer_) {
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
    const bool gpuCull = occlusionCullingRequested_;
    if (!occlusionCullingActive() || !hzbDepthValid_ ||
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

    if (gpuCull) {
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
            if (commandMapped) {
                SDL_UnmapGPUTransferBuffer(device_->handle(), hzbCommandTransfer_.get());
            }
            logError("SDL_MapGPUTransferBuffer failed for HZB uploads: %s",
                SDL_GetError());
            hzbDepthValid_ = false;
            return;
        }
        std::vector<shader::HzbDrawCommand> initialCommands(count);
        hzbInitialInstances_.fill(0u);
        hzbInitialTriangles_.fill(0u);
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
    }

    // Stage 1: 4x4 max reduction of this slot's previous-frame depth into HZB.
    // Both the indirect path and the CPU snapshot fallback need this level.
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

    if (!gpuCull) {
        // CPU fallback only: the snapshot is read back by updateCpuOcclusion.
        return;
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
