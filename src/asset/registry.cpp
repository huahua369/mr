#include "asset/registry.h"

#include "asset/path.h"

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <functional>
#include <utility>

namespace mr::asset {
namespace {

template <typename T>
std::size_t vectorBytes(const std::vector<T>& values)
{
    return values.size() * sizeof(T);
}

std::size_t stringBytes(const std::string& text)
{
    return text.capacity();
}

std::size_t samplerBytes(const AnimationSampler& sampler)
{
    return vectorBytes(sampler.times) + vectorBytes(sampler.values) +
        vectorBytes(sampler.scalars);
}

}

std::size_t AssetKeyHash::operator()(const AssetKey& key) const noexcept
{
    return std::hash<std::string>{}(key.id);
}

std::string AssetKey::label() const
{
    // An embedded image path spells its payload after a '#', so the directory
    // is stripped from the head only and the tail stays readable.
    const size_t anchor = displayPath.find('#');
    const std::string_view head = anchor == std::string::npos
        ? std::string_view(displayPath)
        : std::string_view(displayPath).substr(0, anchor);
    const size_t separator = head.find_last_of("/\\");
    std::string label = separator == std::string_view::npos
        ? std::string(head)
        : std::string(head.substr(separator + 1));
    if (anchor != std::string::npos) {
        label += displayPath.substr(anchor);
    }
    return label;
}

AssetKey makeAssetKey(std::string_view path, int sceneIndex, const LoadOptions& options)
{
    const std::string normalized = normalizePath(path);
#ifdef _WIN32
    const std::string identityPath = asciiLower(normalized);
#else
    const std::string identityPath = normalized;
#endif

    SDL_PathInfo info{};
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    if (SDL_GetPathInfo(normalized.c_str(), &info) && info.type == SDL_PATHTYPE_FILE) {
        size = info.size;
        modified = info.modify_time;
    }

    AssetKey key;
    key.displayPath = std::string(path);
    key.id = identityPath + '|' + std::to_string(sceneIndex) + '|' +
        (options.ktx2 ? 'k' : '-') + (options.draco ? 'd' : '-') + '|' + options.variant +
        '|' + std::to_string(size) + '|' + std::to_string(modified);
    return key;
}

AssetKey makeSceneRequestKey(const std::vector<SceneInput>& inputs, const LoadOptions& options)
{
    if (inputs.empty()) {
        return {};
    }
    if (inputs.size() == 1) {
        return makeAssetKey(inputs.front().path, inputs.front().sceneIndex, options);
    }
    AssetKey key;
    key.id = "merge|" + std::to_string(inputs.size());
    for (const SceneInput& input : inputs) {
        const AssetKey source = makeAssetKey(input.path, input.sceneIndex, options);
        key.id += '|' + std::to_string(source.id.size()) + ':' + source.id;
    }
    key.displayPath = joinSourcePaths(inputs);
    return key;
}

std::size_t estimateMetadataBytes(const Scene& scene)
{
    std::size_t bytes = vectorBytes(scene.primitives) +
        vectorBytes(scene.materials) +
        vectorBytes(scene.images) +
        vectorBytes(scene.samplers) +
        vectorBytes(scene.lights) +
        vectorBytes(scene.nodes) +
        vectorBytes(scene.nodeOrder) +
        vectorBytes(scene.animations) +
        vectorBytes(scene.skins) +
        vectorBytes(scene.morphs) +
        vectorBytes(scene.nodeMorphWeights) +
        vectorBytes(scene.morphWeightDefaults) +
        vectorBytes(scene.lodChains) +
        vectorBytes(scene.variants);
    bytes += stringBytes(scene.path) + stringBytes(scene.name);
    for (const std::string& variant : scene.variants) {
        bytes += stringBytes(variant);
    }
    bytes += vectorBytes(scene.sources);
    for (const SceneSource& source : scene.sources) {
        bytes += stringBytes(source.path);
    }

    // The heap behind the flat arrays: per-primitive joint bounds, names, skin
    // and animation payloads, morph geometry ranges and LOD level tables.
    for (const Primitive& primitive : scene.primitives) {
        bytes += vectorBytes(primitive.jointBoundsMin) + vectorBytes(primitive.jointBoundsMax);
    }
    for (const SceneNode& node : scene.nodes) {
        bytes += stringBytes(node.name);
    }
    for (const ImageData& image : scene.images) {
        bytes += stringBytes(image.sourceKey);
    }
    for (const Skin& skin : scene.skins) {
        bytes += vectorBytes(skin.joints) + vectorBytes(skin.inverseBindMatrices);
    }
    for (const Animation& animation : scene.animations) {
        bytes += stringBytes(animation.name);
        bytes += vectorBytes(animation.channels);
        for (const AnimationChannel& channel : animation.channels) {
            bytes += samplerBytes(channel.sampler);
        }
    }
    for (const LodChain& chain : scene.lodChains) {
        bytes += vectorBytes(chain.levels);
    }
    return bytes;
}

SceneMetadata makeSceneMetadata(const Scene& source, double decodeMs)
{
    SceneMetadata metadata;
    metadata.decodeMs = decodeMs;
    metadata.scene = source;

    std::size_t released = vectorBytes(source.vertices) + vectorBytes(source.indices);
    for (const MorphGeometry& morph : source.morphs) {
        released += morph.deltas.capacity() * sizeof(glm::vec4);
    }
    for (const ImageData& image : source.images) {
        released += image.rgba.capacity();
        released += image.mips.capacity() * sizeof(ImageMip);
        for (const ImageMip& mip : image.mips) {
            released += mip.bytes.capacity();
        }
    }
    metadata.releasedBytes = released;

    Scene& snapshot = metadata.scene;
    std::vector<Vertex>().swap(snapshot.vertices);
    std::vector<std::uint32_t>().swap(snapshot.indices);
    for (MorphGeometry& morph : snapshot.morphs) {
        std::vector<glm::vec4>().swap(morph.deltas);
    }
    for (ImageData& image : snapshot.images) {
        std::vector<std::uint8_t>().swap(image.rgba);
        std::vector<ImageMip>().swap(image.mips);
    }
    metadata.bytes = estimateMetadataBytes(snapshot);
    return metadata;
}

const AssetRegistry::Entry* AssetRegistry::find(const AssetKey& key) const
{
    for (const Entry& entry : entries_) {
        if (entry.key == key) {
            return &entry;
        }
    }
    return nullptr;
}

AssetRegistry::Entry* AssetRegistry::find(const AssetKey& key)
{
    return const_cast<Entry*>(std::as_const(*this).find(key));
}

AssetRegistry::Entry* AssetRegistry::insert(
    AssetKey key,
    SceneMetadata&& metadata,
    std::size_t geometryBytes,
    std::vector<ViewRef> views,
    std::uint64_t frame)
{
    if (find(key)) {
        return nullptr;
    }

    Entry entry;
    entry.key = std::move(key);
    entry.metadata = std::move(metadata);
    entry.geometryBytes = geometryBytes;
    entry.views = std::move(views);
    entry.lastUsed = frame;
    // The caller may still be preparing a scene. Do not leave references or
    // accounting behind if allocating its registry entry fails.
    entries_.reserve(entries_.size() + 1u);
    const std::size_t sharedViews = stats_.sharedViews;
    std::size_t retained = 0;
    try {
        for (; retained < entry.views.size(); ++retained) {
            const ViewRef& view = entry.views[retained];
            retainView(view.token, view.bytes);
        }
    } catch (...) {
        while (retained != 0) {
            releaseView(entry.views[--retained].token);
        }
        stats_.sharedViews = sharedViews;
        throw;
    }
    geometryBytes_ += entry.geometryBytes;
    metadataBytes_ += entry.metadata.bytes;
    ++stats_.insertions;

    entries_.push_back(std::move(entry));
    return &entries_.back();
}

void AssetRegistry::use(const AssetKey& key, std::uint64_t frame)
{
    if (Entry* entry = find(key)) {
        entry->lastUsed = frame;
    }
}

void AssetRegistry::setPinned(const AssetKey& key, bool pinned)
{
    if (Entry* entry = find(key)) {
        entry->pinned = pinned;
    }
}

AssetRegistry::Eviction AssetRegistry::evict(const AssetKey& displayed)
{
    Eviction result;
    const std::size_t capacity = std::max<std::size_t>(options_.capacity, 1u);
    if (entries_.size() <= capacity &&
        geometryBytes_ + viewBytesTotal_ <= options_.gpuBudgetBytes) {
        return result;
    }
    // The renderer needs the entire eviction result to drop its GPU entries.
    // Allocate the result before touching either the entry or view indexes.
    result.dropped.reserve(entries_.size());
    result.viewsFreed.reserve(views_.size());

    while (true) {
        const bool overCapacity = entries_.size() > capacity;
        const bool overBudget = geometryBytes_ + viewBytesTotal_ > options_.gpuBudgetBytes;
        if (!overCapacity && !overBudget) {
            break;
        }

        size_t victim = entries_.size();
        for (size_t i = 0; i < entries_.size(); ++i) {
            const Entry& entry = entries_[i];
            if (entry.pinned || entry.key == displayed) {
                continue;
            }
            if (victim == entries_.size() || entry.lastUsed < entries_[victim].lastUsed) {
                victim = i;
            }
        }
        if (victim == entries_.size()) {
            // Only the protected entries are left; the budget cannot be met and
            // nothing may be dropped, so the displayed scene simply stays.
            break;
        }

        Entry dropped = std::move(entries_[victim]);
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(victim));
        geometryBytes_ -= dropped.geometryBytes;
        metadataBytes_ -= dropped.metadata.bytes;
        for (const ViewRef& view : dropped.views) {
            auto freed = releaseViewRecord(view.token);
            if (freed) {
                result.viewsFreed.push_back(std::move(freed.key()));
            }
        }
        ++stats_.evictions;
        result.dropped.push_back(std::move(dropped));
    }
    return result;
}

bool AssetRegistry::retainView(const std::string& token, std::size_t bytes)
{
    const auto found = views_.find(token);
    if (found != views_.end()) {
        ++found->second.refs;
        ++stats_.sharedViews;
        return false;
    }
    views_.emplace(token, ViewRecord{1u, bytes});
    viewBytesTotal_ += bytes;
    return true;
}

bool AssetRegistry::releaseView(const std::string& token)
{
    return !releaseViewRecord(token).empty();
}

AssetRegistry::ViewTable::node_type AssetRegistry::releaseViewRecord(const std::string& token)
{
    const auto found = views_.find(token);
    if (found == views_.end()) {
        return {};
    }
    if (--found->second.refs > 0u) {
        return {};
    }
    viewBytesTotal_ -= found->second.bytes;
    return views_.extract(found);
}

std::uint32_t AssetRegistry::viewRefs(const std::string& token) const
{
    const auto found = views_.find(token);
    return found == views_.end() ? 0u : found->second.refs;
}

std::size_t AssetRegistry::viewBytes(const std::string& token) const
{
    const auto found = views_.find(token);
    return found == views_.end() ? 0u : found->second.bytes;
}

}
