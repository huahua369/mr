#include "asset/loader.h"

#include "asset/merge.h"
#include "core/log.h"

#include <chrono>
#include <exception>
#include <utility>

namespace mr::asset {

AssetLoader::AssetLoader()
    : AssetLoader(LoadFunction(
          [](const std::string& path, int sceneIndex, Scene& scene, std::string& error) {
              return loadGltf(path, sceneIndex, scene, error);
          }))
{
}

AssetLoader::AssetLoader(LoadFunction load)
    : load_(std::move(load))
{
}

AssetLoader::~AssetLoader()
{
    stop();
}

std::uint64_t AssetLoader::request(const std::string& path, int sceneIndex)
{
    return request(std::vector<std::string>{ path }, sceneIndex);
}

std::uint64_t AssetLoader::request(const std::vector<std::string>& paths, int sceneIndex)
{
    if (paths.empty()) {
        logError("Merge rejected: a merged request needs at least one source.");
        return 0;
    }
    for (std::size_t index = 0; index < paths.size(); ++index) {
        if (paths[index].empty()) {
            logError("Merge rejected: source[%zu] '': the source path is empty.", index);
            return 0;
        }
    }
    if (paths.size() > kMaxMergedSources) {
        logError("Merge rejected: a merged request carries more than %zu sources.",
            kMaxMergedSources);
        return 0;
    }

    Job job;
    job.paths = paths;
    job.path = joinSourcePaths(paths);
    job.sceneIndex = sceneIndex;

    std::lock_guard lock(mutex_);
    if (stopped_) {
        logWarn("Asset loader is stopped; ignoring '%s'", job.path.c_str());
        return 0;
    }

    job.id = nextId_++;
    const std::uint64_t id = job.id;
    waiting_.push_back(std::move(job));
    if (!worker_.joinable()) {
        worker_ = std::thread([this] { run(); });
    }
    workCv_.notify_one();
    return id;
}

bool AssetLoader::cancel(std::uint64_t id)
{
    if (id == 0) {
        return false;
    }

    std::lock_guard lock(mutex_);
    for (auto entry = waiting_.begin(); entry != waiting_.end(); ++entry) {
        if (entry->id != id) {
            continue;
        }
        entry->state = LoadState::Cancelled;
        entry->scene = {};
        done_.push_back(std::move(*entry));
        waiting_.erase(entry);
        return true;
    }

    if (active_ && active_->id == id) {
        // Read by the worker only after the decode returns.
        active_->cancelRequested = true;
        return true;
    }

    for (Job& job : done_) {
        if (job.id != id) {
            continue;
        }
        if (job.state == LoadState::Ready || job.state == LoadState::Failed) {
            job.state = LoadState::Discarded;
            job.scene = {};
            job.error.clear();
        }
        return true;
    }

    return false;
}

bool AssetLoader::poll(LoadResult& out)
{
    std::lock_guard lock(mutex_);
    if (done_.empty()) {
        return false;
    }

    Job& job = done_.front();
    out.id = job.id;
    out.path = std::move(job.path);
    out.state = job.state;
    out.scene = std::move(job.scene);
    out.error = std::move(job.error);
    out.decodeMs = job.decodeMs;
    done_.pop_front();
    return true;
}

std::size_t AssetLoader::pending() const
{
    std::lock_guard lock(mutex_);
    return waiting_.size() + (active_ ? 1u : 0u);
}

void AssetLoader::stop()
{
    {
        std::lock_guard lock(mutex_);
        stopRequested_ = true;
        workCv_.notify_all();
    }

    // Joined outside the lock: the worker still needs it to publish its result.
    if (worker_.joinable()) {
        worker_.join();
    }

    std::lock_guard lock(mutex_);
    stopped_ = true;
    waiting_.clear();
    done_.clear();
    active_.reset();
}

void AssetLoader::run()
{
    for (;;) {
        std::vector<std::string> paths;
        int sceneIndex = -1;
        Job* job = nullptr;
        {
            std::unique_lock lock(mutex_);
            workCv_.wait(lock, [this] { return stopRequested_ || !waiting_.empty(); });
            if (stopRequested_) {
                return;
            }
            active_ = std::move(waiting_.front());
            waiting_.pop_front();
            active_->state = LoadState::Decoding;
            job = &active_.value();
            paths = job->paths;
            sceneIndex = job->sceneIndex;
        }

        const auto start = std::chrono::steady_clock::now();
        Scene scene;
        std::string error;
        bool loaded = false;
        if (paths.size() == 1) {
            // Single-source requests keep the pre-merge path exactly: one
            // importer call, one error string, no merger and no merge logs.
            try {
                loaded = load_(paths.front(), sceneIndex, scene, error);
            }
            catch (const std::exception& exception) {
                loaded = false;
                error = std::string("Import threw: ") + exception.what();
            }
        } else {
            std::vector<Scene> sources;
            sources.reserve(paths.size());
            for (std::size_t index = 0; index < paths.size(); ++index) {
                const std::string& path = paths[index];
                const auto sourceStart = std::chrono::steady_clock::now();
                Scene sourceScene;
                std::string sourceError;
                bool sourceLoaded = false;
                try {
                    sourceLoaded = load_(path, sceneIndex, sourceScene, sourceError);
                }
                catch (const std::exception& exception) {
                    sourceLoaded = false;
                    sourceError = std::string("Import threw: ") + exception.what();
                }
                if (!sourceLoaded) {
                    error = "Merge rejected: source[" + std::to_string(index) + "] '" +
                        path + "': " + sourceError;
                    break;
                }
                const double sourceMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - sourceStart).count();
                logInfo("Merge source %zu/%zu: %s | nodes %zu | primitives %zu | "
                        "materials %zu | images %zu | %.2f ms",
                    index + 1,
                    paths.size(),
                    path.c_str(),
                    sourceScene.nodes.size(),
                    sourceScene.primitives.size(),
                    sourceScene.materials.size(),
                    sourceScene.images.size(),
                    sourceMs);
                sources.push_back(std::move(sourceScene));
            }
            if (error.empty()) {
                MergeStats stats;
                std::string mergeError;
                std::size_t failedSource = 0;
                if (mergeScenes(std::move(sources), scene, stats, failedSource, mergeError)) {
                    loaded = true;
                    logInfo("Merge: %zu sources | nodes %zu | primitives %zu | "
                            "vertices %zu | indices %zu | materials %zu (%zu shared) | "
                            "images %zu (%zu shared) | samplers %zu (%zu shared) | "
                            "animations %zu | lights %zu",
                        paths.size(),
                        scene.nodes.size(),
                        scene.primitives.size(),
                        scene.vertices.size(),
                        scene.indices.size(),
                        scene.materials.size(),
                        stats.sharedMaterials,
                        scene.images.size(),
                        stats.sharedImages,
                        scene.samplers.size(),
                        stats.sharedSamplers,
                        scene.animations.size(),
                        scene.lights.size());
                } else if (failedSource < paths.size()) {
                    error = "Merge rejected: source[" + std::to_string(failedSource) + "] '" +
                        paths[failedSource] + "': " + mergeError;
                } else {
                    error = "Merge rejected: " + mergeError;
                }
            }
        }
        const double decodeMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();

        std::lock_guard lock(mutex_);
        job->decodeMs = decodeMs;
        job->scene = std::move(scene);
        job->error = std::move(error);
        job->state = loaded ? LoadState::Ready : LoadState::Failed;
        if (job->cancelRequested) {
            job->state = LoadState::Discarded;
            job->scene = {};
        }
        done_.push_back(std::move(*job));
        active_.reset();
    }
}

}
