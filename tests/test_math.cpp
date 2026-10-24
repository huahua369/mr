#include "render/shader_types.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <type_traits>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line)
{
    if (!condition) {
        std::printf("FAIL line %d: %s\n", line, expression);
        ++failures;
    }
}

bool nearlyEqual(float a, float b, float epsilon = 1e-5f)
{
    return std::fabs(a - b) <= epsilon;
}

#define CHECK(expression) check((expression), #expression, __LINE__)

// Signed area in screen space (x right, y down). Negative values correspond to
// counter-clockwise winding, which SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE treats
// as front-facing for glTF-style outward faces.
float screenSignedArea(glm::vec2 a, glm::vec2 b, glm::vec2 c)
{
    return 0.5f * ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
}

void testPerspectiveDepthRange()
{
    const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);

    const glm::vec4 nearPoint = projection * glm::vec4(0.0f, 0.0f, -0.1f, 1.0f);
    const glm::vec4 farPoint = projection * glm::vec4(0.0f, 0.0f, -100.0f, 1.0f);

    CHECK(nearlyEqual(nearPoint.z / nearPoint.w, 0.0f));
    CHECK(nearlyEqual(farPoint.z / farPoint.w, 1.0f));
    CHECK(nearPoint.w > 0.0f);
    CHECK(farPoint.w > 0.0f);

    const glm::vec4 behindNear = projection * glm::vec4(0.0f, 0.0f, -0.05f, 1.0f);
    CHECK(behindNear.z / behindNear.w < 0.0f);
}

void testLookAtRH()
{
    const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));

    const glm::vec4 eyeInView = view * glm::vec4(0.0f, 0.0f, 3.0f, 1.0f);
    const glm::vec4 originInView = view * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);

    CHECK(nearlyEqual(eyeInView.x, 0.0f));
    CHECK(nearlyEqual(eyeInView.y, 0.0f));
    CHECK(nearlyEqual(eyeInView.z, 0.0f));
    CHECK(nearlyEqual(originInView.z, -3.0f));

    // lookAtRH keeps the world +Y axis pointing up in view space.
    const glm::vec4 upInView = view * glm::vec4(0.0f, 1.0f, 3.0f, 1.0f);
    CHECK(upInView.y > 0.0f);
}

void testColumnMajorLayout()
{
    const glm::mat4 translation = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f));
    const float* elements = &translation[0][0];

    // column-major storage: the translation lives in column 3 (elements 12..14).
    CHECK(nearlyEqual(elements[12], 1.0f));
    CHECK(nearlyEqual(elements[13], 2.0f));
    CHECK(nearlyEqual(elements[14], 3.0f));
    CHECK(nearlyEqual(elements[15], 1.0f));

    const glm::vec4 transformed = translation * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(nearlyEqual(transformed.x, 1.0f));
    CHECK(nearlyEqual(transformed.y, 2.0f));
    CHECK(nearlyEqual(transformed.z, 3.0f));
}

void testHandednessUnderNegativeScale()
{
    const glm::mat4 mirrored = glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f));
    CHECK(glm::determinant(mirrored) < 0.0f);

    const glm::mat4 upright = glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
    CHECK(glm::determinant(upright) > 0.0f);
}

void testFrontFaceWinding()
{
    // CCW in NDC (y up), as emitted by the cube's outward-facing triangles.
    const glm::vec2 ndcA(-0.5f, -0.5f);
    const glm::vec2 ndcB(0.5f, -0.5f);
    const glm::vec2 ndcC(0.0f, 0.5f);

    const auto toScreen = [](glm::vec2 ndc) {
        return glm::vec2((ndc.x * 0.5f + 0.5f) * 1280.0f, (0.5f - ndc.y * 0.5f) * 720.0f);
    };

    const float area = screenSignedArea(toScreen(ndcA), toScreen(ndcB), toScreen(ndcC));

    // NDC CCW stays CCW on the render target, so it is a front face with
    // SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE.
    CHECK(area < 0.0f);
}

void testShaderUniformLayout()
{
    using namespace mr::shader;

    static_assert(std::is_trivially_copyable_v<SceneFrameVS>);
    static_assert(std::is_trivially_copyable_v<SceneDrawVS>);
    static_assert(std::is_trivially_copyable_v<SceneFramePS>);
    static_assert(std::is_trivially_copyable_v<SceneMaterialPS>);
    static_assert(std::is_trivially_copyable_v<SkyPSUniforms>);
    static_assert(std::is_trivially_copyable_v<TonemapPSUniforms>);
    static_assert(std::is_trivially_copyable_v<ShadowDebugPSUniforms>);
    static_assert(std::is_trivially_copyable_v<SkyCubePSUniforms>);
    static_assert(std::is_trivially_copyable_v<IblFilterPSUniforms>);

    CHECK(sizeof(SceneFrameVS) == 64);
    CHECK(sizeof(SceneDrawVS) == 128);
    CHECK(offsetof(SceneDrawVS, normalMatrix) == 64);
    CHECK(sizeof(SceneFramePS) == 192);
    CHECK(offsetof(SceneFramePS, lightViewProjection) == 80);
    CHECK(offsetof(SceneFramePS, shadowParams) == 144);
    CHECK(offsetof(SceneFramePS, shadowTexel) == 160);
    CHECK(offsetof(SceneFramePS, iblParams) == 176);
    CHECK(sizeof(SceneMaterialPS) == 64);
    CHECK(sizeof(SkyPSUniforms) == 64);
    CHECK(sizeof(TonemapPSUniforms) == 16);
    CHECK(sizeof(ShadowDebugPSUniforms) == 16);
    CHECK(sizeof(SkyCubePSUniforms) == 96);
    CHECK(sizeof(IblFilterPSUniforms) == 32);
}

}

int main()
{
    testPerspectiveDepthRange();
    testLookAtRH();
    testColumnMajorLayout();
    testHandednessUnderNegativeScale();
    testFrontFaceWinding();
    testShaderUniformLayout();

    if (failures != 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }

    std::printf("all math checks passed\n");
    return 0;
}
