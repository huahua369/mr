#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "render/skin_palette_dirty.h"

namespace mr::instances {

// M25 frozen limits (docs/m21-m27-freeze.md §6.1).
constexpr std::uint32_t kMaxInstancesPerGroup = 65536u;
constexpr std::uint32_t kMaxGroups = 64u;
constexpr std::uint32_t kTotalMaxInstances = 262144u;
constexpr std::uint32_t kTransformStride = 56u;
// Frames in flight whose dynamic instance ring slots track their own
// residency for an instance group (M25-01).
constexpr std::uint32_t kInstanceSlots = 2u;
constexpr std::uint32_t kNoGroupBase = 0xffffffffu;

struct GroupDesc
{
    std::uint32_t prototype = 0;
    std::uint32_t maxInstances = 0;
    std::uint32_t flags = 0;
};

// Pinned to MrInstanceTransform: translation 0, rotation 12, scale 28, color 40.
struct Transform
{
    glm::vec3 translation{ 0.0f };
    glm::quat rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
    glm::vec3 scale{ 1.0f };
    glm::vec4 color{ 1.0f };
};
static_assert(sizeof(Transform) == kTransformStride,
    "mr::instances::Transform drifted from 56 B");

// Residency of one instance group inside one frame-in-flight dynamic slot
// (M25-01). `dirty` holds group-local instance spans that the slot has not
// uploaded yet; `resident` is the leading count the slot already carries.
struct SlotResidency
{
    mr::SkinPaletteDirty dirty;
    std::uint32_t resident = 0;
};

struct Group
{
    std::uint32_t id = 0;
    std::uint32_t prototype = 0;
    std::uint32_t maxInstances = 0;
    std::uint32_t flags = 0;
    std::vector<std::uint32_t> primitives;
    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };
    std::vector<Transform> transforms;
    std::array<SlotResidency, kInstanceSlots> slots;
    // First instance index inside the renderer's dynamic instance ring buffer;
    // kNoGroupBase until a region is allocated for the group.
    std::uint32_t base = kNoGroupBase;
    // Instance slots reserved at `base` (>= transforms.size()).
    std::uint32_t capacity = 0;
    bool visible = true;
};

// Pure CPU registry for instance groups. The renderer snapshots the prototype's
// own static primitives at create() and owns the GPU buffer upload.
class Registry
{
public:
    void clear();

    bool create(const GroupDesc& desc,
        const std::vector<std::uint32_t>& prototypePrimitives,
        glm::vec3 boundsMin, glm::vec3 boundsMax,
        std::uint32_t& outId, std::string& error);
    bool destroy(std::uint32_t id, std::string& error);
    Group* find(std::uint32_t id);
    const Group* find(std::uint32_t id) const;
    const std::unordered_map<std::uint32_t, Group>& groups() const
    {
        return groups_;
    }
    std::uint32_t totalMaxInstances() const { return totalMaxInstances_; }
    // Bumped by every successful state change (M25-01 draw-list cache key):
    // visibility, membership, transforms and group visibility all feed the
    // cached draw list, so one monotonic stamp covers the whole registry.
    std::uint64_t revision() const { return revision_; }

    bool setTransforms(std::uint32_t id, const Transform* instances,
        std::uint32_t count, std::string& error);
    bool updateTransforms(std::uint32_t id, std::uint32_t first,
        const Transform* instances, std::uint32_t count, std::string& error);
    bool setVisible(std::uint32_t id, bool visible, std::string& error);

    static bool validateTransform(const Transform& transform, Transform& out,
        std::string& error);

private:
    std::unordered_map<std::uint32_t, Group> groups_;
    std::uint32_t nextId_ = 1u;
    std::uint32_t totalMaxInstances_ = 0;
    std::uint64_t revision_ = 0;
};

} // namespace mr::instances
