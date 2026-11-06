#pragma once

#include "asset/gltf.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace mr::pick {

// A leaf stops here. Four triangles is where a further split costs more nodes
// than it saves: these queries run once per click, so a host pays for the
// build at load and for the traversal per query, and neither wants a node
// count that tracks the triangle count one to one.
inline constexpr std::uint32_t kLeafTriangles = 4u;

// One node of the hierarchy. Internal nodes name two children and carry no
// triangles, leaves carry a range of them and no children. Both kinds sit in
// one flat array so a query walks indices instead of chasing pointers through
// a vector that a later build may reallocate.
struct Node
{
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t left = 0;
    std::uint32_t right = 0;

    bool leaf() const
    {
        return count != 0u;
    }
};

// The nearest triangle a ray crosses, in the space the hierarchy lives in.
struct TriangleHit
{
    // Ordinal inside the primitive's own index range, so
    // first_index + triangle * 3 is the first index of that triangle.
    std::uint32_t triangle = 0;
    // The hierarchy's own ordinal for the same face. It is what corners() reads
    // to get the vertex slots, and it differs from `triangle` only when a
    // degenerate triangle was dropped during the build.
    std::uint32_t face = 0;
    float t = 0.0f;
    // The x and y weights; the third is 1 - x - y.
    glm::vec2 barycentric{0.0f};
};

// Triangle hierarchy over one primitive's bind-pose vertices, in that
// primitive's local space.
//
// Local space is what makes the hierarchy cheap to keep: a query maps the world
// ray through the primitive's current transform instead of re-baking anything
// when a node moves, and an affine map sends the world ray onto the local one
// with a positive scale, so the earliest local hit is the earliest world hit.
class Geometry
{
public:
    // Builds over `indexCount` indices from `firstIndex` of the flat scene
    // arrays. Corner slots are kept as Scene::vertices indices so a hit can read
    // normal and uv from the same record the shader samples. A triangle whose
    // corners fall outside the vertex array is left out rather than clamped --
    // inventing a corner would report a surface the asset does not have.
    void build(const std::vector<asset::Vertex>& vertices,
        const std::vector<std::uint32_t>& indices,
        std::uint32_t firstIndex,
        std::uint32_t indexCount)
    {
        nodes_.clear();
        listing_.clear();
        faceOf_.clear();
        corners_.clear();
        positions_.clear();
        boundsMin_.clear();
        boundsMax_.clear();
        centroids_.clear();
        triangles_ = 0u;

        const std::size_t declared = indexCount / 3u;
        positions_.reserve(declared * 3u);
        corners_.reserve(declared * 3u);
        for (std::size_t face = 0; face < declared; ++face) {
            glm::uvec3 corner{};
            bool usable = true;
            for (std::uint32_t step = 0; step < 3u; ++step) {
                const std::size_t slot = static_cast<std::size_t>(firstIndex) + face * 3u + step;
                usable = usable && slot < indices.size();
                if (!usable) {
                    break;
                }
                corner[step] = indices[slot];
                usable = usable && static_cast<std::size_t>(corner[step]) < vertices.size();
            }
            if (!usable) {
                continue;
            }
            const glm::vec3 a = vertices[corner[0]].position;
            const glm::vec3 b = vertices[corner[1]].position;
            const glm::vec3 c = vertices[corner[2]].position;
            for (std::uint32_t step = 0; step < 3u; ++step) {
                corners_.push_back(corner[step]);
                positions_.push_back(step == 0u ? a : (step == 1u ? b : c));
            }
            boundsMin_.push_back(glm::min(a, glm::min(b, c)));
            boundsMax_.push_back(glm::max(a, glm::max(b, c)));
            centroids_.push_back((a + b + c) * (1.0f / 3.0f));
            faceOf_.push_back(static_cast<std::uint32_t>(face));
            ++triangles_;
        }

        if (triangles_ == 0u) {
            return;
        }
        std::vector<std::uint32_t> order(triangles_);
        for (std::size_t face = 0; face < order.size(); ++face) {
            order[face] = static_cast<std::uint32_t>(face);
        }
        // Two nodes per split is the bound, and the reserve keeps the recursion
        // below from moving the array while it writes links by index.
        nodes_.reserve(triangles_ * 2u);
        buildNode(order, 0u, triangles_);
        listing_ = std::move(order);
    }

    bool empty() const
    {
        return nodes_.empty();
    }

    std::size_t triangleCount() const
    {
        return triangles_;
    }

    // The three Scene::vertices slots of one stored triangle.
    void corners(std::size_t triangle, glm::uvec3& out) const
    {
        out[0] = corners_[triangle * 3u];
        out[1] = corners_[triangle * 3u + 1u];
        out[2] = corners_[triangle * 3u + 2u];
    }

    // Nearest forward hit along origin + direction * t. Back faces count: a
    // picker that hides them cannot select the inside of a closed surface, and
    // an editor that clicks a cube and gets nothing cannot act on the answer.
    bool ray(const glm::vec3& origin, const glm::vec3& direction, TriangleHit& out) const
    {
        if (nodes_.empty()) {
            return false;
        }
        float best = std::numeric_limits<float>::infinity();
        std::size_t bestTriangle = 0u;
        glm::vec2 bestBarycentric{};

        // A median split is at most log2(triangle count) deep, so 64 entries
        // cover any hierarchy build() can produce; both children are pushed
        // together, which is the worst case per level.
        std::uint32_t stack[64];
        std::size_t depth = 0u;
        stack[depth++] = 0u;
        while (depth != 0u) {
            const Node& node = nodes_[stack[--depth]];
            float tMin = 0.0f;
            float tMax = best;
            if (!slab(node.boundsMin, node.boundsMax, origin, direction, tMin, tMax)) {
                continue;
            }
            if (node.leaf()) {
                for (std::uint32_t step = 0; step < node.count; ++step) {
                    const std::uint32_t face = listing_[node.first + step];
                    TriangleHit candidate{};
                    if (faceTriangle(face, origin, direction, candidate) && candidate.t < best) {
                        best = candidate.t;
                        bestTriangle = face;
                        bestBarycentric = candidate.barycentric;
                    }
                }
                continue;
            }
            stack[depth++] = node.left;
            stack[depth++] = node.right;
        }

        if (best == std::numeric_limits<float>::infinity()) {
            return false;
        }
        out.triangle = faceOf_[bestTriangle];
        out.face = static_cast<std::uint32_t>(bestTriangle);
        out.t = best;
        out.barycentric = bestBarycentric;
        return true;
    }

private:
    // Returns the slot of the node it built. The reference to a parent cannot
    // outlive the recursion under it, because the children push and may move
    // the array -- links are written by index afterwards.
    std::uint32_t buildNode(std::vector<std::uint32_t>& order, std::size_t begin, std::size_t end)
    {
        const std::uint32_t slot = static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back(Node{});

        const std::uint32_t firstFace = order[begin];
        glm::vec3 boundsMin = boundsMin_[firstFace];
        glm::vec3 boundsMax = boundsMax_[firstFace];
        glm::vec3 centroidMin = centroids_[firstFace];
        glm::vec3 centroidMax = centroids_[firstFace];
        for (std::size_t step = begin + 1u; step < end; ++step) {
            const std::uint32_t face = order[step];
            boundsMin = glm::min(boundsMin, boundsMin_[face]);
            boundsMax = glm::max(boundsMax, boundsMax_[face]);
            centroidMin = glm::min(centroidMin, centroids_[face]);
            centroidMax = glm::max(centroidMax, centroids_[face]);
        }
        nodes_[slot].boundsMin = boundsMin;
        nodes_[slot].boundsMax = boundsMax;

        const std::size_t count = end - begin;
        if (count <= kLeafTriangles) {
            nodes_[slot].first = static_cast<std::uint32_t>(begin);
            nodes_[slot].count = static_cast<std::uint32_t>(count);
            return slot;
        }

        // Median split of the longest centroid axis. Splits stay on centroid
        // order because a range of triangle indices is what a leaf publishes,
        // and nth_element leaves the two halves in the same two ranges for the
        // rest of the build.
        const glm::vec3 extent = centroidMax - centroidMin;
        std::uint32_t axis = 0u;
        if (extent.y > extent.x && extent.y >= extent.z) {
            axis = 1u;
        } else if (extent.z > extent.x && extent.z > extent.y) {
            axis = 2u;
        }
        const std::size_t middle = begin + count / 2u;
        std::nth_element(
            order.begin() + static_cast<std::ptrdiff_t>(begin),
            order.begin() + static_cast<std::ptrdiff_t>(middle),
            order.begin() + static_cast<std::ptrdiff_t>(end),
            [&](std::uint32_t a, std::uint32_t b) {
                return centroids_[a][axis] < centroids_[b][axis];
            });

        nodes_[slot].left = buildNode(order, begin, middle);
        nodes_[slot].right = buildNode(order, middle, end);
        return slot;
    }

    bool faceTriangle(
        std::size_t face,
        const glm::vec3& origin,
        const glm::vec3& direction,
        TriangleHit& out) const
    {
        const glm::vec3& a = positions_[face * 3u];
        const glm::vec3& b = positions_[face * 3u + 1u];
        const glm::vec3& c = positions_[face * 3u + 2u];

        const glm::vec3 edge1 = b - a;
        const glm::vec3 edge2 = c - a;
        const glm::vec3 crossed = glm::cross(direction, edge2);
        const float determinant = glm::dot(edge1, crossed);
        if (std::abs(determinant) < 1.0e-8f) {
            return false;
        }
        const float inverse = 1.0f / determinant;
        const glm::vec3 toTriangle = origin - a;
        const float u = glm::dot(toTriangle, crossed) * inverse;
        if (u < 0.0f || u > 1.0f) {
            return false;
        }
        const glm::vec3 projected = glm::cross(toTriangle, edge1);
        const float v = glm::dot(direction, projected) * inverse;
        if (v < 0.0f || u + v > 1.0f) {
            return false;
        }
        const float t = glm::dot(edge2, projected) * inverse;
        if (t < 0.0f) {
            return false;
        }
        out.t = t;
        out.barycentric = glm::vec2(u, v);
        return true;
    }

    // Slab test against one box, narrowing [tMin, tMax] rather than starting it
    // at zero so a caller that already has a nearer hit prunes past it.
    static bool slab(
        const glm::vec3& boundsMin,
        const glm::vec3& boundsMax,
        const glm::vec3& origin,
        const glm::vec3& direction,
        float& tMin,
        float& tMax)
    {
        for (std::uint32_t axis = 0; axis < 3u; ++axis) {
            // A zero component divides to +/- infinity, which is the interval
            // an axis-aligned ray has on that axis; the parallel-inside case
            // falls out of the same arithmetic because the numerator is zero.
            const float inverse = 1.0f / direction[axis];
            float near = (boundsMin[axis] - origin[axis]) * inverse;
            float far = (boundsMax[axis] - origin[axis]) * inverse;
            if (near > far) {
                std::swap(near, far);
            }
            if (near > tMin) {
                tMin = near;
            }
            if (far < tMax) {
                tMax = far;
            }
            if (tMin > tMax) {
                return false;
            }
        }
        return true;
    }

    std::vector<Node> nodes_;
    // Leaf ranges index this, and it is the order array after every split:
    // a split only permutes inside its own range, so a leaf's range stays
    // whatever the recursion left in it.
    std::vector<std::uint32_t> listing_;
    // Stored triangle ordinal -> triangle ordinal in the index range, so a
    // dropped degenerate triangle cannot shift the numbering a host sees.
    std::vector<std::uint32_t> faceOf_;
    std::vector<std::uint32_t> corners_;
    std::vector<glm::vec3> positions_;
    std::vector<glm::vec3> boundsMin_;
    std::vector<glm::vec3> boundsMax_;
    std::vector<glm::vec3> centroids_;
    std::size_t triangles_ = 0u;
};

}
