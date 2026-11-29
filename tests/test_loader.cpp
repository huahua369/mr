#include "asset/loader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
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

using Clock = std::chrono::steady_clock;

// Stand-in for loadGltf: records the decode order, can hold decodes in flight
// so cancellation timing is tested instead of raced.
class FakeImport
{
public:
    void closeGate()
    {
        std::lock_guard lock(mutex_);
        gateClosed_ = true;
    }

    void openGate()
    {
        {
            std::lock_guard lock(mutex_);
            gateClosed_ = false;
        }
        cv_.notify_all();
    }

    void failOn(const std::string& path, const std::string& message)
    {
        std::lock_guard lock(mutex_);
        failPath_ = path;
        failMessage_ = message;
    }

    void throwOn(const std::string& path)
    {
        std::lock_guard lock(mutex_);
        throwPath_ = path;
    }

    bool operator()(
        const std::string& path,
        int sceneIndex,
        mr::asset::Scene& scene,
        std::string& error)
    {
        std::string failMessage;
        bool shouldThrow = false;
        {
            std::unique_lock lock(mutex_);
            decoded_.push_back(path);
            cv_.notify_all();
            failMessage = path == failPath_ ? failMessage_ : std::string();
            shouldThrow = path == throwPath_;
            cv_.wait(lock, [this] { return !gateClosed_; });
        }

        if (shouldThrow) {
            throw std::runtime_error("synthetic decoder fault");
        }
        if (!failMessage.empty()) {
            error = failMessage;
            return false;
        }

        scene.path = path;
        scene.name = "fake-" + std::to_string(sceneIndex);
        scene.vertices.assign(4, mr::asset::Vertex{});
        scene.indices.assign(6, std::uint32_t{0});
        return true;
    }

    std::vector<std::string> decoded() const
    {
        std::lock_guard lock(mutex_);
        return decoded_;
    }

    bool waitForDecodes(std::size_t count, std::chrono::milliseconds timeout)
    {
        const auto deadline = Clock::now() + timeout;
        while (Clock::now() < deadline) {
            {
                std::lock_guard lock(mutex_);
                if (decoded_.size() >= count) {
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool gateClosed_ = false;
    std::vector<std::string> decoded_;
    std::string failPath_;
    std::string failMessage_;
    std::string throwPath_;
};

mr::asset::AssetLoader::LoadFunction bindImport(FakeImport& import)
{
    // The fake owns mutex/condition state and is not copyable, so the loader
    // gets a reference-capturing lambda instead of the object itself.
    return [&import](
        const std::string& path,
        int sceneIndex,
        mr::asset::Scene& scene,
        std::string& error) {
        return import(path, sceneIndex, scene, error);
    };
}

bool collect(
    mr::asset::AssetLoader& loader,
    mr::asset::LoadResult& out,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000))
{
    const auto deadline = Clock::now() + timeout;
    while (Clock::now() < deadline) {
        if (loader.poll(out)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

std::size_t collectedCount(
    mr::asset::AssetLoader& loader,
    std::vector<mr::asset::LoadResult>& out,
    std::size_t wanted)
{
    for (std::size_t guard = 0; guard < wanted && out.size() < wanted; ++guard) {
        mr::asset::LoadResult result;
        if (!collect(loader, result)) {
            break;
        }
        out.push_back(std::move(result));
    }
    return out.size();
}

void testFifoOrderAndPayloads()
{
    FakeImport import;
    mr::asset::AssetLoader loader(bindImport(import));

    const std::uint64_t first = loader.request("a.glb", 0);
    const std::uint64_t second = loader.request("b.glb", 1);
    const std::uint64_t third = loader.request("c.glb", 2);
    check(first != 0 && second != 0 && third != 0, "requests return ids");
    check(first < second && second < third, "ids increase per request");

    std::vector<mr::asset::LoadResult> results;
    check(collectedCount(loader, results, 3) == 3, "three results collected");

    check(results[0].id == first && results[0].path == "a.glb", "first result is the first request");
    check(results[1].id == second && results[1].path == "b.glb", "second result is the second request");
    check(results[2].id == third && results[2].path == "c.glb", "third result is the third request");
    for (const mr::asset::LoadResult& result : results) {
        check(result.state == mr::asset::LoadState::Ready, "result ready");
        check(result.scene.vertices.size() == 4, "payload scene moved out");
        check(result.scene.path == result.path, "scene keeps its path");
        check(result.decodeMs >= 0.0, "decode time reported");
    }
    const std::vector<std::string> decoded = import.decoded();
    check(decoded.size() == 3 && decoded[0] == "a.glb" && decoded[2] == "c.glb",
        "worker decodes strictly in request order");
    check(loader.pending() == 0, "nothing pending after collection");
}

void testCancelBeforeDecode()
{
    FakeImport import;
    mr::asset::AssetLoader loader(bindImport(import));
    import.closeGate();

    const std::uint64_t running = loader.request("busy.glb", -1);
    const std::uint64_t queued = loader.request("queued.glb", -1);
    check(import.waitForDecodes(1, std::chrono::milliseconds(2000)), "worker entered the first decode");
    check(loader.pending() == 2, "both jobs pending while the first decodes");
    check(loader.cancel(queued), "queued job cancels");
    check(loader.pending() == 1, "cancelling a queued job drops it from the queue");
    import.openGate();

    mr::asset::LoadResult cancelled;
    check(collect(loader, cancelled), "cancellation is reported");
    check(cancelled.id == queued && cancelled.state == mr::asset::LoadState::Cancelled,
        "queued job reports Cancelled");
    check(cancelled.scene.vertices.empty(), "cancelled job carries no payload");

    mr::asset::LoadResult first;
    check(collect(loader, first), "decoding job still finishes after a sibling cancel");
    check(first.id == running && first.state == mr::asset::LoadState::Ready, "running job stays ready");
    check(import.decoded().size() == 1 && import.decoded()[0] == "busy.glb",
        "a cancelled queued job never reaches the importer");
}

void testCancelDuringDecodeDiscardsResult()
{
    FakeImport import;
    mr::asset::AssetLoader loader(bindImport(import));
    import.closeGate();

    const std::uint64_t running = loader.request("busy.glb", -1);
    check(import.waitForDecodes(1, std::chrono::milliseconds(2000)), "worker entered the decode");
    check(loader.cancel(running), "decoding job accepts cancellation");
    import.openGate();

    mr::asset::LoadResult result;
    check(collect(loader, result), "cancelled decode still reports");
    check(result.id == running && result.state == mr::asset::LoadState::Discarded,
        "decoding job reports Discarded, not Ready");
    check(result.scene.vertices.empty(), "discarded payload is released, not handed to the owner");
    check(loader.pending() == 0, "no job remains after collection");
}

void testCancelUnknownAndCollectedIds()
{
    FakeImport import;
    mr::asset::AssetLoader loader(bindImport(import));

    const std::uint64_t id = loader.request("a.glb", -1);
    mr::asset::LoadResult result;
    check(collect(loader, result), "job collects");
    check(!loader.cancel(999999), "unknown id does not cancel");
    check(!loader.cancel(id), "already collected id does not cancel");
    check(!loader.cancel(0), "id 0 is not cancellable");
}

void testFailurePropagation()
{
    FakeImport import;
    import.failOn("broken.glb", "the glTF file is truncated");
    mr::asset::AssetLoader loader(bindImport(import));

    loader.request("broken.glb", -1);
    loader.request("good.glb", -1);

    mr::asset::LoadResult failed;
    check(collect(loader, failed), "failure is reported");
    check(failed.state == mr::asset::LoadState::Failed, "state is Failed");
    check(failed.error == "the glTF file is truncated", "the importer message survives the handoff");
    check(failed.scene.vertices.empty(), "a failed job carries no payload");

    mr::asset::LoadResult ok;
    check(collect(loader, ok), "the worker keeps running after a failure");
    check(ok.state == mr::asset::LoadState::Ready && ok.path == "good.glb", "next request still loads");
}

void testThrownErrorBecomesFailure()
{
    FakeImport import;
    import.throwOn("explode.glb");
    mr::asset::AssetLoader loader(bindImport(import));

    loader.request("explode.glb", -1);
    mr::asset::LoadResult result;
    check(collect(loader, result), "a throwing decode is collected");
    check(result.state == mr::asset::LoadState::Failed, "a throw becomes Failed, not a dead worker");
    check(result.error.find("Import threw") != std::string::npos, "the throw is described");

    loader.request("after.glb", -1);
    mr::asset::LoadResult next;
    check(collect(loader, next), "the worker survives the throw");
    check(next.state == mr::asset::LoadState::Ready, "later loads still succeed");
}

void testMixedSceneInputs()
{
    FakeImport import;
    std::vector<int> indices;
    mr::asset::AssetLoader loader([&](const std::string& path, int sceneIndex,
        mr::asset::Scene& scene, std::string& error) {
        indices.push_back(sceneIndex);
        return import(path, sceneIndex, scene, error);
    });
    loader.request({{"a.glb", 2}, {"b.glb", -1}, {"a.glb", 0}});
    mr::asset::LoadResult result;
    if (!collect(loader, result)) {
        check(false, "the mixed source request collects");
        return;
    }
    check(result.state == mr::asset::LoadState::Ready, "a mixed source request is merged");
    check(result.path == "a.glb + b.glb + a.glb", "the label preserves input order and duplicates");
    check(import.decoded() == std::vector<std::string>{"a.glb", "b.glb", "a.glb"} &&
        indices == std::vector<int>{2, -1, 0},
        "the worker imports each path with its own scene index");
}

std::uint64_t checksum(const mr::asset::Scene& scene)
{
    std::uint64_t hash = 1469598103934665603ull;
    auto feed = [&hash](const void* data, std::size_t size) {
        const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t index = 0; index < size; ++index) {
            hash ^= bytes[index];
            hash *= 1099511628211ull;
        }
    };

    feed(scene.vertices.data(), scene.vertices.size() * sizeof(mr::asset::Vertex));
    feed(scene.indices.data(), scene.indices.size() * sizeof(std::uint32_t));
    for (const mr::asset::ImageData& image : scene.images) {
        feed(&image.width, sizeof(image.width));
        feed(&image.height, sizeof(image.height));
        feed(image.rgba.data(), image.rgba.size());
    }
    for (const mr::asset::MorphGeometry& morph : scene.morphs) {
        feed(&morph.vertexBase, sizeof(morph.vertexBase));
        feed(&morph.vertexCount, sizeof(morph.vertexCount));
        feed(&morph.declaredTargetCount, sizeof(morph.declaredTargetCount));
        feed(&morph.targetCount, sizeof(morph.targetCount));
        feed(&morph.layout, sizeof(morph.layout));
        feed(morph.deltas.data(), morph.deltas.size() * sizeof(glm::vec4));
    }
    feed(scene.morphWeightDefaults.data(), scene.morphWeightDefaults.size() * sizeof(float));
    feed(&scene.boundsMin, sizeof(scene.boundsMin));
    feed(&scene.boundsMax, sizeof(scene.boundsMax));
    return hash;
}

void testRealAssetMatchesSynchronousLoad()
{
    const std::string path = std::string(MR_ASSET_DIR) + "/models/morph_showcase.glb";

    mr::asset::Scene syncScene;
    std::string error;
    if (!mr::asset::loadGltf(path, -1, syncScene, error)) {
        std::fprintf(stderr, "FAIL: reference load broke: %s\n", error.c_str());
        ++failures;
        return;
    }

    mr::asset::AssetLoader loader;
    loader.request(path, -1);
    mr::asset::LoadResult result;
    check(collect(loader, result, std::chrono::seconds(20)), "real asset loads through the worker");
    check(result.state == mr::asset::LoadState::Ready, "real asset reports Ready");
    check(result.error.empty(), "real asset reports no error");
    check(result.decodeMs > 0.0, "real decode is timed");

    check(result.scene.path == syncScene.path, "path matches the synchronous load");
    check(result.scene.vertices.size() == syncScene.vertices.size(), "vertex count matches");
    check(result.scene.indices.size() == syncScene.indices.size(), "index count matches");
    check(result.scene.primitives.size() == syncScene.primitives.size(), "primitive count matches");
    check(result.scene.materials.size() == syncScene.materials.size(), "material count matches");
    check(result.scene.nodes.size() == syncScene.nodes.size(), "node count matches");
    check(result.scene.animations.size() == syncScene.animations.size(), "animation count matches");
    check(result.scene.skins.size() == syncScene.skins.size(), "skin count matches");
    check(result.scene.morphs.size() == syncScene.morphs.size(), "morph block count matches");
    check(checksum(result.scene) == checksum(syncScene), "decoded bytes match the synchronous load");

    const std::size_t payload = result.scene.vertices.size() + result.scene.indices.size()
        + result.scene.morphs.size();
    check(payload > 0, "the compared payload is not empty");
}

void testConcurrentRequests()
{
    FakeImport import;
    mr::asset::AssetLoader loader(bindImport(import));

    constexpr std::size_t threads = 4;
    constexpr std::size_t perThread = 10;
    std::vector<std::uint64_t> ids(threads * perThread, 0);
    std::vector<std::thread> workers;
    workers.reserve(threads);
    for (std::size_t thread = 0; thread < threads; ++thread) {
        workers.emplace_back([&loader, &ids, thread] {
            for (std::size_t index = 0; index < perThread; ++index) {
                ids[thread * perThread + index] =
                    loader.request("t" + std::to_string(thread) + "-" + std::to_string(index), -1);
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }

    std::vector<mr::asset::LoadResult> results;
    check(collectedCount(loader, results, threads * perThread) == threads * perThread,
        "every concurrent request is reported");
    std::vector<std::uint64_t> collected;
    for (const mr::asset::LoadResult& result : results) {
        collected.push_back(result.id);
    }
    std::sort(collected.begin(), collected.end());
    check(std::adjacent_find(collected.begin(), collected.end()) == collected.end(),
        "request ids are unique under concurrent enqueue");
    std::sort(ids.begin(), ids.end());
    check(ids == collected, "no request was lost or duplicated");
    check(import.decoded().size() == threads * perThread, "each request decoded exactly once");
}

void testStopWaitsForRunningDecodeThenRefuses()
{
    FakeImport import;
    mr::asset::AssetLoader loader(bindImport(import));
    import.closeGate();

    loader.request("busy.glb", -1);
    check(import.waitForDecodes(1, std::chrono::milliseconds(2000)), "worker entered the decode");

    std::atomic<bool> stopReturned{false};
    std::thread stopper([&loader, &stopReturned] {
        loader.stop();
        stopReturned = true;
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(!stopReturned.load(), "stop waits for the decode in flight");
    import.openGate();
    stopper.join();
    check(stopReturned.load(), "stop joins the worker once the decode finishes");

    check(loader.pending() == 0, "nothing is pending after stop");
    check(loader.request("late.glb", -1) == 0, "requests after stop are refused");
    mr::asset::LoadResult result;
    check(!collect(loader, result, std::chrono::milliseconds(50)), "a stopped loader produces no results");
}

void testDestructorStopsIdleWorker()
{
    FakeImport import;
    {
        mr::asset::AssetLoader loader(bindImport(import));
        loader.request("a.glb", -1);
        mr::asset::LoadResult result;
        check(collect(loader, result), "job collects before teardown");
    }
    const std::vector<std::string> decoded = import.decoded();
    check(decoded.size() == 1, "the worker joined without losing the collected job");
}

}

int main()
{
    testFifoOrderAndPayloads();
    testCancelBeforeDecode();
    testCancelDuringDecodeDiscardsResult();
    testCancelUnknownAndCollectedIds();
    testFailurePropagation();
    testThrownErrorBecomesFailure();
    testMixedSceneInputs();
    testRealAssetMatchesSynchronousLoad();
    testConcurrentRequests();
    testStopWaitsForRunningDecodeThenRefuses();
    testDestructorStopsIdleWorker();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all async loader checks passed\n");
    return 0;
}
