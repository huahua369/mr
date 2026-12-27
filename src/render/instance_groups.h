#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace mr::instances {

// M25 frozen limits (docs/m21-m27-freeze.md §6.1).
constexpr std::uint32_t kMaxInstancesPerGroup = 65536u;
constexpr std::uint32_t kMaxGroups = 64u;
constexpr std::uint32_t kTotalMaxInstances = 262144u;
constexpr std::uint32_t kTransformStride = 56u;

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

struct DirtyRange
{
    std::uint32_t first = 0;
    std::uint32_t count = 0;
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
    std::vector<DirtyRange> dirty;
    bool visible = true;
    // Number of instances already resident in the frame's instance buffer.
    // A slot with fewer resident instances than transforms uploads the tail.
    std::uint32_t residentCount = 0;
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
};

} // namespace mr::instances
