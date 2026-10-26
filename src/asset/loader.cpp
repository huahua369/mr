#include "asset/loader.h"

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
    Job job;
    job.path = path;
    job.sceneIndex = sceneIndex;

    std::lock_guard lock(mutex_);
    if (stopped_) {
        logWarn("Asset loader is stopped; ignoring '%s'", path.c_str());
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
        std::string path;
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
            path = job->path;
            sceneIndex = job->sceneIndex;
        }

        const auto start = std::chrono::steady_clock::now();
        Scene scene;
        std::string error;
        bool loaded = false;
        try {
            loaded = load_(path, sceneIndex, scene, error);
        }
        catch (const std::exception& exception) {
            loaded = false;
            error = std::string("Import threw: ") + exception.what();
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
