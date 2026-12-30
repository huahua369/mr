// treegen/src/main.cpp — TreeGenStudio host on vgui + mr renderer.
//
// The procedural core (TreeGen.h / PlantGen.h / TreeExport) is unchanged.
// vgui owns the SDL3 window and GPU device; mr::gpu::Device::adopt() shares
// that device and mr::Renderer renders into an offscreen viewport texture
// which vgui composites into the UI. Generated trees/plants are uploaded
// directly into mr's vegetation channel (original wind + baked bark texture).
#include "treegen/TreeGen.h"
#include "treegen/PlantGen.h"

#include "core/log.h"
#include "gpu/device.h"
#include "platform/window.h"
#include "render/renderer.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <vgui/backend/vgui_multiwindow.h>
#include <vgui/backend/vgui_sdl3.h>
#include <vgui/vgui.h>
#include <glm/glm.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace treegen;

constexpr uint32_t kRgb(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | b;
}
constexpr uint32_t kAccent = kRgb(92, 214, 158);
constexpr uint32_t kPanel = kRgb(19, 27, 25);
constexpr uint32_t kPanel2 = kRgb(25, 36, 33);
constexpr uint32_t kMuted = kRgb(134, 156, 144);

struct AppState {
    Recipe recipe = preset("European Oak");
    PlantModel plant;
    bool plantMode = false;
    bool dirty = true;
    bool windOn = true;
    bool showGrid = true;
    bool showColliders = false;
    float windStrength = 0.55f;
    float windDir = 25.0f;
    float time = 0.0f;
    float fps = 60.0f;
    size_t renderedTriangles = 0;
    std::string status = "就绪";
    std::string leafDir;
    std::string plantDir;
    Vec3 orbitTarget{ 0.0f, 8.0f, 0.0f };
    float orbitYaw = 0.62f, orbitPitch = 0.14f, orbitDistance = 30.0f;
    int libraryFilter = 0; // 0 全部 1 阔叶 2 针叶 3 灌木 4 植株
    std::string searchQuery;
    std::vector<std::string> visibleNames;
    bool cameraDrag = false;
    int dragButton = 1;
    float dragLastX = 0.0f, dragLastY = 0.0f;
    // vgui widgets
    vgui_widget* filterButtons[5]{};
    vgui_widget* libraryList = nullptr;
    vgui_widget* searchEdit = nullptr;
    vgui_widget* viewportWidget = nullptr;
    vgui_widget* statusLabel = nullptr;
    vgui_widget* statsLabel = nullptr;
    mr::Renderer* renderer = nullptr;
    mr::Viewport* viewport = nullptr;
    std::vector<mr::LineVertex> sceneLines;
    int viewportW = 0, viewportH = 0;
};

static void notify(AppState& app, const std::string& msg) {
    app.status = msg;
    if (app.statusLabel) vgui_widget_set_text(app.statusLabel, msg.c_str());
}

static const char* presetZhName(const std::string& name) {
    if (name == "White Oak" || name == "European Oak") return "夏栎（欧洲橡树）";
    if (name == "Sitka Spruce") return "西加云杉";
    if (name == "Downy Birch" || name == "Silver Birch") return "毛桦";
    if (name == "Sycamore Maple") return "欧亚槭";
    if (name == "Aleppo Pine") return "阿勒颇松";
    if (name == "Japanese Cedar") return "日本柳杉";
    if (name == "Weeping Willow") return "垂柳";
    if (name == "Common Hazel") return "欧榛";
    if (name == "Giant Sequoia") return "巨杉";
    if (name == "Early Crocus") return "早春番红花";
    if (name == "Russian Comfrey (Bocking 14)") return "俄国聚合草";
    if (name == "Wood Forget-Me-Not") return "林地勿忘我";
    if (name == "Snake's-Head Fritillary") return "蛇头贝母";
    if (name == "Harebell") return "圆叶风铃草";
    return name.c_str();
}

static const char* formLabel(TreeForm f) {
    switch (f) {
    case TreeForm::Broadleaf: return "阔叶";
    case TreeForm::Conifer: return "针叶";
    case TreeForm::Shrub: return "灌木";
    }
    return "阔叶";
}

static std::string lowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

static void frameCamera(AppState& app) {
    if (app.plantMode) {
        float h = std::max(app.plant.recipe.height, 0.05f);
        app.orbitTarget = Vec3(0.0f, h * 0.45f, 0.0f);
        app.orbitDistance = std::max(0.35f, h * 4.5f);
        app.orbitPitch = 0.32f;
        app.orbitYaw = 0.62f;
    } else {
        app.orbitTarget = Vec3(0.0f, app.recipe.height * 0.5f, 0.0f);
        app.orbitDistance = std::max(4.0f, app.recipe.height * 1.55f);
        app.orbitPitch = 0.14f;
        app.orbitYaw = 0.62f;
    }
}

static bool loadLeafAtlas(const std::string& leafDir, const std::string& name,
                          std::vector<uint8_t>& out, int& w, int& h);
static bool loadPlantAtlas(const std::string& plantDir, const std::string& name,
                           std::vector<uint8_t>& out, int& w, int& h);

static mr::VegetationMesh toVegetationMesh(const Mesh& wood, const Mesh& foliage,
    const std::vector<uint8_t>& barkTex, int barkW, int barkH,
    const std::vector<uint8_t>& leafTex, int leafW, int leafH,
    const glm::vec4& underside, float height) {
    mr::VegetationMesh out;
    auto append = [&out](const Mesh& m, bool leaf, bool bark, bool useLeaf) {
        const uint32_t base = static_cast<uint32_t>(out.vertices.size());
        out.vertices.reserve(out.vertices.size() + m.vertices.size());
        for (const Vertex& v : m.vertices) {
            mr::VegetationVertex o;
            o.position = glm::vec3(v.pos.x, v.pos.y, v.pos.z);
            o.normal = glm::vec3(v.normal.x, v.normal.y, v.normal.z);
            o.color = glm::vec4(v.color.x, v.color.y, v.color.z, 1.0f);
            o.uv = glm::vec2(v.uv.x, v.uv.y);
            o.wind = glm::vec4(v.wind.x, v.wind.y, v.wind.z, v.wind.w);
            o.hang = glm::vec4(v.hang.x, v.hang.y, v.hang.z, v.hang.w);
            out.vertices.push_back(o);
        }
        const uint32_t indexOffset = static_cast<uint32_t>(out.indices.size());
        out.indices.reserve(out.indices.size() + m.indices.size());
        for (uint32_t idx : m.indices) out.indices.push_back(base + idx);
        out.draws.push_back({ indexOffset, static_cast<uint32_t>(m.indices.size()), leaf, bark, useLeaf });
    };
    append(wood, false, !barkTex.empty(), false);
    append(foliage, true, false, !leafTex.empty());
    out.barkTex = barkTex;
    out.barkWidth = static_cast<uint32_t>(barkW);
    out.barkHeight = static_cast<uint32_t>(barkH);
    out.leafTex = leafTex;
    out.leafWidth = static_cast<uint32_t>(leafW);
    out.leafHeight = static_cast<uint32_t>(leafH);
    out.underside = underside;
    out.height = height;
    return out;
}

struct LeafAtlasEntry {
    std::vector<uint8_t> data;
    int w = 0, h = 0;
    bool tried = false;
};

static LeafAtlasEntry& leafAtlasFor(const std::string& leafDir, const std::string& name) {
    static std::unordered_map<std::string, LeafAtlasEntry> cache;
    LeafAtlasEntry& e = cache[name];
    if (!e.tried) {
        e.tried = true;
        loadLeafAtlas(leafDir, name, e.data, e.w, e.h);
    }
    return e;
}

static LeafAtlasEntry& plantAtlasFor(const std::string& plantDir, const std::string& name) {
    static std::unordered_map<std::string, LeafAtlasEntry> cache;
    LeafAtlasEntry& e = cache[name];
    if (!e.tried) {
        e.tried = true;
        loadPlantAtlas(plantDir, name, e.data, e.w, e.h);
    }
    return e;
}

static void rebuildSceneGeometry(AppState& app) {
    if (!app.renderer) return;
    std::string error;
    app.sceneLines.clear();
    if (app.plantMode) {
        app.plant = generatePlant(app.plant.recipe);
        LeafAtlasEntry& leaf = plantAtlasFor(app.plantDir, app.plant.recipe.name);
        mr::VegetationMesh vm = toVegetationMesh(app.plant.wood, app.plant.foliage,
            {}, 0, 0, leaf.data, leaf.w, leaf.h, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f), app.plant.recipe.height);
        if (!app.renderer->setVegetationMesh(vm, error)) {
            notify(app, "植株上传失败: " + error);
            return;
        }
        app.renderedTriangles = app.plant.triangleCount();
    } else {
        TreeModel model = generateTree(app.recipe, 1.0f);
        LeafAtlasEntry& leaf = leafAtlasFor(app.leafDir, app.recipe.name);
        Vec3 under = app.recipe.underside;
        glm::vec4 underside(std::pow(under.x, 2.2f), std::pow(under.y, 2.2f),
                            std::pow(under.z, 2.2f), app.recipe.undersideMix);
        mr::VegetationMesh vm = toVegetationMesh(model.wood, model.foliage,
            model.barkTex, model.barkTexW, model.barkTexH,
            leaf.data, leaf.w, leaf.h, underside, app.recipe.height);
        if (!app.renderer->setVegetationMesh(vm, error)) {
            notify(app, "树体上传失败: " + error);
            return;
        }
        app.renderedTriangles = model.triangleCount();
        if (app.showGrid) {
            const float s = std::max(4.0f, app.recipe.height * 1.5f);
            const int n = 16;
            for (int i = -n; i <= n; ++i) {
                float t = s * static_cast<float>(i) / n;
                glm::vec4 c = i == 0 ? glm::vec4(0.24f, 0.38f, 0.32f, 1.0f)
                                     : glm::vec4(0.15f, 0.22f, 0.19f, 1.0f);
                auto add = [&](glm::vec3 a, glm::vec3 b) {
                    app.sceneLines.push_back({ glm::vec4(a, 1.0f), c });
                    app.sceneLines.push_back({ glm::vec4(b, 1.0f), c });
                };
                add({ t, 0.0f, -s }, { t, 0.0f, s });
                add({ -s, 0.0f, t }, { s, 0.0f, t });
            }
        }
        if (app.showColliders) {
            glm::vec4 c(0.9f, 0.7f, 0.35f, 1.0f);
            for (const Capsule& col : model.colliders) {
                glm::vec3 center(col.a.x, col.a.y, col.a.z);
                float r = col.radius;
                for (int k = 0; k < 12; ++k) {
                    float a0 = 6.283185f * k / 12.0f, a1 = 6.283185f * (k + 1) / 12.0f;
                    app.sceneLines.push_back({ glm::vec4(center + glm::vec3(std::cos(a0) * r, 0, std::sin(a0) * r), 1.0f), c });
                    app.sceneLines.push_back({ glm::vec4(center + glm::vec3(std::cos(a1) * r, 0, std::sin(a1) * r), 1.0f), c });
                }
            }
        }
    }
    app.renderer->setHostLines(app.sceneLines.data(),
        static_cast<uint32_t>(app.sceneLines.size()), true);
    char buf[256];
    std::snprintf(buf, sizeof(buf),
        "%s | %s | 种子 %u | %zu 三角形 | 风力 %.2f | vgui + mr",
        app.plantMode ? app.plant.recipe.name.c_str() : presetZhName(app.recipe.name),
        app.plantMode ? "植株" : formLabel(app.recipe.form),
        app.plantMode ? app.plant.recipe.seed : app.recipe.seed,
        app.renderedTriangles, app.windStrength);
    app.status = buf;
    if (app.statusLabel) vgui_widget_set_text(app.statusLabel, buf);
}

static void exportCurrent(AppState& app, bool glb) {
    std::string path = glb ? "treegen_export.glb" : "treegen_export.obj";
    std::string error;
    bool ok = false;
    if (app.plantMode) {
        TreeModel proxy;
        proxy.recipe = preset("European Oak");
        proxy.wood = app.plant.wood;
        proxy.foliage = app.plant.foliage;
        ok = glb ? exportGLB(proxy, path, error) : exportOBJ(proxy, path, error);
    } else {
        TreeModel model = generateTree(app.recipe, 1.0f);
        ok = glb ? exportGLB(model, path, error) : exportOBJ(model, path, error);
    }
    notify(app, ok ? ("已导出 " + path) : ("导出失败: " + error));
}

struct SliderBinding {
    vgui_widget* widget = nullptr;
    std::function<void(float)> apply;
    float lo = 0.0f, hi = 1.0f;
    void sync(float value) {
        if (widget) vgui_widget_set_value(widget, std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f));
    }
};
static std::vector<SliderBinding> gSliders;

static void onSliderValue(vgui_widget*, float value, void* user) {
    auto* binding = static_cast<SliderBinding*>(user);
    if (binding && binding->apply) binding->apply(binding->lo + value * (binding->hi - binding->lo));
}

static void addParameterSlider(vgui_widget* parent, AppState& app, const char* label,
    float lo, float hi, std::function<void(float)> apply, std::function<float()> get) {
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_padding(row, 4, 2, 4, 2);
    vgui_widget_set_gap(row, 8);
    vgui_widget* caption = vgui_widget_add(row, VGUI_LABEL, label);
    vgui_widget_set_size(caption, 96, 22);
    vgui_widget_set_text_color(caption, kMuted);
    vgui_widget* slider = vgui_widget_add(row, VGUI_SLIDER, nullptr);
    vgui_widget_set_size(slider, 180, 22);
    gSliders.push_back({ slider, [&app, apply](float v) { apply(v); app.dirty = true; }, lo, hi });
    gSliders.back().sync(get());
    vgui_widget_on_value(slider, onSliderValue, &gSliders.back());
}

// mr::Renderer::initialize always queues a glTF scene; give it a valid empty
// scene so only TreeGenStudio's vegetation channel draws geometry.
static std::string ensureEmptyScene(const std::string& exeDir) {
    const std::string path = exeDir + "/treegen_empty_scene.glb";
    {
        std::ifstream in(path, std::ios::binary);
        if (in.good()) return path;
    }
    const std::string json = "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[]}]}";
    std::string padded = json;
    while (padded.size() % 4u) padded.push_back(' ');
    const uint32_t total = 12u + 8u + static_cast<uint32_t>(padded.size());
    std::ofstream out(path, std::ios::binary);
    if (!out) return path;
    auto u32 = [&out](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    u32(0x46546C67u); // 'glTF'
    u32(2u);
    u32(total);
    u32(static_cast<uint32_t>(padded.size()));
    u32(0x4E4F534Au); // 'JSON'
    out.write(padded.data(), static_cast<std::streamsize>(padded.size()));
    return path;
}

static std::string findShaderDir(const std::string& exeDir) {
    namespace fs = std::filesystem;
#ifdef NDEBUG
    const char* preferred = "x64-release";
    const char* fallback = "x64-debug";
#else
    const char* preferred = "x64-debug";
    const char* fallback = "x64-release";
#endif
    std::error_code ec;
    std::vector<fs::path> candidates{ fs::path(exeDir) / "shaders" };
    fs::path dir = fs::weakly_canonical(fs::path(exeDir), ec);
    for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
        const fs::path parent = depth == 0 ? dir : dir.parent_path();
        if (parent.empty()) break;
        candidates.push_back(parent / "out" / "build" / preferred / "shaders");
        candidates.push_back(parent / "shaders");
        candidates.push_back(parent / "out" / "build" / fallback / "shaders");
        dir = parent;
    }
    for (const fs::path& p : candidates) {
        if (fs::exists(p / "vegetation.vert.dxil", ec) || fs::exists(p / "vegetation.vert.spv", ec))
            return fs::weakly_canonical(p, ec).generic_string();
    }
    return candidates.front().generic_string();
}

static std::string findLeafDir(const std::string& exeDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> candidates{ fs::path(exeDir) / "leaf" };
    fs::path dir = fs::weakly_canonical(fs::path(exeDir), ec);
    for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
        const fs::path parent = depth == 0 ? dir : dir.parent_path();
        if (parent.empty()) break;
        candidates.push_back(parent / "leaf");
        candidates.push_back(parent / "treegen" / "assets" / "leaf");
        dir = parent;
    }
    for (const fs::path& p : candidates) {
        if (fs::exists(p / "leaf_White_Oak.png", ec))
            return fs::weakly_canonical(p, ec).generic_string();
    }
    return {};
}

static std::string findPlantDir(const std::string& exeDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> candidates{ fs::path(exeDir) / "plant" };
    fs::path dir = fs::weakly_canonical(fs::path(exeDir), ec);
    for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
        const fs::path parent = depth == 0 ? dir : dir.parent_path();
        if (parent.empty()) break;
        candidates.push_back(parent / "plant");
        candidates.push_back(parent / "treegen" / "assets" / "plant");
        dir = parent;
    }
    for (const fs::path& p : candidates) {
        if (fs::exists(p / "plant_atlas.png", ec))
            return fs::weakly_canonical(p, ec).generic_string();
    }
    return {};
}

static bool loadPngRgba(const std::string& path, const char* label,
                        std::vector<uint8_t>& out, int& w, int& h) {
    out.clear();
    w = h = 0;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << label << " open failed: " << path << "\n";
        return false;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    int channels = 0;
    unsigned char* pixels = stbi_load_from_memory(
        bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
    if (!pixels) {
        std::cerr << label << " decode failed: " << path << " bytes=" << bytes.size()
                  << " reason=" << stbi_failure_reason() << "\n";
        return false;
    }
    out.assign(pixels, pixels + static_cast<std::size_t>(w) * h * 4u);
    stbi_image_free(pixels);
    return true;
}

static bool loadLeafAtlas(const std::string& leafDir, const std::string& name,
                          std::vector<uint8_t>& out, int& w, int& h) {
    if (leafDir.empty()) return false;
    std::string key = name;
    for (char& c : key) if (c == ' ') c = '_';
    return loadPngRgba(leafDir + "/leaf_" + key + ".png", "Leaf atlas", out, w, h);
}

static bool loadPlantAtlas(const std::string& plantDir, const std::string& name,
                           std::vector<uint8_t>& out, int& w, int& h) {
    if (plantDir.empty()) return false;
    // Frogbit 在原版 species 表中独立存在（planes:'star'），QA 烘焙的图集与
    // 其他 34 种草本共用的默认图集不同，按其原版图集单独加载。
    const char* file = name == "Frogbit" ? "/plant_1709.png" : "/plant_atlas.png";
    return loadPngRgba(plantDir + file, "Plant atlas", out, w, h);
}

static std::vector<std::string> utf8Args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide) {
        for (int i = 0; i < count; ++i) {
            const int len = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(len > 0 ? static_cast<size_t>(len - 1) : 0, '\0');
            if (len > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, s.data(), len, nullptr, nullptr);
            out.push_back(std::move(s));
        }
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 1; i < argc; ++i) out.emplace_back(argv[i] ? argv[i] : "");
    return out;
}

static int runSelftest(const std::string& fontSpec) {
    bool ok = true;
    for (const auto& name : presetNames()) {
        Recipe r = preset(name);
        TreeModel a = generateTree(r, 1.0f);
        TreeModel b = generateTree(r, 1.0f);
        bool deterministic = a.triangleCount() == b.triangleCount() &&
                             a.wood.vertices.size() == b.wood.vertices.size() &&
                             a.foliage.vertices.size() == b.foliage.vertices.size();
        auto allFinite = [](const Mesh& m) {
            for (const auto& v : m.vertices) {
                auto fin = [](float x) { return std::isfinite(x); };
                if (!fin(v.pos.x) || !fin(v.pos.y) || !fin(v.pos.z) ||
                    !fin(v.normal.x) || !fin(v.normal.y) || !fin(v.normal.z) ||
                    !fin(v.color.x) || !fin(v.color.y) || !fin(v.color.z) ||
                    !fin(v.uv.x) || !fin(v.uv.y)) return false;
            }
            return true;
        };
        bool finiteOk = allFinite(a.wood) && allFinite(a.foliage);
        bool boundsOk = a.bounds.max.y > r.height * 0.5f &&
                        a.bounds.max.y < r.height * 1.35f &&
                        a.bounds.min.y > -r.height * 0.15f &&
                        a.bounds.max.x > r.radius && finiteOk;
        LodChain lod = buildLodChain(r, 3, 1.0f);
        bool lodOk = lod.levels.size() == 3 &&
                     lod.levels[0].model.triangleCount() > lod.levels[1].model.triangleCount() &&
                     lod.levels[1].model.triangleCount() > lod.levels[2].model.triangleCount();
        bool lodSelect = lod.select(r.height * 0.5f, 0) == 0 &&
                         lod.select(r.height * 3.0f, 0) >= 1;
        Impostor imp = bakeImpostor(a, 64);
        bool impOk = imp.rgba.size() == 64u * 64u * 4u;
        std::string err;
        bool glb = exportGLB(a, "selftest_tree.glb", err);
        bool obj = exportOBJ(a, "selftest_tree.obj", err);
        std::string json = recipeToJson(r);
        Recipe loaded;
        bool jsonOk = recipeFromJson(json, loaded, err) && loaded.name == r.name &&
                      std::abs(loaded.height - r.height) < 1e-4f;
        bool growthOk = true;
        if (r.growth.enabled) {
            GrowthResult g = simulateGrowth(r);
            growthOk = g.height > 0.0f && g.radius > 0.0f;
        }
        std::printf("[%s] tri=%zu wood=%zu leaf=%zu branch=%zu colliders=%zu | det=%d bounds=%d lod=%d/%d imp=%d glb=%d obj=%d json=%d growth=%d\n",
                    name.c_str(), a.triangleCount(), a.wood.vertices.size(), a.foliage.vertices.size(),
                    a.branchCount, a.colliders.size(), deterministic, boundsOk, lodOk, lodSelect,
                    impOk, glb, obj, jsonOk, growthOk);
        ok = ok && deterministic && boundsOk && lodOk && lodSelect && impOk && glb && obj && jsonOk && growthOk
             && a.triangleCount() > 1000 && !a.colliders.empty();
    }
    Recipe oak = preset("European Oak");
    oak.growth.enabled = true;
    GrowthResult g = simulateGrowth(oak);
    Recipe young = modulateByGrowth(oak, g);
    Recipe sapling = applyHabit(oak, TreeHabit::Sapling);
    bool habitOk = sapling.height < oak.height * 0.7f && young.height > 0.0f && !g.stage.empty();
    std::printf("生长模拟: stage=%s height=%.2f radius=%.3f mature=%.2f | 习性=%d\n",
                g.stage.c_str(), g.height, g.radius, g.mature, habitOk);
    ok = ok && habitOk;
    {
        auto allFinitePlant = [](const Mesh& m) {
            for (const auto& v : m.vertices) {
                auto fin = [](float x) { return std::isfinite(x); };
                if (!fin(v.pos.x) || !fin(v.pos.y) || !fin(v.pos.z) || !fin(v.color.x) ||
                    !fin(v.color.y) || !fin(v.color.z) || !fin(v.uv.x) || !fin(v.uv.y) ||
                    !fin(v.hang.x) || !fin(v.hang.y) || !fin(v.wind.x) || !fin(v.wind.w))
                    return false;
            }
            return true;
        };
        bool plantOk = true;
        for (const auto& name : plantPresetNames()) {
            PlantRecipe pr = plantPreset(name);
            PlantModel a = generatePlant(pr);
            PlantModel b2 = generatePlant(pr);
            bool det = a.triangleCount() == b2.triangleCount() &&
                       a.wood.vertices.size() == b2.wood.vertices.size();
            bool fin = allFinitePlant(a.wood) && allFinitePlant(a.foliage);
            bool geo = a.triangleCount() > 50 && a.leafCount > 0 && a.flowerCount > 0;
            bool sizeOk = a.bounds.max.y > pr.height * 0.25f && a.bounds.max.y < pr.height * 2.5f &&
                          a.bounds.max.x > 0.0f;
            // 原版 nv() 对 planes:'star' 植株的 wind 契约；wood 无 wind，独立植株无 _hang
            bool windOk = true;
            for (const auto& v : a.wood.vertices)
                if (std::abs(v.wind.x) + std::abs(v.wind.w) + std::abs(v.hang.x) + std::abs(v.hang.y) > 1e-5f)
                    { windOk = false; break; }
            for (const auto& v : a.foliage.vertices) {
                const float x = std::clamp(v.pos.y / std::max(0.001f, pr.height), 0.0f, 1.0f);
                const float w = std::min(1.0f, pr.height);
                if (std::abs(v.wind.x - x) > 1e-4f || std::abs(v.wind.y - 0.4f) > 1e-4f ||
                    std::abs(v.wind.z - 0.62f) > 1e-4f || std::abs(v.wind.w - w) > 1e-4f ||
                    std::abs(v.hang.x) + std::abs(v.hang.y) > 1e-5f)
                    { windOk = false; break; }
            }
            std::printf("[植株 %s] tri=%zu woodV=%zu leafV=%zu 叶=%zu 花=%zu | det=%d finite=%d geo=%d size=%d wind=%d\n",
                        name.c_str(), a.triangleCount(), a.wood.vertices.size(),
                        a.foliage.vertices.size(), a.leafCount, a.flowerCount, det, fin, geo, sizeOk, windOk);
            plantOk = plantOk && det && fin && geo && sizeOk && windOk;
        }
        std::printf("植株系统: %s\n", plantOk ? "OK" : "FAIL");
        ok = ok && plantOk;
    }
    std::printf("字体集: vgui | 字体名=%s\n", fontSpec.c_str());
    std::printf("SELFTEST %s\n", ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}

static void refreshLibrary(AppState& app) {
    if (!app.libraryList) return;
    vgui_list_clear(app.libraryList);
    app.visibleNames.clear();
    if (app.plantMode) {
        for (const auto& n : plantPresetNames()) app.visibleNames.push_back(n);
    } else {
        for (const auto& n : presetNames()) {
            Recipe pr = preset(n);
            bool conifer = pr.form == TreeForm::Conifer || pr.crown.spire;
            bool pass = app.libraryFilter == 0 ||
                (app.libraryFilter == 1 && !conifer && pr.form == TreeForm::Broadleaf) ||
                (app.libraryFilter == 2 && conifer) ||
                (app.libraryFilter == 3 && pr.form == TreeForm::Shrub);
            if (!pass) continue;
            if (!app.searchQuery.empty()) {
                std::string hay = lowerAscii(n + " " + pr.species + " " + presetZhName(n));
                if (hay.find(lowerAscii(app.searchQuery)) == std::string::npos) continue;
            }
            app.visibleNames.push_back(n);
        }
    }
    for (size_t i = 0; i < app.visibleNames.size(); ++i) {
        vgui_item_id id = vgui_list_add_item(app.libraryList,
            presetZhName(app.visibleNames[i]), reinterpret_cast<void*>(i + 1));
        const std::string& n = app.visibleNames[i];
        bool selected = (!app.plantMode && app.recipe.name == n) ||
                        (app.plantMode && app.plant.recipe.name == n);
        if (selected) vgui_list_select(app.libraryList, id, 1);
    }
}

static void selectSpecies(AppState& app, vgui_item_id item) {
    void* user = vgui_list_get_item_user(app.libraryList, item);
    intptr_t idx = reinterpret_cast<intptr_t>(user) - 1;
    if (idx < 0 || static_cast<size_t>(idx) >= app.visibleNames.size()) return;
    const std::string& name = app.visibleNames[static_cast<size_t>(idx)];
    if (app.plantMode) {
        app.plant.recipe = plantPreset(name);
        app.recipe.name = app.plant.recipe.name;
        app.recipe.species = app.plant.recipe.name;
        app.recipe.height = app.plant.recipe.height;
    } else {
        app.recipe = preset(name);
    }
    frameCamera(app);
    app.dirty = true;
    notify(app, "已切换物种: " + std::string(presetZhName(name)));
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = utf8Args(argc, argv);
    bool selftest = false;
    for (const auto& a : args) if (a == "--selftest") selftest = true;
    if (selftest) return runSelftest("Segoe UI,Microsoft YaHei,Tahoma,Arial");

    // ---- vgui backend: window + SDL_GPUDevice ----
    app_mgr* backend = new app_mgr();
    font_familys_t* familys = new_font_family(backend->font_ctx,
        "Segoe UI,Microsoft YaHei,Tahoma,Arial", nullptr);
    ovg_ctx_cb* cb = new_ctx_cb();
    if (!backend->init_gpu(true)) {
        std::cerr << "vgui init_gpu failed\n";
        return 1;
    }
    os_window* form = backend->create("TreeGen C++ · vgui + mr", 1440, 900, 0, true);
    if (!form) {
        std::cerr << "vgui window creation failed\n";
        return 1;
    }
    int W = 1440, H = 900;
    SDL_GetWindowSizeInPixels(form->window, &W, &H);

    // ---- mr adopts the same GPU device ----
    mr::gpu::Device device;
    mr::gpu::DeviceConfig deviceConfig;
    deviceConfig.vsync = true;
    std::string error;
    if (!device.adopt(backend->device, form->window, deviceConfig, error)) {
        std::cerr << "Device::adopt failed: " << error << "\n";
        return 1;
    }
    const std::string exeDir = mr::Window::basePath();
    mr::RendererConfig rendererConfig;
    rendererConfig.shaderDir = findShaderDir(exeDir);
    rendererConfig.assetRoot = exeDir;
    rendererConfig.modelPath = ensureEmptyScene(exeDir);
    mr::Renderer renderer;
    if (!renderer.initialize(device, form->window, rendererConfig, error)) {
        std::cerr << "Renderer::initialize failed: " << error << "\n";
        return 1;
    }
    renderer.setPresentMode(mr::PresentMode::Host);
    // Same daylight palette as the original TreeGenStudio OpenGL shader.
    const glm::vec3 vegSunDir = glm::normalize(glm::vec3(0.0f, 1.0f, 0.45f));
    const glm::vec3 vegSunColor(1.0f, 0.94f, 0.78f);
    const glm::vec3 vegSkyColor(0.46f, 0.64f, 0.86f);
    const glm::vec3 vegGroundColor(0.22f, 0.26f, 0.19f);
    const glm::vec3 vegFogColor = glm::mix(vegSkyColor, glm::vec3(0.70f, 0.78f, 0.80f), 0.28f);
    renderer.setVegetationLighting(vegSunDir, vegSunColor, vegSkyColor,
        vegGroundColor, vegFogColor, 0.0035f);
    mr::Viewport* viewport = renderer.createViewport(W, H, error);
    if (!viewport) {
        std::cerr << "createViewport failed: " << error << "\n";
        return 1;
    }

    vgui_context* ui = vgui_create(familys, 14.0f);
    vgui_context_set_size(ui, W, H);
    form->sync_ui_scale(true);

    AppState app;
    app.leafDir = findLeafDir(exeDir);
    app.plantDir = findPlantDir(exeDir);
    app.renderer = &renderer;
    app.viewport = viewport;
    frameCamera(app);

    // ---- vgui tree ----
    vgui_widget* root = vgui_root(ui);
    vgui_widget_set_grow(root, 1.0f);
    vgui_widget_set_align_items(root, VGUI_ALIGN_STRETCH);
    vgui_widget_set_layout(root, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_padding(root, 6, 6, 6, 6);
    vgui_widget_set_gap(root, 6);
    vgui_widget_set_background(root, kPanel);

    vgui_widget* toolbar = vgui_widget_add(root, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(toolbar, VGUI_LAYOUT_ROW);
    vgui_widget_set_padding(toolbar, 6, 4, 6, 4);
    vgui_widget_set_gap(toolbar, 6);
    vgui_widget* title = vgui_widget_add(toolbar, VGUI_LABEL, "TreeGen · vgui + mr");
    vgui_widget_set_size(title, 170, 28);
    vgui_widget_set_text_color(title, kAccent);

    const char* filterNames[5] = { "全部", "阔叶", "针叶", "灌木", "植株" };
    for (int i = 0; i < 5; ++i) {
        vgui_widget* chip = vgui_widget_add(toolbar, VGUI_BUTTON, filterNames[i]);
        vgui_widget_set_size(chip, 62, 28);
        vgui_widget_set_background(chip, i == 0 ? kRgb(42, 96, 74) : kPanel2);
        app.filterButtons[i] = chip;
    }
    vgui_widget* btnSeed = vgui_widget_add(toolbar, VGUI_BUTTON, "随机种子");
    vgui_widget_set_size(btnSeed, 84, 28);
    vgui_widget* btnGlb = vgui_widget_add(toolbar, VGUI_BUTTON, "导出 GLB");
    vgui_widget_set_size(btnGlb, 84, 28);
    vgui_widget* btnObj = vgui_widget_add(toolbar, VGUI_BUTTON, "导出 OBJ");
    vgui_widget_set_size(btnObj, 84, 28);

    vgui_widget* mainRow = vgui_widget_add(root, VGUI_PANEL, nullptr);
    vgui_widget_set_grow(mainRow, 1.0f);
    vgui_widget_set_align_items(mainRow, VGUI_ALIGN_STRETCH);
    vgui_widget_set_layout(mainRow, VGUI_LAYOUT_ROW);
    vgui_widget_set_gap(mainRow, 6);

    vgui_widget* left = vgui_widget_add(mainRow, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(left, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_size(left, 304, 600);
    vgui_widget_set_padding(left, 8, 8, 8, 8);
    vgui_widget_set_gap(left, 6);
    vgui_widget_set_background(left, kPanel2);
    app.searchEdit = vgui_widget_add(left, VGUI_EDIT, nullptr);
    vgui_widget_set_size(app.searchEdit, 288, 30);
    vgui_edit_set_placeholder(app.searchEdit, "搜索物种…");
    app.libraryList = vgui_widget_add(left, VGUI_LIST, nullptr);
    vgui_widget_set_size(app.libraryList, 288, 600);

    app.viewportWidget = vgui_widget_add(mainRow, VGUI_CUSTOM, nullptr);
    vgui_widget_set_grow(app.viewportWidget, 1.0f);
    vgui_widget_set_align_self(app.viewportWidget, VGUI_ALIGN_STRETCH);
    vgui_widget_set_background(app.viewportWidget, kRgb(10, 15, 18));

    vgui_widget* right = vgui_widget_add(mainRow, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(right, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_size(right, 336, 600);
    vgui_widget_set_padding(right, 10, 10, 10, 10);
    vgui_widget_set_gap(right, 6);
    vgui_widget_set_background(right, kPanel2);
    vgui_widget* inspectorTitle = vgui_widget_add(right, VGUI_LABEL, "参数与统计");
    vgui_widget_set_text_color(inspectorTitle, kAccent);
    app.statsLabel = vgui_widget_add(right, VGUI_LABEL, "");
    vgui_widget_set_text_color(app.statsLabel, kMuted);

    addParameterSlider(right, app, "树高 / 株高", 0.5f, 40.0f,
        [&app](float v) { app.recipe.height = v; }, [&app] { return app.recipe.height; });
    addParameterSlider(right, app, "冠幅 spread", 0.05f, 1.2f,
        [&app](float v) { app.recipe.spread = v; }, [&app] { return app.recipe.spread; });
    addParameterSlider(right, app, "主枝数", 3.0f, 90.0f,
        [&app](float v) { app.recipe.branches = static_cast<int>(v); }, [&app] { return static_cast<float>(app.recipe.branches); });
    addParameterSlider(right, app, "分叉数", 1.0f, 12.0f,
        [&app](float v) { app.recipe.forks = static_cast<int>(v); }, [&app] { return static_cast<float>(app.recipe.forks); });
    addParameterSlider(right, app, "叶尺寸", 0.05f, 1.0f,
        [&app](float v) { app.recipe.leafSize = v; }, [&app] { return app.recipe.leafSize; });
    addParameterSlider(right, app, "叶密度", 0.2f, 3.0f,
        [&app](float v) { app.recipe.density = v; }, [&app] { return app.recipe.density; });
    addParameterSlider(right, app, "弯曲 bend", 0.0f, 1.0f,
        [&app](float v) { app.recipe.bend = v; }, [&app] { return app.recipe.bend; });
    addParameterSlider(right, app, "风力", 0.0f, 2.0f,
        [&app](float v) { app.windStrength = v; }, [&app] { return app.windStrength; });

    vgui_widget* btnWind = vgui_widget_add(right, VGUI_BUTTON, "风效: 开");
    vgui_widget_set_size(btnWind, 296, 28);
    vgui_widget* btnGrid = vgui_widget_add(right, VGUI_BUTTON, "地面网格: 开");
    vgui_widget_set_size(btnGrid, 296, 28);
    vgui_widget* btnFrame = vgui_widget_add(right, VGUI_BUTTON, "重置视角 (F)");
    vgui_widget_set_size(btnFrame, 296, 28);

    app.statusLabel = vgui_widget_add(root, VGUI_LABEL, "就绪");
    vgui_widget_set_size(app.statusLabel, 1200, 22);
    vgui_widget_set_text_color(app.statusLabel, kMuted);

    refreshLibrary(app);
    vgui_list_on_activate(app.libraryList, [](vgui_widget*, vgui_item_id item, void* user) {
        selectSpecies(*static_cast<AppState*>(user), item);
    }, &app);
    vgui_list_on_select(app.libraryList, [](vgui_widget*, vgui_item_id item, int, void* user) {
        selectSpecies(*static_cast<AppState*>(user), item);
    }, &app);

    auto onFilter = [](vgui_widget* widget, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        const char* label = vgui_widget_get_text(widget);
        int idx = 0;
        if (label && std::strcmp(label, "阔叶") == 0) idx = 1;
        else if (label && std::strcmp(label, "针叶") == 0) idx = 2;
        else if (label && std::strcmp(label, "灌木") == 0) idx = 3;
        else if (label && std::strcmp(label, "植株") == 0) idx = 4;
        app->plantMode = (idx == 4);
        app->libraryFilter = idx;
        for (int i = 0; i < 5; ++i)
            vgui_widget_set_background(app->filterButtons[i], i == idx ? kRgb(42, 96, 74) : kPanel2);
        if (app->plantMode) app->plant.recipe = plantPreset(plantPresetNames().front());
        refreshLibrary(*app);
        frameCamera(*app);
        app->dirty = true;
    };
    for (int i = 0; i < 5; ++i) vgui_widget_on_event(app.filterButtons[i], onFilter, &app);

    vgui_widget_on_event(btnSeed, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->recipe.seed = static_cast<uint32_t>(SDL_GetTicks() * 2654435761u % 999983u + 1u);
        app->dirty = true;
    }, &app);
    vgui_widget_on_event(btnGlb, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type == VGUI_EVENT_CLICK) exportCurrent(*static_cast<AppState*>(user), true);
    }, &app);
    vgui_widget_on_event(btnObj, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type == VGUI_EVENT_CLICK) exportCurrent(*static_cast<AppState*>(user), false);
    }, &app);
    vgui_widget_on_event(btnWind, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->windOn = !app->windOn;
        vgui_widget_set_text(w, app->windOn ? "风效: 开" : "风效: 关");
    }, &app);
    vgui_widget_on_event(btnGrid, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->showGrid = !app->showGrid;
        vgui_widget_set_text(w, app->showGrid ? "地面网格: 开" : "地面网格: 关");
        app->dirty = true;
    }, &app);
    vgui_widget_on_event(btnFrame, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type == VGUI_EVENT_CLICK) frameCamera(*static_cast<AppState*>(user));
    }, &app);
    vgui_widget_on_event(app.searchEdit, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_VALUE_CHANGED && e->type != VGUI_EVENT_TEXT) return;
        auto* app = static_cast<AppState*>(user);
        const char* text = vgui_widget_get_text(w);
        app->searchQuery = text ? text : "";
        refreshLibrary(*app);
    }, &app);

    // Custom viewport: paints the mr offscreen texture and drives orbit camera.
    struct ViewportUser {
        AppState* app;
        vgui_context* ui;
        vgpu_ctx_t* gpu;
        vgui_texture* texture = nullptr;
        SDL_GPUTexture* source = nullptr;
    } vpUser{ &app, ui, backend->vgctx };
    vgui_custom_set_event(app.viewportWidget, [](vgui_widget*, const vgui_event* e, void* user) -> int {
        auto* u = static_cast<ViewportUser*>(user);
        AppState& app = *u->app;
        if (e->type == VGUI_EVENT_MOUSE_DOWN) {
            app.cameraDrag = true;
            app.dragButton = e->button;
            SDL_GetMouseState(&app.dragLastX, &app.dragLastY);
            return 1;
        }
        if (e->type == VGUI_EVENT_MOUSE_UP || e->type == VGUI_EVENT_CANCEL) {
            app.cameraDrag = false;
            return 1;
        }
        if (e->type == VGUI_EVENT_MOUSE_WHEEL) {
            float lo = app.plantMode ? std::max(0.08f, app.plant.recipe.height * 0.6f)
                                     : app.recipe.height * 0.25f;
            float hi = app.plantMode ? app.plant.recipe.height * 14.0f : app.recipe.height * 8.0f;
            app.orbitDistance = std::clamp(app.orbitDistance * (1.0f - e->wheel_y * 0.1f), lo, hi);
            return 1;
        }
        return 0;
    }, &vpUser);
    vgui_custom_set_draw(app.viewportWidget, [](vgui_widget* widget, ovg_ctx_cb* cb, rvg_t* vg,
        float abs_x, float abs_y, float abs_w, float abs_h, float, void* user) {
        auto* u = static_cast<ViewportUser*>(user);
        if (!u->source || abs_w < 4 || abs_h < 4) return;
        if (!u->texture) {
            u->texture = vgui_sdl3_texture_create_native(u->ui, u->gpu, u->source,
                u->app->viewport->targetWidth, u->app->viewport->targetHeight,
                VGUI_TEXTURE_FORMAT_RGBA8);
            if (!u->texture) return;
        } else {
            vgui_sdl3_texture_update_native(u->texture, u->gpu, u->source,
                u->app->viewport->targetWidth, u->app->viewport->targetHeight,
                VGUI_TEXTURE_FORMAT_RGBA8);
        }
        vgui_custom_draw_texture_fit(widget, cb, vg, u->texture,
            abs_x, abs_y, abs_w, abs_h, VGUI_IMAGE_FIT_STRETCH, 0xFFFFFFFFu);
    }, &vpUser);

    multiwindow_host frames(backend, cb);
    if (!frames.attach(form, ui)) {
        std::cerr << "multiwindow_host::attach failed\n";
        return 1;
    }

    Uint64 last = SDL_GetTicksNS();
    bool running = true;
    while (running) {
        Uint64 now = SDL_GetTicksNS();
        float dt = std::clamp(static_cast<float>((now - last) / 1e9), 0.001f, 0.1f);
        last = now;
        app.fps = app.fps * 0.9f + (1.0f / dt) * 0.1f;
        if (app.windOn) app.time += dt;
        if (backend->get_event() < 0 || form->pending_close) running = false;

        int nw = 0, nh = 0;
        SDL_GetWindowSizeInPixels(form->window, &nw, &nh);
        if (nw > 0 && nh > 0 && (nw != W || nh != H)) {
            W = nw; H = nh;
            vgui_context_set_size(ui, W, H);
        }
        if (app.cameraDrag) {
            float mx = 0.0f, my = 0.0f;
            SDL_GetMouseState(&mx, &my);
            const float dx = mx - app.dragLastX;
            const float dy = my - app.dragLastY;
            app.dragLastX = mx;
            app.dragLastY = my;
            if (app.dragButton == SDL_BUTTON_RIGHT) {
                float s = app.orbitDistance * 0.002f;
                Vec3 rightDir(std::cos(app.orbitYaw), 0, -std::sin(app.orbitYaw));
                app.orbitTarget += rightDir * (-dx * s) + Vec3(0, dy * s, 0);
            } else {
                app.orbitYaw -= dx * 0.006f;
                app.orbitPitch = std::clamp(app.orbitPitch + dy * 0.006f, -0.15f, 1.35f);
            }
        }

        frames.begin_frame(dt);
        float rx = 0, ry = 0, rw = 0, rh = 0;
        vgui_widget_get_rect(app.viewportWidget, &rx, &ry, &rw, &rh);
        int vw = std::max(16, static_cast<int>(rw));
        int vh = std::max(16, static_cast<int>(rh));
        if (vw != app.viewportW || vh != app.viewportH) {
            app.viewportW = vw; app.viewportH = vh;
            renderer.resizeViewport(*viewport, vw, vh);
        }

        if (app.dirty) {
            rebuildSceneGeometry(app);
            app.dirty = false;
        }
        float yaw = app.orbitYaw, pitch = app.orbitPitch, dist = app.orbitDistance;
        Vec3 eye = app.orbitTarget + Vec3(
            std::cos(pitch) * std::sin(yaw) * dist,
            std::sin(pitch) * dist,
            std::cos(pitch) * std::cos(yaw) * dist);
        mr::ViewportView view;
        view.enabled = true;
        view.fovY = glm::radians(45.0f);
        view.nearPlane = 0.05f;
        view.farPlane = std::max(400.0f, app.recipe.height * 12.0f);
        view.position = glm::vec3(eye.x, eye.y, eye.z);
        view.target = glm::vec3(app.orbitTarget.x, app.orbitTarget.y, app.orbitTarget.z);
        view.up = glm::vec3(0.0f, 1.0f, 0.0f);
        renderer.setViewportView(*viewport, view, error);
        // 原版 gM.updateWind：草本植株的 tgStrength 先乘 min(1, height*.55)，
        // 着色器内的 sway 再乘一次 min(1, height*.55)，叶颤则用缩放后的 tgStrength。
        const float windForce = app.windOn
            ? app.windStrength * (app.plantMode ? std::min(1.0f, app.plant.recipe.height * 0.55f) : 1.0f)
            : 0.0f;
        renderer.setVegetationWind(app.time, windForce,
            glm::vec2(std::cos(glm::radians(app.windDir)), std::sin(glm::radians(app.windDir))));
        bool rendered = renderer.renderViewport(*viewport, error);
        if (!rendered || !renderer.waitViewport(error)) {
            std::cerr << "viewport render failed: " << error << "\n";
            running = false;
        } else {
            vpUser.source = viewport->color.get();
        }

        char stats[256];
        std::snprintf(stats, sizeof(stats),
            "%s | %s | 种子 %u | %zu 三角形 | %.0f FPS | vgui + mr",
            app.plantMode ? app.plant.recipe.name.c_str() : presetZhName(app.recipe.name),
            app.plantMode ? "植株" : formLabel(app.recipe.form),
            app.plantMode ? app.plant.recipe.seed : app.recipe.seed,
            app.renderedTriangles, app.fps);
        vgui_widget_set_text(app.statsLabel, stats);

        frames.draw_all();
        frames.end_frame();
    }

    if (vpUser.texture) vgui_texture_destroy(vpUser.texture);
    renderer.clearVegetationMesh();
    renderer.destroyViewport(viewport, error);
    renderer.shutdown();
    device.destroy();
    frames.detach(form);
    vgui_destroy(ui);
    form->viewport->ui = nullptr; // 已手动销毁，避免 gui_viewport 析构时重复释放
    backend->shutdown();
    free_ctx_cb(cb);
    delete_font_family(familys);
    delete backend;
    return 0;
}
