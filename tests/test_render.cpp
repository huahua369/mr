#include "render/camera.h"
#include "render/frustum.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

void checkInsideNdc(const glm::mat4& viewProjection, const glm::vec3& point)
{
    const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
    if (clip.w <= 0.0f) {
        check(false, "framed corner is behind the camera");
        return;
    }
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    check(std::abs(ndc.x) <= 1.0f + 1.0e-4f, "framed corner is inside horizontal NDC");
    check(std::abs(ndc.y) <= 1.0f + 1.0e-4f, "framed corner is inside vertical NDC");
    check(ndc.z >= -1.0e-4f && ndc.z <= 1.0f + 1.0e-4f, "framed corner is inside the depth range");
}

void checkFitsAspect(const glm::vec3& boundsMin, const glm::vec3& boundsMax, float aspect)
{
    mr::Camera camera;
    camera.frame(boundsMin, boundsMax, mr::CameraMode::Orbit, aspect);

    const glm::mat4 viewProjection =
        camera.projectionMatrix(aspect) * camera.viewMatrix();
    for (int corner = 0; corner < 8; ++corner) {
        checkInsideNdc(
            viewProjection,
            glm::vec3(
                (corner & 1) ? boundsMax.x : boundsMin.x,
                (corner & 2) ? boundsMax.y : boundsMin.y,
                (corner & 4) ? boundsMax.z : boundsMin.z));
    }

    const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
    const glm::vec4 clipCenter = viewProjection * glm::vec4(center, 1.0f);
    const glm::vec2 ndcCenter = glm::vec2(clipCenter) / clipCenter.w;
    check(std::abs(ndcCenter.x) < 0.05f, "framed target is horizontally centered");
    check(std::abs(ndcCenter.y) < 0.05f, "framed target is vertically centered");

    mr::Frustum frustum;
    frustum.fromViewProjection(viewProjection);
    check(frustum.intersects(boundsMin, boundsMax), "scene bounds intersect the camera frustum");
}

void testCameraFraming()
{
    const glm::vec3 boxMin(-4.0f, 0.0f, -2.5f);
    const glm::vec3 boxMax(4.0f, 2.0f, 2.5f);
    checkFitsAspect(boxMin, boxMax, 16.0f / 9.0f);
    checkFitsAspect(boxMin, boxMax, 4.0f / 3.0f);
    checkFitsAspect(boxMin, boxMax, 21.0f / 9.0f);
    checkFitsAspect(glm::vec3(-0.75f), glm::vec3(0.75f), 16.0f / 9.0f);
}

void testFrustumCulling()
{
    mr::Camera camera;
    const glm::vec3 boundsMin(-2.0f, 0.0f, -2.0f);
    const glm::vec3 boundsMax(2.0f, 2.0f, 2.0f);
    camera.frame(boundsMin, boundsMax, mr::CameraMode::Orbit, 16.0f / 9.0f);

    mr::Frustum frustum;
    frustum.fromViewProjection(camera.projectionMatrix(16.0f / 9.0f) * camera.viewMatrix());

    check(frustum.intersects(boundsMin, boundsMax), "scene AABB is visible");

    const glm::vec3 forward = camera.forward();
    const glm::vec3 behind = camera.position() - forward * 100.0f;
    check(!frustum.intersects(behind - glm::vec3(1.0f), behind + glm::vec3(1.0f)),
        "AABB behind the camera is culled");

    const glm::vec3 right = glm::normalize(
        glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 outside = camera.position() + right * 1000.0f;
    check(!frustum.intersects(outside - glm::vec3(1.0f), outside + glm::vec3(1.0f)),
        "AABB far outside the frustum is culled");
}

void testCameraModes()
{
    mr::Camera camera;
    camera.frame(glm::vec3(-1.0f), glm::vec3(1.0f), mr::CameraMode::Orbit, 16.0f / 9.0f);
    check(camera.mode() == mr::CameraMode::Orbit, "camera starts in orbit mode");
    check(std::abs(camera.position().y) > 0.0f, "orbit camera starts above the target");

    camera.setMode(mr::CameraMode::Fly, nullptr);
    check(camera.mode() == mr::CameraMode::Fly, "camera switches to fly mode");
    check(std::abs(glm::length(camera.forward()) - 1.0f) < 1.0e-4f,
        "fly mode keeps a unit forward vector");
    check(!camera.mouseCaptured(), "fly mode starts without a captured mouse");
}

}

int main()
{
    testCameraFraming();
    testFrustumCulling();
    testCameraModes();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all render checks passed\n");
    return 0;
}
