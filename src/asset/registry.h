#pragma once

#include "merge.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mr::asset {

// Identity of one load request. `id` is a precomposed, case-folded string that
// covers path, scene index, decode options and the file's size and modification
// time, so saving an asset over the same path cannot hit a stale entry.
// `displayPath` keeps the caller's spelling for logs and stays out of the
// comparison.
struct AssetKey
{
    std::string id;
    std::string displayPath;

    bool valid() const { return !id.empty(); }
    bool operator==(const AssetKey& other) const { return id == other.id; }
    // The file name alone, for the log lines that quote an entry.
    std::string label() const;
};

struct AssetKeyHash
{
    std::size_t operator()(const AssetKey& key) const noexcept;
};

// Stats the file through SDL and folds the normalized path on Windows. A file
// that cannot be opened still produces a key with zeroed stat fields; the
// importer remains the place that reports a missing model.
AssetKey makeAssetKey(
    std::string_view path,
    int sceneIndex,
    const LoadOptions& options);

// One input uses exactly its historical single-source key. Merges encode
// every input in order with an unambiguous length prefix.
AssetKey makeSceneRequestKey(const std::vector<SceneInput>& inputs, const LoadOptions& options);

// The part of a decoded scene the registry may keep: everything the frame path
// reads, with the bulk arrays that only the upload consumes emptied.
struct SceneMetadata
{
    Scene scene;
    std::size_t bytes = 0;
    std::size_t releasedBytes = 0;
    double decodeMs = 0.0;
};

// Copies `source` and empties the bulk arrays of the copy, so the renderer can
// keep mutating and eventually release its own working copy. The snapshot is
// taken from the freshly imported scene, before any derived state has been
// written into it.
SceneMetadata makeSceneMetadata(const Scene& source, double decodeMs);

// Byte total of the arrays a snapshot retains; used for the capacity budget.
std::size_t estimateMetadataBytes(const Scene& scene);

// Main-thread bookkeeping for retained scenes. It owns no GPU object: geometry
// buffers and image textures stay with the renderer, which registers what it
// keeps and retires whatever `evict()` reports as freed. Image views are the one
// thing shared between entries, so they carry a reference count here and a view
// is only released when the last entry retaining it goes away.
class AssetRegistry
{
public:
    struct Options
    {
        // Entries kept besides the displayed one, so 1 means "no cross-scene
        // retention" and is the same shape as --no-asset-registry without
        // taking the hit path away.
        std::size_t capacity = 3;
        // Ceiling on the device bytes the registry may keep beyond the
        // displayed scene. Over budget evicts the least recently used entries.
        std::size_t gpuBudgetBytes = 256ull * 1024ull * 1024ull;
    };

    // One image view this entry references. `token` is composed by the renderer
    // from `ImageData::sourceKey` plus the view's format, channel, normal-map
    // and mip-mode discriminators; the bytes are what the view costs on the
    // device. Keeping the token opaque here leaves the asset layer free of GPU
    // types.
    struct ViewRef
    {
        std::string token;
        std::size_t bytes = 0;
    };

    struct Entry
    {
        AssetKey key;
        SceneMetadata metadata;
        // Geometry buffers the renderer holds for this entry alone.
        std::size_t geometryBytes = 0;
        // Image views this entry retains.
        std::vector<ViewRef> views;
        std::uint64_t lastUsed = 0;
        bool pinned = false;
    };

    struct Stats
    {
        std::size_t hits = 0;
        std::size_t misses = 0;
        std::size_t insertions = 0;
        std::size_t evictions = 0;
        // Retains that found a view another entry already owned.
        std::size_t sharedViews = 0;
        // The CPU payload a hit avoided producing: the retained metadata plus the
        // bulk arrays the snapshot never kept.
        std::size_t decodedBytes = 0;
        std::size_t uploadedBytes = 0;
        double decodedMs = 0.0;
    };

    AssetRegistry() = default;
    explicit AssetRegistry(const Options& options) : options_(options) {}

    const Options& options() const { return options_; }
    void setOptions(const Options& options) { options_ = options; }

    const Entry* find(const AssetKey& key) const;
    Entry* find(const AssetKey& key);
    // Moves a snapshot in and retains its views. Returns null when an entry with
    // the same key already exists, which is a caller error rather than an
    // overwrite: a hit never re-inserts.
    Entry* insert(
        AssetKey key,
        SceneMetadata&& metadata,
        std::size_t geometryBytes,
        std::vector<ViewRef> views,
        std::uint64_t frame);
    // Touch on display; an unknown key is ignored so the hit and miss paths can
    // both call it.
    void use(const AssetKey& key, std::uint64_t frame);
    void setPinned(const AssetKey& key, bool pinned);

    // Drops every entry that capacity or the GPU budget does not allow, never
    // the displayed or a pinned one, least recently used first. `viewsFreed` is
    // the list of tokens whose reference count reached zero.
    struct Eviction
    {
        std::vector<Entry> dropped;
        std::vector<std::string> viewsFreed;
    };
    Eviction evict(const AssetKey& displayed);

    // True when this is the view's first retain, i.e. the caller must create it.
    bool retainView(const std::string& token, std::size_t bytes);
    // True when the last holder went away, i.e. the caller must retire it.
    bool releaseView(const std::string& token);
    std::uint32_t viewRefs(const std::string& token) const;
    std::size_t viewBytes(const std::string& token) const;

    std::size_t entryCount() const { return entries_.size(); }
    std::size_t metadataBytes() const { return metadataBytes_; }
    std::size_t geometryBytes() const { return geometryBytes_; }
    std::size_t viewBytes() const { return viewBytesTotal_; }
    // Everything the registry keeps alive that the displayed scene does not
    // already account for.
    std::size_t retainedBytes() const { return metadataBytes_ + geometryBytes_ + viewBytesTotal_; }
    const std::vector<Entry>& entries() const { return entries_; }

    void countHit(std::size_t decodedBytes, std::size_t uploadedBytes, double decodeMs)
    {
        ++stats_.hits;
        stats_.decodedBytes += decodedBytes;
        stats_.uploadedBytes += uploadedBytes;
        stats_.decodedMs += decodeMs;
    }
    void countMiss() { ++stats_.misses; }
    const Stats& stats() const { return stats_; }

private:
    struct ViewRecord
    {
        std::uint32_t refs = 0;
        std::size_t bytes = 0;
    };

    using ViewTable = std::unordered_map<std::string, ViewRecord>;
    ViewTable::node_type releaseViewRecord(const std::string& token);

    Options options_;
    std::vector<Entry> entries_;
    ViewTable views_;
    std::size_t metadataBytes_ = 0;
    std::size_t geometryBytes_ = 0;
    std::size_t viewBytesTotal_ = 0;
    Stats stats_;
};

}
