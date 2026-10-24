#include "render/camera.h"
#include "render/frustum.h"
#include "render/instance_batch.h"
#include "render/oit.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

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

mr::InstanceKey makeKey(
    std::uint32_t firstIndex,
    std::uint32_t indexCount,
    std::uint32_t material,
    bool doubleSided = false)
{
    return mr::InstanceKey{ firstIndex, indexCount, material, doubleSided };
}

// Each batch owns one contiguous, ascending, non-empty instance range: the draw
// uses firstInstance directly, so a gap or overlap would read the wrong rows.
void checkBatchRanges(const mr::BatchedDraws<std::uint32_t>& batched, const char* message)
{
    std::uint32_t next = 0;
    for (const mr::InstanceBatch& batch : batched.batches) {
        check(batch.instanceCount > 0, "batch owns at least one instance");
        check(batch.firstInstance == next, message);
        next += batch.instanceCount;
    }
    check(next == batched.payloads.size(), "instance ranges cover every payload");
}

void testInstanceBatching()
{
    using Candidates = std::vector<mr::InstanceCandidate<std::uint32_t>>;
    const Candidates candidates{
        { makeKey(0, 36, 1), 0 },
        { makeKey(0, 36, 2), 1 },
        { makeKey(0, 36, 1), 2 },
        { makeKey(64, 12, 1), 3 },
        { makeKey(0, 36, 1, true), 4 },
        { makeKey(0, 36, 1), 5 },
    };

    const mr::BatchedDraws<std::uint32_t> merged = mr::makeBatches(candidates, true);
    check(merged.batches.size() == 4, "same mesh and material merge while other keys stay separate");
    checkBatchRanges(merged, "merged ranges are contiguous");
    check(merged.batches[0].key == makeKey(0, 36, 1), "the first batch holds the first key seen");
    check(merged.batches[0].instanceCount == 3, "the repeated key collects all of its instances");
    check(merged.payloads == std::vector<std::uint32_t>{ 0, 2, 5, 1, 3, 4 }, "payloads pack in batch order");

    const mr::BatchedDraws<std::uint32_t> single = mr::makeBatches(candidates, false);
    check(single.batches.size() == candidates.size(), "without merging each draw keeps its own batch");
    checkBatchRanges(single, "unmerged ranges are contiguous");
    check(single.payloads == std::vector<std::uint32_t>{ 0, 1, 2, 3, 4, 5 }, "unmerged order is preserved");

    const mr::BatchedDraws<std::uint32_t> empty = mr::makeBatches(Candidates{}, true);
    check(empty.batches.empty() && empty.payloads.empty(), "no candidates produce no batches");

    // Grouping reads keys only, so the same cull result has to produce the same
    // layout frame after frame; the screenshot parity checks depend on it.
    check(mr::makeBatches(candidates, true).payloads == merged.payloads, "grouping is deterministic");

    std::vector<mr::InstanceBatch> regions = merged.batches;
    mr::offsetBatchInstances(regions, 100);
    check(regions[0].firstInstance == 100 && regions[1].firstInstance == 103,
        "region offsets shift every range");
}

void testOitResolve()
{
    const glm::vec3 background(0.2f, 0.3f, 0.4f);
    const glm::vec3 color(0.8f, 0.1f, 0.2f);
    const float range = mr::oit::depthRange(8.0f, 5.0f);

    // One layer has to reproduce plain SRC_ALPHA blending exactly. That is what
    // keeps glass that does not intersect anything identical to the pre-OIT path.
    mr::oit::Accumulation single;
    single.add({ color, 0.35f, 6.0f }, range);
    const glm::vec3 expected = color * 0.35f + background * 0.65f;
    check(
        glm::length(single.resolve(background) - expected) < 1.0e-5f,
        "a single OIT layer equals SRC_ALPHA blending");

    // The coverage channel accumulates ln(1 - alpha), so a stack of identical
    // layers reproduces the front-to-back product exactly. Without it the glass
    // would resolve thinner than the sorted path for every extra surface.
    mr::oit::Accumulation pile;
    for (int index = 0; index < 5; ++index) {
        pile.add({ color, 0.3f, 2.0f + static_cast<float>(index) }, range);
    }
    const float revealage = std::pow(0.7f, 5.0f);
    const glm::vec3 sorted = color * (1.0f - revealage) + background * revealage;
    check(
        glm::length(pile.resolve(background) - sorted) < 1.0e-4f,
        "a stack of equal-colour layers equals sorted blending");

    check(
        glm::length(mr::oit::Accumulation{}.resolve(background) - background) == 0.0f,
        "empty accumulation leaves the background untouched");

    check(
        mr::oit::weight(0.5f, 2.0f, range) > mr::oit::weight(0.5f, 12.0f, range),
        "weights fall off with distance");
    check(
        mr::oit::weight(0.05f, 5.0f, range) < mr::oit::weight(0.9f, 5.0f, range),
        "thinner layers weigh less than opaque ones");
    const float extreme = mr::oit::weight(1.0f, 1.0e6f, range);
    check(
        extreme >= mr::kOitWeightMin && extreme <= mr::kOitWeightMax,
        "weights stay inside the float16 range");
    check(
        mr::oit::depthRange(0.05f, 0.01f) >= mr::kOitDepthRangeMin,
        "degenerate bounds keep the depth scale positive");

    // Additive accumulation makes the stack order-free up to floating-point
    // associativity, which is the whole reason per-triangle sorting is not needed.
    const std::vector<mr::oit::Layer> layers{
        { color, 0.5f, 3.0f },
        { glm::vec3(0.1f, 0.7f, 0.3f), 0.25f, 8.0f },
        { glm::vec3(0.9f, 0.9f, 0.1f), 0.8f, 13.0f },
    };
    mr::oit::Accumulation forward;
    mr::oit::Accumulation backward;
    for (std::size_t index = 0; index < layers.size(); ++index) {
        forward.add(layers[index], range);
        backward.add(layers[layers.size() - 1 - index], range);
    }
    check(
        std::abs(backward.alphaSum - forward.alphaSum) < 1.0e-6f &&
            std::abs(backward.weightSum - forward.weightSum) < 1.0e-6f,
        "accumulated sums do not depend on draw order");
    check(
        glm::length(backward.resolve(background) - forward.resolve(background)) < 1.0e-5f,
        "the resolved colour is order independent");

    // Coverage and colour are normalised by the same weight sum, so the nearer
    // layer dominates wherever two layers overlap.
    mr::oit::Accumulation stack;
    stack.add({ glm::vec3(1.0f, 0.0f, 0.0f), 0.5f, 2.0f }, range);
    stack.add({ glm::vec3(0.0f, 0.0f, 1.0f), 0.5f, 12.0f }, range);
    const glm::vec3 stacked = stack.resolve(background);
    check(stacked.r > stacked.b, "the nearer layer dominates a stacked pair");
}

}

int main()
{
    testCameraFraming();
    testFrustumCulling();
    testCameraModes();
    testInstanceBatching();
    testOitResolve();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all render checks passed\n");
    return 0;
}
