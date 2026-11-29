#pragma once

#include "asset/gltf.h"

#include <cstddef>
#include <string>
#include <vector>

namespace mr::asset {

// One merged request may carry at most this many sources; the bound keeps the
// composite registry key and the per-source logs finite.
inline constexpr std::size_t kMaxMergedSources = 64;

// Importer inputs travel together through the queue and the registry key.
struct SceneInput
{
    std::string path;
    int sceneIndex = -1;
};

// Counts a merge cannot derive from the merged scene alone.
struct MergeStats
{
    // Occurrences that reused an entry already present in the merged table.
    std::size_t sharedMaterials = 0;
    std::size_t sharedImages = 0;
    std::size_t sharedSamplers = 0;
};

// The caller-spelling label of one request: source paths joined with " + " in
// request order. A single source keeps its own spelling, which is what makes
// the registry display path and LoadResult.path stay byte-identical for one
// source and read as one label for several.
std::string joinSourcePaths(const std::vector<std::string>& paths);
std::string joinSourcePaths(const std::vector<SceneInput>& inputs);

// Appends `sources` into `merged` in order. Geometry is never deduplicated;
// images are merged by ImageData::sourceKey, samplers by value and materials by
// name plus every render-affecting field, with texture image/sampler indices
// compared after the global remap. Nodes, primitives, skins, animations,
// lights, LOD chains and morph weights are renumbered onto the merged tables.
// `merged.sources` records each source's node range, while path and name come
// from the first source. On failure `merged` is untouched, `failedSource` names
// the source whose append broke a limit and `error` says which one.
bool mergeScenes(
    std::vector<Scene>&& sources,
    Scene& merged,
    MergeStats& stats,
    std::size_t& failedSource,
    std::string& error);

}
