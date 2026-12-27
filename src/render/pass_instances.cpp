#include "render/renderer.h"

#include "core/log.h"
#include "render/pass_common.h"

#include <algorithm>
#include <cstring>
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
    instances::Group* existing = instanceGroups_.find(group);
    const std::uint32_t base = existing ? existing->base : instances::kNoGroupBase;
    const std::uint32_t capacity = existing ? existing->capacity : 0u;
    if (!instanceGroups_.destroy(group, error)) {
        return false;
    }
    if (base != instances::kNoGroupBase) {
        // The registry row is gone; release its ring region with the saved
        // bounds so the next group can reuse the span.
        instances::Group scratch;
        scratch.base = base;
        scratch.capacity = capacity;
        releaseGroupAllocation(scratch);
    }
    return true;
}

bool Renderer::setInstanceGroupTransforms(std::uint32_t group,
    const instances::Transform* instances, std::uint32_t count,
    std::string& error)
{
    if (!instanceGroups_.setTransforms(group, instances, count, error)) {
        return false;
    }
    if (instances::Group* entry = instanceGroups_.find(group)) {
        ensureGroupAllocation(*entry);
    }
    return true;
}

bool Renderer::updateInstanceGroupTransforms(std::uint32_t group,
    std::uint32_t first, const instances::Transform* instances,
    std::uint32_t count, std::string& error)
{
    if (!instanceGroups_.updateTransforms(group, first, instances, count, error)) {
        return false;
    }
    if (instances::Group* entry = instanceGroups_.find(group)) {
        if (!entry->transforms.empty() &&
            (entry->base == instances::kNoGroupBase ||
                entry->capacity < entry->transforms.size())) {
            ensureGroupAllocation(*entry);
        }
    }
    return true;
}

bool Renderer::setInstanceGroupVisible(std::uint32_t group, bool visible,
    std::string& error)
{
    return instanceGroups_.setVisible(group, visible, error);
}

// ---- M25-01: persistent instance stream + dynamic ring slots --------------

shader::SceneDrawVS Renderer::makeInstancePayload(const instances::Transform& item)
{
    const glm::mat4 model =
        glm::translate(glm::mat4(1.0f), item.translation) *
        glm::mat4_cast(item.rotation) *
        glm::scale(glm::mat4(1.0f), item.scale);
    const glm::mat4 normalTransform(
        glm::mat3(glm::transpose(glm::inverse(glm::mat3(model)))));
    shader::SceneDrawVS payload{ model, normalTransform };
    for (int channel = 0; channel < 4; ++channel) {
        payload.color[channel] = std::max(0.0f, item.color[channel]);
    }
    return payload;
}

void Renderer::resetInstanceGroupAllocator()
{
    groupBufferBase_ = instanceCapacity_;
    groupHighWater_ = 0;
    groupFreeBlocks_.clear();
    lastGroupInstanceUploadBytes_ = 0;
    lastGroupInstanceUploadRanges_ = 0;
    ++drawListVersion_;
}

void Renderer::ensureGroupAllocation(instances::Group& group)
{
    const std::uint32_t count = static_cast<std::uint32_t>(group.transforms.size());
    if (count == 0u) {
        return;
    }
    if (group.base != instances::kNoGroupBase && group.capacity >= count) {
        return;
    }
    // A new region moves the group's absolute instance base, which the draw
    // list bakes into its group batches (M25-01 cache key).
    ++drawListVersion_;
    if (group.base != instances::kNoGroupBase) {
        releaseGroupAllocation(group);
    }
    // Rounded so a growing instance count reuses the current region instead of
    // relocating on every appended batch of transforms.
    constexpr std::uint32_t kAllocUnit = 64u;
    const std::uint32_t need = ((count + kAllocUnit - 1u) / kAllocUnit) * kAllocUnit;
    std::uint32_t offset = instances::kNoGroupBase;
    for (std::size_t index = 0; index < groupFreeBlocks_.size(); ++index) {
        if (groupFreeBlocks_[index].second < need) {
            continue;
        }
        offset = groupFreeBlocks_[index].first;
        if (groupFreeBlocks_[index].second == need) {
            groupFreeBlocks_.erase(
                groupFreeBlocks_.begin() + static_cast<std::ptrdiff_t>(index));
        } else {
            groupFreeBlocks_[index].first += need;
            groupFreeBlocks_[index].second -= need;
        }
        break;
    }
    if (offset == instances::kNoGroupBase) {
        offset = groupHighWater_;
        groupHighWater_ += need;
    }
    group.base = groupBufferBase_ + offset;
    group.capacity = need;
    for (instances::SlotResidency& slot : group.slots) {
        slot.resident = 0;
        slot.dirty.clear();
        slot.dirty.setAll(count);
    }
}

void Renderer::releaseGroupAllocation(instances::Group& group)
{
    if (group.base == instances::kNoGroupBase) {
        return;
    }
    ++drawListVersion_;
    const std::uint32_t offset =
        group.base >= groupBufferBase_ ? group.base - groupBufferBase_ : groupHighWater_;
    const std::uint32_t capacity = group.capacity;
    group.base = instances::kNoGroupBase;
    group.capacity = 0;
    for (instances::SlotResidency& slot : group.slots) {
        slot.resident = 0;
        slot.dirty.clear();
    }
    if (offset >= groupHighWater_) {
        return;
    }
    auto it = groupFreeBlocks_.begin();
    while (it != groupFreeBlocks_.end() && it->first < offset) {
        ++it;
    }
    it = groupFreeBlocks_.insert(it, { offset, capacity });
    auto next = it + 1;
    if (next != groupFreeBlocks_.end() && it->first + it->second == next->first) {
        it->second += next->second;
        groupFreeBlocks_.erase(next);
    }
    if (it != groupFreeBlocks_.begin()) {
        auto previous = it - 1;
        if (previous->first + previous->second == it->first) {
            previous->second += it->second;
            groupFreeBlocks_.erase(it);
            it = previous;
        }
    }
    while (!groupFreeBlocks_.empty()) {
        auto last = groupFreeBlocks_.end() - 1;
        if (last->first + last->second != groupHighWater_) {
            break;
        }
        groupHighWater_ = last->first;
        groupFreeBlocks_.pop_back();
    }
}

bool Renderer::createGroupInstanceBuffer(
    FrameResources& frame, std::uint32_t needed, std::string& error)
{
    if (needed == 0u) {
        return true;
    }
    const Uint32 byteSize =
        needed * static_cast<Uint32>(sizeof(shader::SceneDrawVS));
    SDL_GPUBufferCreateInfo bufferInfo{};
    bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufferInfo.size = byteSize;
    SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
    if (!buffer) {
        error = "SDL_CreateGPUBuffer failed while growing the instance ring: " +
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
        error = "SDL_CreateGPUTransferBuffer failed while growing the instance ring: " +
            std::string(SDL_GetError());
        return false;
    }
    std::vector<gpu::Buffer> oldBuffers;
    std::vector<gpu::TransferBuffer> oldTransfers;
    if (frame.groupInstanceBuffer) {
        oldBuffers.push_back(std::move(frame.groupInstanceBuffer));
    }
    if (frame.groupInstanceTransfer) {
        oldTransfers.push_back(std::move(frame.groupInstanceTransfer));
    }
    frame.groupInstanceBuffer = gpu::Buffer(device_->handle(), buffer);
    frame.groupInstanceTransfer = gpu::TransferBuffer(device_->handle(), transfer);
    frame.groupInstanceCapacity = needed;
    retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));
    return true;
}

bool Renderer::ensureInstanceCapacity(std::uint32_t needed, std::string& error)
{
    if (needed <= instanceCapacity_) {
        return true;
    }
    return rebuildInstanceStreams(needed, error);
}

bool Renderer::ensureMotionDrawBuffers(std::string& error)
{
    if (!taaEnabled_ || !frames_[0].motionDrawBuffer) {
        return true;
    }
    const std::uint32_t capacity = motionDrawCapacity();
    if (frames_[0].motionDrawCapacity >= capacity) {
        return true;
    }
    const Uint32 byteSize =
        capacity * static_cast<Uint32>(sizeof(shader::MotionDrawVS));
    std::vector<gpu::Buffer> oldBuffers;
    std::vector<gpu::TransferBuffer> oldTransfers;
    for (FrameResources& frame : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        bufferInfo.size = byteSize;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = "SDL_CreateGPUBuffer failed for the motion draw stream: " +
                std::string(SDL_GetError());
            retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));
            return false;
        }
        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = byteSize;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            SDL_ReleaseGPUBuffer(device_->handle(), buffer);
            error = "SDL_CreateGPUTransferBuffer failed for the motion draw stream: " +
                std::string(SDL_GetError());
            retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));
            return false;
        }
        if (frame.motionDrawBuffer) {
            oldBuffers.push_back(std::move(frame.motionDrawBuffer));
        }
        if (frame.motionDrawTransfer) {
            oldTransfers.push_back(std::move(frame.motionDrawTransfer));
        }
        frame.motionDrawBuffer = gpu::Buffer(device_->handle(), buffer);
        frame.motionDrawTransfer = gpu::TransferBuffer(device_->handle(), transfer);
        frame.motionDrawCapacity = capacity;
    }
    retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));
    return true;
}

bool Renderer::uploadStaticInstanceData(
    SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    using Span = std::pair<std::uint32_t, std::uint32_t>;
    constexpr std::uint32_t kStride =
        static_cast<std::uint32_t>(sizeof(shader::SceneDrawVS));
    // A run of unchanged entries shorter than this is folded into the upload
    // span instead of paying another copy call.
    constexpr std::size_t kMergeGap = 64u;
    constexpr std::size_t kMaxSpans = 32u;

    const std::uint32_t count =
        static_cast<std::uint32_t>(instanceScratch_.size());
    std::vector<shader::SceneDrawVS>& shadow = sceneInstances_.shadow;
    const std::size_t oldCount = shadow.size();

    std::vector<Span> spans;
    const auto sameAt = [&](std::size_t index) {
        return index < oldCount &&
            std::memcmp(&instanceScratch_[index], &shadow[index], kStride) == 0;
    };
    std::size_t cursor = 0;
    while (cursor < count) {
        while (cursor < count && sameAt(cursor)) {
            ++cursor;
        }
        if (cursor >= count) {
            break;
        }
        const std::size_t start = cursor;
        std::size_t last = cursor + 1u;
        std::size_t scan = cursor + 1u;
        while (scan < count) {
            if (!sameAt(scan)) {
                ++scan;
                last = scan;
                continue;
            }
            std::size_t run = scan;
            while (run < count && sameAt(run)) {
                ++run;
            }
            if (run - scan >= kMergeGap || run >= count) {
                break;
            }
            scan = run;
        }
        spans.emplace_back(
            static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(last));
        cursor = scan;
    }
    if (spans.size() > kMaxSpans) {
        // Bound the number of copy calls: one enclosing span covers every diff.
        const std::uint32_t end = spans.back().second;
        spans.resize(1u);
        spans[0].second = end;
    }

    if (spans.empty()) {
        if (shadow.size() != count) {
            shadow.resize(count);
        }
        if (lastStaticInstanceUploadBytes_ != 0u ||
            lastStaticInstanceUploadRanges_ != 0u) {
            logInfo("Instance stream: static upload idle (0 B of %u instance slot(s) cached)",
                count);
            lastStaticInstanceUploadBytes_ = 0u;
            lastStaticInstanceUploadRanges_ = 0u;
        }
        return true;
    }

    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(), frame.instanceTransfer.get(), false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the instance stream: %s",
            SDL_GetError());
        return false;
    }
    auto* bytes = static_cast<std::uint8_t*>(mapped);
    for (const Span& span : spans) {
        const std::uint32_t length = span.second - span.first;
        std::memcpy(bytes + static_cast<std::size_t>(span.first) * kStride,
            &instanceScratch_[span.first],
            static_cast<std::size_t>(length) * kStride);
    }
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.instanceTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the instance stream: %s",
            SDL_GetError());
        return false;
    }
    std::uint32_t uploadedBytes = 0u;
    for (const Span& span : spans) {
        const Uint32 offset = span.first * kStride;
        const Uint32 length = (span.second - span.first) * kStride;
        SDL_GPUTransferBufferLocation source{};
        source.transfer_buffer = frame.instanceTransfer.get();
        source.offset = offset;
        SDL_GPUBufferRegion destination{};
        destination.buffer = sceneInstances_.buffer.get();
        destination.offset = offset;
        destination.size = length;
        SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
        uploadedBytes += length;
    }
    SDL_EndGPUCopyPass(copyPass);

    shadow.resize(count);
    for (const Span& span : spans) {
        std::memcpy(&shadow[span.first], &instanceScratch_[span.first],
            static_cast<std::size_t>(span.second - span.first) * kStride);
    }
    const std::uint32_t ranges = static_cast<std::uint32_t>(spans.size());
    if (uploadedBytes != lastStaticInstanceUploadBytes_ ||
        ranges != lastStaticInstanceUploadRanges_) {
        logInfo("Instance stream: static upload %u B in %u range(s) of %u instance slot(s)",
            uploadedBytes, ranges, count);
        lastStaticInstanceUploadBytes_ = uploadedBytes;
        lastStaticInstanceUploadRanges_ = ranges;
    }
    return true;
}

bool Renderer::uploadGroupInstanceData(
    SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    const std::size_t slotIndex =
        static_cast<std::size_t>(&frame - frames_.data());
    if (slotIndex >= instances::kInstanceSlots) {
        return true;
    }
    struct WorkGroup
    {
        instances::Group* group = nullptr;
        std::uint32_t count = 0;
        std::uint32_t spanCount = 0;
        SkinPaletteDirty::Span spans[SkinPaletteDirty::kMaxSpans]{};
    };

    // Every group with transforms owns a stable region in both ring slots.
    std::uint32_t residentGroups = 0;
    for (const auto& entry : instanceGroups_.groups()) {
        instances::Group* group = instanceGroups_.find(entry.first);
        if (!group || group->transforms.empty()) {
            continue;
        }
        ++residentGroups;
        if (group->base == instances::kNoGroupBase ||
            group->capacity < group->transforms.size()) {
            ensureGroupAllocation(*group);
        }
    }

    const std::uint32_t needed = groupBufferBase_ + groupHighWater_;
    if (needed > frame.groupInstanceCapacity) {
        std::string error;
        if (!createGroupInstanceBuffer(frame, needed, error)) {
            logError("%s", error.c_str());
            return false;
        }
        // A fresh ring slot holds nothing: every region re-uploads in full.
        for (const auto& entry : instanceGroups_.groups()) {
            instances::Group* group = instanceGroups_.find(entry.first);
            if (!group || group->base == instances::kNoGroupBase) {
                continue;
            }
            instances::SlotResidency& slot = group->slots[slotIndex];
            slot.resident = 0u;
            slot.dirty.clear();
            slot.dirty.setAll(static_cast<std::uint32_t>(group->transforms.size()));
        }
    }

    std::vector<WorkGroup> work;
    for (const auto& entry : instanceGroups_.groups()) {
        instances::Group* group = instanceGroups_.find(entry.first);
        if (!group || group->transforms.empty() ||
            group->base == instances::kNoGroupBase) {
            continue;
        }
        const std::uint32_t count =
            static_cast<std::uint32_t>(group->transforms.size());
        instances::SlotResidency& slot = group->slots[slotIndex];
        slot.dirty.clampTo(count);
        if (slot.resident != count && slot.dirty.empty()) {
            // Count moved without spans (buffer was recreated under the slot or
            // a shrink raced the recorded edits): take the conservative range.
            slot.dirty.setAll(count);
        }
        if (slot.dirty.empty()) {
            continue;
        }
        WorkGroup item;
        item.group = group;
        item.count = count;
        item.spanCount = slot.dirty.spanCount();
        for (std::uint32_t index = 0; index < item.spanCount; ++index) {
            item.spans[index] = slot.dirty.spanAt(index);
        }
        work.push_back(item);
    }

    if (work.empty()) {
        if (lastGroupInstanceUploadBytes_ != 0u ||
            lastGroupInstanceUploadRanges_ != 0u) {
            logInfo("Instance stream: group upload idle (0 B, %u group(s) across %u ring slot(s))",
                residentGroups, instances::kInstanceSlots);
            lastGroupInstanceUploadBytes_ = 0u;
            lastGroupInstanceUploadRanges_ = 0u;
        }
        return true;
    }
    if (residentGroups == 0u || !frame.groupInstanceBuffer ||
        !frame.groupInstanceTransfer) {
        return true;
    }

    constexpr std::uint32_t kStride =
        static_cast<std::uint32_t>(sizeof(shader::SceneDrawVS));
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(), frame.groupInstanceTransfer.get(), false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the instance ring: %s",
            SDL_GetError());
        return false;
    }
    auto* bytes = static_cast<std::uint8_t*>(mapped);
    for (const WorkGroup& item : work) {
        for (std::uint32_t index = 0; index < item.spanCount; ++index) {
            const std::uint32_t first = item.spans[index].first;
            const std::uint32_t end = item.spans[index].end;
            std::uint8_t* destination = bytes +
                static_cast<std::size_t>(item.group->base + first) * kStride;
            for (std::uint32_t instance = first; instance < end; ++instance) {
                const shader::SceneDrawVS payload =
                    makeInstancePayload(item.group->transforms[instance]);
                std::memcpy(destination +
                        static_cast<std::size_t>(instance - first) * kStride,
                    &payload, kStride);
            }
        }
    }
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.groupInstanceTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the instance ring: %s",
            SDL_GetError());
        return false;
    }
    std::uint32_t uploadedBytes = 0u;
    std::uint32_t uploadedRanges = 0u;
    for (const WorkGroup& item : work) {
        for (std::uint32_t index = 0; index < item.spanCount; ++index) {
            const std::uint32_t first = item.spans[index].first;
            const std::uint32_t end = item.spans[index].end;
            const Uint32 offset = (item.group->base + first) * kStride;
            const Uint32 length = (end - first) * kStride;
            SDL_GPUTransferBufferLocation source{};
            source.transfer_buffer = frame.groupInstanceTransfer.get();
            source.offset = offset;
            SDL_GPUBufferRegion destination{};
            destination.buffer = frame.groupInstanceBuffer.get();
            destination.offset = offset;
            destination.size = length;
            SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
            uploadedBytes += length;
            ++uploadedRanges;
        }
    }
    SDL_EndGPUCopyPass(copyPass);

    for (WorkGroup& item : work) {
        instances::SlotResidency& slot = item.group->slots[slotIndex];
        slot.dirty.clear();
        slot.resident = item.count;
    }
    if (uploadedBytes != lastGroupInstanceUploadBytes_ ||
        uploadedRanges != lastGroupInstanceUploadRanges_) {
        logInfo("Instance stream: group upload %u B in %u range(s) across %zu group(s) (ring slot %zu of %u)",
            uploadedBytes, uploadedRanges, work.size(), slotIndex,
            instances::kInstanceSlots);
        lastGroupInstanceUploadBytes_ = uploadedBytes;
        lastGroupInstanceUploadRanges_ = uploadedRanges;
    }
    return true;
}

} // namespace mr
