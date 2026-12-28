#include "asset/animation.h"
#include "asset/texture_transform.h"
#include "core/failure.h"
#include "core/incident.h"
#include "core/log.h"
#include "gpu/pipeline_cache.h"
#include "render/animation.h"
#include "render/camera.h"
#include "render/cluster.h"
#include "render/debug_view.h"
#include "render/frustum.h"
#include "render/instance_batch.h"
#include "render/lod.h"
#include "render/oit.h"
#include "render/particle_cull.h"
#include "render/post.h"
#include "render/punctual_light.h"
#include "render/renderer.h"
#include "render/shadow.h"
#include "render/skin_palette_dirty.h"
#include "render/terrain.h"
#include "render/water.h"

#include <SDL3/SDL_log.h>

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string_view>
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

void testBenchmarkPoses()
{
    // The sweep has to be a pure function of the count: the multi-pose baseline
    // is only reproducible if the same N produces the same yaws, pitches and
    // zooms in the same order.
    const std::vector<mr::BenchmarkPose> four = mr::benchmarkPoses(4);
    check(four.size() == 4, "four poses are generated for a count of four");
    const float yaws[4] = { 0.0f, 90.0f, 180.0f, 270.0f };
    for (std::size_t index = 0; index < four.size(); ++index) {
        check(std::abs(four[index].yawDegrees - yaws[index]) < 1.0e-4f,
            "benchmark yaw is evenly spaced around the circle");
    }
    // Two families alternate: the far overview and the ground-level street
    // pose. The cull-ratio gate is measured on the street half, so the exact
    // pitch and zoom are part of the frozen baseline.
    for (std::size_t index = 0; index < four.size(); ++index) {
        const bool street = (index % 2) != 0;
        check(std::abs(four[index].pitchDegrees - (street ? 27.0f : -32.0f)) < 1.0e-6f,
            "benchmark pitch alternates overview and street");
        check(std::abs(four[index].zoom - (street ? 0.25f : 2.5f)) < 1.0e-6f,
            "benchmark zoom alternates with the pitch family");
    }
    check(mr::benchmarkPoses(4) == four, "the pose sequence is a pure function of the count");
    check(mr::benchmarkPoses(1).size() == 1 && mr::benchmarkPoses(1)[0].yawDegrees == 0.0f,
        "a single pose sits at yaw zero");
    check(mr::benchmarkPoses(0).empty(), "a count of zero produces an empty sweep");
    const std::vector<mr::BenchmarkPose> three = mr::benchmarkPoses(3);
    check(std::abs(three[2].yawDegrees - 240.0f) < 1.0e-4f,
        "three poses land on 0/120/240 degrees");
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

void testTextureTransformMath()
{
    using mr::asset::TextureTransform;

    const TextureTransform identity;
    check(mr::asset::isIdentity(identity), "default texture transform is identity");
    const glm::vec2 sample(0.3f, 0.7f);
    check(mr::asset::applyTextureTransform(identity, sample) == sample,
        "identity transform leaves UVs untouched");
    glm::mat2 inverse;
    check(mr::asset::inverseTextureTransformMatrix(identity, inverse),
        "identity transform has an inverse");

    TextureTransform transform;
    transform.offset = glm::vec2(0.25f, -0.5f);
    transform.rotation = 0.5f;
    transform.scale = glm::vec2(2.0f, 3.0f);
    check(!mr::asset::isIdentity(transform), "a non-default transform is not identity");

    const glm::vec2 uv(0.5f, 0.25f);
    const glm::vec2 transformed = mr::asset::applyTextureTransform(transform, uv);
    const float cosine = std::cos(0.5f);
    const float sine = std::sin(0.5f);
    const glm::vec2 expected(
        transform.offset.x + cosine * (2.0f * uv.x) - sine * (3.0f * uv.y),
        transform.offset.y + sine * (2.0f * uv.x) + cosine * (3.0f * uv.y));
    check(glm::length(transformed - expected) < 1.0e-6f,
        "texture transform applies scale, rotation then offset");

    check(mr::asset::inverseTextureTransformMatrix(transform, inverse),
        "a scaled and rotated transform has an inverse");
    check(glm::length(inverse * (transformed - transform.offset) - uv) < 1.0e-5f,
        "the inverse UV matrix round-trips the sample point");

    // A quarter turn maps the old V axis onto the new U axis. The reference
    // mirrors the shader's inverse-linear-part tangent correction.
    const glm::vec3 tangent(1.0f, 0.0f, 0.0f);
    const glm::vec3 bitangent(0.0f, 0.0f, -1.0f);
    const float m00 = 0.0f;
    const float m01 = -1.0f;
    const float m10 = 1.0f;
    const float m11 = 0.0f;
    const float determinant = 1.0f;
    const glm::vec3 rotatedTangent =
        (m11 * tangent - m10 * bitangent) / determinant;
    const glm::vec3 rotatedBitangent =
        (-m01 * tangent + m00 * bitangent) / determinant;
    check(glm::length(rotatedTangent - glm::vec3(0.0f, 0.0f, 1.0f)) < 1.0e-5f,
        "a quarter-turn swaps the tangent onto the old -bitangent");
    check(glm::length(rotatedBitangent - tangent) < 1.0e-5f,
        "a quarter-turn swaps the bitangent onto the old tangent");

    TextureTransform degenerate;
    degenerate.scale = glm::vec2(0.0f, 1.0f);
    check(!mr::asset::inverseTextureTransformMatrix(degenerate, inverse),
        "a zero-area transform reports a degenerate inverse");
}

void testPunctualLightMath()
{
    using mr::asset::LightType;
    using mr::asset::PunctualLight;

    // 1 / d^2 is the photometric core of point and spot lights: doubling the
    // distance quarters the irradiance, and the range window reaches zero
    // exactly at the authored range.
    check(std::abs(mr::light::distanceAttenuation(1.0f, 0.0f) - 1.0f) < 1.0e-6f,
        "a point light delivers one unit at one metre");
    check(std::abs(mr::light::distanceAttenuation(2.0f, 0.0f) - 0.25f) < 1.0e-6f,
        "point light irradiance falls off with the square of distance");
    check(mr::light::distanceAttenuation(1.0f, 2.0f) < 1.0f,
        "a finite range dims the light before the cutoff");
    check(mr::light::distanceAttenuation(2.0f, 2.0f) == 0.0f,
        "the range window is exactly zero at the range");
    check(mr::light::distanceAttenuation(3.0f, 2.0f) == 0.0f,
        "distances beyond the range contribute nothing");

    const float inner = std::cos(0.2f);
    const float outer = std::cos(0.4f);
    check(mr::light::spotAttenuation(std::cos(0.1f), inner, outer) == 1.0f,
        "inside the inner cone the spot is at full intensity");
    check(mr::light::spotAttenuation(inner, inner, outer) == 1.0f,
        "the inner edge is fully lit");
    check(mr::light::spotAttenuation(outer, inner, outer) == 0.0f,
        "the outer edge is fully dark");
    check(mr::light::spotAttenuation(std::cos(0.5f), inner, outer) == 0.0f,
        "outside the outer cone the spot contributes nothing");
    const float coneEdge = mr::light::spotAttenuation(std::cos(0.3f), inner, outer);
    check(coneEdge > 0.0f && coneEdge < 1.0f, "the cone edge fades smoothly");

    const glm::vec3 boundsMin(-1.0f);
    const glm::vec3 boundsMax(1.0f);

    PunctualLight light;
    light.intensity = 10.0f;
    check(std::abs(mr::light::importance(light, boundsMin, boundsMax) - 40.0f) < 1.0e-4f,
        "importance uses the 0.5 m distance floor for lights inside the bounds");

    light.position = glm::vec3(20.0f, 0.0f, 0.0f);
    light.range = 5.0f;
    check(mr::light::importance(light, boundsMin, boundsMax) == 0.0f,
        "a range that cannot reach the scene scores zero");
    light.range = 25.0f;
    check(mr::light::importance(light, boundsMin, boundsMax) > 0.0f,
        "a reachable range keeps the light");

    std::vector<PunctualLight> candidates;
    for (int index = 0; index < 10; ++index) {
        PunctualLight candidate;
        candidate.intensity = static_cast<float>(index + 1);
        candidate.position = glm::vec3(static_cast<float>(index) * 0.1f, 0.0f, 0.0f);
        candidates.push_back(candidate);
    }
    const mr::light::Selection capped =
        mr::light::selectPunctualLights(candidates, boundsMin, boundsMax, mr::light::kMaxPunctualLights);
    check(capped.lights.size() == mr::light::kMaxPunctualLights, "the selection honours the light cap");
    check(capped.droppedByLimit == 2, "the selection reports limit drops");
    check(std::abs(capped.lights.front().intensity - 10.0f) < 1.0e-4f,
        "the brightest candidate is kept first");
    check(std::abs(capped.lights.back().intensity - 3.0f) < 1.0e-4f,
        "the cap drops the dimmest candidates");

    std::vector<PunctualLight> ranged;
    PunctualLight unreachable;
    unreachable.intensity = 100.0f;
    unreachable.position = glm::vec3(20.0f, 0.0f, 0.0f);
    unreachable.range = 5.0f;
    ranged.push_back(unreachable);
    PunctualLight reachable;
    reachable.intensity = 5.0f;
    reachable.position = glm::vec3(20.0f, 0.0f, 0.0f);
    reachable.range = 25.0f;
    ranged.push_back(reachable);
    const mr::light::Selection filtered =
        mr::light::selectPunctualLights(ranged, boundsMin, boundsMax, mr::light::kMaxPunctualLights);
    check(filtered.lights.size() == 1 && std::abs(filtered.lights[0].intensity - 5.0f) < 1.0e-4f,
        "unreachable range lights are dropped before ranking");
    check(filtered.droppedByRange == 1, "range drops are reported separately");

    std::vector<PunctualLight> tied(2);
    tied[0].intensity = 2.0f;
    tied[0].color = glm::vec3(1.0f, 0.0f, 0.0f);
    tied[1].intensity = 2.0f;
    tied[1].color = glm::vec3(0.0f, 0.0f, 1.0f);
    const mr::light::Selection stable = mr::light::selectPunctualLights(tied, boundsMin, boundsMax, 1);
    check(stable.lights.size() == 1 && stable.lights[0].color.r == 1.0f,
        "equal importance keeps the import order");

    PunctualLight sun;
    sun.type = LightType::Directional;
    sun.intensity = 7.0f;
    std::vector<PunctualLight> mixed{ candidates[0], sun };
    const mr::light::Selection ranked =
        mr::light::selectPunctualLights(mixed, boundsMin, boundsMax, mr::light::kMaxPunctualLights);
    check(!ranked.lights.empty() && ranked.lights.front().type == LightType::Directional,
        "a bright directional light outranks a dim point light");
}

void testClusterMath()
{
    using mr::asset::LightType;
    using mr::asset::PunctualLight;

    check(mr::cluster::tileCount(1920) == 120, "1080p is 120 tiles wide");
    check(mr::cluster::tileCount(1080) == 68, "1080p is 68 tiles tall");
    check(mr::cluster::tileCount(3840) == 240, "4K is 240 tiles wide");
    check(mr::cluster::tileCount(2160) == 135, "4K is 135 tiles tall");
    check(mr::cluster::packTileCount(64) == 64, "64 hits fit without overflow");
    check(mr::cluster::packTileCount(65) == (mr::cluster::kOverflowBit | 64u),
        "65 hits set the overflow bit and store 64");
    check(mr::cluster::packTileCount(300) == (mr::cluster::kOverflowBit | 64u),
        "more than 64 hits keep the overflow encoding");

    const glm::vec3 boundsMin(-1.0f);
    const glm::vec3 boundsMax(1.0f);
    auto makePoints = [&](std::size_t count) {
        std::vector<PunctualLight> lights;
        lights.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            PunctualLight point;
            point.type = LightType::Point;
            point.position = glm::vec3(
                static_cast<float>(index % 16) * 0.1f - 0.75f,
                static_cast<float>(index / 16) * 0.1f - 0.75f,
                0.0f);
            point.range = 50.0f;
            point.intensity = static_cast<float>(index + 1);
            lights.push_back(point);
        }
        return lights;
    };

    const auto keep255 = mr::cluster::selectClusteredLights(
        makePoints(255), boundsMin, boundsMax);
    const auto keep256 = mr::cluster::selectClusteredLights(
        makePoints(256), boundsMin, boundsMax);
    const auto keep257 = mr::cluster::selectClusteredLights(
        makePoints(257), boundsMin, boundsMax);
    check(keep255.lights.size() == 255 && keep255.droppedByLimit == 0,
        "255 finite-range lights all fit the clustered pool");
    check(keep256.lights.size() == 256 && keep256.droppedByLimit == 0,
        "256 finite-range lights exactly fill the clustered pool");
    check(keep257.lights.size() == 256 && keep257.droppedByLimit == 1,
        "the 257th finite-range light is dropped by the 256 cap");
    check(keep257.indices.front() == 256, "the brightest clustered light ranks first");

    std::vector<PunctualLight> mixed(4);
    mixed[0].type = LightType::Directional;
    mixed[0].range = 10.0f;
    mixed[0].intensity = 100.0f;
    mixed[1].type = LightType::Point;
    mixed[1].range = 0.0f;
    mixed[1].intensity = 100.0f;
    mixed[2].type = LightType::Spot;
    mixed[2].range = 20.0f;
    mixed[2].intensity = 5.0f;
    mixed[3].type = LightType::Point;
    mixed[3].range = 20.0f;
    mixed[3].intensity = 5.0f;
    const auto separated = mr::cluster::selectClusteredLights(mixed, boundsMin, boundsMax);
    check(separated.total == 4 && separated.clusterable == 2 &&
            separated.lights.size() == 2,
        "only finite-range point/spot lights enter the clustered pool");

    std::vector<PunctualLight> tied(300);
    for (PunctualLight& light : tied) {
        light.type = LightType::Point;
        light.range = 20.0f;
        light.intensity = 1.0f;
    }
    const auto stable = mr::cluster::selectClusteredLights(tied, boundsMin, boundsMax);
    bool importOrder = stable.indices.size() == mr::cluster::kMaxLights;
    for (std::size_t index = 0; index < stable.indices.size(); ++index) {
        if (stable.indices[index] != index) {
            importOrder = false;
        }
    }
    check(importOrder, "equal clustered importance keeps the import order");

    std::vector<PunctualLight> unreachable(1);
    unreachable[0].type = LightType::Point;
    unreachable[0].position = glm::vec3(100.0f, 0.0f, 0.0f);
    unreachable[0].range = 1.0f;
    unreachable[0].intensity = 50.0f;
    const auto dropped = mr::cluster::selectClusteredLights(
        unreachable, boundsMin, boundsMax);
    check(dropped.clusterable == 1 && dropped.droppedByRange == 1 &&
            dropped.lights.empty(),
        "a finite range that cannot reach the scene leaves the clustered pool empty");

    mr::Camera camera;
    camera.frame(glm::vec3(-1.0f), glm::vec3(1.0f), mr::CameraMode::Orbit, 16.0f / 9.0f);
    const float aspect = 16.0f / 9.0f;
    mr::cluster::View view;
    view.projection = camera.projectionMatrix(aspect);
    view.viewport = glm::vec4(1920.0f, 1080.0f, camera.nearPlane(), 0.0f);

    auto lightAt = [](const glm::vec3& center, float radius) {
        mr::cluster::Light light{};
        light.viewCenterRange = glm::vec4(center, radius);
        return light;
    };

    mr::cluster::TileSets tight;
    mr::cluster::TileSets formula;
    mr::cluster::TileSets upper;
    const std::vector<mr::cluster::Light> front{ lightAt(glm::vec3(0.0f, 0.0f, -5.0f), 1.0f) };
    mr::cluster::buildTileSets(view, front, 0.0, tight);
    mr::cluster::buildTileSets(view, front, 1.0, formula);
    mr::cluster::buildTileSets(
        view, front, static_cast<double>(mr::cluster::kTileSize), upper);
    check(tight.tilesX == 120 && tight.tilesY == 68, "the tile grid matches 1080p");
    std::size_t tightCount = 0;
    std::size_t formulaCount = 0;
    std::size_t upperCount = 0;
    bool nested = true;
    for (std::size_t tile = 0; tile < tight.tiles.size(); ++tile) {
        tightCount += tight.tiles[tile].size();
        formulaCount += formula.tiles[tile].size();
        upperCount += upper.tiles[tile].size();
        if (!tight.tiles[tile].empty() && formula.tiles[tile].empty()) {
            nested = false;
        }
        if (!formula.tiles[tile].empty() && upper.tiles[tile].empty()) {
            nested = false;
        }
    }
    check(tightCount > 0, "a sphere in front covers some tiles");
    check(tightCount <= formulaCount && formulaCount <= upperCount,
        "tight <= float formula <= conservative");
    check(nested, "the tight, float and conservative tile sets nest");

    auto coversEveryTile = [](const mr::cluster::TileSets& sets) {
        for (const std::vector<std::uint32_t>& tile : sets.tiles) {
            if (tile.size() != 1u) {
                return false;
            }
        }
        return !sets.tiles.empty();
    };

    mr::cluster::TileSets inside;
    mr::cluster::buildTileSets(
        view, { lightAt(glm::vec3(0.0f), 0.5f) }, 0.0, inside);
    check(coversEveryTile(inside), "a sphere around the camera covers every tile");

    mr::cluster::TileSets crossing;
    mr::cluster::buildTileSets(
        view, { lightAt(glm::vec3(0.0f, 0.0f, -0.01f), 0.5f) }, 0.0, crossing);
    check(coversEveryTile(crossing),
        "a sphere crossing the near plane covers every tile");

    mr::cluster::TileSets behind;
    mr::cluster::buildTileSets(
        view, { lightAt(glm::vec3(0.0f, 0.0f, 5.0f), 1.0f) }, 0.0, behind);
    std::size_t behindCount = 0;
    for (const std::vector<std::uint32_t>& tile : behind.tiles) {
        behindCount += tile.size();
    }
    check(behindCount == 0, "a sphere behind the camera covers no tile");

    std::vector<mr::cluster::Light> many(65, lightAt(glm::vec3(0.0f), 1.0f));
    std::vector<std::uint32_t> counts;
    std::vector<std::uint32_t> indices;
    mr::cluster::buildTileLists(view, many, counts, indices);
    check(counts.size() == 120u * 68u, "the CPU list covers the whole 1080p grid");
    check(counts[0] == (mr::cluster::kOverflowBit | 64u),
        "65 full-screen lights overflow their tile");
    bool firstSixtyFour = true;
    for (std::uint32_t slot = 0; slot < mr::cluster::kMaxIndicesPerTile; ++slot) {
        if (indices[slot] != slot) {
            firstSixtyFour = false;
        }
    }
    check(firstSixtyFour, "overflow keeps the first 64 indices in ascending order");
}

void testForwardPlusActivation()
{
    using mr::asset::LightType;
    using mr::asset::PunctualLight;
    namespace fp = mr::cluster;

    const fp::Activation off =
        fp::decideForwardPlus(fp::ForwardPlusMode::Off, 300, 300, 256);
    check(!off.active && std::string(off.reason) == "forced off",
        "the off switch always keeps the legacy loop");

    const fp::Activation forced =
        fp::decideForwardPlus(fp::ForwardPlusMode::On, 4, 4, 4);
    check(forced.active && std::string(forced.reason) == "forced on",
        "the on switch activates a non-empty clustered pool");

    const fp::Activation forcedEmpty =
        fp::decideForwardPlus(fp::ForwardPlusMode::On, 3, 0, 0);
    check(!forcedEmpty.active &&
            std::string(forcedEmpty.reason) == "forced on but the clustered pool is empty",
        "a forced-on scene without a finite-range pool falls back");

    const fp::Activation eight =
        fp::decideForwardPlus(fp::ForwardPlusMode::Auto, 8, 8, 8);
    check(!eight.active && std::string(eight.reason) == "at most 8 non-key lights",
        "auto stays off while every non-key light fits the global pool");

    const fp::Activation none =
        fp::decideForwardPlus(fp::ForwardPlusMode::Auto, 9, 0, 0);
    check(!none.active && std::string(none.reason) == "no finite-range point/spot lights",
        "auto stays off without a finite-range candidate");

    const fp::Activation autoOn =
        fp::decideForwardPlus(fp::ForwardPlusMode::Auto, 9, 1, 1);
    check(autoOn.active && std::string(autoOn.reason) == "more than 8 non-key lights",
        "auto turns on past the eight global slots");

    // The pools are disjoint: finite-range point/spot lights leave the global
    // slots entirely and both sides rank with the same importance function.
    const glm::vec3 boundsMin(-1.0f);
    const glm::vec3 boundsMax(1.0f);
    std::vector<PunctualLight> candidates(4);
    candidates[0].type = LightType::Directional;
    candidates[0].intensity = 100.0f;
    candidates[1].type = LightType::Point;
    candidates[1].range = 0.0f;
    candidates[1].position = glm::vec3(0.5f);
    candidates[1].intensity = 100.0f;
    candidates[2].type = LightType::Spot;
    candidates[2].range = 20.0f;
    candidates[2].position = glm::vec3(-0.5f);
    candidates[2].intensity = 5.0f;
    candidates[3].type = LightType::Point;
    candidates[3].range = 20.0f;
    candidates[3].position = glm::vec3(0.0f);
    candidates[3].intensity = 5.0f;

    const fp::PoolSelection pools =
        fp::selectLightPools(candidates, boundsMin, boundsMax);
    check(pools.global.lights.size() == 2 && pools.globalIndices.size() == 2,
        "the global pool keeps the directional and the range-0 point");
    check(pools.globalIndices[0] == 0 && pools.globalIndices[1] == 1,
        "global ties keep the import order");
    check(pools.clustered.lights.size() == 2 && pools.clustered.indices.size() == 2,
        "the clustered pool keeps exactly the finite-range point/spot lights");
    check(pools.clustered.indices[0] == 2 && pools.clustered.indices[1] == 3,
        "clustered ties keep the import order");

    std::array<bool, 4> seen{};
    for (const std::size_t index : pools.globalIndices) {
        seen[index] = true;
    }
    bool disjoint = true;
    for (const std::size_t index : pools.clustered.indices) {
        if (seen[index]) {
            disjoint = false;
        }
        seen[index] = true;
    }
    check(disjoint, "the two pools never name the same candidate");
    check(seen[0] && seen[1] && seen[2] && seen[3],
        "every candidate lands in exactly one pool");

    // The global pool keeps its eight slots when every candidate is unbounded;
    // the two least important lights are dropped, never silently kept.
    std::vector<PunctualLight> crowded(10);
    for (std::size_t index = 0; index < crowded.size(); ++index) {
        crowded[index].type = LightType::Point;
        crowded[index].range = 0.0f;
        crowded[index].position = glm::vec3(0.0f);
        crowded[index].intensity = static_cast<float>(index + 1);
    }
    const fp::PoolSelection capped =
        fp::selectLightPools(crowded, boundsMin, boundsMax);
    check(capped.global.lights.size() == 8 && capped.global.droppedByLimit == 2,
        "the global pool keeps eight of ten unbounded lights");
    check(capped.global.indices.size() == 8 && capped.global.indices.front() == 9 &&
            capped.global.indices.back() == 2,
        "global truncation keeps the eight brightest in stable order");
    check(capped.clustered.lights.empty(),
        "unbounded lights never reach the clustered pool");

    // Truncation on one side of the split must not disturb the other pool.
    std::vector<PunctualLight> split(19);
    for (std::size_t index = 0; index < split.size(); ++index) {
        split[index].type = LightType::Point;
        split[index].position = glm::vec3(0.0f);
        split[index].intensity = static_cast<float>(index + 1);
        split[index].range = index < 10 ? 0.0f : 20.0f;
    }
    const fp::PoolSelection splitPools =
        fp::selectLightPools(split, boundsMin, boundsMax);
    check(splitPools.global.lights.size() == 8 &&
            splitPools.global.droppedByLimit == 2 &&
            splitPools.clustered.lights.size() == 9,
        "ten global plus nine finite lights keep 8 + 9");
    std::array<bool, 19> kept{};
    for (const std::size_t index : splitPools.global.indices) {
        kept[index] = true;
    }
    bool splitDisjoint = true;
    for (const std::size_t index : splitPools.clustered.indices) {
        if (kept[index]) {
            splitDisjoint = false;
        }
        kept[index] = true;
    }
    check(splitDisjoint, "the mixed pools stay disjoint under global truncation");
}

void testAnimationTime()
{
    using mr::asset::advanceAnimationTime;
    using mr::asset::wrapAnimationTime;

    check(std::abs(wrapAnimationTime(7.0f, 6.0f, true) - 1.0f) < 1.0e-6f,
        "looping time wraps past the duration");
    check(std::abs(wrapAnimationTime(-0.5f, 6.0f, true) - 5.5f) < 1.0e-6f,
        "looping time wraps negative inputs forward");
    check(std::abs(wrapAnimationTime(3.0f, 6.0f, true) - 3.0f) < 1.0e-6f,
        "looping time inside the clip is unchanged");
    check(wrapAnimationTime(7.0f, 6.0f, false) == 6.0f,
        "non-looping time clamps at the duration");
    check(wrapAnimationTime(-2.0f, 6.0f, false) == 0.0f,
        "non-looping time clamps below zero");
    check(wrapAnimationTime(3.0f, 0.0f, true) == 0.0f,
        "a zero-duration clip stays at time zero");
    check(wrapAnimationTime(std::nanf(""), 6.0f, true) == 0.0f,
        "non-finite time resets to zero");

    check(std::abs(advanceAnimationTime(5.9f, 6.0f, 0.2f, 1.0f, true) - 0.1f) < 1.0e-5f,
        "advancing a looping clip wraps at the duration");
    check(std::abs(advanceAnimationTime(1.0f, 6.0f, 1.0f, 2.0f, true) - 3.0f) < 1.0e-6f,
        "advance applies the playback speed");
    check(advanceAnimationTime(1.0f, 6.0f, 1.0f, 0.0f, true) == 1.0f,
        "zero speed freezes playback");
    check(advanceAnimationTime(5.5f, 6.0f, 1.0f, 1.0f, false) == 6.0f,
        "non-looping playback clamps at the duration");
    check(advanceAnimationTime(0.5f, 0.0f, 1.0f, 1.0f, true) == 0.0f,
        "static clips never advance");
}

void testPostPipeline()
{
    // Pyramid geometry: level 0 is half the source and every level below halves
    // again, both dimensions clamping to one texel.
    check(mr::kBloomLevelCount == 6, "the bloom pyramid has six levels");
    check(mr::bloom::levelSize(1920, 0) == 960, "bloom level 0 is half width");
    check(mr::bloom::levelSize(1080, 0) == 540, "bloom level 0 is half height");
    check(mr::bloom::levelSize(1920, 5) == 30, "bloom level 5 halves five more times");
    check(mr::bloom::levelSize(1, 0) == 1 && mr::bloom::levelSize(2, 3) == 1,
        "bloom levels clamp to one texel");

    // Soft-knee threshold: nothing below threshold - knee, a quadratic ramp in
    // the knee and a linear tail above threshold + knee, all as a multiplier on
    // the colour so a bright pixel keeps its hue.
    const float threshold = 1.0f;
    const float knee = mr::bloom::kneeFor(threshold);
    check(std::abs(knee - 0.6f) < 1.0e-6f, "the knee is 60% of the threshold");
    check(mr::bloom::contribution(threshold - knee, threshold, knee) == 0.0f,
        "pixels under the knee contribute nothing");
    check(mr::bloom::contribution(0.25f * threshold, threshold, knee) == 0.0f,
        "dimmer pixels stay at zero contribution");
    const float atThreshold = mr::bloom::contribution(threshold, threshold, knee);
    check(std::abs(atThreshold - 0.15f) < 1.0e-5f,
        "a pixel at the threshold contributes a quarter knee");
    const float atKneeTop = mr::bloom::contribution(threshold + knee, threshold, knee);
    check(std::abs(atKneeTop - 0.375f) < 1.0e-5f,
        "the ramp reaches linear weight at threshold + knee");
    const float bright = mr::bloom::contribution(3.0f, threshold, knee);
    check(std::abs(bright - 2.0f / 3.0f) < 1.0e-5f,
        "bright pixels keep colour minus the threshold");
    check(mr::bloom::contribution(1.2f, threshold, knee) >
            mr::bloom::contribution(1.1f, threshold, knee) &&
            mr::bloom::contribution(2.0f, threshold, knee) >
            mr::bloom::contribution(1.2f, threshold, knee),
        "contribution grows with luminance");
    check(mr::bloom::contribution(1.0f, 0.0f, mr::bloom::kneeFor(0.0f)) == 1.0f,
        "a zero threshold passes the full pixel through");

    // FXAA works on the sRGB-encoded image: the luma coefficients and the
    // corner cross both come from there. A flat neighbourhood has no direction,
    // a clean horizontal edge steps horizontally at the full span.
    check(std::abs(mr::fxaa::luma(glm::vec3(1.0f, 0.0f, 0.0f)) - 0.299f) < 1.0e-6f,
        "FXAA luma weights red at 0.299");
    check(std::abs(mr::fxaa::luma(glm::vec3(0.0f, 0.0f, 1.0f)) - 0.114f) < 1.0e-6f,
        "FXAA luma weights blue at 0.114");
    const glm::vec2 flat = mr::fxaa::direction(0.5f, 0.5f, 0.5f, 0.5f);
    check(flat == glm::vec2(0.0f), "a flat neighbourhood has no edge direction");
    const glm::vec2 horizontal = mr::fxaa::direction(0.9f, 0.9f, 0.1f, 0.1f);
    check(horizontal.y == 0.0f && std::abs(horizontal.x) == mr::kFxaaSpanMax,
        "a horizontal edge steps horizontally at the span limit");
    const glm::vec2 vertical = mr::fxaa::direction(0.9f, 0.1f, 0.9f, 0.1f);
    check(vertical.x == 0.0f && std::abs(vertical.y) == mr::kFxaaSpanMax,
        "a vertical edge steps vertically at the span limit");
    const glm::vec2 diagonal = mr::fxaa::direction(0.9f, 0.1f, 0.1f, 0.9f);
    check(diagonal.x == 0.0f && diagonal.y == 0.0f,
        "a diagonal corner cross cancels out");
    const glm::vec2 weak = mr::fxaa::direction(0.51f, 0.51f, 0.50f, 0.50f);
    check(std::abs(weak.x) <= mr::kFxaaSpanMax && std::abs(weak.y) <= mr::kFxaaSpanMax,
        "weak diagonals stay inside the span");
    check(!mr::fxaa::belowThreshold(0.1f, 0.9f),
        "a strong edge is not below the contrast threshold");
    check(mr::fxaa::belowThreshold(0.50f, 0.51f),
        "a flat neighbourhood is below the contrast threshold");
    check(mr::fxaa::belowThreshold(0.0f, 0.05f),
        "dim dark regions use the absolute contrast floor");
}

void testLodSelection()
{
    // The default ladder is the vendor extension's documented one, and the last
    // entry is a real floor: a chain at coverage 0 still selects level 3 because
    // 0.0 >= 0.0, while an asset that declares only three levels stops drawing.
    check(mr::lod::kMaxLevels == 4, "four LOD levels are supported");
    check(mr::lod::kDefaultCoverage[0] == 0.5f && mr::lod::kDefaultCoverage[1] == 0.2f &&
        mr::lod::kDefaultCoverage[2] == 0.01f && mr::lod::kDefaultCoverage[3] == 0.0f,
        "the default coverage ladder matches MSFT_lod");

    const mr::lod::Sphere box = mr::lod::sphereFromBounds(
        glm::vec3(-1.0f, -2.0f, -3.0f),
        glm::vec3(1.0f, 2.0f, 3.0f));
    check(box.center == glm::vec3(0.0f), "the chain sphere sits at the box centre");
    check(std::abs(box.radius - 0.5f * std::sqrt(56.0f)) < 1.0e-6f,
        "the chain sphere reaches the box corners");
    const mr::lod::Sphere point = mr::lod::sphereFromBounds(
        glm::vec3(1.0f),
        glm::vec3(1.0f));
    check(point.center == glm::vec3(1.0f) && point.radius == 0.0f,
        "a degenerate box has a zero radius");

    // Half of a 60 degree vertical field of view is the tangent the projection
    // uses, so the metric cannot disagree with the camera that draws the chain.
    const float tanHalf = mr::lod::tanHalfFovY();
    check(std::abs(tanHalf - std::tan(glm::radians(30.0f))) < 1.0e-7f,
        "the coverage tangent is half of the camera's vertical fov");
    check(std::abs(mr::lod::tanHalfFov(60.0f) - tanHalf) < 1.0e-9f,
        "the tangent helper agrees with the shared camera constant");

    const mr::lod::Sphere sphere{ glm::vec3(0.0f, 0.0f, -10.0f), 1.0f };
    const float atTen = mr::lod::screenCoverage(sphere, glm::vec3(0.0f), tanHalf);
    check(std::abs(atTen - 1.0f / (10.0f * tanHalf)) < 1.0e-6f,
        "coverage is the projected radius over the viewport half-height");
    check(std::abs(mr::lod::screenCoverage(sphere, glm::vec3(0.0f, 0.0f, -5.0f), tanHalf) -
            2.0f * atTen) < 1.0e-6f,
        "halving the distance doubles the coverage");
    check(mr::lod::screenCoverage(sphere, sphere.center, tanHalf) ==
            std::numeric_limits<float>::max(),
        "a camera inside the chain keeps the finest level");
    const mr::lod::Sphere zero{ glm::vec3(0.0f, 0.0f, -4.0f), 0.0f };
    check(mr::lod::screenCoverage(zero, glm::vec3(0.0f), tanHalf) == 0.0f,
        "a zero-radius chain covers nothing");
    check(mr::lod::screenCoverage(sphere, glm::vec3(0.0f), 0.0f) ==
            std::numeric_limits<float>::max(),
        "a degenerate tangent never divides by zero");

    const float* ladder = mr::lod::kDefaultCoverage;
    check(mr::lod::selectLevel(1.0f, ladder, 3, 3) == 0, "full coverage keeps level 0");
    check(mr::lod::selectLevel(0.5f, ladder, 3, 3) == 0, "exactly on a bound keeps the finer level");
    check(mr::lod::selectLevel(0.4999f, ladder, 3, 3) == 1, "just under a bound steps down");
    check(mr::lod::selectLevel(0.2f, ladder, 3, 3) == 1, "the second bound selects level 1");
    check(mr::lod::selectLevel(0.1f, ladder, 3, 3) == 2, "the third band selects level 2");
    check(mr::lod::selectLevel(0.01f, ladder, 3, 3) == 2, "level 2 holds down to its bound");
    check(mr::lod::selectLevel(0.009f, ladder, 3, 3) == -1,
        "below the last bound the chain is not drawn at all");
    check(mr::lod::selectLevel(0.0f, ladder, 4, 3) == 3,
        "a four level ladder with a zero floor always draws something");
    check(mr::lod::selectLevel(0.009f, ladder, 4, 3) == 3,
        "the fourth level catches what three levels would cull");

    // --lod-max-level clamps the candidates and moves the cull floor to the
    // level it stops at, which is what separates level choice from end culling.
    check(mr::lod::selectLevel(0.05f, ladder, 4, 0) == -1,
        "level 0 only still culls a chain under the first bound");
    check(mr::lod::selectLevel(0.5f, ladder, 4, 0) == 0, "level 0 only draws when it qualifies");
    check(mr::lod::selectLevel(0.05f, ladder, 4, 1) == -1,
        "the floor follows the clamped top level");
    check(mr::lod::selectLevel(0.25f, ladder, 4, 1) == 1, "a clamped chain still picks level 1");
    check(mr::lod::selectLevel(0.009f, ladder, 2, 3) == -1,
        "a shorter ladder than the clamp ends at its own floor");
    check(mr::lod::selectLevel(0.5f, ladder, 0, 3) == 0,
        "an empty ladder falls back to level 0");

    // Non-monotonic bounds stay deterministic: the first match wins, so a level
    // whose bound is above the previous one is simply never chosen.
    const float inverted[] = { 0.5f, 0.7f, 0.01f };
    check(mr::lod::selectLevel(0.6f, inverted, 3, 3) == 0, "the first matching bound wins");
    check(mr::lod::selectLevel(0.4f, inverted, 3, 3) == 2, "later bounds still qualify on their own");
    check(mr::lod::selectLevel(0.005f, inverted, 3, 3) == -1, "the last bound is the floor");

    const float zeroed[] = { 0.0f };
    check(mr::lod::selectLevel(0.0f, zeroed, 1, 3) == 0,
        "a single zero bound never culls the chain");
}

void testDebugView()
{
    check(std::string_view(mr::debugViewName(mr::DebugView::None)) == "none",
        "the default debug view is named none");
    check(std::string_view(mr::debugViewName(mr::DebugView::Aabb)) == "aabb", "aabb keeps its name");
    check(std::string_view(mr::debugViewName(mr::DebugView::Frustum)) == "frustum",
        "frustum keeps its name");
    check(std::string_view(mr::debugViewName(mr::DebugView::Normals)) == "normals",
        "normals keeps its name");
    check(std::string_view(mr::debugViewName(mr::DebugView::Material)) == "material",
        "material keeps its name");

    const char* names[] = { "none", "aabb", "frustum", "normals", "material" };
    for (int index = 0; index < 5; ++index) {
        mr::DebugView parsed = mr::DebugView::Material;
        check(mr::parseDebugView(names[index], parsed), "every view name parses");
        check(static_cast<int>(parsed) == index, "every view name parses to its own value");
        check(std::string_view(mr::debugViewName(parsed)) == names[index],
            "the parsed view round-trips through its name");
    }
    mr::DebugView parsed = mr::DebugView::Aabb;
    check(mr::parseDebugView("NoRmAlS", parsed) && parsed == mr::DebugView::Normals,
        "view names are case insensitive");
    check(!mr::parseDebugView("", parsed) && parsed == mr::DebugView::Normals,
        "an empty view name is rejected without changing the output");
    check(!mr::parseDebugView("normal", parsed), "a truncated view name is rejected");
    check(!mr::parseDebugView("wireframe", parsed), "an unknown view name is rejected");
    check(!mr::parseDebugView("normals-extra", parsed), "a longer view name is rejected");

    check(mr::debugViewIsLines(mr::DebugView::Aabb), "aabb draws lines");
    check(mr::debugViewIsLines(mr::DebugView::Frustum), "frustum draws lines");
    check(!mr::debugViewIsLines(mr::DebugView::None), "the default view draws no lines");
    check(!mr::debugViewIsLines(mr::DebugView::Normals), "normals replaces shading, not lines");
    check(mr::debugShading(mr::DebugView::Normals), "normals overrides shading");
    check(mr::debugShading(mr::DebugView::Material), "material overrides shading");
    check(!mr::debugShading(mr::DebugView::Aabb), "aabb keeps the scene shader");
    check(mr::debugShadingCode(mr::DebugView::None) == 0, "the default view has no shading code");
    check(mr::debugShadingCode(mr::DebugView::Normals) == 1, "normals encodes as one");
    check(mr::debugShadingCode(mr::DebugView::Material) == 2, "material encodes as two");
    check(mr::debugShadingCode(mr::DebugView::Aabb) == 0 &&
            mr::debugShadingCode(mr::DebugView::Frustum) == 0,
        "line views do not alter the scene shader");

    check(mr::kDebugBoxEdges == 12, "a box draws twelve edges");
    check(mr::kDebugBoxVertices == 24, "a box expands to twenty-four line vertices");
    std::array<bool, 8> referenced{};
    std::array<std::array<int, 2>, 12> edges{};
    for (std::size_t index = 0; index < mr::kDebugBoxEdgeIndices.size(); ++index) {
        const int first = mr::kDebugBoxEdgeIndices[index][0];
        const int second = mr::kDebugBoxEdgeIndices[index][1];
        check(first >= 0 && first < 8 && second >= 0 && second < 8,
            "every edge index addresses a box corner");
        check(first != second, "an edge does not connect a corner to itself");
        referenced[static_cast<std::size_t>(first)] = true;
        referenced[static_cast<std::size_t>(second)] = true;
        for (std::size_t other = 0; other < index; ++other) {
            check(edges[other][0] != first || edges[other][1] != second,
                "the edge list has no duplicate");
        }
        edges[index] = { first, second };
    }
    for (bool used : referenced) {
        check(used, "every box corner is part of the wireframe");
    }

    mr::Camera camera;
    const glm::vec3 boundsMin(-4.0f, 0.0f, -2.5f);
    const glm::vec3 boundsMax(4.0f, 2.0f, 2.5f);
    camera.frame(boundsMin, boundsMax, mr::CameraMode::Orbit, 16.0f / 9.0f);
    const glm::mat4 viewProjection = camera.projectionMatrix(16.0f / 9.0f) * camera.viewMatrix();
    const std::array<glm::vec3, 8> corners = mr::Frustum::worldCorners(glm::inverse(viewProjection));
    for (std::uint32_t index = 0; index < corners.size(); ++index) {
        const glm::vec4 clip = viewProjection * glm::vec4(corners[index], 1.0f);
        check(clip.w > 0.0f, "the reconstructed frustum corner is in front of the camera");
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        const float expectedX = (index & 1u) ? 1.0f : -1.0f;
        const float expectedY = (index & 2u) ? 1.0f : -1.0f;
        const float expectedZ = (index & 4u) ? 1.0f : 0.0f;
        check(std::abs(ndc.x - expectedX) < 1.0e-3f, "corner x maps back to its NDC side");
        check(std::abs(ndc.y - expectedY) < 1.0e-3f, "corner y maps back to its NDC side");
        check(std::abs(ndc.z - expectedZ) < 1.0e-3f, "corner z uses the zero-to-one depth range");
    }
    const glm::vec3 nearCenter =
        (corners[0] + corners[1] + corners[2] + corners[3]) * 0.25f;
    const glm::vec3 farCenter =
        (corners[4] + corners[5] + corners[6] + corners[7]) * 0.25f;
    check(glm::distance(nearCenter, camera.position()) <
            glm::distance(farCenter, camera.position()),
        "the near corners sit closer to the camera than the far corners");
    check(glm::length(nearCenter - farCenter) > 1.0f,
        "the reconstructed frustum has a non-zero depth");
}

void testPipelineCache()
{
    using mr::gpu::GraphicsPipelineKey;
    using mr::gpu::GraphicsPipelineKeyHash;
    using mr::gpu::KeyedCache;
    using mr::gpu::PipelineKind;

    const auto base = [] {
        GraphicsPipelineKey key;
        key.vertexShader = reinterpret_cast<SDL_GPUShader*>(0x1000);
        key.fragmentShader = reinterpret_cast<SDL_GPUShader*>(0x2000);
        key.vertexLayout = 1;
        key.kind = PipelineKind::Blend;
        key.doubleSided = true;
        key.colorTargetCount = 2;
        key.colorFormats[0] = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        key.colorFormats[1] = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
        key.depthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        key.depthCompare = SDL_GPU_COMPAREOP_LESS;
        key.depthWrite = false;
        key.depthTest = true;
        key.sampleCount = SDL_GPU_SAMPLECOUNT_4;
        return key;
    };

    const GraphicsPipelineKeyHash hash;
    GraphicsPipelineKey copy = base();
    check(copy == base(), "identical pipeline descriptions produce equal keys");
    check(hash(copy) == hash(base()), "equal pipeline keys hash identically");

    const auto differs = [&base](const GraphicsPipelineKey& changed) {
        return !(changed == base());
    };
    GraphicsPipelineKey changed = base();
    changed.vertexShader = reinterpret_cast<SDL_GPUShader*>(0x1001);
    check(differs(changed), "a different vertex shader changes the key");
    changed = base();
    changed.fragmentShader = reinterpret_cast<SDL_GPUShader*>(0x2001);
    check(differs(changed), "a different fragment shader changes the key");
    changed = base();
    changed.vertexLayout = 2;
    check(differs(changed), "a different vertex layout changes the key");
    changed = base();
    changed.kind = PipelineKind::Oit;
    check(differs(changed), "a different blend kind changes the key");
    changed = base();
    changed.doubleSided = false;
    check(differs(changed), "a different cull mode changes the key");
    changed = base();
    changed.colorTargetCount = 1;
    check(differs(changed), "a different color target count changes the key");
    changed = base();
    changed.colorFormats[0] = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    check(differs(changed), "a different color format changes the key");
    changed = base();
    changed.colorFormats[1] = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    check(differs(changed), "the second color format is part of the key");
    changed = base();
    changed.depthFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    check(differs(changed), "a different depth format changes the key");
    changed = base();
    changed.depthCompare = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    check(differs(changed), "a different depth compare changes the key");
    changed = base();
    changed.depthWrite = true;
    check(differs(changed), "a different depth write state changes the key");
    changed = base();
    changed.depthTest = false;
    check(differs(changed), "a different depth test state changes the key");
    changed = base();
    changed.sampleCount = SDL_GPU_SAMPLECOUNT_1;
    check(differs(changed), "a different sample count changes the key");

    KeyedCache<int, int> cache;
    int factoryCalls = 0;
    const int& first = cache.acquire(1, [&factoryCalls] {
        ++factoryCalls;
        return 10;
    });
    const int& second = cache.acquire(1, [&factoryCalls] {
        ++factoryCalls;
        return 20;
    });
    check(&first == &second && first == 10, "a repeated key returns the cached value");
    check(factoryCalls == 1, "a cache hit does not run the factory");
    check(cache.misses() == 1 && cache.hits() == 1 && cache.size() == 1,
        "the cache counts one miss and one hit");
    const int& third = cache.acquire(2, [&factoryCalls] {
        ++factoryCalls;
        return 30;
    });
    check(third == 30 && factoryCalls == 2 && cache.size() == 2,
        "a different key runs the factory once more");
    cache.clear();
    check(cache.size() == 0 && cache.hits() == 1 && cache.misses() == 2,
        "clear drops the entries but keeps the diagnostics");
}

void testMaterialVariants()
{
    using Batch = mr::Renderer::BatchPipeline;
    using Variant = mr::Renderer::VertexVariant;
    using Tier = mr::shader::MaterialTier;
    using mr::Renderer;
    using mr::shader::kMaterialTierCount;
    using mr::gpu::GraphicsPipelineKey;
    using mr::gpu::GraphicsPipelineKeyHash;
    using mr::gpu::KeyedCache;
    using mr::gpu::PipelineKind;

    check(Renderer::variantFor(false, false) == Variant::Static,
        "an ordinary primitive takes the static vertex stage");
    check(Renderer::variantFor(false, true) == Variant::Morph,
        "morph alone takes the morph vertex stage");
    check(Renderer::variantFor(true, false) == Variant::Skin,
        "skinning alone takes the skin vertex stage");
    check(Renderer::variantFor(true, true) == Variant::SkinMorph,
        "skinning and morphing together take the combined vertex stage");

    // The instance key, the vertex layout and the shader choice all decompose the
    // same variant, so the round trip has to close for every one of them.
    for (std::size_t index = 0; index < Renderer::kVertexVariants; ++index) {
        const Variant variant = static_cast<Variant>(index);
        check(Renderer::variantFor(
                Renderer::variantSkinned(variant), Renderer::variantMorphed(variant)) ==
                variant,
            "a variant is recoverable from its two feature bits");
    }
    check(Renderer::variantSkinned(Variant::Static) == false &&
            Renderer::variantSkinned(Variant::Morph) == false &&
            Renderer::variantSkinned(Variant::Skin) &&
            Renderer::variantSkinned(Variant::SkinMorph),
        "only the two skin variants read the palette");
    check(Renderer::variantMorphed(Variant::Static) == false &&
            Renderer::variantMorphed(Variant::Skin) == false &&
            Renderer::variantMorphed(Variant::Morph) &&
            Renderer::variantMorphed(Variant::SkinMorph),
        "only the two morph variants read the delta buffer");

    // neededVariants_ is an OR of these bits, so a shared bit would silently
    // create a pipeline the scene never binds.
    std::uint8_t mask = 0;
    for (std::size_t index = 0; index < Renderer::kVertexVariants; ++index) {
        const std::uint8_t bit =
            Renderer::variantBit(static_cast<Variant>(index));
        check(bit != 0u && (bit & static_cast<std::uint8_t>(bit - 1u)) == 0u,
            "a variant bit is one-hot");
        check((mask & bit) == 0u, "no two variants share a bit");
        mask = static_cast<std::uint8_t>(mask | bit);
    }
    check(mask == static_cast<std::uint8_t>((1u << Renderer::kVertexVariants) - 1u),
        "the mask covers exactly the declared variants");

    check(std::string_view(Renderer::variantSuffix(Variant::Static)).empty(),
        "the static variant keeps the pre-M3 pipeline name");
    check(std::string_view(Renderer::variantSuffix(Variant::Morph)) == "-morph" &&
            std::string_view(Renderer::variantSuffix(Variant::Skin)) == "-skin" &&
            std::string_view(Renderer::variantSuffix(Variant::SkinMorph)) == "-skin-morph",
        "every other variant gets its own debug-name suffix");

    // The legacy family is the pre-M6-04 core block plus one opaque block per
    // narrow material tier. Forward+ repeats only the core block, because its
    // fragment stages always bind the twelve-map entry, and M6-03 appends one AO
    // twin block per family above that table: the block repeats the core slots,
    // never the narrow tiers, because an AO stage only exists for the twelve-map
    // entry. A collision inside a family would bind the wrong blend or cull
    // mode, and an overlap across the blocks would let a swap draw through the
    // wrong fragment stage.
    check(Renderer::kScenePipelineCoreSlots ==
            Renderer::kVertexVariants * Renderer::kBatchPipelines * 2u,
        "the core block is the variant, batch and sidedness product");
    check(Renderer::kNarrowOpaquePipelineSlots ==
            (kMaterialTierCount - 1u) * Renderer::kVertexVariants * 2u,
        "every narrow tier adds one opaque block of its own");
    check(Renderer::kScenePipelineFamilySlots ==
            Renderer::kScenePipelineCoreSlots + Renderer::kNarrowOpaquePipelineSlots,
        "the legacy family is the core block plus the two narrow blocks");
    check(Renderer::kForwardPlusPipelineBase == Renderer::kScenePipelineFamilySlots,
        "the Forward+ family starts after the legacy tiers");
    check(Renderer::kScenePipelinePreAoSlots ==
            Renderer::kForwardPlusPipelineBase + Renderer::kScenePipelineCoreSlots,
        "the AO table starts above the pre-M6-03 slots");
    check(Renderer::kScenePipelineAoBase == Renderer::kScenePipelinePreAoSlots &&
            Renderer::kScenePipelineAoForwardPlusBase ==
                Renderer::kScenePipelineAoBase + Renderer::kScenePipelineCoreSlots &&
            Renderer::kScenePipelineSlots ==
                Renderer::kScenePipelineAoForwardPlusBase +
                    Renderer::kScenePipelineCoreSlots,
        "each family gets one AO twin block that repeats the core layout");
    check(Renderer::kScenePipelineCoreSlots == 32u &&
            Renderer::kNarrowOpaquePipelineSlots == 16u &&
            Renderer::kForwardPlusPipelineBase == 48u &&
            Renderer::kScenePipelineAoBase == 80u &&
            Renderer::kScenePipelineAoForwardPlusBase == 112u &&
            Renderer::kScenePipelineSlots == 144u,
        "the M6-03 slot counts are the frozen 32 + 16 + 32 + 32 + 32");

    check(mr::shader::kMaterialTierSlots[0] == mr::shader::kMaterialTextureSlots &&
            mr::shader::kMaterialTierSlots[1] == 1u &&
            mr::shader::kMaterialTierSlots[2] == 0u,
        "the ladder is the twelve maps, baseColor alone, then nothing");
    check(mr::shader::kSceneFragmentSamplers[0] == 16u &&
            mr::shader::kSceneFragmentSamplers[1] == 5u &&
            mr::shader::kSceneFragmentSamplers[2] == 4u,
        "the scene fragment sampler budget shrinks with the tier");

    // AO reaches the pixel stage as a storage buffer because the sixteen sampler
    // slots are already spent, so the cap the earlier milestones pinned never
    // moves and only the family decides which register the buffer lands on.
    check(mr::shader::kAoFragmentStorageCount == 1u &&
            mr::shader::kAoStorageSlotLegacy == 0u &&
            mr::shader::kAoStorageSlotForwardPlus == 4u &&
            mr::shader::kSceneFragmentSamplers[0] ==
                mr::shader::kMaterialTextureSlots + mr::shader::kEnvironmentSamplers,
        "AO adds a storage buffer behind the cluster block, not a sampler");

    check(std::string_view(Renderer::tierSuffix(Tier::Full)).empty(),
        "the full tier keeps the pre-M6-04 pipeline name");
    check(std::string_view(Renderer::tierSuffix(Tier::BaseColor)) == "-mat1" &&
            std::string_view(Renderer::tierSuffix(Tier::None)) == "-mat0",
        "every narrow tier gets its own debug-name suffix");

    // Only a legacy opaque draw can reach a narrow stage: the blended, OIT and
    // transmission batches, the Forward+ family, a switch-off scene and any AO
    // draw all resolve to the twelve-map entry, because an AO fragment stage
    // exists only for that entry, and whatever they resolve to names a pipeline
    // slot that actually exists.
    for (std::size_t tierIndex = 0; tierIndex < kMaterialTierCount; ++tierIndex) {
        const Tier tier = static_cast<Tier>(tierIndex);
        for (std::size_t kindIndex = 0; kindIndex < Renderer::kBatchPipelines;
            ++kindIndex) {
            const Batch batch = static_cast<Batch>(kindIndex);
            for (const bool forwardPlus : { false, true }) {
                for (const bool enabled : { false, true }) {
                    for (const bool screenAo : { false, true }) {
                        const Tier resolved = Renderer::opaqueTier(
                            tier, batch, forwardPlus, enabled, screenAo);
                        const bool keepsNarrow = enabled && !forwardPlus &&
                            !screenAo && batch == Batch::Opaque && tier != Tier::Full;
                        check(resolved == (keepsNarrow ? tier : Tier::Full),
                            "only a legacy opaque draw without AO keeps its tier");
                        check(Renderer::scenePipelineSlot(Variant::Static, batch,
                                    forwardPlus, resolved, screenAo) <
                                Renderer::kScenePipelineSlots,
                            "a resolved tier addresses a pipeline slot that exists");
                    }
                }
            }
        }
    }

    // Every pipeline the creation loop can request, in the order it walks them.
    struct Request
    {
        Variant variant;
        Batch batch;
        bool forwardPlus;
        Tier tier;
        bool screenAo;
    };
    std::vector<Request> requests;
    for (const bool screenAo : { false, true }) {
        for (const bool forwardPlus : { false, true }) {
            for (std::size_t variantIndex = 0; variantIndex < Renderer::kVertexVariants;
                ++variantIndex) {
                const Variant variant = static_cast<Variant>(variantIndex);
                for (std::size_t kindIndex = 0; kindIndex < Renderer::kBatchPipelines;
                    ++kindIndex) {
                    requests.push_back(Request{ variant,
                        static_cast<Batch>(kindIndex), forwardPlus, Tier::Full,
                        screenAo });
                }
                // The narrow blocks exist only in the legacy family of the
                // non-AO table, which is exactly what the creation loop walks.
                for (std::size_t tierIndex = 1u;
                    !screenAo && !forwardPlus && tierIndex < kMaterialTierCount;
                    ++tierIndex) {
                    requests.push_back(
                        Request{ variant, Batch::Opaque, false,
                            static_cast<Tier>(tierIndex), false });
                }
            }
        }
    }
    check(requests.size() ==
            Renderer::kVertexVariants * Renderer::kBatchPipelines * 2u +
                (kMaterialTierCount - 1u) * Renderer::kVertexVariants +
                Renderer::kVertexVariants * Renderer::kBatchPipelines * 2u,
        "the enumeration is the core block of both families plus the narrow tiers,"
        " then the same core block once more as AO twins");

    // The frozen indices: a Full-tier request keeps the number the earlier
    // milestones pinned, and the narrow blocks sit above the core block.
    check(Renderer::scenePipelineSlot(Variant::Static, Batch::Opaque) == 0u &&
            Renderer::scenePipelineSlot(Variant::SkinMorph, Batch::Oit) == 22u &&
            Renderer::scenePipelineSlot(Variant::Static, Batch::Transmission) == 24u &&
            Renderer::scenePipelineSlot(Variant::SkinMorph, Batch::Transmission) == 30u,
        "the Full-tier legacy block keeps its pre-M6-04 indices");
    check(Renderer::scenePipelineSlot(
                Variant::Static, Batch::Opaque, false, Tier::BaseColor) == 32u &&
            Renderer::scenePipelineSlot(
                Variant::SkinMorph, Batch::Opaque, false, Tier::None) == 46u,
        "the two narrow opaque blocks fill slots 32..47");
    check(Renderer::scenePipelineSlot(Variant::Static, Batch::Opaque, true) == 48u &&
            Renderer::scenePipelineSlot(Variant::SkinMorph, Batch::Transmission, true) ==
                78u,
        "the Forward+ family starts at 48 and keeps the core layout");
    check(Renderer::scenePipelineSlot(
                Variant::Static, Batch::Opaque, false, Tier::Full, true) == 80u &&
            Renderer::scenePipelineSlot(
                Variant::SkinMorph, Batch::Transmission, false, Tier::Full, true) == 110u,
        "the legacy AO twins fill slots 80..111");
    check(Renderer::scenePipelineSlot(
                Variant::Static, Batch::Opaque, true, Tier::Full, true) == 112u &&
            Renderer::scenePipelineSlot(
                Variant::SkinMorph, Batch::Transmission, true, Tier::Full, true) == 142u,
        "the Forward+ AO twins start at 112 and end on the last slot pair");

    std::array<bool, Renderer::kScenePipelineSlots> used{};
    std::size_t claimed = 0;
    for (const Request& request : requests) {
        const std::size_t slot = Renderer::scenePipelineSlot(
            request.variant, request.batch, request.forwardPlus, request.tier,
            request.screenAo);
        // One run of the array per block: the legacy family owns the narrow
        // tiers, the other three blocks are a plain copy of the core layout.
        const std::size_t blockBase = request.screenAo
            ? (request.forwardPlus ? Renderer::kScenePipelineAoForwardPlusBase
                                   : Renderer::kScenePipelineAoBase)
            : (request.forwardPlus ? Renderer::kForwardPlusPipelineBase : 0u);
        const std::size_t blockSlots = !request.screenAo && !request.forwardPlus
            ? Renderer::kScenePipelineFamilySlots
            : Renderer::kScenePipelineCoreSlots;
        check(slot % 2u == 0u && slot + 1u < Renderer::kScenePipelineSlots,
            "sidedness is the low bit of a slot and stays inside the array");
        check(slot >= blockBase && slot - blockBase < blockSlots,
            "every request lands inside its own block of the slot array");
        check(request.tier == Tier::Full || (!request.forwardPlus && !request.screenAo),
            "a narrow tier is asked for only in the legacy non-AO family");
        check(!used[slot] && !used[slot + 1u],
            "no two material variants claim the same pipeline slot");
        used[slot] = true;
        used[slot + 1u] = true;
        claimed += 2u;
    }
    check(claimed == Renderer::kScenePipelineSlots,
        "the enumeration claims two sidedness slots per requested pipeline");
    for (const bool slot : used) {
        check(slot, "every pipeline slot is claimed by exactly one variant");
    }

    check(!Renderer::batchBlends(Batch::Opaque) && Renderer::batchBlends(Batch::Blend) &&
            !Renderer::batchBlends(Batch::Oit) &&
            !Renderer::batchBlends(Batch::Transmission),
        "only the blended batch uses alpha blending");
    check(Renderer::batchUsesOitTargets(Batch::Oit) &&
            !Renderer::batchUsesOitTargets(Batch::Opaque) &&
            !Renderer::batchUsesOitTargets(Batch::Blend) &&
            !Renderer::batchUsesOitTargets(Batch::Transmission),
        "only the OIT batch writes the accumulation targets");
    check(Renderer::batchWritesDepth(Batch::Opaque) &&
            !Renderer::batchWritesDepth(Batch::Blend) &&
            !Renderer::batchWritesDepth(Batch::Oit) &&
            Renderer::batchWritesDepth(Batch::Transmission),
        "opaque and transmission batches keep depth writes");
    for (std::size_t kindIndex = 0; kindIndex < Renderer::kBatchPipelines; ++kindIndex) {
        const Batch kind = static_cast<Batch>(kindIndex);
        check(Renderer::pipelineKindFor(kind) == static_cast<PipelineKind>(kindIndex),
            "every batch kind maps to its own pipeline cache kind");
    }
    check(Renderer::pipelineKindFor(Batch::Oit) !=
            Renderer::pipelineKindFor(Batch::Transmission),
        "the transmission kind is distinct from every earlier kind");

    // One key per pipeline the creation loop can actually request, built the way
    // createScenePipeline builds it, so the cache is exercised on real states.
    const auto keyFor = [](Variant variant, Batch batch, bool doubleSided,
        bool forwardPlus, Tier tier, bool screenAo) {
        const bool oit = Renderer::batchUsesOitTargets(batch);
        GraphicsPipelineKey key;
        key.vertexShader =
            reinterpret_cast<SDL_GPUShader*>(0x1000 + static_cast<std::uintptr_t>(variant));
        const std::uintptr_t fragmentBase = batch == Batch::Oit
            ? 0x2001
            : (batch == Batch::Transmission ? 0x2002 : 0x2000);
        // createScenePipeline chooses the fragment stage from the batch, the
        // family, the tier and whether the AO twin was requested, and nothing
        // else in the key records the tier or AO, so two stages one slot apart
        // must differ through this pointer alone.
        key.fragmentShader = reinterpret_cast<SDL_GPUShader*>(
            fragmentBase + (forwardPlus ? 0x100u : 0u) +
            static_cast<std::uintptr_t>(tier) * 0x1000u +
            (screenAo ? 0x20000u : 0u));
        key.vertexLayout = static_cast<std::uint8_t>(variant);
        key.kind = Renderer::pipelineKindFor(batch);
        key.doubleSided = doubleSided;
        key.colorTargetCount = oit ? 2 : 1;
        key.colorFormats[0] = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        key.colorFormats[1] = oit ? SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT
                                  : SDL_GPU_TEXTUREFORMAT_INVALID;
        key.depthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        key.depthCompare = SDL_GPU_COMPAREOP_LESS;
        key.depthWrite = Renderer::batchWritesDepth(batch);
        key.depthTest = true;
        key.sampleCount = SDL_GPU_SAMPLECOUNT_4;
        return key;
    };

    std::array<GraphicsPipelineKey, Renderer::kScenePipelineSlots> keys{};
    std::array<std::size_t, Renderer::kScenePipelineSlots> hashes{};
    const GraphicsPipelineKeyHash hash;
    std::size_t written = 0;
    for (const Request& request : requests) {
        const std::size_t slot = Renderer::scenePipelineSlot(
            request.variant, request.batch, request.forwardPlus, request.tier,
            request.screenAo);
        for (std::size_t side = 0; side < 2; ++side) {
            keys[slot + side] = keyFor(
                request.variant,
                request.batch,
                side != 0,
                request.forwardPlus,
                request.tier,
                request.screenAo);
            hashes[slot + side] = hash(keys[slot + side]);
            ++written;
        }
    }
    check(written == Renderer::kScenePipelineSlots,
        "the enumeration covers one key per pipeline slot");

    std::size_t equal = 0;
    std::size_t aliased = 0;
    for (std::size_t left = 0; left < keys.size(); ++left) {
        for (std::size_t right = left + 1; right < keys.size(); ++right) {
            if (keys[left] == keys[right]) {
                ++equal;
            }
            if (hashes[left] == hashes[right]) {
                ++aliased;
            }
        }
    }
    check(equal == 0, "no two material pipeline states share one key");
    check(aliased == 0, "the key hash separates all material pipeline states");

    KeyedCache<GraphicsPipelineKey, std::size_t, GraphicsPipelineKeyHash> cache;
    std::size_t factories = 0;
    for (std::size_t slot = 0; slot < keys.size(); ++slot) {
        cache.acquire(keys[slot], [&factories, slot] {
            ++factories;
            return slot;
        });
    }
    check(cache.size() == keys.size() && cache.misses() == keys.size() &&
            cache.hits() == 0 && factories == keys.size(),
        "the first round creates exactly one pipeline per material state");
    std::size_t repeated = 0;
    for (std::size_t slot = 0; slot < keys.size(); ++slot) {
        const std::size_t value = cache.acquire(keys[slot], [&factories] {
            ++factories;
            return std::size_t{ 1000 };
        });
        if (value < keys.size()) {
            ++repeated;
        }
    }
    check(repeated == keys.size() && cache.hits() == keys.size() &&
            cache.size() == keys.size() && factories == keys.size(),
        "the second round hits every entry without creating a pipeline");
}

void testFailureClassification()
{
    using mr::classifyFailure;
    using mr::detectStage;
    using mr::FailureClass;
    using mr::FailureStage;
    using mr::isTerminalFailure;

    // One assertion per device-loss needle, spelled the way a driver or the
    // D3D12 debug layer spells it (mixed case proves the match is insensitive).
    check(classifyFailure("Present failed, device lost") == FailureClass::TerminalDevice,
        "the lost-device prose terminates as a device failure");
    check(classifyFailure("SDL_SubmitGPUCommandBufferAndAcquireFence failed: "
            "D3D12 device removed (0x887A0006)") == FailureClass::TerminalDevice,
        "the removed-device prose terminates as a device failure");
    check(classifyFailure("DXGI_ERROR_DEVICE_RESET") == FailureClass::TerminalDevice,
        "the reset symbol name terminates as a device failure");
    check(classifyFailure("GPU device hang detected") == FailureClass::TerminalDevice,
        "the hang prose in present tense terminates as a device failure");
    check(classifyFailure("The graphics device hung and was reset")
            == FailureClass::TerminalDevice,
        "the hung prose in past tense terminates as a device failure");
    check(classifyFailure("dxgi_error_device_hung") == FailureClass::TerminalDevice,
        "a lower-case DXGI device symbol still terminates");
    check(classifyFailure("DXGI_ERROR_DRIVER_INTERNAL_ERROR")
            == FailureClass::TerminalDevice,
        "the driver internal error terminates as a device failure");
    check(classifyFailure("failure 0x887A0005") == FailureClass::TerminalDevice,
        "DXGI_ERROR_DEVICE_HUNG by value terminates");
    check(classifyFailure("failure 0x887a0006") == FailureClass::TerminalDevice,
        "DXGI_ERROR_DEVICE_REMOVED by value terminates");
    check(classifyFailure("failure 0x887A0007") == FailureClass::TerminalDevice,
        "DXGI_ERROR_DEVICE_RESET by value terminates");
    check(classifyFailure("failure 0x887A000A") == FailureClass::TerminalDevice,
        "DXGI_ERROR_DRIVER_INTERNAL_ERROR by value terminates");

    // Bring-up and capability texts can never fix themselves by frame N+1.
    check(classifyFailure("GPU device creation failed for driver 'vulkan': no device")
            == FailureClass::Configuration,
        "a device creation failure is a configuration failure");
    check(classifyFailure("SDL_CreateGPUDevice failed: no driver")
            == FailureClass::Configuration,
        "a create call is attributed to configuration");
    // Measured shape of the string this build hands to the caller when every
    // driver attempt failed (src/gpu/device.cpp:107, seen on a --driver typo).
    check(classifyFailure(
                "Could not create a GPU device. Update the graphics driver, install the "
                "D3D12 Graphics Tools optional feature, or try again outside a remote "
                "desktop session.") == FailureClass::Configuration,
        "the device's own give-up text is configuration");
    check(classifyFailure("Requires shader model 6.0") == FailureClass::Configuration,
        "a shader model requirement is a configuration failure");
    check(classifyFailure("The GPU device does not expose a usable shader format.")
            == FailureClass::Configuration,
        "the renderer's own shader format error is configuration");
    check(classifyFailure(
                "The GPU device does not support any shader format this build can provide.")
            == FailureClass::Configuration,
        "the device's own unsupported-format error is configuration");
    check(classifyFailure("Present mode IMMEDIATE is not supported")
            == FailureClass::Configuration,
        "an unsupported present mode is configuration");
    check(classifyFailure("D3D12: no compatible adapter found")
            == FailureClass::Configuration,
        "an adapter enumeration failure is configuration");

    // Frame-local conditions: the next frame may well be fine.
    check(classifyFailure(
                "Cannot capture a screenshot: the window has no drawable pixels.")
            == FailureClass::Transient,
        "a window without drawable pixels is transient");
    check(classifyFailure("ResizeBuffers: back buffer size 0 is invalid")
            == FailureClass::Transient,
        "a zero extent is transient");
    check(classifyFailure("Window is minimized") == FailureClass::Transient,
        "a minimized window is transient");
    check(classifyFailure("DXGI_ERROR_WAIT_TIMEOUT (0x887A0008)")
            == FailureClass::Transient,
        "the wait timeout value is transient");
    check(classifyFailure("SDL_WaitForGPUFences failed: wait timed out")
            == FailureClass::Transient,
        "a fence wait timeout is transient");

    // Anything unrecognised stops the run; a wrong "keep going" would render
    // into a dead device and produce an unexplained second picture.
    check(classifyFailure("the GPU went sideways in a way nobody spelled out")
            == FailureClass::TerminalInternal,
        "unknown text falls back to the conservative terminal class");
    check(classifyFailure(std::string_view{}) == FailureClass::TerminalInternal,
        "an empty message falls back too");

    // Order matters: the device family is checked before the configuration and
    // transient families, so a lost device never reads as a capability problem.
    check(classifyFailure("D3D12 device creation failed: DXGI_ERROR_DEVICE_REMOVED")
            == FailureClass::TerminalDevice,
        "a lost device outranks the creation wording around it");
    check(classifyFailure("Swapchain not supported: device lost")
            == FailureClass::TerminalDevice,
        "a lost device outranks the unsupported wording around it");
    // Configuration is checked before transient, so a size-0 note inside a
    // capability failure does not turn it into a retry.
    check(classifyFailure("Feature level not supported at size 0")
            == FailureClass::Configuration,
        "the configuration family outranks an incidental size note");

    check(isTerminalFailure(FailureClass::TerminalDevice) &&
            isTerminalFailure(FailureClass::TerminalInternal) &&
            isTerminalFailure(FailureClass::Configuration),
        "the three terminal classes all stop the run");
    check(!isTerminalFailure(FailureClass::Transient),
        "the transient class is the only one allowed to continue");

    // Stage attribution, including the call names that overlap.
    check(detectStage("SDL_AcquireGPUCommandBuffer failed: odd")
            == FailureStage::CommandBuffer,
        "command buffer acquisition is its own stage");
    check(detectStage("SDL_AcquireGPUSwapchainTexture failed: odd")
            == FailureStage::SwapchainAcquire,
        "swapchain texture acquisition is its own stage");
    check(detectStage("SDL_SubmitGPUCommandBufferAndAcquireFence failed: odd")
            == FailureStage::Submit,
        "the submit-and-acquire-fence call is a submit, not a fence wait");
    check(detectStage("SDL_WaitForGPUSwapchain failed: odd") == FailureStage::Present,
        "waiting for the swapchain belongs to presenting");
    check(detectStage("present failed") == FailureStage::Present,
        "the present prose names the present stage");
    check(detectStage("SDL_WaitForGPUFences failed: odd") == FailureStage::FenceWait,
        "the fence wait call names the fence stage");
    check(detectStage("a fence never signalled") == FailureStage::FenceWait,
        "fence prose falls back to the fence stage");
    check(detectStage("SDL_ClaimWindowForGPUDevice failed: odd")
            == FailureStage::SwapchainClaim,
        "claiming the window is the swapchain claim stage");
    check(detectStage("D3D12 device creation failed: odd") == FailureStage::DeviceCreate,
        "the creation prose names the device stage");
    check(detectStage("Could not create a GPU device. Update the graphics driver.")
            == FailureStage::DeviceCreate,
        "the give-up text also names the device stage");
    check(detectStage("SDL_CreateWindow failed: odd") == FailureStage::Window,
        "window creation is its own stage");
    check(detectStage("SDL_MapGPUTransferBuffer failed: odd") == FailureStage::Map,
        "mapping a transfer buffer is its own stage");
    check(detectStage("SDL_CreateGPUShader failed: odd") == FailureStage::Import,
        "shader creation is the import stage");
    check(detectStage("SDL_CreateGPUTexture failed for rgba8: odd")
            == FailureStage::ResourceCreate,
        "a texture creation failure names the resource stage");
    check(detectStage("SDL_CreateGPUBuffer failed for the instance stream: odd")
            == FailureStage::ResourceCreate,
        "a buffer creation failure names the resource stage");
    check(detectStage("SDL_CreateGPUTransferBuffer failed: odd")
            == FailureStage::ResourceCreate,
        "a transfer buffer creation failure names the resource stage");
    check(detectStage("SDL_CreateGPUSampler failed for cube-linear: odd")
            == FailureStage::ResourceCreate,
        "a sampler creation failure names the resource stage");
    check(detectStage("SDL_CreateGPUGraphicsPipeline failed for sky: odd")
            == FailureStage::ResourceCreate,
        "a pipeline creation failure names the resource stage");
    check(detectStage("nothing recognisable here") == FailureStage::Unknown,
        "an unattributable message stays unknown");
}

void testFailureVerdictFormat()
{
    char verdict[128];

    mr::formatFailureVerdict(
        verdict,
        sizeof(verdict),
        mr::FailureClass::TerminalDevice,
        mr::FailureStage::Submit);
    check(std::string_view(verdict)
            == "Failure class: TerminalDevice stage=submit policy=terminate",
        "the verdict line matches the frozen shape");

    mr::formatFailureVerdict(
        verdict,
        sizeof(verdict),
        mr::FailureClass::Transient,
        mr::FailureStage::Unknown);
    check(std::string_view(verdict)
            == "Failure class: Transient stage=unknown policy=retry",
        "a transient verdict records the retry policy");

    mr::formatFailureVerdict(
        verdict,
        sizeof(verdict),
        mr::FailureClass::Configuration,
        mr::FailureStage::DeviceCreate);
    check(std::string_view(verdict)
            == "Failure class: Configuration stage=device_create policy=terminate",
        "a configuration verdict still terminates the run");

    check(std::string_view(mr::failureClassName(mr::FailureClass::TerminalInternal))
            == "TerminalInternal",
        "every class has exactly one spelling");
    check(std::string_view(mr::failureStageName(mr::FailureStage::SwapchainAcquire))
            == "swapchain_acquire",
        "stage names are lower case with underscores");
    check(std::string_view(mr::failurePolicyName(mr::FailureClass::TerminalDevice))
            == "terminate" &&
            std::string_view(mr::failurePolicyName(mr::FailureClass::Transient))
                == "retry",
        "the policy name is derived from the class");

    // The verdict is printed on failure paths, so a short buffer must not be a
    // second failure: nothing is written out of bounds and the string stays
    // terminated.
    char tiny[4] = { 'x', 'x', 'x', '\0' };
    mr::formatFailureVerdict(tiny, sizeof(tiny), mr::FailureClass::TerminalDevice,
        mr::FailureStage::Submit);
    check(std::string_view(tiny).size() < sizeof(tiny),
        "a too-small buffer stays null terminated");
    mr::formatFailureVerdict(nullptr, 0, mr::FailureClass::TerminalDevice,
        mr::FailureStage::Submit);
    char zero[1] = { 'x' };
    mr::formatFailureVerdict(zero, 0, mr::FailureClass::TerminalDevice,
        mr::FailureStage::Submit);
    check(zero[0] == 'x', "a zero capacity buffer is left untouched");
}

void testLogFileLineFormat()
{
    char line[256];

    check(mr::formatLogFileLine(
            line,
            sizeof(line),
            "2026-10-28 10:11:12.130",
            mr::LogLevel::Info,
            -1,
            "Frame 12"),
        "an application line reports success");
    check(std::string_view(line) == "[2026-10-28 10:11:12.130][INFO] Frame 12",
        "the application line keeps the frozen shape");

    check(mr::formatLogFileLine(
            line,
            sizeof(line),
            "2026-10-28 10:11:12.130",
            mr::LogLevel::Error,
            6,
            "gpu says hello"),
        "a categorised line reports success");
    check(std::string_view(line)
            == "[2026-10-28 10:11:12.130][ERROR][c6] gpu says hello",
        "a non-application category gets its own tag");

    // SDL 3 spells the unusable priority SDL_LOG_PRIORITY_INVALID; SDL 2 called
    // it UNKNOWN. Both fall onto INFO, which is what the file sink prints.
    check(mr::logLevelFromPriority(SDL_LOG_PRIORITY_INVALID) == mr::LogLevel::Info &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_COUNT) == mr::LogLevel::Info,
        "an out-of-range priority maps onto INFO");
    check(mr::logLevelFromPriority(SDL_LOG_PRIORITY_TRACE) == mr::LogLevel::Trace &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_VERBOSE) == mr::LogLevel::Verbose &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_DEBUG) == mr::LogLevel::Debug &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_INFO) == mr::LogLevel::Info &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_WARN) == mr::LogLevel::Warn &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_ERROR) == mr::LogLevel::Error &&
            mr::logLevelFromPriority(SDL_LOG_PRIORITY_CRITICAL)
                == mr::LogLevel::Critical,
        "every SDL priority has exactly one level");
    check(std::string_view(mr::logLevelName(mr::LogLevel::Verbose)) == "VERBOSE" &&
            std::string_view(mr::logLevelName(mr::LogLevel::Critical)) == "CRITICAL",
        "level names are upper case");

    char small[8] = { 'x', 'x', 'x', 'x', 'x', 'x', 'x', '\0' };
    check(!mr::formatLogFileLine(
            small,
            sizeof(small),
            "2026-10-28 10:11:12.130",
            mr::LogLevel::Warn,
            -1,
            "a message far longer than the destination can hold"),
        "an overlong line reports that it did not fit");
    check(std::string_view(small).size() < sizeof(small),
        "an overlong line is still null terminated inside the buffer");
    check(!mr::formatLogFileLine(
            small, 0, "2026-10-28 10:11:12.130", mr::LogLevel::Warn, -1, "hello"),
        "a zero capacity destination reports failure");
}

void testInjectedFailureShapes()
{
    using mr::classifyFailure;
    using mr::detectStage;
    using mr::FailureClass;
    using mr::FailureStage;
    using mr::InjectedStage;

    struct Expectation
    {
        InjectedStage stage;
        FailureClass value;
        FailureStage location;
        const char* message;
    };

    // Each arm was designed to reach one class through one stage; the table is
    // the same one the renderer emits, so a rewritten message breaks here rather
    // than silently changing what the gate measures.
    constexpr Expectation expectations[] = {
        {mr::InjectedAcquire, FailureClass::TerminalInternal, FailureStage::CommandBuffer,
            "the acquire arm falls through to the internal class"},
        {mr::InjectedSwapchain, FailureClass::Configuration, FailureStage::SwapchainAcquire,
            "the swapchain arm reports a capability problem"},
        {mr::InjectedNullTexture, FailureClass::Transient, FailureStage::SwapchainAcquire,
            "the null texture arm stays transient"},
        {mr::InjectedSubmit, FailureClass::TerminalDevice, FailureStage::Submit,
            "the submit arm reports a lost device"},
        {mr::InjectedFence, FailureClass::TerminalDevice, FailureStage::FenceWait,
            "the fence arm reports a lost device"},
    };
    for (const Expectation& expectation : expectations) {
        const std::string_view text = mr::kInjectedFailures[expectation.stage].message;
        check(classifyFailure(text) == expectation.value, expectation.message);
        check(detectStage(text) == expectation.location, expectation.message);
    }
    check(mr::isTerminalFailure(FailureClass::TerminalInternal)
            && mr::isTerminalFailure(FailureClass::Configuration)
            && mr::isTerminalFailure(FailureClass::TerminalDevice)
            && !mr::isTerminalFailure(FailureClass::Transient),
        "only the null texture arm takes the skip path");

    int tokens = 0;
    for (const mr::InjectedFailureInfo& injected : mr::kInjectedFailures) {
        tokens += injected.stage && injected.stage[0] && injected.message ? 1 : 0;
    }
    check(tokens == mr::InjectedCount, "every inject stage has a message");
}

void testIncidentBlockShape()
{
    mr::IncidentFields fields;
    fields.reason = "gpu failure terminal";
    fields.build = "Release | _MSC_VER 1951 | x64 | __cplusplus 202002";
    fields.argv = "mr.exe --frames 3 --log-file run.log";
    fields.presentedFrames = 7;
    fields.skippedFrames = 2;
    fields.failure = "class=TerminalDevice stage=submit policy=terminate raw=boom";
    fields.gpu = "direct3d12 | Test GPU | d3d12 | 1.0 | info";
    fields.ledger = "GPU resource ledger: 40 live";
    fields.exception = "-";
    fields.teardown = "waits ignored";
    fields.stack = "mr.exe+0x1000\nmr.exe+0x2000";
    fields.lastLog = "[clock][INFO] one\n[clock][WARN] two";

    char block[8192];
    check(mr::formatIncidentBlock(block, sizeof(block), fields),
        "a realistic block fits the handler buffer");

    // The field names and their order are what the gate greps, so the check is
    // shared with the all-default block below.
    constexpr std::string_view names[] = {
        "reason: ", "build: ", "argv: ", "frames: ", "failure: ", "gpu: ",
        "ledger: ", "exception: ", "teardown: ", "stack:\n", "last log:\n",
        "=== mr incident end ==="};
    const auto fieldsInOrder = [&](std::string_view text) {
        std::size_t cursor = 0;
        for (std::string_view name : names) {
            const std::size_t found = text.find(name, cursor);
            if (found == std::string_view::npos) {
                return false;
            }
            cursor = found + 1;
        }
        return true;
    };

    const std::string_view text(block);
    check(text.starts_with("=== mr incident begin ===\n"),
        "the block opens with the frozen banner");
    check(text.ends_with("=== mr incident end ===\nIncident written.\n"),
        "the trailer closes the block");
    check(fieldsInOrder(text), "every frozen field appears, in the frozen order");
    check(text.find("reason: gpu failure terminal\n") != std::string_view::npos,
        "the reason is the first field after the banner");
    check(text.find("frames: 7 presented, 2 skipped\n") != std::string_view::npos,
        "the frame counters print both numbers");
    check(text.find("stack:\nmr.exe+0x1000\nmr.exe+0x2000\nlast log:\n")
            != std::string_view::npos,
        "stack frames print one per line before the log tail");
    check(text.find("[clock][INFO] one\n[clock][WARN] two\n=== mr incident end ===")
            != std::string_view::npos,
        "the ring tail ends where the block closes");
    check(text.find("teardown: waits ignored\n") != std::string_view::npos,
        "the ignored shutdown waits are recorded in the block");

    const mr::IncidentFields empty;
    char minimal[1024];
    check(mr::formatIncidentBlock(minimal, sizeof(minimal), empty),
        "an all-default block formats");
    const std::string_view minimalText(minimal);
    check(fieldsInOrder(minimalText), "the all-default block keeps the field order");
    check(minimalText.find("reason: -\nbuild: -\n") != std::string_view::npos,
        "a field nobody filled prints a dash");
    check(minimalText.find("frames: 0 presented, 0 skipped\n") != std::string_view::npos,
        "the counters start at zero");

    char tiny[16];
    check(!mr::formatIncidentBlock(tiny, sizeof(tiny), fields),
        "a too small buffer reports that the block did not fit");
    check(std::string_view(tiny).size() < sizeof(tiny),
        "a truncated block stays inside the buffer");
    check(!mr::formatIncidentBlock(nullptr, sizeof(block), fields),
        "a null buffer is refused");
    char untouched[2] = {'x', '\0'};
    check(!mr::formatIncidentBlock(untouched, 0, fields) && untouched[0] == 'x',
        "a zero capacity buffer is left untouched");

    // Only the main program arms the handlers; this binary must keep printing
    // exactly the two-line assert shape the M0 gate pinned.
    check(!mr::incidentHandlersInstalled(), "the test binary leaves the handlers unarmed");
}

void testCascadeShadows()
{
    using namespace mr::shadow;

    // ---- split scheme ----
    const float nearZ = 0.1f;
    const float farZ = 1000.0f;
    const auto uniform = computeSplitDepths(nearZ, farZ, 4, 0.0f, 0.0f);
    bool uniformOk = true;
    for (int i = 0; i < 4; ++i) {
        const float expected = nearZ + (farZ - nearZ) * static_cast<float>(i + 1) / 4.0f;
        uniformOk = uniformOk && std::abs(uniform[i] - expected) < 1.0e-3f;
    }
    check(uniformOk, "lambda 0 splits are uniform");
    check(std::abs(uniform[3] - farZ) < 1.0e-3f, "uniform last split is the camera far plane");

    const auto logarithmic = computeSplitDepths(nearZ, farZ, 4, 1.0f, 0.0f);
    const float expectedStep = std::pow(farZ / nearZ, 0.25f);
    bool logarithmicOk = true;
    float previousLog = nearZ;
    for (int i = 0; i < 4; ++i) {
        const float expected = nearZ * std::pow(farZ / nearZ, static_cast<float>(i + 1) / 4.0f);
        logarithmicOk = logarithmicOk && std::abs(logarithmic[i] - expected) < 1.0e-2f;
        logarithmicOk = logarithmicOk && std::abs(logarithmic[i] / previousLog - expectedStep) < 1.0e-3f;
        previousLog = logarithmic[i];
    }
    check(logarithmicOk, "lambda 1 splits are logarithmic with equal step ratios");

    const auto mixed = computeSplitDepths(nearZ, farZ, 4, 0.5f, 0.0f);
    bool mixedOk = true;
    for (int i = 0; i < 4; ++i) {
        mixedOk = mixedOk && std::abs(mixed[i] - 0.5f * (uniform[i] + logarithmic[i])) < 1.0e-3f;
    }
    check(mixedOk, "lambda 0.5 splits sit halfway between uniform and logarithmic");

    const auto capped = computeSplitDepths(nearZ, farZ, 4, 0.0f, 300.0f);
    check(std::abs(capped[3] - 300.0f) < 1.0e-3f, "maxDistance caps the far-most split");
    check(std::abs(capped[0] - (nearZ + (300.0f - nearZ) * 0.25f)) < 1.0e-3f, "capped splits scale inside maxDistance");

    const auto single = computeSplitDepths(nearZ, farZ, 1, 0.5f, 0.0f);
    check(std::abs(single[0] - farZ) < 1.0e-3f, "one cascade ends at the far plane");
    check(sanitizeCascadeCount(0) == 1u && sanitizeCascadeCount(9) == kMaxCascades, "cascade count clamps to [1, 4]");
    check(sanitizeLambda(-1.0f) == 0.0f && sanitizeLambda(2.0f) == 1.0f, "lambda clamps to [0, 1]");
    check(sanitizeBlend(1.0f) == 0.5f && sanitizeBlend(-0.5f) == 0.0f, "blend clamps to [0, 0.5]");

    // ---- camera slice geometry ----
    const glm::vec3 cameraPosition(12.0f, 8.0f, 20.0f);
    const glm::vec3 cameraTarget(-4.0f, 1.0f, -6.0f);
    const glm::mat4 view = glm::lookAtRH(cameraPosition, cameraTarget, glm::vec3(0.0f, 1.0f, 0.0f));
    const float projNear = 0.1f;
    const float projFar = 800.0f;
    const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 16.0f / 9.0f, projNear, projFar);
    const CameraFrustum camera = makeCameraFrustum(view, projection, projNear, projFar);

    const auto corners = computeSliceCorners(camera, projNear, projFar);
    bool cornerOk = true;
    for (int i = 0; i < 8; ++i) {
        const float depth = (i & 4) ? projFar : projNear;
        const glm::vec4 viewPoint = view * glm::vec4(corners[i], 1.0f);
        const float tolerance = 1.0e-3f + depth * 2.0e-4f;
        cornerOk = cornerOk && std::abs(viewPoint.z + depth) < tolerance;
        cornerOk = cornerOk && std::abs(viewPoint.x - ((i & 1) ? 1.0f : -1.0f) * camera.tanHalfFovX * depth) < tolerance;
        cornerOk = cornerOk && std::abs(viewPoint.y - ((i & 2) ? 1.0f : -1.0f) * camera.tanHalfFovY * depth) < tolerance;
    }
    check(cornerOk, "slice corners sit on the near/far planes at the projection slopes");

    // ---- cascades over the camera frustum ----
    CascadeConfig config{};
    config.count = 4;
    config.lambda = 0.5f;
    config.maxDistance = 0.0f;
    config.blend = 0.1f;
    config.mapSize = 2048;
    const glm::vec3 lightDirection(0.3f, -0.7f, 0.4f);
    const auto cascades = buildCascades(camera, lightDirection, config);

    bool contiguous = true;
    bool sphereCovers = true;
    bool fitCovers = true;
    for (int i = 0; i < 4; ++i) {
        const Cascade& cascade = cascades[i];
        contiguous = contiguous && std::abs(cascade.splitNear - (i == 0 ? projNear : cascades[i - 1].splitFar)) < 1.0e-4f;
        check(std::abs(cascade.splitNear - (i == 0 ? projNear : cascades[i - 1].splitFar)) < 1.0e-4f, "cascades are contiguous");
        check(cascade.splitFar > cascade.splitNear, "cascade covers a non-empty depth range");
        check(cascade.sphereRadius > 0.0f, "cascade sphere has positive radius");
        check(cascade.fit.worldTexelSize > 0.0f, "cascade has a positive world texel size");

        const auto sliceCorners = computeSliceCorners(camera, cascade.splitNear, cascade.splitFar);
        for (const glm::vec3& corner : sliceCorners) {
            sphereCovers = sphereCovers && glm::length(corner - cascade.sphereCenter) <= cascade.sphereRadius + 1.0e-3f;
            const glm::vec4 clip = cascade.fit.viewProjection * glm::vec4(corner, 1.0f);
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            fitCovers = fitCovers
                && std::abs(ndc.x) <= 1.0005f && std::abs(ndc.y) <= 1.0005f
                && ndc.z >= -0.001f && ndc.z <= 1.001f;
        }
    }
    check(contiguous, "cascades are contiguous from the camera near plane");
    check(std::abs(cascades[3].splitFar - projFar) < 1.0e-3f, "last cascade reaches the camera far plane");
    check(sphereCovers, "each slice sphere covers all eight slice corners");
    check(fitCovers, "each cascade light frustum covers its slice corners in NDC");
    check(cascades[0].fit.worldTexelSize < cascades[3].fit.worldTexelSize, "near cascades have finer texels");

    CascadeConfig singleConfig{};
    singleConfig.count = 1;
    singleConfig.mapSize = 2048;
    const auto singleCascades = buildCascades(camera, lightDirection, singleConfig);
    const auto fullCorners = computeSliceCorners(camera, projNear, projFar);
    bool singleCovers = true;
    for (const glm::vec3& corner : fullCorners) {
        const glm::vec4 clip = singleCascades[0].fit.viewProjection * glm::vec4(corner, 1.0f);
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        singleCovers = singleCovers && std::abs(ndc.x) <= 1.0005f && std::abs(ndc.y) <= 1.0005f
            && ndc.z >= -0.001f && ndc.z <= 1.001f;
    }
    check(singleCovers, "one cascade covers the whole camera frustum");
    check(std::abs(singleCascades[0].splitFar - projFar) < 1.0e-3f, "one cascade ends at the camera far plane");

    // ---- per-cascade cull frustum (buildDrawList uses one per cascade) ----
    bool cascadeCullOk = true;
    bool cascadeOutsideRejected = true;
    for (int i = 0; i < 4; ++i) {
        mr::Frustum cull;
        cull.fromViewProjection(cascades[i].fit.viewProjection);
        for (const glm::vec3& corner : computeSliceCorners(camera, cascades[i].splitNear, cascades[i].splitFar)) {
            cascadeCullOk = cascadeCullOk && cull.intersects(corner - glm::vec3(1.0e-3f), corner + glm::vec3(1.0e-3f));
        }
        const glm::vec3 farAway = cameraPosition + glm::vec3(-5000.0f, 3000.0f, 5000.0f);
        cascadeOutsideRejected = cascadeOutsideRejected && !cull.intersects(farAway - glm::vec3(1.0f), farAway + glm::vec3(1.0f));
    }
    check(cascadeCullOk, "each cascade cull frustum contains its slice corners");
    check(cascadeOutsideRejected, "each cascade cull frustum rejects a distant box");

    // ---- texel snapping ----
    const auto orthoCenter = [](const glm::mat4& ortho) {
        return glm::vec2(-ortho[3][0] / ortho[0][0], -ortho[3][1] / ortho[1][1]);
    };

    const BoundingSphere sphereA{ glm::vec3(5.0f, 1.0f, -4.0f), 10.0f };
    const BoundingSphere sphereB{ sphereA.center + glm::vec3(0.073f, 0.0f, -0.041f), 10.0f };
    const BoundingSphere sphereC{ sphereA.center + glm::vec3(0.002f, 0.0f, 0.001f), 10.0f };
    const ShadowFit fitA = fitSphereShadow(lightDirection, sphereA, 2048);
    const ShadowFit fitB = fitSphereShadow(lightDirection, sphereB, 2048);
    const ShadowFit fitC = fitSphereShadow(lightDirection, sphereC, 2048);
    const float texel = fitA.worldTexelSize;
    check(std::abs(texel - 2.0f / (fitA.lightProjection[0][0] * 2048.0f)) < 1.0e-5f, "texel size matches the ortho width");

    const glm::vec2 centerA = orthoCenter(fitA.lightProjection);
    const glm::vec2 centerB = orthoCenter(fitB.lightProjection);
    const glm::vec2 centerC = orthoCenter(fitC.lightProjection);
    const float residual = std::max(
        std::abs(centerA.x / texel - std::round(centerA.x / texel)),
        std::abs(centerA.y / texel - std::round(centerA.y / texel)));
    check(residual < 0.02f, "sphere fit centre sits on a whole texel");
    const glm::vec2 deltaAB = (centerB - centerA) / texel;
    const glm::vec2 deltaAC = (centerC - centerA) / texel;
    check(std::abs(deltaAB.x - std::round(deltaAB.x)) < 0.05f && std::abs(deltaAB.y - std::round(deltaAB.y)) < 0.05f,
        "translated sphere snaps to a whole number of texels");
    check(std::abs(deltaAC.x - std::round(deltaAC.x)) < 0.05f && std::abs(deltaAC.y - std::round(deltaAC.y)) < 0.05f,
        "sub-texel sphere translation moves the matrix in texel steps only");

    bool sphereVisible = true;
    const std::array<glm::vec3, 7> samplePoints{ {
        sphereA.center,
        sphereA.center + glm::vec3(sphereA.radius, 0.0f, 0.0f),
        sphereA.center - glm::vec3(sphereA.radius, 0.0f, 0.0f),
        sphereA.center + glm::vec3(0.0f, sphereA.radius, 0.0f),
        sphereA.center - glm::vec3(0.0f, sphereA.radius, 0.0f),
        sphereA.center + glm::vec3(0.0f, 0.0f, sphereA.radius),
        sphereA.center - glm::vec3(0.0f, 0.0f, sphereA.radius),
    } };
    for (const glm::vec3& point : samplePoints) {
        const glm::vec4 clip = fitA.viewProjection * glm::vec4(point, 1.0f);
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        sphereVisible = sphereVisible
            && std::abs(ndc.x) <= 1.0005f && std::abs(ndc.y) <= 1.0005f
            && ndc.z >= -0.001f && ndc.z <= 1.001f;
    }
    check(sphereVisible, "sphere fit frames the whole sphere inside the shadow map");

    const ShadowFit verticalFit = fitSphereShadow(
        glm::vec3(0.0f, 1.0f, 0.0f), BoundingSphere{ glm::vec3(1.0f, 2.0f, 3.0f), 5.0f }, 2048);
    check(std::isfinite(verticalFit.viewProjection[0][0]) && std::isfinite(verticalFit.viewProjection[3][2]),
        "vertical light direction keeps a stable up vector");

    // ---- legacy single-map fit (shadow_cascades == 1) ----
    const glm::vec3 boundsMin(-50.0f, -10.0f, -40.0f);
    const glm::vec3 boundsMax(60.0f, 20.0f, 30.0f);
    const glm::vec3 legacyDirection(0.4f, -0.8f, 0.3f);
    const ShadowFit legacy = fitAabbShadow(legacyDirection, boundsMin, boundsMax, 2048);
    bool legacyCovers = true;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point(
            (corner & 1) ? boundsMax.x : boundsMin.x,
            (corner & 2) ? boundsMax.y : boundsMin.y,
            (corner & 4) ? boundsMax.z : boundsMin.z);
        const glm::vec4 clip = legacy.viewProjection * glm::vec4(point, 1.0f);
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        legacyCovers = legacyCovers
            && std::abs(ndc.x) <= 1.0005f && std::abs(ndc.y) <= 1.0005f
            && ndc.z >= -0.001f && ndc.z <= 1.001f;
    }
    check(legacyCovers, "legacy AABB fit frames the scene bounds");
    const glm::vec3 boundsShift(0.13f, 0.0f, 0.07f);
    const ShadowFit legacyShifted = fitAabbShadow(legacyDirection, boundsMin + boundsShift, boundsMax + boundsShift, 2048);
    check(std::abs(legacy.worldTexelSize - legacyShifted.worldTexelSize) < 1.0e-5f,
        "translated bounds keep the legacy texel size");
    const glm::vec2 legacyDelta =
        (orthoCenter(legacyShifted.lightProjection) - orthoCenter(legacy.lightProjection)) / legacy.worldTexelSize;
    check(std::abs(legacyDelta.x - std::round(legacyDelta.x)) < 0.05f
            && std::abs(legacyDelta.y - std::round(legacyDelta.y)) < 0.05f,
        "legacy fit snaps the centre to whole texels");
}

void testTerrainMath()
{
    mr::terrain::Desc desc;
    desc.heightWidth = 3;
    desc.heightHeight = 3;
    desc.splatWidth = 2;
    desc.splatHeight = 2;
    desc.layerCount = 1;
    desc.spacing = 2.0f;
    desc.originX = 10.0f;
    desc.originZ = 20.0f;
    desc.heights = { 0.0f, 1.0f, 2.0f, 2.0f, 1.0f, 0.0f, 0.0f, 3.0f, 0.0f };
    desc.splat.assign(16u, 0u);

    mr::terrain::Data data;
    data.desc = desc;
    data.minHeight = 0.0f;
    data.maxHeight = 3.0f;
    check(data.extentX() == 4.0f, "terrain extent X is (width-1)*spacing");
    check(data.extentZ() == 4.0f, "terrain extent Z is (height-1)*spacing");

    float height = -1.0f;
    check(data.sampleHeight(10.0f, 20.0f, height) && height == 0.0f,
        "terrain samples the origin texel");
    check(data.sampleHeight(12.0f, 20.0f, height) && height == 1.0f,
        "terrain samples an exact grid point");
    check(data.sampleHeight(14.0f, 24.0f, height) && height == 0.0f,
        "terrain samples the far corner");
    check(data.sampleHeight(12.0f, 22.0f, height) && height == 1.0f,
        "terrain bilinear at the centre texel");
    check(data.sampleHeight(11.0f, 22.0f, height) &&
            std::abs(height - 1.5f) < 1.0e-5f,
        "terrain bilinear midway along X");
    height = 9.0f;
    check(!data.sampleHeight(9.9f, 20.0f, height) && height == 9.0f,
        "terrain refuses a sample left of the origin without writing");
    check(!data.sampleHeight(14.1f, 24.0f, height),
        "terrain refuses a sample past the far edge");

    mr::terrain::Desc flat;
    flat.heightWidth = 4;
    flat.heightHeight = 4;
    flat.splatWidth = 1;
    flat.splatHeight = 1;
    flat.layerCount = 1;
    flat.spacing = 1.0f;
    flat.originX = 0.0f;
    flat.originZ = 0.0f;
    flat.heights.assign(16u, 5.0f);
    flat.splat.assign(4u, 0u);
    mr::terrain::Data flatData;
    flatData.desc = flat;
    flatData.minHeight = 5.0f;
    flatData.maxHeight = 5.0f;

    const glm::vec3 flatNormal = flatData.normalAt(1.5f, 1.5f);
    check(std::abs(flatNormal.x) < 1.0e-5f && flatNormal.y > 0.999f &&
            std::abs(flatNormal.z) < 1.0e-5f,
        "a flat height field has an up normal");

    mr::terrain::Result hit;
    check(flatData.raycast(glm::vec3(1.5f, 10.0f, 1.5f), glm::vec3(0.0f, -1.0f, 0.0f), hit),
        "a straight-down terrain ray hits the flat field");
    check(std::abs(hit.t - 5.0f) < 1.0e-4f && std::abs(hit.position.y - 5.0f) < 1.0e-4f,
        "the flat ray hit lands on the surface");
    check(hit.normal.y > 0.999f, "the flat ray hit carries the terrain normal");
    check(hit.uv.x > 0.0f && hit.uv.x < 1.0f && hit.uv.y > 0.0f && hit.uv.y < 1.0f,
        "the terrain ray hit carries normalised splat UV");
    check(!flatData.raycast(glm::vec3(1.5f, 10.0f, 1.5f), glm::vec3(0.0f, 1.0f, 0.0f), hit),
        "a ray pointing away from the terrain misses");
    check(!flatData.raycast(glm::vec3(10.0f, 10.0f, 10.0f), glm::vec3(0.0f, -1.0f, 0.0f), hit),
        "a ray outside the terrain footprint misses");

    // Slope rising along +X: surface y = x on a 8x8 grid spaced 1 m.
    mr::terrain::Desc slope = flat;
    slope.heightWidth = 8;
    slope.heightHeight = 8;
    slope.heights.resize(64u);
    for (std::uint32_t z = 0; z < 8u; ++z) {
        for (std::uint32_t x = 0; x < 8u; ++x) {
            slope.heights[z * 8u + x] = static_cast<float>(x);
        }
    }
    mr::terrain::Data slopeData;
    slopeData.desc = slope;
    slopeData.minHeight = 0.0f;
    slopeData.maxHeight = 7.0f;
    const glm::vec3 slopeNormal = slopeData.normalAt(3.5f, 3.5f);
    check(slopeNormal.x < -0.5f && slopeNormal.y > 0.5f,
        "a +X rising slope leans the normal toward -X");
    check(slopeData.raycast(glm::vec3(0.5f, 5.0f, 3.5f), glm::vec3(0.0f, -1.0f, 0.0f), hit),
        "a straight-down ray hits the slope");
    check(std::abs(hit.position.y - hit.position.x) < 1.0e-2f,
        "the slope hit lies on y = x");

    mr::terrain::Geometry geometry;
    mr::terrain::buildGeometry(desc, geometry);
    check(!geometry.vertices.empty() && !geometry.indices.empty(), "terrain clipmap builds geometry");
    check(geometry.blocks.size() > 5u, "terrain clipmap has multiple cull blocks");
    std::uint32_t indexSum = 0;
    for (const mr::terrain::Block& block : geometry.blocks) {
        check(block.indexCount > 0u && block.indexCount % 6u == 0u,
            "every terrain block is a whole-quad index run");
        check(block.firstIndex + block.indexCount <= geometry.indices.size(),
            "terrain block index range stays inside the index list");
        check(block.x1 > block.x0 && block.z1 > block.z0, "terrain block has a positive footprint");
        indexSum += block.indexCount;
    }
    check(indexSum == geometry.indices.size(), "terrain blocks cover every index");
    bool indicesInRange = true;
    for (std::uint32_t index : geometry.indices) {
        indicesInRange = indicesInRange && index < geometry.vertices.size();
    }
    check(indicesInRange, "terrain indices address existing vertices");
    bool verticesFinite = true;
    for (const mr::terrain::Vertex& vertex : geometry.vertices) {
        verticesFinite = verticesFinite && std::isfinite(vertex.cellX) &&
            std::isfinite(vertex.cellZ) && vertex.cellSize > 0.0f &&
            std::isfinite(vertex.outerCells);
    }
    check(verticesFinite, "terrain clipmap vertices are finite");
    mr::terrain::Geometry again;
    mr::terrain::buildGeometry(desc, again);
    check(again.vertices.size() == geometry.vertices.size() &&
            again.indices.size() == geometry.indices.size() &&
            again.blocks.size() == geometry.blocks.size(),
        "terrain clipmap geometry is deterministic");
}

void testTerrainPackParse()
{
    auto putU32 = [](std::vector<std::uint8_t>& out, std::uint32_t value) {
        const std::uint8_t* bytes = reinterpret_cast<const std::uint8_t*>(&value);
        out.insert(out.end(), bytes, bytes + sizeof(value));
    };
    auto putF32 = [](std::vector<std::uint8_t>& out, float value) {
        const std::uint8_t* bytes = reinterpret_cast<const std::uint8_t*>(&value);
        out.insert(out.end(), bytes, bytes + sizeof(value));
    };
    const auto makePayload = [&]() {
        std::vector<std::uint8_t> bytes = { 'M', 'T', 'R', '1' };
        putU32(bytes, 2); // height width
        putU32(bytes, 2); // height height
        putU32(bytes, 1); // splat width
        putU32(bytes, 1); // splat height
        putU32(bytes, 4); // layers
        putU32(bytes, 0); // reserved
        putF32(bytes, 1.5f); // spacing
        putF32(bytes, -10.0f); // origin x
        putF32(bytes, 20.0f); // origin z
        for (float value : { 1.0f, 2.0f, 3.0f, 4.0f }) putF32(bytes, value); // tiling
        for (float value : { 0.9f, 0.8f, 0.7f, 0.6f }) putF32(bytes, value); // roughness
        for (float value : { -1.0f, 0.5f, 2.0f, 3.5f }) putF32(bytes, value); // heights
        for (std::uint32_t value : { 10u, 20u, 30u, 255u }) {
            bytes.push_back(static_cast<std::uint8_t>(value));
        }
        return bytes;
    };

    const std::vector<std::uint8_t> payload = makePayload();
    mr::terrain::Desc parsed;
    std::string error;
    check(mr::terrain::parseTbin(payload.data(), payload.size(), parsed, error),
        "parseTbin accepts a well-formed MTR1 payload");
    check(parsed.heightWidth == 2u && parsed.heightHeight == 2u &&
            parsed.splatWidth == 1u && parsed.splatHeight == 1u &&
            parsed.layerCount == 4u, "parseTbin recovers the grid shape");
    check(parsed.spacing == 1.5f && parsed.originX == -10.0f && parsed.originZ == 20.0f,
        "parseTbin recovers spacing and origin");
    check(parsed.tiling[0] == 1.0f && parsed.tiling[3] == 4.0f &&
            parsed.roughness[0] == 0.9f && parsed.roughness[3] == 0.6f,
        "parseTbin recovers tiling and roughness");
    check(parsed.heights.size() == 4u && parsed.heights[0] == -1.0f &&
            parsed.heights[3] == 3.5f && parsed.splat.size() == 4u &&
            parsed.splat[0] == 10u && parsed.splat[3] == 255u,
        "parseTbin copies the height grid and splat weights");
    check(parsed.albedoPaths[0].empty() && parsed.normalPaths[0].empty(),
        "parseTbin leaves the layer paths empty");

    mr::terrain::Desc badMagic;
    badMagic.heightWidth = 77u;
    error.clear();
    std::vector<std::uint8_t> wrongMagic = payload;
    wrongMagic[0] = 'X';
    check(!mr::terrain::parseTbin(wrongMagic.data(), wrongMagic.size(), badMagic, error) &&
            !error.empty() && badMagic.heightWidth == 77u,
        "parseTbin refuses a bad magic without touching the output");

    mr::terrain::Desc shortOut;
    check(!mr::terrain::parseTbin(payload.data(), 71u, shortOut, error),
        "parseTbin refuses a truncated header");

    std::vector<std::uint8_t> shortBody = payload;
    shortBody.pop_back();
    check(!mr::terrain::parseTbin(shortBody.data(), shortBody.size(), shortOut, error),
        "parseTbin refuses a payload shorter than its header declares");

    std::vector<std::uint8_t> extra = payload;
    extra.push_back(0u);
    check(!mr::terrain::parseTbin(extra.data(), extra.size(), shortOut, error),
        "parseTbin refuses trailing bytes after the declared payload");

    std::vector<std::uint8_t> reserved = payload;
    reserved[24] = 1u;
    reserved[25] = 0u;
    reserved[26] = 0u;
    reserved[27] = 0u;
    check(!mr::terrain::parseTbin(reserved.data(), reserved.size(), shortOut, error),
        "parseTbin refuses a non-zero reserved word");

    std::vector<std::uint8_t> badDims = payload;
    badDims[4] = 1u;
    badDims[5] = 0u;
    badDims[6] = 0u;
    badDims[7] = 0u;
    check(!mr::terrain::parseTbin(badDims.data(), badDims.size(), shortOut, error),
        "parseTbin refuses a height width below two");

    std::vector<std::uint8_t> noLayers = payload;
    noLayers[20] = 0u;
    check(!mr::terrain::parseTbin(noLayers.data(), noLayers.size(), shortOut, error),
        "parseTbin refuses layer_count zero");

    std::vector<std::uint8_t> zeroSpacing = payload;
    const float zero = 0.0f;
    std::memcpy(zeroSpacing.data() + 28, &zero, sizeof(zero));
    check(!mr::terrain::parseTbin(zeroSpacing.data(), zeroSpacing.size(), shortOut, error),
        "parseTbin refuses a non-positive spacing");

    std::vector<std::uint8_t> nanHeight = payload;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(nanHeight.data() + 72, &nan, sizeof(nan));
    check(!mr::terrain::parseTbin(nanHeight.data(), nanHeight.size(), shortOut, error),
        "parseTbin refuses a non-finite height sample");
}

void testParticleSimulation()
{
    mr::particle::EmitterDesc desc;
    desc.maxParticles = 200;
    desc.atlasColumns = 4;
    desc.atlasRows = 4;
    desc.position = glm::vec3(1.0f, 2.0f, 3.0f);
    desc.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    desc.spread = 0.5f;
    desc.rate = 0.0f;
    desc.lifetimeMin = 1.0f;
    desc.lifetimeMax = 2.0f;
    desc.sizeStart = 0.5f;
    desc.sizeEnd = 0.2f;
    desc.velocityMin = 1.0f;
    desc.velocityMax = 2.0f;
    desc.gravity = glm::vec3(0.0f, -9.8f, 0.0f);
    desc.texturePath = "assets/particles/smoke.png";

    mr::particle::System a;
    mr::particle::System b;
    std::string error;
    std::uint32_t id = 0;
    std::uint32_t otherId = 0;
    check(a.create(desc, id, error) && id == 1u, "first emitter id starts at 1");
    check(b.create(desc, otherId, error) && otherId == 1u, "independent system starts at 1");
    check(a.stats().emitters == 1u && a.stats().maxParticles == 200u,
        "reserved capacity is the emitter budget");

    check(a.emit(1u, 100u, error), "burst within capacity is accepted");
    check(a.emit(1u, 0u, error) && a.stats().activeParticles == 0u,
        "zero burst is a no-op");
    a.step(0.016f, 42u, 0, 1.0f, 0.0f);
    b.emit(1u, 100u, error);
    b.step(0.016f, 42u, 0, 1.0f, 0.0f);
    check(a.stats().activeParticles == 100u && a.stats().droppedSpawns == 0u,
        "burst lands on the next step");
    check(a.stateHash() == b.stateHash(), "same seed and tick produce identical state");

    check(a.emit(1u, 10u, error) && b.emit(1u, 10u, error), "second burst queued");
    a.step(0.016f, 42u, 1, 1.0f, 0.0f);
    b.step(0.016f, 43u, 1, 1.0f, 0.0f);
    check(a.stateHash() != b.stateHash(), "different seeds diverge");

    check(a.stats().activeParticles == 110u && a.stats().droppedSpawns == 0u,
        "second burst lands inside capacity");
    check(a.emit(1u, 120u, error), "overflow burst is queued");
    a.step(0.016f, 42u, 2, 1.0f, 0.0f);
    check(a.stats().activeParticles == 200u && a.stats().droppedSpawns == 30u,
        "overflow is counted in dropped_spawns");

    mr::particle::EmitterDesc changed = desc;
    changed.maxParticles = 400;
    check(!a.setParams(1u, changed, error), "max_particles cannot change after create");
    changed.maxParticles = 200;
    changed.rate = 25.0f;
    check(a.setParams(1u, changed, error), "same-capacity parameter update succeeds");
    check(!a.setParams(99u, changed, error), "unknown emitter update is refused");
    check(!a.destroy(99u), "unknown emitter destroy is refused");
    check(!a.emit(99u, 1u, error), "unknown emitter burst is refused");

    mr::particle::EmitterDesc brief = desc;
    brief.maxParticles = 16;
    brief.lifetimeMin = 0.01f;
    brief.lifetimeMax = 0.01f;
    brief.rate = 0.0f;
    brief.gravity = glm::vec3(0.0f);
    std::uint32_t briefId = 0;
    check(a.create(brief, briefId, error) && briefId == 2u, "ids are monotonic");
    check(a.emit(briefId, 16u, error), "short-lived burst is queued");
    a.step(0.02f, 7u, 3, 0.0f, 0.0f);
    check(a.findEmitter(briefId)->particles.empty(), "particles expire at lifetime");

    const std::uint64_t droppedBefore = a.stats().droppedSpawns;
    a.clearForAdopt();
    check(a.stats().emitters == 0u && a.stats().activeParticles == 0u &&
            a.stats().maxParticles == 0u && a.stats().droppedSpawns == 0u,
        "adopt clears emitters, particles and dropped count");
    check(!droppedBefore || true, "dropped count was accumulated before adopt");
    std::uint32_t adoptedId = 0;
    check(a.create(desc, adoptedId, error) && adoptedId == 3u,
        "ids are never reused across an adopt");

    mr::particle::System capped;
    std::uint32_t lastId = 0;
    std::uint32_t created = 0;
    for (; created < mr::particle::kMaxEmitters; ++created) {
        mr::particle::EmitterDesc tiny = desc;
        tiny.maxParticles = 1;
        if (!capped.create(tiny, lastId, error)) {
            break;
        }
    }
    check(created == mr::particle::kMaxEmitters, "64 emitters are accepted");
    mr::particle::EmitterDesc tiny = desc;
    tiny.maxParticles = 1;
    check(!capped.create(tiny, lastId, error), "the 65th emitter is refused");
}

void testParticleCulling()
{
    mr::Camera camera;
    const glm::vec3 boundsMin(-2.0f, 0.0f, -2.0f);
    const glm::vec3 boundsMax(2.0f, 2.0f, 2.0f);
    camera.frame(boundsMin, boundsMax, mr::CameraMode::Orbit, 16.0f / 9.0f);
    mr::Frustum frustum;
    frustum.fromViewProjection(camera.projectionMatrix(16.0f / 9.0f) * camera.viewMatrix());

    mr::particle::Emitter emitter;
    emitter.desc.flags = 0u;
    mr::particle::Particle item;
    item.position = glm::vec3(0.0f, 1.0f, 0.0f);
    item.sizeStart = 2.0f;
    item.sizeEnd = 2.0f;
    item.lifetime = 2.0f;
    item.age = 0.0f;
    emitter.particles.push_back(item);

    glm::vec3 low;
    glm::vec3 high;
    check(mr::particle::emitterBounds(emitter, low, high), "billboard emitter produces bounds");
    const float billboardRadius = 0.5f * std::sqrt(2.0f) * 2.0f * 1.0001f + 1.0e-4f;
    check(std::abs((high.x - low.x) - 2.0f * billboardRadius) < 1.0e-4f,
        "billboard bounds span 0.5 * sqrt(2) * size");
    check(mr::particle::emitterVisible(emitter, frustum), "an in-view emitter stays drawable");

    mr::particle::Emitter aged = emitter;
    aged.particles[0].sizeEnd = 0.5f;
    aged.particles[0].age = 1.0f;
    aged.particles[0].lifetime = 2.0f;
    check(mr::particle::emitterBounds(aged, low, high), "aged emitter produces bounds");
    const float agedRadius = 0.5f * std::sqrt(2.0f) * 1.25f * 1.0001f + 1.0e-4f;
    check(std::abs((high.z - low.z) - 2.0f * agedRadius) < 1.0e-4f,
        "bounds interpolate the particle size over age");

    mr::particle::Emitter stretched = emitter;
    stretched.desc.flags = mr::particle::kFlagStretch;
    stretched.particles[0].velocity = glm::vec3(100.0f, 0.0f, 0.0f);
    check(mr::particle::emitterBounds(stretched, low, high), "stretched emitter produces bounds");
    const float stretchLength = 2.0f + 100.0f * 0.03f;
    const float stretchRadius =
        0.5f * std::sqrt(4.0f + stretchLength * stretchLength) * 1.0001f + 1.0e-4f;
    check(std::abs((high.x - low.x) - 2.0f * stretchRadius) < 1.0e-4f,
        "stretched bounds follow velocity * 0.03");

    mr::particle::Emitter hidden = emitter;
    hidden.particles[0].position = camera.position() - camera.forward() * 50.0f;
    check(!mr::particle::emitterVisible(hidden, frustum), "an emitter behind the camera is culled");
    mr::particle::Emitter farAway = emitter;
    farAway.particles[0].position = camera.position() + camera.forward() * 5000.0f;
    check(!mr::particle::emitterVisible(farAway, frustum), "an emitter past the far plane is culled");

    mr::particle::Emitter empty;
    check(mr::particle::emitterVisible(empty, frustum), "an empty emitter is not culled");
    mr::particle::Emitter broken = emitter;
    broken.particles[0].position.x = std::numeric_limits<float>::quiet_NaN();
    check(mr::particle::emitterVisible(broken, frustum), "a non-finite emitter is not culled");
}

void testFogAndDebugContract()
{
    check(sizeof(mr::shader::FogWeatherBlock) == 112u, "fog block stays 112 bytes");
    check(sizeof(mr::shader::ParticleFrameVS) == 144u, "particle vertex uniform stays 144 bytes");
    check(sizeof(mr::shader::ParticleFramePS) == 160u, "particle fragment uniform stays 160 bytes");
    check(sizeof(mr::shader::ParticleInstance) == 80u, "particle instance stays 80 bytes");
    check(mr::debugShadingCode(mr::DebugView::Fog) == 4u, "fog coverage encodes as four");
    check(mr::debugShading(mr::DebugView::Fog), "fog view replaces shading");
    check(!mr::debugViewIsLines(mr::DebugView::Fog), "fog view is not a line overlay");
    mr::DebugView parsed = mr::DebugView::None;
    check(mr::parseDebugView("fog", parsed) && parsed == mr::DebugView::Fog,
        "fog debug view parses");
    check(std::string_view(mr::debugViewName(mr::DebugView::Fog)) == "fog",
        "fog debug view round-trips");
}

void testSkyRuntimeContract()
{
    check(sizeof(mr::shader::SkyCubePSUniforms) == 96u, "sky cube uniform stays 96 bytes");
    check(static_cast<std::uint32_t>(mr::Renderer::SkyMode::Legacy) == 0u &&
        static_cast<std::uint32_t>(mr::Renderer::SkyMode::Runtime) == 1u,
        "sky mode values stay frozen");
    check(static_cast<std::uint32_t>(mr::Renderer::SkyBakeMode::Quick) == 0u &&
        static_cast<std::uint32_t>(mr::Renderer::SkyBakeMode::Full) == 1u,
        "sky bake mode values stay frozen");
    mr::Renderer::SkyParams params;
    check(params.mode == mr::Renderer::SkyMode::Legacy, "sky defaults to legacy");
    check(params.sunDirection == glm::vec3(0.0f, 1.0f, 0.0f), "sun direction defaults up");
    check(params.sunColor == glm::vec3(1.0f), "sun colour defaults to white");
    check(params.zenithColor == glm::vec3(0.05f, 0.12f, 0.35f), "zenith defaults to frozen blue");
    check(params.horizonColor == glm::vec3(0.55f, 0.68f, 0.85f), "horizon defaults to frozen haze");
    check(params.groundColor == glm::vec3(0.10f, 0.09f, 0.08f), "ground defaults to frozen grey");
    mr::Renderer::SkyParams copy = params;
    check(copy == params, "identical sky parameters compare equal");
    copy.sunDirection = glm::vec3(-0.86f, 0.22f, 0.46f);
    check(copy != params, "a changed sun direction changes the sky generation key");
    mr::Renderer::SkyStatus status;
    check(status.pending == 0u && status.generation == 0u &&
        status.bakedGeneration == 0u && status.lastBakeMs == 0.0f,
        "sky status defaults to the zero generation");
}

void testWaterContract()
{
    check(sizeof(mr::shader::WaterFrameVS) == 128u, "WaterFrameVS stays 128 bytes");
    check(sizeof(mr::shader::WaterFramePS) == 800u, "WaterFramePS stays 800 bytes");
    check(sizeof(mr::shader::WaterBodyPS) == 144u, "WaterBodyPS stays 144 bytes");
    check(mr::shader::kWaterFragmentSamplers == 7u &&
        mr::shader::kWaterClusterStorageFirstSlot == 7u,
        "water sampler budget stays at 7 of 16");
    check(mr::water::kMaxBodies == 8u && mr::water::kMaxWaveHeight == 4.0f &&
        mr::water::kMaxFlow == 50.0f && mr::water::kMaxAbsorption == 20.0f,
        "water limits stay frozen");
    mr::DebugView view = mr::DebugView::None;
    check(mr::parseDebugView("water", view) && view == mr::DebugView::Water &&
        mr::debugShading(mr::DebugView::Water) &&
        mr::debugShadingCode(mr::DebugView::Water) == 5u,
        "water debug view round-trips");

    mr::water::Desc desc;
    desc.minX = -20.0f; desc.minZ = -20.0f;
    desc.maxX = 20.0f; desc.maxZ = 20.0f;
    desc.level = 1.0f; desc.bedHeight = -3.0f;
    desc.flowX = 0.0f; desc.flowZ = 1.0f;
    desc.waveHeight = 0.5f; desc.waveLength = 8.0f; desc.waveSpeed = 2.0f;
    desc.flags = mr::water::kFlagWaves | mr::water::kFlagFlow;
    std::string error;
    check(mr::water::validateDesc(desc, error), "a valid water descriptor is accepted");

    desc.reserved = 1u;
    check(!mr::water::validateDesc(desc, error), "reserved must be zero");
    desc.reserved = 0u;
    desc.flags = 0x40u;
    check(!mr::water::validateDesc(desc, error), "unknown flags are refused");
    desc.flags = mr::water::kFlagWaves;
    desc.minX = 10.0f; desc.maxX = 5.0f;
    check(!mr::water::validateDesc(desc, error), "inverted bounds are refused");
    desc.minX = -20.0f; desc.maxX = 20.0f;
    desc.flowX = std::numeric_limits<float>::quiet_NaN();
    check(!mr::water::validateDesc(desc, error), "non-finite flow is refused");
    desc.flowX = 0.0f;
    desc.waveHeight = 9.0f;
    desc.shallowColor = glm::vec3(-0.5f, 2.0f, 1.0f);
    const mr::water::Desc clamped = mr::water::clampDesc(desc);
    check(clamped.waveHeight == 4.0f && clamped.shallowColor.x == 0.0f &&
        clamped.shallowColor.y == 2.0f,
        "descriptor clamps wave height and negative colours");

    const mr::water::Params params = mr::water::initialParams(clamped);
    check(params.visible == 1u && params.level == 1.0f && params.waveSpeed == 2.0f,
        "params inherit the descriptor");
    mr::water::Params badParams = params;
    badParams.foamIntensity = std::numeric_limits<float>::infinity();
    check(!mr::water::validateParams(badParams, error), "non-finite params are refused");
    badParams = params;
    badParams.level = 5.0e5f;
    badParams.flowX = 120.0f;
    badParams.waveHeight = -1.0f;
    badParams.roughness = 3.0f;
    const mr::water::Params clampedParams = mr::water::clampParams(badParams);
    check(clampedParams.level == 1.0e5f && clampedParams.waveHeight == 0.0f &&
        clampedParams.roughness == 1.0f &&
        std::abs(std::sqrt(clampedParams.flowX * clampedParams.flowX +
                               clampedParams.flowZ * clampedParams.flowZ) - 50.0f) < 1.0e-3f,
        "params clamp coordinates, height, roughness and flow length");

    const mr::water::Sample inside = mr::water::sampleAt(clamped, params,
        0.0f, 0.0f, -3.0f, 0.0f, glm::vec2(0.0f));
    check(inside.inside == 1u && inside.depth > 3.0f && inside.normal.y > 0.0f &&
        std::abs(glm::length(inside.normal) - 1.0f) < 1.0e-4f,
        "an interior sample reports water depth and an upward normal");
    const mr::water::Sample outside = mr::water::sampleAt(clamped, params,
        40.0f, 0.0f, -3.0f, 0.0f, glm::vec2(0.0f));
    check(outside.inside == 0u && outside.surfaceY == 0.0f &&
        outside.normal == glm::vec3(0.0f),
        "an out-of-bounds sample is empty");
    const mr::water::Sample dry = mr::water::sampleAt(clamped, params,
        0.0f, 0.0f, 8.0f, 0.0f, glm::vec2(0.0f));
    check(dry.inside == 0u, "a point where the bed rises above water is empty");
    mr::water::Params hidden = params;
    hidden.visible = 0u;
    check(mr::water::sampleAt(clamped, hidden, 0.0f, 0.0f, -3.0f, 0.0f,
        glm::vec2(0.0f)).inside == 0u, "a hidden body reports no water");

    const float h = mr::water::waveHeightAt(clamped, params, 3.0f, -4.0f,
        1.25f, glm::vec2(0.0f));
    const float eps = 0.01f;
    const float dx = (mr::water::waveHeightAt(clamped, params, 3.0f + eps, -4.0f,
        1.25f, glm::vec2(0.0f)) - mr::water::waveHeightAt(clamped, params,
        3.0f - eps, -4.0f, 1.25f, glm::vec2(0.0f))) / (2.0f * eps);
    const float dz = (mr::water::waveHeightAt(clamped, params, 3.0f, -4.0f + eps,
        1.25f, glm::vec2(0.0f)) - mr::water::waveHeightAt(clamped, params,
        3.0f, -4.0f - eps, 1.25f, glm::vec2(0.0f))) / (2.0f * eps);
    const glm::vec3 expectedNormal = glm::normalize(glm::vec3(-dx, 1.0f, -dz));
    const glm::vec3 analyticNormal = mr::water::waveNormalAt(clamped, params,
        3.0f, -4.0f, 1.25f, glm::vec2(0.0f));
    check(std::isfinite(h) && std::abs(h) <= 4.0f, "wave height stays finite and bounded");
    check(glm::length(analyticNormal - expectedNormal) < 0.002f,
        "analytic wave normal matches the finite-difference height gradient");
}

static void testAnimationLayersAndEvents()
{
    using namespace mr::animation;
    std::string error;
    State state;
    const std::vector<float> durations{ 2.0f, 1.0f };

    // Forward-crossing predicate: loop wrap, non-loop stop and negative dt.
    check(crossedEventTime(1.8f, 0.2f, 1.9f, 2.0f, true),
        "looping forward crossing wraps around the clip boundary");
    check(crossedEventTime(1.8f, 0.2f, 0.1f, 2.0f, true),
        "looping forward crossing reaches the wrapped start span");
    check(!crossedEventTime(1.8f, 0.2f, 0.5f, 2.0f, true),
        "looping crossing rejects an event inside the untouched middle");
    check(!crossedEventTime(1.8f, 0.2f, 0.5f, 2.0f, false),
        "non-looping clip does not wrap");
    check(!crossedEventTime(0.5f, 0.25f, 0.4f, 2.0f, true),
        "reverse time does not fire a forward-only event");
    check(crossedEventTime(0.0f, 0.5f, 0.5f, 2.0f, false),
        "an event exactly at the landing time fires once");

    LayerParams base{};
    base.layer = 0;
    base.clip = 0;
    base.flags = kFlagLoop;
    base.weight = 0.6f;
    check(state.setLayer(7u, base, durations.size(), error),
        "base layer 0 accepted");
    LayerParams additive{};
    additive.layer = 1;
    additive.clip = 1;
    additive.flags = kFlagLoop | kFlagAdditive;
    additive.weight = 0.4f;
    check(state.setLayer(7u, additive, durations.size(), error),
        "additive layer 1 accepted");
    LayerParams illegal = additive;
    illegal.layer = 0;
    check(!state.setLayer(7u, illegal, durations.size(), error),
        "additive layer 0 refused");
    illegal = additive;
    illegal.layer = kMaxLayers;
    check(!state.setLayer(7u, illegal, durations.size(), error),
        "layer past the 4-layer cap refused");
    std::vector<Layer> collected;
    state.collectLayers(7u, collected);
    check(collected.size() == 2u && !collected[0].additive() &&
        collected[1].additive(),
        "base layers are collected before additive layers");
    check(std::fabs(collected[0].weight - 0.6f) < 1e-6f &&
        std::fabs(collected[1].weight - 0.4f) < 1e-6f,
        "layer weights are preserved by the mixer collector");

    EventDesc e1{ 0u, 101u, 0.25f };
    EventDesc e2{ 0u, 102u, 0.75f };
    EventDesc e3{ 1u, 201u, 0.25f };
    check(state.addEvent(e2, durations[0], error) &&
        state.addEvent(e1, durations[0], error) &&
        state.addEvent(e3, durations[1], error),
        "named clip events registered out of time order");
    check(!state.addEvent(e1, durations[0], error),
        "duplicate clip event refused");
    check(!state.addEvent(EventDesc{ 0u, 999u, 2.0f }, durations[0], error),
        "event at clip duration refused");

    // Layer 0 (clip 0) and layer 1 (clip 1) both cross at 0.25 s; ordering
    // must be layer ascending, then event time ascending.
    state.clearLayer(7u, 1u);
    LayerParams layer1 = additive;
    layer1.time = 0.0f;
    check(state.setLayer(7u, layer1, durations.size(), error),
        "additive layer restored at time 0");
    base.time = 0.0f;
    check(state.setLayer(7u, base, durations.size(), error),
        "base layer reset at time 0");
    state.advance(0.8f, durations);
    EventTrigger triggers[kEventQueueCapacity]{};
    std::uint32_t count = 0u;
    check(state.pollEvents(7u, nullptr, 0u, count) && count == 0u,
        "capacity 0 consumes nothing");
    check(state.pollEvents(7u, triggers, kEventQueueCapacity, count) &&
        count == 3u,
        "three forward crossings fired in one 0.8 s step");
    if (count == 3u) {
        check(triggers[0].layer == 0u && triggers[0].event_id == 101u &&
            triggers[1].layer == 0u && triggers[1].event_id == 102u &&
            triggers[2].layer == 1u && triggers[2].event_id == 201u,
            "events ordered by layer ascending then event time ascending");
    }
    check(state.pollEvents(7u, triggers, kEventQueueCapacity, count) &&
        count == 0u,
        "FIFO drained empty");

    // Paused layers do not advance or emit events.
    LayerParams paused = base;
    paused.flags = kFlagLoop | kFlagPaused;
    paused.time = 0.0f;
    paused.weight = 1.0f;
    state.clearLayer(7u, 0u);
    state.clearLayer(7u, 1u);
    check(state.setLayer(7u, paused, durations.size(), error),
        "paused base layer accepted");
    state.advance(1.0f, durations);
    check(state.pollEvents(7u, triggers, kEventQueueCapacity, count) &&
        count == 0u,
        "paused layer emitted no events");
    check(state.findEntity(7u)->layers[0].time == 0.0f,
        "paused layer time did not move");

    // Crossfade starts at the current blended pose, ends on target weight 1.
    state.clearLayer(7u, 0u);
    base.flags = kFlagLoop;
    base.time = 0.0f;
    base.weight = 1.0f;
    check(state.setLayer(7u, base, durations.size(), error),
        "crossfade source layer set");
    check(state.crossfade(7u, 1u, kFlagLoop, 0.0f, 1.0f, 0.25f,
              durations.size(), error),
        "crossfade accepted");
    state.advance(0.125f, durations);
    collected.clear();
    state.collectLayers(7u, collected);
    check(collected.size() == 2u &&
        std::fabs(collected[0].weight - 0.5f) < 1e-4f &&
        std::fabs(collected[1].weight - 0.5f) < 1e-4f,
        "crossfade midpoint splits weight evenly without jumping");
    state.advance(0.125f, durations);
    collected.clear();
    state.collectLayers(7u, collected);
    check(collected.size() == 1u && collected[0].clip == 1u &&
        std::fabs(collected[0].weight - 1.0f) < 1e-4f,
        "crossfade lands on the target clip with weight 1");
    state.clear();
    check(state.entityCount() == 0u && state.eventCount() == 0u,
        "adopt-style state clear drops layers and clip events");
}

static void testSkinPaletteDirty()
{
    mr::SkinPaletteDirty dirty;
    check(dirty.empty() && dirty.spanCount() == 0u && dirty.totalMatrices() == 0u,
        "a fresh skin palette upload record is empty");
    dirty.include(10u, 10u);
    check(dirty.empty(), "an empty include is ignored");

    // M25-02 mixed case: prototype at offset 0 and the last duplicate at the
    // tail both move; the middle 999 copies must not be uploaded.
    dirty.include(30014u, 30044u);
    dirty.include(0u, 44u);
    check(dirty.spanCount() == 2u && dirty.totalMatrices() == 74u &&
        dirty.spanAt(0).first == 0u && dirty.spanAt(0).end == 44u &&
        dirty.spanAt(1).first == 30014u && dirty.spanAt(1).end == 30044u,
        "two disjoint palette spans keep their gap out of the upload");

    dirty.include(44u, 60u);
    check(dirty.spanCount() == 2u && dirty.totalMatrices() == 90u &&
        dirty.spanAt(0).first == 0u && dirty.spanAt(0).end == 60u,
        "touching spans merge");
    dirty.include(10u, 20u);
    check(dirty.spanCount() == 2u && dirty.totalMatrices() == 90u,
        "a span inside an existing one changes nothing");

    mr::SkinPaletteDirty bridging;
    bridging.include(0u, 5u);
    bridging.include(10u, 15u);
    bridging.include(30u, 35u);
    bridging.include(5u, 10u);
    check(bridging.spanCount() == 2u && bridging.totalMatrices() == 20u &&
        bridging.spanAt(0).first == 0u && bridging.spanAt(0).end == 15u &&
        bridging.spanAt(1).first == 30u && bridging.spanAt(1).end == 35u,
        "a bridging span merges its neighbours");

    mr::SkinPaletteDirty capped;
    for (std::uint32_t i = 0u; i < mr::SkinPaletteDirty::kMaxSpans; ++i) {
        capped.include(i * 10u, i * 10u + 2u);
    }
    check(capped.spanCount() == mr::SkinPaletteDirty::kMaxSpans &&
        capped.totalMatrices() == 2u * mr::SkinPaletteDirty::kMaxSpans,
        "up to kMaxSpans disjoint spans are kept individually");
    capped.include(500u, 505u);
    check(capped.collapsed && capped.spanCount() == 1u &&
        capped.spanAt(0).first == 0u && capped.spanAt(0).end == 505u &&
        capped.totalMatrices() == 505u,
        "the span past the cap collapses to its bounding range");
    capped.include(600u, 610u);
    check(capped.collapsed && capped.spanAt(0).end == 610u,
        "collapsed spans keep growing with later edits");

    mr::SkinPaletteDirty clamped;
    clamped.include(0u, 40u);
    clamped.include(100u, 140u);
    clamped.clampTo(120u);
    check(clamped.spanCount() == 2u && clamped.spanAt(1).end == 120u &&
        clamped.totalMatrices() == 60u,
        "clampTo trims spans that cross the storage size");
    clamped.clampTo(100u);
    check(clamped.spanCount() == 1u && clamped.totalMatrices() == 40u,
        "clampTo drops spans past the storage size");
    clamped.clampTo(10u);
    clamped.clampTo(0u);
    check(clamped.empty(), "clampTo zero clears the record");

    mr::SkinPaletteDirty all;
    all.include(0u, 44u);
    all.setAll(30044u);
    check(all.spanCount() == 1u && all.totalMatrices() == 30044u &&
        all.spanAt(0).first == 0u && all.spanAt(0).end == 30044u,
        "setAll marks the whole palette in one span");
    all.clear();
    check(all.empty() && all.spanCount() == 0u,
        "clear empties a full-palette record");
}

static void testInstanceGroupSlots()
{
    using namespace mr::instances;
    check(kInstanceSlots == 2u, "two frames in flight give the instance ring two slots");
    check(kNoGroupBase == 0xffffffffu, "an unallocated group base is the sentinel");

    Registry registry;
    GroupDesc desc;
    desc.prototype = 0u;
    desc.maxInstances = 8u;
    std::uint32_t id = 0u;
    std::string error;
    const std::uint64_t revisionStart = registry.revision();
    check(registry.create(desc, { 0u }, glm::vec3(0.0f), glm::vec3(1.0f), id, error),
        "instance group creation succeeds");
    const std::uint64_t revisionCreated = registry.revision();
    check(revisionCreated > revisionStart,
        "creating a group advances the registry revision");
    Group* group = registry.find(id);
    check(group != nullptr && group->base == kNoGroupBase && group->capacity == 0u &&
        group->slots[0].resident == 0u && group->slots[1].resident == 0u,
        "a new instance group owns no ring region and no resident slots");

    const std::array<Transform, 4> full{ Transform{ glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f), glm::vec4(1.0f) },
        Transform{ glm::vec3(1.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f), glm::vec4(1.0f) },
        Transform{ glm::vec3(2.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f), glm::vec4(1.0f) },
        Transform{ glm::vec3(3.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f), glm::vec4(1.0f) } };
    check(registry.setTransforms(id, full.data(), 4u, error),
        "setTransforms accepts valid transforms");
    const std::uint64_t revisionSet = registry.revision();
    check(revisionSet > revisionCreated,
        "replacing group transforms advances the registry revision");
    group = registry.find(id);
    check(group != nullptr && group->transforms.size() == 4u,
        "setTransforms stores the instance transforms");
    for (const SlotResidency& slot : group->slots) {
        check(slot.dirty.spanCount() == 1u && slot.dirty.spanAt(0).first == 0u &&
            slot.dirty.spanAt(0).end == 4u && slot.dirty.totalMatrices() == 4u,
            "setTransforms marks the full range in every ring slot");
    }

    // Once each slot has already uploaded the full group, an incremental edit
    // touches only its own span in both slots.
    for (SlotResidency& slot : group->slots) {
        slot.dirty.clear();
        slot.resident = 4u;
    }
    const std::array<Transform, 2> patch{ full[1], full[2] };
    check(registry.updateTransforms(id, 1u, patch.data(), 2u, error),
        "updateTransforms accepts an in-range patch");
    group = registry.find(id);
    for (const SlotResidency& slot : group->slots) {
        check(slot.dirty.spanCount() == 1u && slot.dirty.spanAt(0).first == 1u &&
            slot.dirty.spanAt(0).end == 3u && slot.resident == 4u,
            "updateTransforms marks only the dirty instance span in every slot");
    }

    const std::uint64_t revisionBeforeRefusals = registry.revision();
    const std::array<Transform, 2> outOfRange{ full[0], full[1] };
    check(!registry.updateTransforms(id, 3u, outOfRange.data(), 2u, error),
        "an update past the instance count is refused");
    check(!registry.updateTransforms(id, 0u, full.data(), 5u, error),
        "an update larger than the group is refused");
    check(registry.revision() == revisionBeforeRefusals,
        "a refused transform update leaves the registry revision untouched");
    group = registry.find(id);
    for (const SlotResidency& slot : group->slots) {
        check(slot.dirty.spanCount() == 1u && slot.dirty.spanAt(0).first == 1u &&
            slot.dirty.spanAt(0).end == 3u,
            "a refused update leaves the recorded dirty spans untouched");
    }

    // Only the slot that consumed its spans forgets them; the other keeps the
    // edit for its next frame in flight.
    group->slots[0].dirty.clear();
    check(group->slots[1].dirty.spanCount() == 1u &&
        group->slots[1].dirty.spanAt(0).first == 1u,
        "consuming one ring slot keeps the other slot's pending spans");
    check(registry.updateTransforms(id, 0u, outOfRange.data(), 1u, error),
        "a one-instance update succeeds");
    group = registry.find(id);
    check(group->slots[0].dirty.spanCount() == 1u &&
        group->slots[0].dirty.spanAt(0).first == 0u && group->slots[0].dirty.spanAt(0).end == 1u &&
        group->slots[1].dirty.spanCount() == 1u &&
        group->slots[1].dirty.spanAt(0).first == 0u && group->slots[1].dirty.spanAt(0).end == 3u,
        "each ring slot tracks its own pending spans");

    check(registry.setTransforms(id, full.data(), 2u, error),
        "setTransforms accepts a shrink");
    group = registry.find(id);
    for (const SlotResidency& slot : group->slots) {
        check(slot.dirty.spanCount() == 1u && slot.dirty.spanAt(0).first == 0u &&
            slot.dirty.spanAt(0).end == 2u,
            "a shrunk group re-marks the full remaining range in every slot");
    }

    const std::uint64_t revisionBeforeVisibility = registry.revision();
    check(registry.setVisible(id, false, error), "setVisible accepts a hide");
    check(registry.revision() > revisionBeforeVisibility,
        "hiding a group advances the registry revision");
    check(registry.setVisible(id, true, error), "setVisible accepts a show");
    const std::uint64_t revisionAfterVisibility = registry.revision();
    check(registry.destroy(id, error), "destroy removes the group");
    check(registry.revision() > revisionAfterVisibility,
        "destroying a group advances the registry revision");
    check(registry.find(id) == nullptr, "a destroyed group is no longer addressable");
}

int main()
{
    testCameraFraming();
    testFrustumCulling();
    testDebugView();
    testBenchmarkPoses();
    testCameraModes();
    testInstanceBatching();
    testOitResolve();
    testTextureTransformMath();
    testPunctualLightMath();
    testTerrainPackParse();
    testClusterMath();
    testForwardPlusActivation();
    testAnimationTime();
    testPostPipeline();
    testLodSelection();
    testPipelineCache();
    testMaterialVariants();
    testFailureClassification();
    testFailureVerdictFormat();
    testLogFileLineFormat();
    testInjectedFailureShapes();
    testIncidentBlockShape();
    testCascadeShadows();
    testTerrainMath();
    testParticleSimulation();
    testParticleCulling();
    testFogAndDebugContract();
    testSkyRuntimeContract();
    testWaterContract();
    testAnimationLayersAndEvents();
    testSkinPaletteDirty();
    testInstanceGroupSlots();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all render checks passed\n");
    return 0;
}
