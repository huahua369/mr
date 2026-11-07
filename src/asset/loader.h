#pragma once

#include "gltf.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace mr::asset {

enum class LoadState : std::uint8_t
{
    Queued,
    Decoding,
    Ready,
    Failed,
    Cancelled,
    // The decode finished but the result was cancelled meanwhile; the payload
    // is already released and only the record is reported.
    Discarded
};

struct LoadResult
{
    std::uint64_t id = 0;
    std::string path;
    LoadState state = LoadState::Queued;
    Scene scene;
    std::string error;
    double decodeMs = 0.0;
};

// Background glTF decode with a request queue. The worker is the only caller
// of the importer, so tinygltf and stb stay serialised and no GPU call can
// reach them. Results are handed over by moving `Scene`, and the owner
// collects them from its own thread with poll().
class AssetLoader
{
public:
    using LoadFunction = std::function<bool(
        const std::string& path,
        int sceneIndex,
        Scene& scene,
        std::string& error)>;

    AssetLoader();
    explicit AssetLoader(LoadFunction load);
    ~AssetLoader();

    AssetLoader(const AssetLoader&) = delete;
    AssetLoader& operator=(const AssetLoader&) = delete;

    // Starts the worker on first use. Returns 0 when the loader is stopped or
    // the request is malformed (no path, an empty path element, more than
    // kMaxMergedSources sources). A one-element request runs the single-source
    // branch unchanged; several paths are decoded in order and merged on the
    // worker thread before the result is published.
    std::uint64_t request(const std::vector<std::string>& paths, int sceneIndex);
    std::uint64_t request(const std::string& path, int sceneIndex);

    // Queued jobs are dropped before decoding, a decoding job cannot be
    // interrupted and its result is discarded instead.
    bool cancel(std::uint64_t id);

    // Non-blocking; false means nothing has finished.
    bool poll(LoadResult& out);

    // Jobs still queued or decoding.
    std::size_t pending() const;

    // Lets the running decode finish, abandons the rest and joins.
    void stop();

private:
    struct Job
    {
        std::uint64_t id = 0;
        std::vector<std::string> paths;
        // Caller spellings joined with " + "; one source keeps its spelling.
        std::string path;
        int sceneIndex = -1;
        LoadState state = LoadState::Queued;
        bool cancelRequested = false;
        Scene scene;
        std::string error;
        double decodeMs = 0.0;
    };

    void run();

    mutable std::mutex mutex_;
    std::condition_variable workCv_;
    std::deque<Job> waiting_;
    std::deque<Job> done_;
    std::optional<Job> active_;
    std::thread worker_;
    std::uint64_t nextId_ = 1;
    bool stopRequested_ = false;
    bool stopped_ = false;
    LoadFunction load_;
};

}
