#include "treegen/NativeGen.h"

// Relative path on purpose: the native library also ships a treegen.h, and on
// Windows' case-insensitive file system "treegen/treegen.h" and our
// "treegen/TreeGen.h" would resolve to each other through the include path.
#include "../../external/treegen-native/include/treegen/treegen.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace treegen {

struct NativeRecipeSession {
    tg_recipe* recipe = nullptr;
};

namespace {

tg_recipe* createRecipe(const std::string& species, std::string& error) {
    tg_recipe* recipe = nullptr;
    if (tg_recipe_create(species.c_str(), &recipe) != TG_OK || !recipe) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_recipe_create failed";
        return nullptr;
    }
    return recipe;
}

// Turns a grown plant into the editor's meshes and textures.
bool convertPlant(const tg_recipe* recipe, tg_plant* plant, NativePlantData& out, std::string& error) {
    out = NativePlantData{};
    if (!plant) {
        error = "tg_grow failed";
        return false;
    }
    double recipeHeight = 0.0;
    if (tg_recipe_get_number(recipe, "height", &recipeHeight) != TG_OK || recipeHeight <= 0.0)
        recipeHeight = 0.0;

    const uint32_t parts = tg_plant_part_count(plant);
    out.partCount = parts;
    float maxY = 0.0f;
    for (uint32_t pi = 0; pi < parts; ++pi) {
        tg_part part = TG_INIT(tg_part);
        if (tg_plant_part(plant, pi, &part) != TG_OK) continue;
        const bool leaf = part.is_leaf != 0;
        if (!leaf) ++out.woodParts;

        const uint32_t w = part.colour.width, h = part.colour.height;
        const bool hasImage = w && h && part.colour.texels;
        // Upstream emits one bark picture and one leaf picture for the plant;
        // any further wood part (the sawn/broken ends of lopped limbs from
        // habits like dead, charred, lightning, storm or pollarded) carries a
        // ring picture of its own and must stay a separate mesh + texture.
        Mesh* dst = nullptr;
        if (leaf) {
            if (hasImage && out.leafTex.empty()) {
                out.leafW = static_cast<int>(w);
                out.leafH = static_cast<int>(h);
                out.leafTex.assign(part.colour.texels, part.colour.texels + static_cast<size_t>(w) * h * 4u);
            }
            dst = &out.foliage;
        } else if (hasImage && out.barkTex.empty()) {
            const size_t texels = static_cast<size_t>(w) * h;
            out.barkW = static_cast<int>(w);
            out.barkH = static_cast<int>(h);
            out.barkTex.assign(part.colour.texels, part.colour.texels + texels * 4u);
            out.barkAuxTex.resize(texels * 4u);
            out.barkHeightTex.resize(texels);
            const bool hasNormal = part.normal.texels && part.normal.width == w && part.normal.height == h;
            const bool hasOrm = part.orm.texels && part.orm.width == w && part.orm.height == h;
            for (size_t i = 0; i < texels; ++i) {
                const uint8_t* nm = hasNormal ? part.normal.texels + i * 4u : nullptr;
                const uint8_t* om = hasOrm ? part.orm.texels + i * 4u : nullptr;
                out.barkAuxTex[i * 4u + 0u] = nm ? nm[0] : 128u; // normal x
                out.barkAuxTex[i * 4u + 1u] = nm ? nm[1] : 128u; // normal y
                out.barkAuxTex[i * 4u + 2u] = om ? om[1] : 255u; // roughness (orm.g)
                out.barkAuxTex[i * 4u + 3u] = om ? om[0] : 255u; // occlusion (orm.r)
                out.barkHeightTex[i] = om ? om[3] : 255u;        // height (orm.a)
            }
            dst = &out.wood;
        } else if (hasImage &&
                   !(static_cast<int>(w) == out.barkW && static_cast<int>(h) == out.barkH &&
                     std::memcmp(part.colour.texels, out.barkTex.data(),
                                 static_cast<size_t>(w) * h * 4u) == 0)) {
            if (out.cutTex.empty()) {
                out.cutW = static_cast<int>(w);
                out.cutH = static_cast<int>(h);
                out.cutTex.assign(part.colour.texels, part.colour.texels + static_cast<size_t>(w) * h * 4u);
            }
            dst = &out.cutWood;
        } else {
            dst = &out.wood;
        }

        Mesh& target = *dst;
        const uint32_t base = static_cast<uint32_t>(target.vertices.size());
        if (dst == &out.wood) {
            const tg_grid* grids = nullptr;
            uint32_t count = 0;
            if (tg_plant_part_grids(plant, pi, &grids, &count) == TG_OK && grids) {
                out.woodGrids.reserve(out.woodGrids.size() + count);
                for (uint32_t g = 0; g < count; ++g)
                    out.woodGrids.push_back({ base + grids[g].first, grids[g].rows, grids[g].cols, grids[g].level });
            }
        }
        target.vertices.reserve(target.vertices.size() + part.vertex_count);
        for (uint32_t i = 0; i < part.vertex_count; ++i) {
            Vertex v;
            v.pos = Vec3(part.positions[i * 3u], part.positions[i * 3u + 1u], part.positions[i * 3u + 2u]);
            v.normal = Vec3(part.normals[i * 3u], part.normals[i * 3u + 1u], part.normals[i * 3u + 2u]);
            v.color = Vec3(part.colours[i * 3u], part.colours[i * 3u + 1u], part.colours[i * 3u + 2u]);
            v.uv = Vec2(part.uvs[i * 2u], part.uvs[i * 2u + 1u]);
            // Native parts carry no wind data: branches sway through the
            // position-based trunk term, leaves stay attached to their twigs.
            v.wind = Vec4(0.0f);
            v.hang = Vec4(0.0f);
            v.skin = 0.0f; // mature bark: POM / detail enabled
            target.vertices.push_back(v);
            if (v.pos.y > maxY) maxY = v.pos.y;
        }
        target.indices.reserve(target.indices.size() + part.index_count);
        for (uint32_t i = 0; i < part.index_count; ++i)
            target.indices.push_back(base + part.indices[i]);
    }

    out.height = recipeHeight > 0.0 ? static_cast<float>(recipeHeight) : (maxY > 0.0f ? maxY : 1.0f);
    return true;
}

} // namespace

const std::vector<NativeSpeciesInfo>& nativeSpeciesCatalog() {
    static const std::vector<NativeSpeciesInfo> list = [] {
        std::vector<NativeSpeciesInfo> v;
        const uint32_t count = tg_species_count();
        v.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const char* name = tg_species_name(i);
            const char* kind = tg_species_kind(i);
            if (!name) continue;
            v.push_back({ name, kind ? kind : "" });
        }
        return v;
    }();
    return list;
}

bool nativeRecipeDefaults(const std::string& species, NativeRecipeDefaults& out, std::string& error) {
    out = NativeRecipeDefaults{};
    tg_recipe* recipe = createRecipe(species, error);
    if (!recipe) return false;
    double value = 0.0;
    if (tg_recipe_get_number(recipe, "height", &value) == TG_OK) out.height = value;
    if (tg_recipe_get_number(recipe, "seed", &value) == TG_OK) out.seed = value;
    if (tg_recipe_get_number(recipe, "resolution", &value) == TG_OK) out.resolution = value;
    if (tg_recipe_get_number(recipe, "density", &value) == TG_OK) { out.density = value; out.hasDensity = true; }
    if (tg_recipe_get_number(recipe, "leafSize", &value) == TG_OK) { out.leafSize = value; out.hasLeafSize = true; }
    const char* text = nullptr;
    auto readText = [&](const char* key, std::string& dst) {
        text = nullptr;
        if (tg_recipe_get_text(recipe, key, &text) == TG_OK && text) dst = text;
    };
    readText("detail", out.detail);
    readText("habit", out.habit);
    readText("leaf", out.leaf);
    readText("tips", out.tips);
    readText("bark", out.bark);
    tg_recipe_destroy(recipe);
    return true;
}

bool nativeGrow(const std::string& species, const NativeGrowParams& params,
                NativePlantData& out, std::string& error) {
    out = NativePlantData{};
    tg_recipe* recipe = createRecipe(species, error);
    if (!recipe) return false;
    auto setNumber = [&](const char* key, double value) {
        (void)tg_recipe_set_number(recipe, key, value);
    };
    auto setText = [&](const char* key, const std::string& value) {
        if (!value.empty()) (void)tg_recipe_set_text(recipe, key, value.c_str());
    };
    if (params.setSeed) setNumber("seed", params.seed);
    if (params.setHeight && params.height > 0.0) setNumber("height", params.height);
    if (params.setDensity) setNumber("density", params.density);
    if (params.setLeafSize) setNumber("leafSize", params.leafSize);
    setText("detail", params.detail);
    setText("habit", params.habit);
    setText("leaf", params.leaf);
    setText("tips", params.tips);
    if (params.resolution > 0.0) setNumber("resolution", params.resolution);
    for (const auto& [key, value] : params.numbers) (void)tg_recipe_set_number(recipe, key.c_str(), value);
    for (const auto& [key, value] : params.texts) (void)tg_recipe_set_text(recipe, key.c_str(), value.c_str());

    tg_plant* plant = nullptr;
    if (tg_grow(recipe, &plant) != TG_OK || !plant) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_grow failed";
        tg_recipe_destroy(recipe);
        return false;
    }
    const bool ok = convertPlant(recipe, plant, out, error);
    tg_plant_destroy(plant);
    tg_recipe_destroy(recipe);
    return ok;
}

NativeRecipeSession* nativeSessionCreate(const std::string& species, std::string& error) {
    tg_recipe* recipe = createRecipe(species, error);
    if (!recipe) return nullptr;
    return new NativeRecipeSession{ recipe };
}

void nativeSessionDestroy(NativeRecipeSession* session) {
    if (!session) return;
    tg_recipe_destroy(session->recipe);
    delete session;
}

bool nativeSessionReadAll(const NativeRecipeSession* session, const std::vector<std::string>& numberKeys,
                          const std::vector<std::string>& textKeys, NativeRecipeState& out, std::string& error) {
    out = NativeRecipeState{};
    if (!session || !session->recipe) { error = "empty recipe session"; return false; }
    for (const std::string& key : numberKeys) {
        double value = 0.0;
        if (tg_recipe_get_number(session->recipe, key.c_str(), &value) == TG_OK) out.numbers.emplace_back(key, value);
    }
    for (const std::string& key : textKeys) {
        const char* text = nullptr;
        if (tg_recipe_get_text(session->recipe, key.c_str(), &text) == TG_OK && text && *text)
            out.texts.emplace_back(key, text);
    }
    return true;
}

bool nativeSessionSetNumber(NativeRecipeSession* session, const std::string& key, double value,
                            double& actual, std::string& error) {
    if (!session || !session->recipe) { error = "empty recipe session"; return false; }
    if (tg_recipe_set_number(session->recipe, key.c_str(), value) != TG_OK) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_recipe_set_number failed";
        return false;
    }
    double readBack = value;
    if (tg_recipe_get_number(session->recipe, key.c_str(), &readBack) != TG_OK) readBack = value;
    actual = readBack;
    return true;
}

bool nativeSessionSetText(NativeRecipeSession* session, const std::string& key, const std::string& value,
                          std::string& error) {
    if (!session || !session->recipe) { error = "empty recipe session"; return false; }
    if (tg_recipe_set_text(session->recipe, key.c_str(), value.c_str()) != TG_OK) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_recipe_set_text failed";
        return false;
    }
    return true;
}

bool nativeGrowSession(const NativeRecipeSession* session, NativePlantData& out, std::string& error) {
    out = NativePlantData{};
    if (!session || !session->recipe) { error = "empty recipe session"; return false; }
    tg_plant* plant = nullptr;
    if (tg_grow(session->recipe, &plant) != TG_OK || !plant) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_grow failed";
        return false;
    }
    const bool ok = convertPlant(session->recipe, plant, out, error);
    tg_plant_destroy(plant);
    return ok;
}

bool nativeGrowLod(const NativeRecipeSession* session, float factor,
                   NativePlantData& out, std::string& error) {
    out = NativePlantData{};
    if (!session || !session->recipe) { error = "empty recipe session"; return false; }
    tg_recipe* recipe = nullptr;
    if (tg_recipe_copy(session->recipe, &recipe) != TG_OK || !recipe) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_recipe_copy failed";
        return false;
    }
    const double f = std::clamp(static_cast<double>(factor), 0.1, 1.0);
    // ringRes / curveRes clamp at 0.25 upstream, density at 0: keep the clamps
    // explicit so a recipe already at the floor keeps its own value.
    auto scale = [&](const char* key, double floorValue) {
        double v = 1.0;
        if (tg_recipe_get_number(recipe, key, &v) != TG_OK) return;
        (void)tg_recipe_set_number(recipe, key, std::max(floorValue, v * f));
    };
    scale("ringRes", 0.25);
    scale("curveRes", 0.25);
    scale("density", 0.0);
    tg_plant* plant = nullptr;
    if (tg_grow(recipe, &plant) != TG_OK || !plant) {
        const char* msg = tg_last_error();
        error = msg ? msg : "tg_grow failed";
        tg_recipe_destroy(recipe);
        return false;
    }
    const bool ok = convertPlant(recipe, plant, out, error);
    tg_plant_destroy(plant);
    tg_recipe_destroy(recipe);
    return ok;
}

} // namespace treegen
