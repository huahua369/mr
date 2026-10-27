#pragma once

#include <glm/glm.hpp>

#include <array>

namespace mr {

struct Frustum
{
    glm::vec4 planes[6];

    // NDC corners of a view-projection, index bits 0/1/2 = +x/+y/+far.
    // z uses the zero-to-one depth range this renderer uses.
    static std::array<glm::vec3, 8> worldCorners(const glm::mat4& inverseViewProjection)
    {
        std::array<glm::vec3, 8> corners{};
        for (std::uint32_t index = 0; index < corners.size(); ++index) {
            const float x = (index & 1u) ? 1.0f : -1.0f;
            const float y = (index & 2u) ? 1.0f : -1.0f;
            const float z = (index & 4u) ? 1.0f : 0.0f;
            const glm::vec4 world = inverseViewProjection * glm::vec4(x, y, z, 1.0f);
            corners[index] = glm::vec3(world) / world.w;
        }
        return corners;
    }

    void fromViewProjection(const glm::mat4& matrix)
    {
        const glm::vec4 row0(matrix[0][0], matrix[1][0], matrix[2][0], matrix[3][0]);
        const glm::vec4 row1(matrix[0][1], matrix[1][1], matrix[2][1], matrix[3][1]);
        const glm::vec4 row2(matrix[0][2], matrix[1][2], matrix[2][2], matrix[3][2]);
        const glm::vec4 row3(matrix[0][3], matrix[1][3], matrix[2][3], matrix[3][3]);

        planes[0] = row3 + row0;
        planes[1] = row3 - row0;
        planes[2] = row3 + row1;
        planes[3] = row3 - row1;
        planes[4] = row2;
        planes[5] = row3 - row2;

        for (glm::vec4& plane : planes) {
            const float length = glm::length(glm::vec3(plane));
            if (length > 0.0f) {
                plane /= length;
            }
        }
    }

    bool intersects(const glm::vec3& boundsMin, const glm::vec3& boundsMax) const
    {
        for (const glm::vec4& plane : planes) {
            const glm::vec3 positive(
                plane.x >= 0.0f ? boundsMax.x : boundsMin.x,
                plane.y >= 0.0f ? boundsMax.y : boundsMin.y,
                plane.z >= 0.0f ? boundsMax.z : boundsMin.z);
            if (glm::dot(glm::vec3(plane), positive) + plane.w < 0.0f) {
                return false;
            }
        }
        return true;
    }
};

}
