#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

namespace mr::shadow {

// Pure cascade shadow math frozen for M21 (docs/m21-m27-freeze.md). Nothing in
// this module touches the renderer or the GPU: the split scheme, the slice
// bounding sphere, the texel snap and the per-cascade light matrices all have
// their single CPU reference here, and the renderer consumes them in M21-01.
// The legacy single-map fit keeps the exact arithmetic updateShadowMatrix uses
// today, so `shadow_cascades == 1` can stay byte-identical.

inline constexpr std::uint32_t kMaxCascades = 4u;
inline constexpr float kFitPadding = 1.02f;
inline constexpr float kMinHalfExtent = 0.5f;
inline constexpr float kFitDistanceScale = 3.0f;
inline constexpr float kFitDistanceBase = 1.0f;
inline constexpr float kDepthMarginScale = 0.25f;
inline constexpr float kMinDepthMargin = 0.5f;
inline constexpr float kMinNear = 0.01f;
inline constexpr std::uint32_t kMinShadowMapSize = 64u;

struct CascadeConfig
{
    std::uint32_t count = 1u;
    // 0 = uniform splits, 1 = logarithmic, values in between interpolate.
    float lambda = 0.5f;
    // 0 = camera far plane; otherwise the far-most cascade endpoint in view depth.
    float maxDistance = 0.0f;
    // [0, 0.5] sampling transition band between neighbours; carried for the
    // caller, the splits and matrices do not depend on it.
    float blend = 0.0f;
    std::uint32_t mapSize = 2048u;
};

// A perspective camera reduced to what a slice needs: the inverse view and the
// four side-plane slopes. The projection has to be a symmetric perspective
// (MrDesc cameras are), so the slopes come straight from projection[0][0] and
// projection[1][1].
struct CameraFrustum
{
    glm::mat4 inverseView{ 1.0f };
    float nearZ = 0.1f;
    float farZ = 1000.0f;
    float tanHalfFovX = 0.5f;
    float tanHalfFovY = 0.5f;
};

struct BoundingSphere
{
    glm::vec3 center{ 0.0f };
    float radius = 0.0f;
};

struct ShadowFit
{
    glm::mat4 lightView{ 1.0f };
    glm::mat4 lightProjection{ 1.0f };
    glm::mat4 viewProjection{ 1.0f };
    float worldTexelSize = 0.0f;
    float nearPlane = 0.0f;
    float farPlane = 0.0f;
};

struct Cascade
{
    glm::vec3 sphereCenter{ 0.0f };
    float sphereRadius = 0.0f;
    // View-space depth range (positive distances) this cascade covers.
    float splitNear = 0.0f;
    float splitFar = 0.0f;
    ShadowFit fit{};
};

std::uint32_t sanitizeCascadeCount(std::uint32_t count);
float sanitizeLambda(float lambda);
float sanitizeBlend(float blend);

CameraFrustum makeCameraFrustum(const glm::mat4& view, const glm::mat4& projection, float nearZ, float farZ);

// Returns splitFar for entries [0, count); every remaining slot repeats the
// final far depth. Results are monotonic and contiguous starting at nearZ.
std::array<float, kMaxCascades + 1> computeSplitDepths(
    float nearZ, float farZ, std::uint32_t count, float lambda, float maxDistance);

// World-space corners of one frustum slice, index bits 0/1/2 = +x/+y/+far.
std::array<glm::vec3, 8> computeSliceCorners(const CameraFrustum& camera, float splitNear, float splitFar);

// Smallest sphere around the eight slice corners: centre at their average,
// radius out to the farthest corner. Spheres stay invariant under the camera
// rotation the slice already carries, so the fit needs no per-axis stabilising.
BoundingSphere fitSliceSphere(const CameraFrustum& camera, float splitNear, float splitFar);

// Single-map fit identical to the one updateShadowMatrix performs for the
// default path: bounds AABB into light space, 1.02 padded square, centre
// snapped to the texel grid, depth padded by 25% of the bounds radius.
ShadowFit fitAabbShadow(
    const glm::vec3& lightDirection, const glm::vec3& boundsMin, const glm::vec3& boundsMax, std::uint32_t mapSize);

// Sphere fit: the light view keeps world-stable X/Y (its translation moves
// along the light ray only), so snapping the sphere centre to whole texels
// makes sub-texel camera translation leave the matrix unchanged.
ShadowFit fitSphereShadow(const glm::vec3& lightDirection, const BoundingSphere& sphere, std::uint32_t mapSize);

// Builds [0, count) cascades; entries past count are left default-initialised.
std::array<Cascade, kMaxCascades> buildCascades(
    const CameraFrustum& camera, const glm::vec3& lightDirection, const CascadeConfig& config);

}
