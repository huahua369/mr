#pragma once

#include <glm/glm.hpp>

#include <cmath>

namespace mr::asset {

// KHR_texture_transform values before they reach the material uniform. The
// spec's uv' = offset + R(rotation) * diag(scale) * uv is kept in that order so
// the CPU reference and the shader agree.
struct TextureTransform
{
    glm::vec2 offset{ 0.0f };
    glm::vec2 scale{ 1.0f };
    float rotation = 0.0f;
};

inline glm::mat2 textureTransformMatrix(const TextureTransform& transform)
{
    const float cosine = std::cos(transform.rotation);
    const float sine = std::sin(transform.rotation);
    return glm::mat2(
        glm::vec2(cosine * transform.scale.x, sine * transform.scale.x),
        glm::vec2(-sine * transform.scale.y, cosine * transform.scale.y));
}

inline glm::vec2 applyTextureTransform(const TextureTransform& transform, glm::vec2 uv)
{
    return textureTransformMatrix(transform) * uv + transform.offset;
}

inline bool isIdentity(const TextureTransform& transform)
{
    return transform.offset == glm::vec2(0.0f) &&
        transform.scale == glm::vec2(1.0f) &&
        transform.rotation == 0.0f;
}

// Returns false for a zero-area transform. Callers keep the untransformed
// tangent frame in that case; the shader mirrors this guard.
inline bool inverseTextureTransformMatrix(const TextureTransform& transform, glm::mat2& inverse)
{
    const glm::mat2 matrix = textureTransformMatrix(transform);
    const float determinant = glm::determinant(matrix);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-8f) {
        return false;
    }
    inverse = glm::inverse(matrix);
    return true;
}

}
