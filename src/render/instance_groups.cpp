#include "render/instance_groups.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mr::instances {

namespace {

bool finiteVec(glm::vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finiteVec(glm::vec4 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) &&
        std::isfinite(v.z) && std::isfinite(v.w);
}

void markAllSlots(Group& group, std::uint32_t count)
{
    for (SlotResidency& slot : group.slots) {
        slot.dirty.clear();
        slot.dirty.setAll(count);
    }
}

void markSlotRange(Group& group, std::uint32_t first, std::uint32_t count)
{
    if (count == 0u) {
        return;
    }
    for (SlotResidency& slot : group.slots) {
        slot.dirty.include(first, first + count);
    }
}

} // namespace

void Registry::clear()
{
    groups_.clear();
    nextId_ = 1u;
    totalMaxInstances_ = 0;
    ++revision_;
}

bool Registry::validateTransform(const Transform& transform, Transform& out,
    std::string& error)
{
    if (!finiteVec(transform.translation) || !finiteVec(transform.scale) ||
        !finiteVec(transform.color)) {
        error = "instance transform contains a non-finite component.";
        return false;
    }
    const glm::quat q = transform.rotation;
    if (!std::isfinite(q.x) || !std::isfinite(q.y) ||
        !std::isfinite(q.z) || !std::isfinite(q.w)) {
        error = "instance rotation contains a non-finite component.";
        return false;
    }
    if (glm::dot(q, q) <= 1.0e-12f) {
        error = "instance rotation magnitude must exceed 1e-6.";
        return false;
    }
    out = transform;
    out.rotation = glm::normalize(q);
    out.color = glm::max(out.color, glm::vec4(0.0f));
    return true;
}

bool Registry::create(const GroupDesc& desc,
    const std::vector<std::uint32_t>& prototypePrimitives,
    glm::vec3 boundsMin, glm::vec3 boundsMax,
    std::uint32_t& outId, std::string& error)
{
    if (desc.flags != 0u) {
        error = "instance group flags must be zero in v1.";
        return false;
    }
    if (desc.maxInstances < 1u || desc.maxInstances > kMaxInstancesPerGroup) {
        error = "max_instances must lie in [1, 65536].";
        return false;
    }
    if (groups_.size() >= kMaxGroups) {
        error = "the instance group table is full (64 groups).";
        return false;
    }
    if (totalMaxInstances_ > kTotalMaxInstances - desc.maxInstances) {
        error = "the total instance capacity exceeds MR_INSTANCE_GROUP_TOTAL_MAX (262144).";
        return false;
    }
    Group group;
    group.id = nextId_;
    group.prototype = desc.prototype;
    group.maxInstances = desc.maxInstances;
    group.flags = desc.flags;
    group.primitives = prototypePrimitives;
    group.boundsMin = boundsMin;
    group.boundsMax = boundsMax;
    groups_.emplace(group.id, std::move(group));
    ++nextId_;
    totalMaxInstances_ += desc.maxInstances;
    ++revision_;
    outId = group.id;
    return true;
}

bool Registry::destroy(std::uint32_t id, std::string& error)
{
    const auto it = groups_.find(id);
    if (it == groups_.end()) {
        error = "unknown instance group.";
        return false;
    }
    totalMaxInstances_ -= it->second.maxInstances;
    groups_.erase(it);
    ++revision_;
    return true;
}

Group* Registry::find(std::uint32_t id)
{
    const auto it = groups_.find(id);
    return it == groups_.end() ? nullptr : &it->second;
}

const Group* Registry::find(std::uint32_t id) const
{
    const auto it = groups_.find(id);
    return it == groups_.end() ? nullptr : &it->second;
}

bool Registry::setTransforms(std::uint32_t id, const Transform* instances,
    std::uint32_t count, std::string& error)
{
    Group* group = find(id);
    if (!group) {
        error = "unknown instance group.";
        return false;
    }
    if (count > group->maxInstances) {
        error = "instance count exceeds the group's max_instances.";
        return false;
    }
    if (count > 0u && !instances) {
        error = "instances must not be null when count is non-zero.";
        return false;
    }
    std::vector<Transform> clean;
    clean.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        Transform validated{};
        if (!validateTransform(instances[index], validated, error)) {
            return false;
        }
        clean.push_back(validated);
    }
    group->transforms = std::move(clean);
    markAllSlots(*group, count);
    ++revision_;
    return true;
}

bool Registry::updateTransforms(std::uint32_t id, std::uint32_t first,
    const Transform* instances, std::uint32_t count, std::string& error)
{
    Group* group = find(id);
    if (!group) {
        error = "unknown instance group.";
        return false;
    }
    if (count > 0u && !instances) {
        error = "instances must not be null when count is non-zero.";
        return false;
    }
    if (first > group->transforms.size() ||
        count > group->transforms.size() - first) {
        error = "first + count is past the current instance count.";
        return false;
    }
    std::vector<Transform> clean;
    clean.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        Transform validated{};
        if (!validateTransform(instances[index], validated, error)) {
            return false;
        }
        clean.push_back(validated);
    }
    for (std::uint32_t index = 0; index < count; ++index) {
        group->transforms[first + index] = clean[index];
    }
    markSlotRange(*group, first, count);
    if (count > 0u) {
        ++revision_;
    }
    return true;
}

bool Registry::setVisible(std::uint32_t id, bool visible, std::string& error)
{
    Group* group = find(id);
    if (!group) {
        error = "unknown instance group.";
        return false;
    }
    group->visible = visible;
    ++revision_;
    return true;
}

} // namespace mr::instances
