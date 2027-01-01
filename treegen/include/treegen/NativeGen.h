#pragma once

// Bridge to the vendored treegen-native library (external/treegen-native):
// species catalog, recipe defaults and plant growing converted into the
// editor's own Mesh / texture layout. Keeps the native C header out of the
// rest of TreeGenStudio (both projects ship a "treegen/treegen.h", so only
// NativeGen.cpp includes the native one by relative path).

#include "treegen/TreeGen.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace treegen {

struct NativeSpeciesInfo {
    std::string name; // English catalog name, e.g. "English Oak"
    std::string kind; // tree, shrub, flower, fern, crop, grass, nature or rock
};

// Every species the native library knows (catalog order).
const std::vector<NativeSpeciesInfo>& nativeSpeciesCatalog();

// Defaults of a species recipe, read straight from treegen-native.
struct NativeRecipeDefaults {
    double height = 1.0;
    double seed = 1.0;
    double resolution = 512.0;
    double density = 1.0;
    double leafSize = 0.1;
    bool hasDensity = false;
    bool hasLeafSize = false;
    std::string detail; // "balanced" / "closeup"
    std::string habit;  // "natural", "old", ...
    std::string leaf;   // "#rrggbb"
    std::string tips;   // "#rrggbb"
    std::string bark;   // "#rrggbb"
};

bool nativeRecipeDefaults(const std::string& species, NativeRecipeDefaults& out, std::string& error);

// Settings overridden from the editor; empty / unset fields keep the species default.
struct NativeGrowParams {
    bool setSeed = false;
    double seed = 1.0;
    bool setHeight = false;
    double height = 0.0;
    bool setDensity = false;
    double density = 1.0;
    bool setLeafSize = false;
    double leafSize = 0.1;
    std::string detail;
    std::string habit;
    std::string leaf;
    std::string tips;
    double resolution = 0.0;
    // Full generic override set (applied after the fields above): every setting
    // key of the native recipe that the editor inspector exposes.
    std::vector<std::pair<std::string, double>> numbers;
    std::vector<std::pair<std::string, std::string>> texts;
};

// One limb or root grid inside NativePlantData::wood (rows rings of cols quads from corner
// `first`), with the limb level: 0 trunk, 1 branch/root, 2 fork, 3 shoot (from treegen-native).
struct NativeWoodGrid {
    uint32_t first = 0;
    uint32_t rows = 0;
    uint32_t cols = 0;
    uint32_t level = 0;
};

// Everything needed to render a native plant in mr's vegetation channel.
struct NativePlantData {
    Mesh wood;    // is_leaf == 0 parts sharing the main bark picture
    std::vector<NativeWoodGrid> woodGrids; // limb grids of `wood`, in growth order
    // is_leaf == 0 parts carrying a picture of their own (sawn / broken limb
    // ends from habits such as dead, charred, lightning, storm, pollarded)
    Mesh cutWood;
    Mesh foliage; // is_leaf == 1 parts
    std::vector<uint8_t> barkTex;     // RGBA8 sRGB albedo (first wood part)
    std::vector<uint8_t> barkAuxTex;  // RGBA8 linear: r/g = normal x/y, b = roughness, a = AO
    std::vector<uint8_t> barkHeightTex; // R8: height (orm alpha)
    int barkW = 0, barkH = 0;
    std::vector<uint8_t> leafTex; // RGBA8 sRGB + coverage alpha (first leaf part)
    int leafW = 0, leafH = 0;
    std::vector<uint8_t> cutTex;  // RGBA8 sRGB (first extra wood part: ring atlas)
    int cutW = 0, cutH = 0;
    uint32_t partCount = 0;
    uint32_t woodParts = 0;
    float height = 1.0f;
};

bool nativeGrow(const std::string& species, const NativeGrowParams& params,
                NativePlantData& out, std::string& error);

// Live editable recipe: one tg_recipe kept across parameter edits so clamping,
// colour validation and leaf/bark borrowing persist between reads and writes.
struct NativeRecipeSession;

NativeRecipeSession* nativeSessionCreate(const std::string& species, std::string& error);
void nativeSessionDestroy(NativeRecipeSession* session);
// Effective recipe values: only settings that exist for the species are returned.
struct NativeRecipeState {
    std::vector<std::pair<std::string, double>> numbers;
    std::vector<std::pair<std::string, std::string>> texts;
};
bool nativeSessionReadAll(const NativeRecipeSession* session, const std::vector<std::string>& numberKeys,
                          const std::vector<std::string>& textKeys, NativeRecipeState& out, std::string& error);
bool nativeSessionSetNumber(NativeRecipeSession* session, const std::string& key, double value,
                            double& actual, std::string& error);
bool nativeSessionSetText(NativeRecipeSession* session, const std::string& key, const std::string& value,
                          std::string& error);
bool nativeGrowSession(const NativeRecipeSession* session, NativePlantData& out, std::string& error);

// Mesh LOD level of the same recipe: grows a copy of the session recipe with the
// geometry density knobs scaled by factor (ringRes / curveRes / density), so the
// silhouette, colours and textures stay the species' own while branches and
// leaves get sparser as factor shrinks. factor 1 reproduces the full model.
bool nativeGrowLod(const NativeRecipeSession* session, float factor,
                   NativePlantData& out, std::string& error);

} // namespace treegen
