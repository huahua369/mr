#include "render/cull.h"

#include "core/log.h"
#include "gpu/device.h"
#include "render/renderer.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace mr::cull {
namespace {

// The shader's positive-vertex plane test, expressed through the CPU Frustum so
// the reference cannot drift from the arithmetic the draw list uses.
bool insideVolume(
    const glm::vec4* planes,
    const glm::vec3& boundsMin,
    const glm::vec3& boundsMax)
{
    Frustum frustum;
    std::copy(planes, planes + 6, frustum.planes);
    return frustum.intersects(boundsMin, boundsMax);
}

bool withinTolerance(std::uint32_t gpuValue, std::uint32_t cpuValue)
{
    // The relative bound only matters for four-figure primitive counts, where a
    // single boundary flip is noise; below that it demands an exact match.
    const double reference = static_cast<double>(std::max<std::uint32_t>(1u, cpuValue));
    const double delta = std::abs(
        static_cast<double>(gpuValue) - static_cast<double>(cpuValue));
    return delta <= 0.005 * reference;
}

bool withinTolerance(std::uint64_t gpuValue, std::uint64_t cpuValue)
{
    const double reference =
        static_cast<double>(std::max<std::uint64_t>(1ull, cpuValue));
    const double delta = std::abs(
        static_cast<double>(gpuValue) - static_cast<double>(cpuValue));
    return delta <= 0.005 * reference;
}

std::uint32_t levelFieldFor(bool tagged, int chosen)
{
    if (!tagged) {
        return 0u;
    }
    return chosen < 0 ? kLevelDropped : static_cast<std::uint32_t>(chosen + 1);
}

}

void evaluateCpu(
    const Uniform& uniform,
    const std::vector<Primitive>& primitives,
    const std::vector<Chain>& chains,
    Result& result)
{
    result.counters.fill(0u);
    result.words.assign(primitives.size(), 0u);

    const glm::vec3 cameraPosition(uniform.cameraPosition);
    for (std::size_t index = 0; index < primitives.size(); ++index) {
        const Primitive& primitive = primitives[index];
        const glm::vec3 boundsMin(primitive.boundsMin);
        const glm::vec3 boundsMax(primitive.boundsMax);
        const std::uint32_t triangles = primitive.indexCount / 3u;

        bool tagged = false;
        int chosen = 0;
        if (primitive.chain > 0u) {
            tagged = true;
            // --no-lod leaves the chain pinned at its first level, exactly as the
            // compute stage does, so the flag's draw set is the LOD0-only one.
            if (uniform.lodEnabled != 0u &&
                static_cast<std::size_t>(primitive.chain - 1u) < chains.size()) {
                const Chain& chain = chains[primitive.chain - 1u];
                const lod::Sphere sphere{ glm::vec3(chain.centerRadius), chain.centerRadius.w };
                const float coverage = lod::screenCoverage(
                    sphere, cameraPosition, uniform.tanHalfAngle);
                chosen = lod::selectLevel(
                    coverage,
                    &chain.coverage[0],
                    chain.levelCount,
                    uniform.maxLevel);
            }
        }
        const bool lodSkipped = tagged && static_cast<int>(primitive.level) != chosen;

        const bool shadow = uniform.shadowEnabled != 0u &&
            (primitive.flags & kFlagBlend) == 0u &&
            !lodSkipped &&
            insideVolume(uniform.planes + 6, boundsMin, boundsMax);
        if (shadow) {
            result.counters[kShadowVisible] += 1u;
        }

        std::uint32_t reason = kReasonDrawn;
        bool visible = false;
        if (!insideVolume(uniform.planes, boundsMin, boundsMax)) {
            reason = kReasonFrustum;
            result.counters[kFrustumCulled] += 1u;
        } else {
            if (!tagged || primitive.level == 0u) {
                result.counters[kTrianglesAtLod0] += triangles;
            }
            if (lodSkipped) {
                reason = chosen < 0 ? kReasonLodFloor : kReasonLodLevel;
                result.counters[kLodCulled] += 1u;
            } else {
                visible = true;
                result.counters[kVisible] += 1u;
                result.counters[kTrianglesDrawn] += triangles;
            }
        }

        result.words[index] =
            packWord(visible, shadow, levelFieldFor(tagged, chosen), reason);
    }
}

bool Evaluator::initialize(
    const gpu::Device& device,
    const std::string& shaderPath,
    std::string& error)
{
    device_ = &device;
    return device.createComputePipeline(
        shaderPath,
        "CSMain",
        0u,
        1u,
        0u,
        2u,
        1u,
        64u,
        1u,
        1u,
        pipeline_,
        error);
}

void Evaluator::shutdown()
{
    pipeline_.reset();
    device_ = nullptr;
}

bool Evaluator::evaluate(
    const Uniform& uniform,
    const std::vector<Primitive>& primitives,
    const std::vector<Chain>& chains,
    Result& result,
    std::string& error)
{
    result.counters.fill(0u);
    result.words.clear();

    if (!device_ || !pipeline_.get()) {
        error = "The cull evaluator has no compute pipeline.";
        return false;
    }

    const std::size_t count = primitives.size();
    result.words.assign(count, 0u);
    if (count == 0) {
        return true;
    }

    const Uint32 primitiveBytes = static_cast<Uint32>(count * sizeof(Primitive));
    const Uint32 chainBytes = static_cast<Uint32>(
        std::max<std::size_t>(chains.size(), 1u) * sizeof(Chain));
    const std::vector<Chain> chainStorage = chains.empty()
        ? std::vector<Chain>(1u)
        : chains;

    gpu::Buffer primitiveBuffer;
    gpu::Buffer chainBuffer;
    gpu::Buffer resultBuffer;
    std::vector<std::uint32_t> zeroed(kHeaderWords + count, 0u);
    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
            primitives.data(),
            primitiveBytes,
            primitiveBuffer,
            error) ||
        !device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
            chainStorage.data(),
            chainBytes,
            chainBuffer,
            error) ||
        // The counters are InterlockedAdd targets, so every run restarts them with
        // an explicit zero image instead of relying on a GPU clear.
        !device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
            zeroed.data(),
            static_cast<Uint32>(zeroed.size() * sizeof(std::uint32_t)),
            resultBuffer,
            error)) {
        return false;
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    // The results buffer is the pass's read-write binding; the two inputs are
    // read-only and bound by slot below. SDL numbers each group from zero, so
    // slot 0 here is the shader's first StructuredBuffer.
    SDL_GPUStorageBufferReadWriteBinding writeBinding{};
    writeBinding.buffer = resultBuffer.get();
    writeBinding.cycle = false;

    SDL_GPUComputePass* pass =
        SDL_BeginGPUComputePass(command, nullptr, 0u, &writeBinding, 1u);
    if (!pass) {
        SDL_CancelGPUCommandBuffer(command);
        error = std::string("SDL_BeginGPUComputePass failed: ") + SDL_GetError();
        return false;
    }

    SDL_GPUBuffer* readBindings[2] = { primitiveBuffer.get(), chainBuffer.get() };
    SDL_BindGPUComputePipeline(pass, pipeline_.get());
    SDL_BindGPUComputeStorageBuffers(pass, 0u, readBindings, 2u);
    // The count travels with the uniform, so a stale value cannot read past the
    // buffer the call just built.
    Uniform uploaded = uniform;
    uploaded.primitiveCount = static_cast<std::uint32_t>(count);
    SDL_PushGPUComputeUniformData(command, 0u, &uploaded, sizeof(uploaded));
    SDL_DispatchGPUCompute(
        pass,
        static_cast<Uint32>((count + 63u) / 64u),
        1u,
        1u);
    SDL_EndGPUComputePass(pass);

    if (!SDL_SubmitGPUCommandBuffer(command)) {
        error = std::string("SDL_SubmitGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    std::vector<std::uint8_t> bytes;
    if (!device_->downloadBufferRange(
            resultBuffer,
            0u,
            static_cast<Uint32>(zeroed.size() * sizeof(std::uint32_t)),
            bytes,
            error)) {
        return false;
    }
    if (bytes.size() < zeroed.size() * sizeof(std::uint32_t)) {
        error = "The cull evaluator read back a short buffer.";
        return false;
    }

    std::memcpy(result.counters.data(), bytes.data(), sizeof(std::uint32_t) * kHeaderWords);
    for (std::size_t index = 0; index < count; ++index) {
        std::memcpy(
            &result.words[index],
            bytes.data() + (kHeaderWords + index) * sizeof(std::uint32_t),
            sizeof(std::uint32_t));
    }
    return true;
}

const std::vector<Pose>& probePoses()
{
    // Four yaw by four zoom, then four extremes: a near-vertical view, a
    // low-and-far one, a camera pushed inside the scene, and a maximum pull-back.
    static const std::vector<Pose> poses = [] {
        std::vector<Pose> generated;
        const float yaws[4] = { 0.0f, 90.0f, 180.0f, 270.0f };
        const float zooms[4] = { 0.4f, 1.0f, 2.5f, 6.0f };
        for (const float yaw : yaws) {
            for (const float zoom : zooms) {
                generated.push_back(Pose{ yaw, -22.0f, zoom });
            }
        }
        generated.push_back(Pose{ 33.0f, 89.0f, 0.1f });
        generated.push_back(Pose{ 200.0f, -89.0f, 10.0f });
        generated.push_back(Pose{ -45.0f, 0.0f, 0.1f });
        generated.push_back(Pose{ 135.0f, 45.0f, 10.0f });
        return generated;
    }();
    return poses;
}

bool runCullProbe(
    gpu::Device& device,
    Renderer& renderer,
    const std::string& shaderPath,
    std::string& error)
{
    Evaluator evaluator;
    if (!evaluator.initialize(device, shaderPath, error)) {
        return false;
    }

    const asset::Scene& scene = renderer.scene();
    if (scene.primitives.empty()) {
        error = "The scene has no primitives to cull.";
        return false;
    }
    if (renderer.targetHeight() <= 0) {
        error = "The cull probe needs an offscreen target size.";
        return false;
    }

    std::vector<Primitive> primitives(scene.primitives.size());
    for (std::size_t index = 0; index < scene.primitives.size(); ++index) {
        const asset::Primitive& source = scene.primitives[index];
        Primitive& target = primitives[index];
        target.boundsMin = glm::vec4(source.boundsMin, 0.0f);
        target.boundsMax = glm::vec4(source.boundsMax, 0.0f);
        target.chain = source.lod >= 0 ? static_cast<std::uint32_t>(source.lod) + 1u : 0u;
        target.level = source.lodLevel;
        target.flags = source.alphaMode == asset::AlphaMode::Blend ? kFlagBlend : 0u;
        target.indexCount = source.indexCount;
    }

    const std::size_t chainCount = scene.lodChains.size();
    std::vector<Chain> chains(chainCount);
    for (std::size_t chain = 0; chain < chainCount; ++chain) {
        const asset::LodChain& source = scene.lodChains[chain];
        Chain& target = chains[chain];
        for (std::size_t level = 0; level < source.levels.size() && level < lod::kMaxLevels;
             ++level) {
            target.coverage[static_cast<int>(level)] = source.levels[level].coverage;
        }
        target.levelCount = static_cast<std::uint32_t>(
            std::min<std::size_t>(source.levels.size(), lod::kMaxLevels));
    }

    // Pin the pose so a probe run never depends on elapsed time.
    renderer.seekAnimation(0.0f);
    const float aspect = static_cast<float>(renderer.targetWidth()) /
        static_cast<float>(renderer.targetHeight());

    logInfo("Cull probe: %zu primitive(s), %zu chain(s), LOD %s, max level %u",
        scene.primitives.size(),
        chainCount,
        renderer.lodEnabled() ? "on" : "off",
        renderer.lodMaxLevel());

    std::size_t failedPoses = 0;
    for (std::size_t index = 0; index < probePoses().size(); ++index) {
        const Pose& pose = probePoses()[index];
        // Re-frame first: setOrbitView scales the current distance, so without a
        // reset the poses would compound and stop being reproducible.
        renderer.camera().frame(
            scene.boundsMin, scene.boundsMax, CameraMode::Orbit, aspect);
        renderer.camera().setOrbitView(pose.yawDegrees, pose.pitchDegrees, pose.zoom);

        const glm::mat4 viewProjection =
            renderer.camera().projectionMatrix(aspect) * renderer.camera().viewMatrix();
        renderer.buildProbeDrawList(viewProjection);

        const std::vector<lod::Sphere>& spheres = renderer.lodSpheres();
        for (std::size_t chain = 0; chain < chainCount && chain < spheres.size(); ++chain) {
            chains[chain].centerRadius =
                glm::vec4(spheres[chain].center, spheres[chain].radius);
        }

        Uniform uniform{};
        Frustum camera;
        camera.fromViewProjection(viewProjection);
        std::copy(camera.planes, camera.planes + 6, uniform.planes);
        Frustum light;
        light.fromViewProjection(renderer.shadowViewProjection());
        std::copy(light.planes, light.planes + 6, uniform.planes + 6);
        uniform.cameraPosition = glm::vec4(renderer.camera().position(), 0.0f);
        uniform.tanHalfAngle = lod::tanHalfFovY();
        uniform.maxLevel = renderer.lodMaxLevel();
        uniform.lodEnabled = renderer.lodEnabled() ? 1u : 0u;
        uniform.shadowEnabled = renderer.shadowsEnabled() ? 1u : 0u;

        Result reference;
        Result gpuResult;
        evaluateCpu(uniform, primitives, chains, reference);
        if (!evaluator.evaluate(uniform, primitives, chains, gpuResult, error)) {
            evaluator.shutdown();
            return false;
        }

        std::size_t wordMismatch = 0;
        for (std::size_t primitive = 0; primitive < reference.words.size(); ++primitive) {
            if (reference.words[primitive] != gpuResult.words[primitive]) {
                ++wordMismatch;
            }
        }

        std::size_t counterMismatch = 0;
        for (std::size_t counter = 0; counter < kCounters; ++counter) {
            if (!withinTolerance(gpuResult.counters[counter], reference.counters[counter])) {
                ++counterMismatch;
            }
        }

        // The draw list is the third opinion: the reference must also match what
        // the renderer actually queued for this pose.
        const bool listMismatch =
            !withinTolerance(reference.counters[kVisible], renderer.lastVisiblePrimitives()) ||
            !withinTolerance(reference.counters[kFrustumCulled], renderer.lastCulledPrimitives()) ||
            !withinTolerance(reference.counters[kLodCulled], renderer.lastLodCulledPrimitives()) ||
            !withinTolerance(reference.counters[kShadowVisible], renderer.lastShadowCasters()) ||
            !withinTolerance(
                static_cast<std::uint64_t>(reference.counters[kTrianglesDrawn]),
                renderer.lastTrianglesDrawn()) ||
            !withinTolerance(
                static_cast<std::uint64_t>(reference.counters[kTrianglesAtLod0]),
                renderer.lastTrianglesAtLod0());

        if (wordMismatch != 0 || counterMismatch != 0 || listMismatch) {
            ++failedPoses;
            logError(
                "Cull pose %zu (yaw %.1f, pitch %.1f, zoom %.2f): word %zu, counter %zu, "
                "draw list %s | gpu %u/%u/%u/%u reference %u/%u/%u/%u viewer %u/%u/%u/%u",
                index,
                pose.yawDegrees,
                pose.pitchDegrees,
                pose.zoom,
                wordMismatch,
                counterMismatch,
                listMismatch ? "differs" : "ok",
                gpuResult.counters[kVisible],
                gpuResult.counters[kFrustumCulled],
                gpuResult.counters[kLodCulled],
                gpuResult.counters[kShadowVisible],
                reference.counters[kVisible],
                reference.counters[kFrustumCulled],
                reference.counters[kLodCulled],
                reference.counters[kShadowVisible],
                renderer.lastVisiblePrimitives(),
                renderer.lastCulledPrimitives(),
                renderer.lastLodCulledPrimitives(),
                renderer.lastShadowCasters());
        } else {
            logInfo(
                "Cull pose %zu (yaw %.1f, pitch %.1f, zoom %.2f): visible %u, frustum %u, "
                "lod %u, shadow %u, tris %u of %u",
                index,
                pose.yawDegrees,
                pose.pitchDegrees,
                pose.zoom,
                reference.counters[kVisible],
                reference.counters[kFrustumCulled],
                reference.counters[kLodCulled],
                reference.counters[kShadowVisible],
                reference.counters[kTrianglesDrawn],
                reference.counters[kTrianglesAtLod0]);
        }
    }

    evaluator.shutdown();

    const std::size_t total = probePoses().size();
    if (failedPoses != 0) {
        error = std::to_string(failedPoses) + " of " + std::to_string(total) +
            " probe poses disagreed";
        return false;
    }
    logInfo("Cull probe: %zu pose(s) matched the CPU draw list", total);
    return true;
}

}
