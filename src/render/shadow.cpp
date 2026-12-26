#include "render/shadow.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace mr::shadow {

namespace {

glm::vec3 normalizedLightDirection(const glm::vec3& lightDirection)
{
    const float length = glm::length(lightDirection);
    if (!std::isfinite(length) || length < 1.0e-6f) {
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }
    return lightDirection / length;
}

glm::vec3 stableUp(const glm::vec3& direction)
{
    return std::abs(direction.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
}

float sanitizedMapSize(std::uint32_t mapSize)
{
    return static_cast<float>(std::max(mapSize, kMinShadowMapSize));
}

}

std::uint32_t sanitizeCascadeCount(std::uint32_t count)
{
    return std::clamp(count, 1u, kMaxCascades);
}

float sanitizeLambda(float lambda)
{
    return std::isfinite(lambda) ? std::clamp(lambda, 0.0f, 1.0f) : 0.5f;
}

float sanitizeBlend(float blend)
{
    return std::isfinite(blend) ? std::clamp(blend, 0.0f, 0.5f) : 0.0f;
}

CameraFrustum makeCameraFrustum(const glm::mat4& view, const glm::mat4& projection, float nearZ, float farZ)
{
    CameraFrustum camera{};
    camera.inverseView = glm::inverse(view);
    camera.nearZ = std::max(nearZ, kMinNear);
    camera.farZ = std::max(farZ, camera.nearZ + 1.0e-4f);
    // A symmetric perspective matrix carries 1/(aspect*tan(fov/2)) in [0][0]
    // and 1/tan(fov/2) in [1][1]; the slice corners only need the slopes.
    const float p00 = projection[0][0];
    const float p11 = projection[1][1];
    camera.tanHalfFovX = (std::isfinite(p00) && std::abs(p00) > 1.0e-6f) ? std::abs(1.0f / p00) : 0.0f;
    camera.tanHalfFovY = (std::isfinite(p11) && std::abs(p11) > 1.0e-6f) ? std::abs(1.0f / p11) : 0.0f;
    return camera;
}

std::array<float, kMaxCascades + 1> computeSplitDepths(
    float nearZ, float farZ, std::uint32_t count, float lambda, float maxDistance)
{
    std::array<float, kMaxCascades + 1> splits{};
    const std::uint32_t cascades = sanitizeCascadeCount(count);
    const float nearValue = std::max(nearZ, kMinNear);
    float farValue = std::max(farZ, nearValue + 1.0e-4f);
    if (std::isfinite(maxDistance) && maxDistance > 0.0f) {
        farValue = std::clamp(maxDistance, nearValue + 1.0e-4f, farValue);
    }

    const float mix = sanitizeLambda(lambda);
    const float ratio = farValue / nearValue;
    float previous = nearValue;
    for (std::uint32_t index = 0; index < cascades; ++index) {
        const float t = static_cast<float>(index + 1) / static_cast<float>(cascades);
        const float uniform = nearValue + (farValue - nearValue) * t;
        const float logarithmic = nearValue * std::pow(ratio, t);
        float split = uniform;
        if (mix >= 1.0f) {
            split = logarithmic;
        } else if (mix > 0.0f) {
            split = uniform + (logarithmic - uniform) * mix;
        }
        split = std::clamp(split, previous, farValue);
        if (index + 1 == cascades) {
            split = farValue;
        }
        splits[index] = split;
        previous = split;
    }
    for (std::uint32_t index = cascades; index <= kMaxCascades; ++index) {
        splits[index] = farValue;
    }
    return splits;
}

std::array<glm::vec3, 8> computeSliceCorners(const CameraFrustum& camera, float splitNear, float splitFar)
{
    const float nearValue = std::max(splitNear, 0.0f);
    const float farValue = std::max(splitFar, nearValue);
    std::array<glm::vec3, 8> corners{};
    for (std::uint32_t index = 0; index < corners.size(); ++index) {
        const float sx = (index & 1u) ? 1.0f : -1.0f;
        const float sy = (index & 2u) ? 1.0f : -1.0f;
        const float depth = (index & 4u) ? farValue : nearValue;
        const glm::vec4 world = camera.inverseView *
            glm::vec4(sx * camera.tanHalfFovX * depth, sy * camera.tanHalfFovY * depth, -depth, 1.0f);
        corners[index] = glm::vec3(world) / world.w;
    }
    return corners;
}

BoundingSphere fitSliceSphere(const CameraFrustum& camera, float splitNear, float splitFar)
{
    const std::array<glm::vec3, 8> corners = computeSliceCorners(camera, splitNear, splitFar);
    glm::vec3 center(0.0f);
    for (const glm::vec3& corner : corners) {
        center += corner;
    }
    center /= static_cast<float>(corners.size());

    float radius = 0.0f;
    for (const glm::vec3& corner : corners) {
        radius = std::max(radius, glm::length(corner - center));
    }
    return BoundingSphere{ center, radius };
}

ShadowFit fitAabbShadow(
    const glm::vec3& lightDirection, const glm::vec3& boundsMin, const glm::vec3& boundsMax, std::uint32_t mapSize)
{
    const glm::vec3 direction = normalizedLightDirection(lightDirection);
    const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
    const glm::vec3 extents = glm::max(boundsMax - boundsMin, glm::vec3(0.0f));
    const float sceneRadius = std::max(glm::length(extents) * 0.5f, 0.1f);

    const glm::vec3 eye = center - direction * (sceneRadius * kFitDistanceScale + kFitDistanceBase);
    const glm::mat4 lightView = glm::lookAtRH(eye, center, stableUp(direction));

    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float minZ = std::numeric_limits<float>::max();
    float maxX = -std::numeric_limits<float>::max();
    float maxY = -std::numeric_limits<float>::max();
    float maxZ = -std::numeric_limits<float>::max();
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point(
            (corner & 1) ? boundsMax.x : boundsMin.x,
            (corner & 2) ? boundsMax.y : boundsMin.y,
            (corner & 4) ? boundsMax.z : boundsMin.z);
        const glm::vec4 lightSpace = lightView * glm::vec4(point, 1.0f);
        minX = std::min(minX, lightSpace.x);
        minY = std::min(minY, lightSpace.y);
        minZ = std::min(minZ, lightSpace.z);
        maxX = std::max(maxX, lightSpace.x);
        maxY = std::max(maxY, lightSpace.y);
        maxZ = std::max(maxZ, lightSpace.z);
    }

    float halfExtent = std::max(maxX - minX, maxY - minY) * 0.5f;
    halfExtent = std::max(halfExtent * kFitPadding, kMinHalfExtent);

    const float texelSize = 2.0f * halfExtent / sanitizedMapSize(mapSize);
    const float centerX = std::floor((minX + maxX) * 0.5f / texelSize + 0.5f) * texelSize;
    const float centerY = std::floor((minY + maxY) * 0.5f / texelSize + 0.5f) * texelSize;

    const float depthMargin = std::max(sceneRadius * kDepthMarginScale, kMinDepthMargin);
    const float nearPlane = std::max(kMinNear, -maxZ - depthMargin);
    const float farPlane = std::max(nearPlane + 0.01f, -minZ + depthMargin);

    ShadowFit fit{};
    fit.lightView = lightView;
    fit.lightProjection = glm::orthoRH_ZO(
        centerX - halfExtent, centerX + halfExtent,
        centerY - halfExtent, centerY + halfExtent,
        nearPlane, farPlane);
    fit.viewProjection = fit.lightProjection * lightView;
    fit.worldTexelSize = texelSize;
    fit.nearPlane = nearPlane;
    fit.farPlane = farPlane;
    return fit;
}

ShadowFit fitSphereShadow(const glm::vec3& lightDirection, const BoundingSphere& sphere, std::uint32_t mapSize)
{
    const glm::vec3 direction = normalizedLightDirection(lightDirection);
    const float radius = std::max(sphere.radius, 0.0f);
    const float distance = radius * kFitDistanceScale + kFitDistanceBase;
    // The eye only shifts along the light ray: that keeps the sphere centre at
    // depth -distance while its light-space X/Y stay world-stable, which is
    // what lets the texel snap below hold under camera translation.
    const glm::vec3 eye = direction * (glm::dot(direction, sphere.center) - distance);
    const glm::mat4 lightView = glm::lookAtRH(eye, eye + direction, stableUp(direction));
    const glm::vec3 lightCenter = glm::vec3(lightView * glm::vec4(sphere.center, 1.0f));

    const float halfExtent = std::max(radius * kFitPadding, kMinHalfExtent);
    const float texelSize = 2.0f * halfExtent / sanitizedMapSize(mapSize);
    const float centerX = std::floor(lightCenter.x / texelSize + 0.5f) * texelSize;
    const float centerY = std::floor(lightCenter.y / texelSize + 0.5f) * texelSize;

    const float depthMargin = std::max(radius * kDepthMarginScale, kMinDepthMargin);
    const float nearPlane = std::max(kMinNear, distance - radius - depthMargin);
    const float farPlane = std::max(nearPlane + 0.01f, distance + radius + depthMargin);

    ShadowFit fit{};
    fit.lightView = lightView;
    fit.lightProjection = glm::orthoRH_ZO(
        centerX - halfExtent, centerX + halfExtent,
        centerY - halfExtent, centerY + halfExtent,
        nearPlane, farPlane);
    fit.viewProjection = fit.lightProjection * lightView;
    fit.worldTexelSize = texelSize;
    fit.nearPlane = nearPlane;
    fit.farPlane = farPlane;
    return fit;
}

std::array<Cascade, kMaxCascades> buildCascades(
    const CameraFrustum& camera, const glm::vec3& lightDirection, const CascadeConfig& config)
{
    std::array<Cascade, kMaxCascades> cascades{};
    const std::uint32_t count = sanitizeCascadeCount(config.count);
    const std::uint32_t mapSize = std::max(config.mapSize, kMinShadowMapSize);

    CameraFrustum sanitized = camera;
    sanitized.nearZ = std::max(camera.nearZ, kMinNear);
    sanitized.farZ = std::max(camera.farZ, sanitized.nearZ + 1.0e-4f);

    const std::array<float, kMaxCascades + 1> splits =
        computeSplitDepths(sanitized.nearZ, sanitized.farZ, count, config.lambda, config.maxDistance);

    float previousFar = sanitized.nearZ;
    for (std::uint32_t index = 0; index < count; ++index) {
        const float splitFar = splits[index];
        const BoundingSphere sphere = fitSliceSphere(sanitized, previousFar, splitFar);
        Cascade& cascade = cascades[index];
        cascade.sphereCenter = sphere.center;
        cascade.sphereRadius = sphere.radius;
        cascade.splitNear = previousFar;
        cascade.splitFar = splitFar;
        cascade.fit = fitSphereShadow(lightDirection, sphere, mapSize);
        previousFar = splitFar;
    }
    return cascades;
}

}
