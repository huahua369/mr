// treegen/src/main.cpp — TreeGenStudio host on vgui + mr renderer.
//
// The procedural core (TreeGen.h / PlantGen.h / TreeExport) is unchanged.
// vgui owns the SDL3 window and GPU device; mr::gpu::Device::adopt() shares
// that device and mr::Renderer renders into an offscreen viewport texture
// which vgui composites into the UI. Generated trees/plants are uploaded
// directly into mr's vegetation channel (original wind + baked bark texture).
#include "treegen/TreeGen.h"
#include "treegen/PlantGen.h"
#include "treegen/NativeGen.h"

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
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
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
    Recipe baseRecipe = preset("European Oak"); // 当前物种预设（生长形态/恢复预设基线）
    PlantModel plant;
    bool plantMode = false;
    // treegen-native 后端（工具栏「原生库」开关）；开启时忽略 Recipe 预设，直接用原生配方生长。
    bool nativeMode = false;
    std::string nativeSpecies;
    std::string nativeKind;
    uint32_t nativeSeed = 1;
    float nativeHeight = 10.0f;
    float nativeDensity = 1.0f;
    float nativeLeafSize = 0.1f;
    bool nativeHasDensity = false;
    bool nativeHasLeafSize = false;
    int nativeDetail = 0;   // 0 均衡 balanced / 1 特写 closeup
    int nativeHabit = 0;    // kNativeHabits 下标
    int nativeRes = 1;      // 0 256px / 1 512px
    Vec3 nativeLeafColor{ 0.3f, 0.46f, 0.18f };
    Vec3 nativeTipsColor{ 0.75f, 0.82f, 0.35f };
    float nativeBarkDepth = 0.016f;
    NativePlantData nativeData;
    bool dirty = true;
    bool windOn = true;
    bool showGrid = true;
    bool showColliders = false;
    float windStrength = 0.55f;
    float windDir = 25.0f;
    float detailLevel = 1.0f;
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
    bool libraryBusy = false; // 刷新列表时忽略 vgui 触发的选择通知
    bool cameraDrag = false;
    int dragButton = 1;
    float dragLastX = 0.0f, dragLastY = 0.0f;
    // vgui widgets
    vgui_context* ui = nullptr;
    vgui_widget* filterButtons[5]{};
    vgui_widget* libraryList = nullptr;
    vgui_widget* searchEdit = nullptr;
    vgui_widget* viewportWidget = nullptr;
    vgui_widget* statusLabel = nullptr;
    vgui_widget* statsLabel = nullptr;
    vgui_widget* shapeTreePane = nullptr;
    vgui_widget* shapePlantPane = nullptr;
    vgui_widget* matTreePane = nullptr;
    vgui_widget* matPlantPane = nullptr;
    vgui_widget* shapeNativePane = nullptr;
    vgui_widget* matNativePane = nullptr;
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

// —— treegen-native 参数表 ——
struct NativeHabit { const char* key; const char* label; };
static const NativeHabit kNativeHabits[] = {
    { "natural", "自然生长 natural" }, { "sapling", "幼树 sapling" }, { "old", "老树 old" },
    { "windswept", "风袭 windswept" }, { "pollarded", "截顶 pollarded" }, { "pruned", "修剪 pruned" },
    { "storm", "风暴 storm" }, { "charred", "焦枯 charred" } };
static const char* kNativeDetailKeys[] = { "balanced", "closeup" };
static const char* kNativeDetailLabels[] = { "均衡 balanced", "特写 closeup" };

static int nativeHabitIndex(const std::string& key) {
    for (size_t i = 0; i < std::size(kNativeHabits); ++i)
        if (key == kNativeHabits[i].key) return static_cast<int>(i);
    return 0;
}

static std::string colorHex(const Vec3& c) {
    auto byte = [](float x) { return static_cast<int>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", byte(c.x), byte(c.y), byte(c.z));
    return buf;
}

static const char* nativeKindZh(const std::string& kind) {
    if (kind == "tree") return "乔木";
    if (kind == "shrub") return "灌木";
    if (kind == "flower") return "花卉";
    if (kind == "fern") return "蕨类";
    if (kind == "crop") return "作物";
    if (kind == "grass") return "草类";
    if (kind == "nature") return "自然物";
    if (kind == "rock") return "岩石";
    return "植物";
}

static void frameCamera(AppState& app) {
    if (app.nativeMode) {
        const float h = std::max(app.nativeHeight, 0.05f);
        const bool tall = app.nativeKind == "tree" || app.nativeKind == "shrub";
        if (tall) {
            app.orbitTarget = Vec3(0.0f, h * 0.5f, 0.0f);
            app.orbitDistance = std::max(4.0f, h * 1.55f);
            app.orbitPitch = 0.14f;
        } else {
            app.orbitTarget = Vec3(0.0f, h * 0.45f, 0.0f);
            app.orbitDistance = std::max(0.35f, h * 4.5f);
            app.orbitPitch = 0.32f;
        }
        app.orbitYaw = 0.62f;
    } else if (app.plantMode) {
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
    const std::vector<uint8_t>& barkTex, const std::vector<uint8_t>& barkAuxTex,
    const std::vector<uint8_t>& barkHeightTex, int barkW, int barkH,
    const std::vector<uint8_t>& leafTex, int leafW, int leafH,
    const glm::vec4& underside, const glm::vec4& material, float height) {
    mr::VegetationMesh out;
    auto append = [&out](const Mesh& m, bool leaf, bool bark, bool useLeaf) {
        const uint32_t base = static_cast<uint32_t>(out.vertices.size());
        out.vertices.reserve(out.vertices.size() + m.vertices.size());
        for (const Vertex& v : m.vertices) {
            mr::VegetationVertex o;
            o.position = glm::vec3(v.pos.x, v.pos.y, v.pos.z);
            o.normal = glm::vec3(v.normal.x, v.normal.y, v.normal.z);
            o.color = glm::vec4(v.color.x, v.color.y, v.color.z, leaf ? 1.0f : v.skin);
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
    out.barkAuxTex = barkAuxTex;
    out.barkHeightTex = barkHeightTex;
    out.barkWidth = static_cast<uint32_t>(barkW);
    out.barkHeight = static_cast<uint32_t>(barkH);
    out.leafTex = leafTex;
    out.leafWidth = static_cast<uint32_t>(leafW);
    out.leafHeight = static_cast<uint32_t>(leafH);
    out.underside = underside;
    out.material = material;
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
    if (app.nativeMode) {
        NativeGrowParams np;
        np.setSeed = true;
        np.seed = static_cast<double>(app.nativeSeed);
        np.setHeight = true;
        np.height = static_cast<double>(app.nativeHeight);
        np.setDensity = app.nativeHasDensity;
        np.density = static_cast<double>(app.nativeDensity);
        np.setLeafSize = app.nativeHasLeafSize;
        np.leafSize = static_cast<double>(app.nativeLeafSize);
        np.detail = kNativeDetailKeys[std::clamp(app.nativeDetail, 0, 1)];
        np.habit = kNativeHabits[std::clamp(app.nativeHabit, 0, static_cast<int>(std::size(kNativeHabits)) - 1)].key;
        np.leaf = colorHex(app.nativeLeafColor);
        np.tips = colorHex(app.nativeTipsColor);
        np.resolution = app.nativeRes == 0 ? 256.0 : 512.0;
        NativePlantData data;
        std::string nativeError;
        if (!nativeGrow(app.nativeSpecies, np, data, nativeError)) {
            notify(app, "原生生长失败: " + nativeError);
            return;
        }
        // 原生顶点色即原版顶点色（已含树皮/叶片亮度），贴图为原版烘焙的 sRGB 图片；
        // 材质参数沿用原版 MeshStandard 语义：叶片 1.0/0.57/1.26，树皮 POM 深度可调。
        mr::VegetationMesh vm = toVegetationMesh(data.wood, data.foliage,
            data.barkTex, data.barkAuxTex, data.barkHeightTex, data.barkW, data.barkH,
            data.leafTex, data.leafW, data.leafH, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f),
            glm::vec4(1.0f, 0.57f, 1.26f, app.nativeBarkDepth), data.height);
        if (!app.renderer->setVegetationMesh(vm, error)) {
            notify(app, "原生树体上传失败: " + error);
            return;
        }
        app.nativeData = std::move(data);
        app.renderedTriangles = app.nativeData.wood.triangleCount() + app.nativeData.foliage.triangleCount();
        if (app.showGrid) {
            const float s = std::max(4.0f, app.nativeHeight * 1.5f);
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
        app.renderer->setHostLines(app.sceneLines.data(),
            static_cast<uint32_t>(app.sceneLines.size()), true);
        char buf[320];
        std::snprintf(buf, sizeof(buf),
            "%s | 原生·%s | 种子 %u | 部件 %u | %zu 三角形 | 风力 %.2f | treegen-native",
            app.nativeSpecies.c_str(), nativeKindZh(app.nativeKind), app.nativeSeed,
            app.nativeData.partCount, app.renderedTriangles, app.windStrength);
        app.status = buf;
        if (app.statusLabel) vgui_widget_set_text(app.statusLabel, buf);
        return;
    }
    if (app.plantMode) {
        app.plant = generatePlant(app.plant.recipe);
        LeafAtlasEntry& leaf = plantAtlasFor(app.plantDir, app.plant.recipe.name);
        mr::VegetationMesh vm = toVegetationMesh(app.plant.wood, app.plant.foliage,
            {}, {}, {}, 0, 0, leaf.data, leaf.w, leaf.h, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f),
            glm::vec4(1.0f, 0.57f, 1.26f, 0.88f), app.plant.recipe.height);
        if (!app.renderer->setVegetationMesh(vm, error)) {
            notify(app, "植株上传失败: " + error);
            return;
        }
        app.renderedTriangles = app.plant.triangleCount();
    } else {
        TreeModel model = generateTree(app.recipe, app.detailLevel);
        LeafAtlasEntry& leaf = leafAtlasFor(app.leafDir, app.recipe.name);
        Vec3 under = app.recipe.underside;
        glm::vec4 underside(std::pow(under.x, 2.2f), std::pow(under.y, 2.2f),
                            std::pow(under.z, 2.2f), app.recipe.undersideMix);
        // material.w 现在承载原版 POM 深度：barkDepth = (H1.has(barkType) ? .022 : .011) * ridges
        const BarkStyle bs = app.recipe.barkStyle;
        const bool deepBark = bs == BarkStyle::Reticulate || bs == BarkStyle::Furrowed ||
            bs == BarkStyle::Plate || bs == BarkStyle::Shaggy || bs == BarkStyle::Scaly ||
            bs == BarkStyle::Fibrous || bs == BarkStyle::Diamond || bs == BarkStyle::Block ||
            bs == BarkStyle::Cork;
        const float barkDepth = (deepBark ? 0.022f : 0.011f) * app.recipe.ridges;
        glm::vec4 material(app.recipe.leafOpacity, app.recipe.leafRoughness,
                           app.recipe.transmission, barkDepth);
        mr::VegetationMesh vm = toVegetationMesh(model.wood, model.foliage,
            model.barkTex, model.barkAuxTex, model.barkHeightTex, model.barkTexW, model.barkTexH,
            leaf.data, leaf.w, leaf.h, underside, material, app.recipe.height);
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
    if (app.nativeMode) {
        TreeModel proxy;
        proxy.recipe.name = app.nativeSpecies;
        proxy.recipe.seed = app.nativeSeed;
        proxy.recipe.height = app.nativeHeight;
        proxy.wood = app.nativeData.wood;
        proxy.foliage = app.nativeData.foliage;
        ok = glb ? exportGLB(proxy, path, error) : exportOBJ(proxy, path, error);
    } else if (app.plantMode) {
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

// —— 参数面板绑定：数字框 + 滑块双向同步、下拉、颜色、折叠分组 ——
// 所有绑定存放在 std::deque 中，保证回调持有的指针在追加控件时不会失效。
static void syncAllParams(AppState& app);

struct ParamBinding {
    vgui_widget* slider = nullptr;
    vgui_widget* edit = nullptr;
    std::function<float()> get;
    std::function<void(float)> set;
    float lo = 0.0f, hi = 1.0f, step = 0.01f;
    int decimals = 2;
    bool busy = false;
    void writeEdit(float v) {
        if (!edit) return;
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
        vgui_edit_set_text(edit, buf);
    }
    void sync() {
        if (!get) return;
        float v = std::clamp(get(), lo, hi);
        busy = true;
        if (slider) vgui_widget_set_value(slider, v);
        writeEdit(v);
        busy = false;
    }
    void commit(float v, bool rewriteEdit) {
        if (!set) return;
        v = std::clamp(v, lo, hi);
        if (step > 0.0f) v = std::clamp(std::round(v / step) * step, lo, hi);
        busy = true;
        set(v);
        busy = false;
        if (slider) vgui_widget_set_value(slider, v);
        if (rewriteEdit) writeEdit(v);
    }
};
static std::deque<ParamBinding> gParams;

static void onParamSlider(vgui_widget*, float value, void* user) {
    auto* b = static_cast<ParamBinding*>(user);
    if (!b || b->busy) return;
    b->commit(value, true);
}

static void onParamEdit(vgui_widget* w, const vgui_event* e, void* user) {
    auto* b = static_cast<ParamBinding*>(user);
    if (!b || b->busy) return;
    if (e->type == VGUI_EVENT_CANCEL) { b->sync(); return; }
    const bool submit = e->type == VGUI_EVENT_SUBMIT;
    const bool live = e->type == VGUI_EVENT_TEXT || e->type == VGUI_EVENT_VALUE_CHANGED;
    if (!submit && !live) return;
    const char* text = vgui_edit_get_text(w);
    if (!text || !*text) return;
    char* end = nullptr;
    float v = std::strtof(text, &end);
    if (end == text) return;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end != '\0' && *end != '\r' && *end != '\n') return;
    b->commit(v, submit);
}

struct ChoiceBinding {
    vgui_widget* button = nullptr;
    vgui_widget* menu = nullptr;
    std::vector<std::string> labels;
    std::function<int()> get;
    std::function<void(int)> set;
    bool busy = false;
    void sync() {
        if (!button || !get || labels.empty()) return;
        int idx = std::clamp(get(), 0, static_cast<int>(labels.size()) - 1);
        busy = true;
        std::string text = labels[static_cast<size_t>(idx)] + "  ▾";
        vgui_widget_set_text(button, text.c_str());
        busy = false;
    }
};
static std::deque<ChoiceBinding> gChoices;

static void onChoiceActivate(vgui_widget* menu, vgui_item_id item, void* user) {
    auto* b = static_cast<ChoiceBinding*>(user);
    if (!b || b->busy) return;
    intptr_t idx = reinterpret_cast<intptr_t>(vgui_menu_get_item_user(menu, item));
    if (idx < 0 || idx >= static_cast<intptr_t>(b->labels.size())) return;
    b->busy = true;
    if (b->set) b->set(static_cast<int>(idx));
    b->busy = false;
    b->sync();
}

static void onChoiceButton(vgui_widget*, const vgui_event* e, void* user) {
    auto* b = static_cast<ChoiceBinding*>(user);
    if (!b || !b->menu || e->type != VGUI_EVENT_CLICK) return;
    vgui_menu_open_below(b->menu, b->button);
}

static ChoiceBinding* addChoiceRow(vgui_widget* parent, AppState& app, const char* label,
    std::vector<std::string> labels, std::function<int()> get, std::function<void(int)> set) {
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 5);
    vgui_widget* caption = vgui_widget_add(row, VGUI_LABEL, label);
    vgui_widget_set_size(caption, 104, 22);
    vgui_widget_set_text_color(caption, kMuted);
    vgui_widget* button = vgui_widget_add(row, VGUI_BUTTON, "");
    vgui_widget_set_size(button, 206, 22);
    gChoices.emplace_back();
    ChoiceBinding* b = &gChoices.back();
    b->button = button;
    b->labels = std::move(labels);
    b->get = std::move(get);
    b->set = std::move(set);
    b->menu = vgui_widget_create(app.ui, VGUI_MENU, nullptr);
    for (size_t i = 0; i < b->labels.size(); ++i) {
        vgui_item_id id = vgui_menu_add_item(b->menu, b->labels[i].c_str());
        vgui_menu_set_item_user(b->menu, id, reinterpret_cast<void*>(i));
    }
    vgui_menu_on_activate(b->menu, onChoiceActivate, b);
    vgui_widget_on_event(button, onChoiceButton, b);
    b->sync();
    return b;
}

static bool parseHexColor(const char* text, Vec3& out) {
    if (!text) return false;
    while (*text == ' ' || *text == '\t') ++text;
    if (*text == '#') ++text;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int digits[6];
    int n = 0;
    while (n < 6 && nib(text[n]) >= 0) { digits[n] = nib(text[n]); ++n; }
    if ((n != 3 && n != 6) || text[n] != '\0') return false;
    if (n == 3) {
        for (int i = 0; i < 3; ++i) {
            digits[i * 2] = digits[i * 2 + 1] = digits[i];
        }
    }
    out = Vec3((digits[0] * 16 + digits[1]) / 255.0f,
               (digits[2] * 16 + digits[3]) / 255.0f,
               (digits[4] * 16 + digits[5]) / 255.0f);
    return true;
}

struct ColorBinding {
    vgui_widget* swatch = nullptr;
    vgui_widget* edit = nullptr;
    vgui_widget* menu = nullptr;
    std::function<Vec3()> get;
    std::function<void(const Vec3&)> set;
    bool busy = false;
    void sync() {
        if (!get) return;
        Vec3 c = get();
        int r = static_cast<int>(std::lround(std::clamp(c.x, 0.0f, 1.0f) * 255.0f));
        int g = static_cast<int>(std::lround(std::clamp(c.y, 0.0f, 1.0f) * 255.0f));
        int b = static_cast<int>(std::lround(std::clamp(c.z, 0.0f, 1.0f) * 255.0f));
        busy = true;
        if (swatch) vgui_widget_set_background(swatch, kRgb(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)));
        if (edit) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
            vgui_edit_set_text(edit, buf);
        }
        busy = false;
    }
};
static std::deque<ColorBinding> gColors;

static void onColorMenuActivate(vgui_widget* menu, vgui_item_id item, void* user) {
    auto* b = static_cast<ColorBinding*>(user);
    if (!b || b->busy) return;
    Vec3 c;
    if (!parseHexColor(vgui_menu_get_item_text(menu, item), c)) return;
    b->busy = true;
    if (b->set) b->set(c);
    b->busy = false;
    b->sync();
}

static void onColorSwatchClick(vgui_widget*, const vgui_event* e, void* user) {
    auto* b = static_cast<ColorBinding*>(user);
    if (!b || !b->menu || e->type != VGUI_EVENT_CLICK) return;
    vgui_menu_open_below(b->menu, b->swatch);
}

static void onColorEdit(vgui_widget* w, const vgui_event* e, void* user) {
    auto* b = static_cast<ColorBinding*>(user);
    if (!b || b->busy) return;
    if (e->type == VGUI_EVENT_CANCEL) { b->sync(); return; }
    const bool submit = e->type == VGUI_EVENT_SUBMIT;
    const bool live = e->type == VGUI_EVENT_TEXT || e->type == VGUI_EVENT_VALUE_CHANGED;
    if (!submit && !live) return;
    Vec3 c;
    if (!parseHexColor(vgui_edit_get_text(w), c)) return;
    b->busy = true;
    if (b->set) b->set(c);
    b->busy = false;
    if (submit) b->sync();
    else if (b->swatch) {
        int r = static_cast<int>(std::lround(c.x * 255.0f));
        int g = static_cast<int>(std::lround(c.y * 255.0f));
        int bl = static_cast<int>(std::lround(c.z * 255.0f));
        vgui_widget_set_background(b->swatch, kRgb(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(bl)));
    }
}

static ColorBinding* addColorRow(vgui_widget* parent, AppState& app, const char* label,
    std::function<Vec3()> get, std::function<void(const Vec3&)> set) {
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 5);
    vgui_widget* caption = vgui_widget_add(row, VGUI_LABEL, label);
    vgui_widget_set_size(caption, 104, 22);
    vgui_widget_set_text_color(caption, kMuted);
    vgui_widget* swatch = vgui_widget_add(row, VGUI_BUTTON, nullptr);
    vgui_widget_set_size(swatch, 46, 22);
    vgui_widget* edit = vgui_widget_add(row, VGUI_EDIT, nullptr);
    vgui_widget_set_size(edit, 98, 22);
    gColors.emplace_back();
    ColorBinding* b = &gColors.back();
    b->swatch = swatch;
    b->edit = edit;
    b->get = std::move(get);
    b->set = std::move(set);
    b->menu = vgui_widget_create(app.ui, VGUI_MENU, nullptr);
    static const char* kPalette[] = {
        "#8e887a", "#70604b", "#d4cec2", "#b9aa8c", "#81604b", "#895640",
        "#4d6f2f", "#a4ba55", "#285342", "#7aa68a", "#c3ce98", "#d8ebbc",
        "#658438", "#c7d46d", "#e5b149", "#c43e16", "#ffffff", "#000000"
    };
    for (const char* hex : kPalette) {
        vgui_item_id id = vgui_menu_add_item(b->menu, hex);
        (void)id;
    }
    vgui_menu_on_activate(b->menu, onColorMenuActivate, b);
    vgui_widget_on_event(swatch, onColorSwatchClick, b);
    vgui_widget_on_event(edit, onColorEdit, b);
    b->sync();
    return b;
}

static ParamBinding* addNumberRow(vgui_widget* parent, AppState& app, const char* label,
    float lo, float hi, float step, std::function<float()> get, std::function<void(float)> set,
    const char* unit = nullptr, bool withSlider = true) {
    (void)app;
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 5);
    vgui_widget* caption = vgui_widget_add(row, VGUI_LABEL, label);
    vgui_widget_set_size(caption, 104, 22);
    vgui_widget_set_text_color(caption, kMuted);
    vgui_widget* slider = nullptr;
    if (withSlider) {
        slider = vgui_widget_add(row, VGUI_SLIDER, nullptr);
        vgui_widget_set_size(slider, 142, 22);
        vgui_widget_set_range(slider, lo, hi);
        vgui_widget_set_step(slider, step);
    }
    vgui_widget* edit = vgui_widget_add(row, VGUI_EDIT, nullptr);
    vgui_widget_set_size(edit, withSlider ? 54.0f : 142.0f, 22.0f);
    if (unit && *unit) {
        vgui_widget* unitLabel = vgui_widget_add(row, VGUI_LABEL, unit);
        vgui_widget_set_size(unitLabel, 16, 22);
        vgui_widget_set_text_color(unitLabel, kMuted);
    }
    gParams.emplace_back();
    ParamBinding* b = &gParams.back();
    b->slider = slider;
    b->edit = edit;
    b->get = std::move(get);
    b->set = std::move(set);
    b->lo = lo;
    b->hi = hi;
    b->step = step;
    if (step >= 1.0f) b->decimals = 0;
    else if (step >= 0.1f) b->decimals = 1;
    else if (step >= 0.01f) b->decimals = 2;
    else b->decimals = 3;
    b->sync();
    if (slider) vgui_widget_on_value(slider, onParamSlider, b);
    vgui_widget_on_event(edit, onParamEdit, b);
    return b;
}

struct Section {
    vgui_widget* header = nullptr;
    vgui_widget* content = nullptr;
    std::string title;
    bool open = true;
};
static std::deque<Section> gSections;

static void updateSectionHeader(Section& s) {
    std::string text = (s.open ? "▾ " : "▸ ") + s.title;
    vgui_widget_set_text(s.header, text.c_str());
}

static void onSectionClick(vgui_widget*, const vgui_event* e, void* user) {
    if (e->type != VGUI_EVENT_CLICK) return;
    auto* s = static_cast<Section*>(user);
    s->open = !s->open;
    vgui_widget_set_visible(s->content, s->open ? 1 : 0);
    updateSectionHeader(*s);
}

static vgui_widget* addSection(vgui_widget* parent, const char* title, bool open = true) {
    vgui_widget* header = vgui_widget_add(parent, VGUI_BUTTON, nullptr);
    vgui_widget_set_size(header, 340, 26);
    vgui_widget_set_min_size(header, 160, 26);
    vgui_widget_set_align_self(header, VGUI_ALIGN_STRETCH);
    vgui_widget_set_background(header, kRgb(31, 46, 42));
    vgui_widget_set_text_color(header, kAccent);
    vgui_widget* content = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(content, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_align_items(content, VGUI_ALIGN_STRETCH);
    vgui_widget_set_align_self(content, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(content, 2, 2, 2, 4);
    vgui_widget_set_gap(content, 1);
    vgui_widget_set_background(content, kRgb(22, 33, 30));
    vgui_widget_set_visible(content, open ? 1 : 0);
    gSections.push_back({header, content, title, open});
    Section* s = &gSections.back();
    updateSectionHeader(*s);
    vgui_widget_on_event(header, onSectionClick, s);
    return content;
}

static void syncAllParams(AppState& app) {
    (void)app;
    for (auto& b : gParams) b.sync();
    for (auto& c : gChoices) c.sync();
    for (auto& c : gColors) c.sync();
}

static void updateModePanes(AppState& app) {
    const bool nat = app.nativeMode;
    if (app.shapeTreePane) vgui_widget_set_visible(app.shapeTreePane, (!nat && !app.plantMode) ? 1 : 0);
    if (app.shapePlantPane) vgui_widget_set_visible(app.shapePlantPane, (!nat && app.plantMode) ? 1 : 0);
    if (app.matTreePane) vgui_widget_set_visible(app.matTreePane, (!nat && !app.plantMode) ? 1 : 0);
    if (app.matPlantPane) vgui_widget_set_visible(app.matPlantPane, (!nat && app.plantMode) ? 1 : 0);
    if (app.shapeNativePane) vgui_widget_set_visible(app.shapeNativePane, nat ? 1 : 0);
    if (app.matNativePane) vgui_widget_set_visible(app.matNativePane, nat ? 1 : 0);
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
        // 参数生效性：修改 Recipe 字段后几何/树皮必须变化，防止 UI 参数空转
        Recipe base = preset("White Oak");
        TreeModel m0 = generateTree(base, 1.0f);
        auto posDiff = [](const Mesh& a, const Mesh& b) -> float {
            if (a.vertices.size() != b.vertices.size()) return 1e9f;
            float d = 0.0f;
            for (size_t i = 0; i < a.vertices.size(); ++i)
                d = std::max(d, glm::length(a.vertices[i].pos - b.vertices[i].pos));
            return d;
        };
        auto colDiff = [](const Mesh& a, const Mesh& b) -> float {
            if (a.vertices.size() != b.vertices.size()) return 1e9f;
            float d = 0.0f;
            for (size_t i = 0; i < a.vertices.size(); ++i)
                d = std::max(d, glm::length(a.vertices[i].color - b.vertices[i].color));
            return d;
        };
        Recipe rh = base; rh.height *= 1.5f;
        bool pHeight = generateTree(rh, 1.0f).bounds.max.y > m0.bounds.max.y * 1.15f;
        Recipe rn = base; rn.trunkNoise = 1.5f;
        bool pNoise = posDiff(m0.wood, generateTree(rn, 1.0f).wood) > 0.01f;
        Recipe rc = base; rc.curveRes = 1.6f; rc.ringRes = 1.4f;
        bool pRes = generateTree(rc, 1.0f).wood.vertices.size() > m0.wood.vertices.size();
        Recipe rll = base; rll.leafLow = 40.0f;
        bool pLeafLow = generateTree(rll, 1.0f).foliage.vertices.size() < m0.foliage.vertices.size();
        Recipe rlh = base; rlh.leafHigh = 40.0f;
        bool pLeafHigh = generateTree(rlh, 1.0f).foliage.vertices.size() < m0.foliage.vertices.size();
        Recipe rp = base; rp.barkStyle = BarkStyle::Plain;
        bool pPlain = generateTree(rp, 1.0f).barkTex.empty();
        Recipe rr = base; rr.barkRes = 256;
        TreeModel mr = generateTree(rr, 1.0f);
        bool pBarkRes = mr.barkTexW == 256 && mr.barkTexH == 256 && !mr.barkTex.empty();
        Recipe rbs = base; rbs.barkStyle = BarkStyle::Paper;
        bool pBarkStyle = !generateTree(rbs, 1.0f).barkTex.empty() && !m0.barkTex.empty() &&
                          generateTree(rbs, 1.0f).barkTex != m0.barkTex;
        Recipe ra = base; ra.autumn = 1.0f;
        bool pAutumn = colDiff(m0.foliage, generateTree(ra, 1.0f).foliage) > 0.05f;
        Recipe rls = base; rls.leafShape = LeafShape::Needle;
        bool pLeafShape = posDiff(m0.foliage, generateTree(rls, 1.0f).foliage) > 0.005f;
        Recipe rlf = base; rlf.leafFold = 0.5f; rlf.leafCurl = 0.3f;
        bool pLeafDeform = posDiff(m0.foliage, generateTree(rlf, 1.0f).foliage) > 0.002f;
        bool paramsOk = pHeight && pNoise && pRes && pLeafLow && pLeafHigh && pPlain &&
                        pBarkRes && pBarkStyle && pAutumn && pLeafShape && pLeafDeform;
        std::printf("参数生效: 高度=%d 主干噪声=%d 细分=%d 叶下限=%d 叶上限=%d 树皮关=%d 树皮分辨率=%d 树皮样式=%d 秋季=%d 叶形=%d 叶形变=%d\n",
                    pHeight, pNoise, pRes, pLeafLow, pLeafHigh, pPlain, pBarkRes, pBarkStyle,
                    pAutumn, pLeafShape, pLeafDeform);
        ok = ok && paramsOk;
    }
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
    {
        // treegen-native 接入：目录、默认配方、生长与贴图通道齐全
        const auto& catalog = nativeSpeciesCatalog();
        bool catOk = catalog.size() > 2000;
        bool hasOak = false, hasBirch = false;
        for (const auto& s : catalog) {
            if (s.name == "English Oak" && s.kind == "tree") hasOak = true;
            if (s.name == "Silver Birch" && s.kind == "tree") hasBirch = true;
        }
        NativeRecipeDefaults defaults;
        std::string err;
        bool defaultsOk = nativeRecipeDefaults("Silver Birch", defaults, err) &&
            defaults.height > 1.0 && !defaults.leaf.empty() && !defaults.tips.empty();
        NativeGrowParams gp;
        gp.setSeed = true;
        gp.seed = defaults.seed;
        gp.setHeight = true;
        gp.height = defaults.height;
        gp.detail = kNativeDetailKeys[0];
        gp.habit = "natural";
        gp.leaf = defaults.leaf;
        gp.tips = defaults.tips;
        gp.resolution = 512.0;
        NativePlantData data;
        bool grew = defaultsOk && nativeGrow("Silver Birch", gp, data, err);
        bool texOk = grew && data.barkW == 512 && data.barkH == 512 && data.barkTex.size() == 512u * 512u * 4u &&
            data.barkAuxTex.size() == data.barkTex.size() &&
            data.barkHeightTex.size() == 512u * 512u && data.leafW == 512 && data.leafH == 512 &&
            data.leafTex.size() == 512u * 512u * 4u;
        auto finiteMesh = [](const Mesh& m) {
            for (const auto& v : m.vertices) {
                auto fin = [](float x) { return std::isfinite(x); };
                if (!fin(v.pos.x) || !fin(v.pos.y) || !fin(v.pos.z) ||
                    !fin(v.normal.x) || !fin(v.normal.y) || !fin(v.normal.z) ||
                    !fin(v.color.x) || !fin(v.color.y) || !fin(v.color.z) ||
                    !fin(v.uv.x) || !fin(v.uv.y)) return false;
            }
            return true;
        };
        bool meshOk = grew && !data.wood.vertices.empty() && !data.foliage.vertices.empty() &&
            finiteMesh(data.wood) && finiteMesh(data.foliage) && data.partCount >= 2;
        bool nativeOk = catOk && hasOak && hasBirch && defaultsOk && texOk && meshOk;
        std::printf("原生库: 目录=%zu oak=%d birch=%d 默认=%d 生长=%d 贴图=%d 网格=%d | %s\n",
                    catalog.size(), hasOak, hasBirch, defaultsOk, grew, texOk, meshOk,
                    nativeOk ? "OK" : "FAIL");
        ok = ok && nativeOk;
    }
    std::printf("字体集: vgui | 字体名=%s\n", fontSpec.c_str());
    std::printf("SELFTEST %s\n", ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}

static const char* kBuiltinFilterLabels[5] = { "全部", "阔叶", "针叶", "灌木", "植株" };
static const char* kNativeFilterLabels[5] = { "全部", "乔木", "灌木", "花草", "林下" };

static void updateFilterChips(AppState& app) {
    const char* const* labels = app.nativeMode ? kNativeFilterLabels : kBuiltinFilterLabels;
    for (int i = 0; i < 5; ++i) {
        if (!app.filterButtons[i]) continue;
        vgui_widget_set_text(app.filterButtons[i], labels[i]);
        vgui_widget_set_background(app.filterButtons[i], i == app.libraryFilter ? kRgb(42, 96, 74) : kPanel2);
    }
}

static std::string nativeKindOf(const std::string& name) {
    for (const auto& s : nativeSpeciesCatalog()) if (s.name == name) return s.kind;
    return "";
}

// 读取原生物种默认配方，写入编辑器状态（切换原生物种时调用）
static void applyNativeDefaults(AppState& app, const std::string& name) {
    NativeRecipeDefaults d;
    std::string err;
    if (!nativeRecipeDefaults(name, d, err)) {
        notify(app, "原生物种配方读取失败: " + err);
        return;
    }
    app.nativeSpecies = name;
    app.nativeKind = nativeKindOf(name);
    app.nativeSeed = static_cast<uint32_t>(std::lround(std::clamp(d.seed, 0.0, 999999.0)));
    app.nativeHeight = static_cast<float>(std::max(0.01, d.height));
    app.nativeDensity = d.hasDensity ? static_cast<float>(d.density) : 1.0f;
    app.nativeLeafSize = d.hasLeafSize ? static_cast<float>(d.leafSize) : 0.1f;
    app.nativeHasDensity = d.hasDensity;
    app.nativeHasLeafSize = d.hasLeafSize;
    app.nativeDetail = d.detail == "closeup" ? 1 : 0;
    // 草本在 balanced 下只是一张整株绘画卡片，编辑器中默认用 closeup 才是 3D 植株
    if (app.nativeKind != "tree" && app.nativeKind != "shrub") app.nativeDetail = 1;
    app.nativeHabit = nativeHabitIndex(d.habit);
    app.nativeRes = d.resolution >= 512.0 ? 1 : 0;
    if (!parseHexColor(d.leaf.c_str(), app.nativeLeafColor)) app.nativeLeafColor = Vec3(0.3f, 0.46f, 0.18f);
    if (!parseHexColor(d.tips.c_str(), app.nativeTipsColor)) app.nativeTipsColor = Vec3(0.75f, 0.82f, 0.35f);
}

static bool nativeFilterPass(const std::string& kind, int filter) {
    switch (filter) {
    case 1: return kind == "tree";
    case 2: return kind == "shrub";
    case 3: return kind == "flower" || kind == "fern" || kind == "crop";
    case 4: return kind == "grass" || kind == "nature" || kind == "rock";
    default: return true;
    }
}

static void refreshLibrary(AppState& app) {
    if (!app.libraryList) return;
    // vgui_list_clear 会把旧选中项以 selected=0 通知选择回调，刷新期间必须屏蔽，
    // 否则旧条目下标会在新列表里选中错误物种（如切原生库时被旧列表的 White Oak 覆盖）。
    const bool wasBusy = app.libraryBusy;
    app.libraryBusy = true;
    vgui_list_clear(app.libraryList);
    app.visibleNames.clear();
    const std::string query = lowerAscii(app.searchQuery);
    if (app.nativeMode) {
        for (const auto& s : nativeSpeciesCatalog()) {
            if (!nativeFilterPass(s.kind, app.libraryFilter)) continue;
            if (!query.empty()) {
                std::string hay = lowerAscii(s.name + " " + s.kind);
                if (hay.find(query) == std::string::npos) continue;
            }
            app.visibleNames.push_back(s.name);
        }
    } else if (app.plantMode) {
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
            if (!query.empty()) {
                std::string hay = lowerAscii(n + " " + pr.species + " " + presetZhName(n));
                if (hay.find(query) == std::string::npos) continue;
            }
            app.visibleNames.push_back(n);
        }
    }
    for (size_t i = 0; i < app.visibleNames.size(); ++i) {
        vgui_item_id id = vgui_list_add_item(app.libraryList,
            presetZhName(app.visibleNames[i]), reinterpret_cast<void*>(i + 1));
        const std::string& n = app.visibleNames[i];
        bool selected = app.nativeMode ? (app.nativeSpecies == n)
            : ((!app.plantMode && app.recipe.name == n) || (app.plantMode && app.plant.recipe.name == n));
        if (selected) vgui_list_select(app.libraryList, id, 1);
    }
    app.libraryBusy = wasBusy;
}

static void selectSpecies(AppState& app, vgui_item_id item) {
    void* user = vgui_list_get_item_user(app.libraryList, item);
    intptr_t idx = reinterpret_cast<intptr_t>(user) - 1;
    if (idx < 0 || static_cast<size_t>(idx) >= app.visibleNames.size()) return;
    const std::string name = app.visibleNames[static_cast<size_t>(idx)];
    if (app.nativeMode) {
        applyNativeDefaults(app, name);
        syncAllParams(app);
        frameCamera(app);
        app.dirty = true;
        notify(app, "已切换原生物种: " + name);
        return;
    }
    if (app.plantMode) {
        app.plant.recipe = plantPreset(name);
        app.recipe.name = app.plant.recipe.name;
        app.recipe.species = app.plant.recipe.name;
        app.recipe.height = app.plant.recipe.height;
    } else {
        app.baseRecipe = preset(name);
        app.recipe = app.baseRecipe;
    }
    syncAllParams(app);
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
    // --dumpbark <dir>：导出各树种烘焙树皮贴图为 PPM，便于核对纹理（诊断用）
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] != "--dumpbark" || i + 1 >= args.size()) continue;
        std::filesystem::create_directories(args[i + 1]);
        for (const auto& name : presetNames()) {
            Recipe r = preset(name);
            TreeModel m = generateTree(r, 1.0f);
            if (m.barkTex.empty()) continue;
            std::string fn = args[i + 1] + "/bark_" + name + ".ppm";
            for (auto& c : fn) if (c == ' ') c = '_';
            std::ofstream f(fn, std::ios::binary);
            f << "P6\n" << m.barkTexW << " " << m.barkTexH << "\n255\n";
            for (size_t p = 0; p + 3 < m.barkTex.size(); p += 4) {
                f.put(static_cast<char>(m.barkTex[p]));
                f.put(static_cast<char>(m.barkTex[p + 1]));
                f.put(static_cast<char>(m.barkTex[p + 2]));
            }
            // 原始 RGBA（行序与烘焙一致）供与原版逐像素比对
            std::string baseFn = fn.substr(0, fn.size() - 4);
            {
                std::ofstream raw(baseFn + "_albedo.raw", std::ios::binary);
                raw.write(reinterpret_cast<const char*>(m.barkTex.data()), static_cast<std::streamsize>(m.barkTex.size()));
            }
            if (!m.barkAuxTex.empty()) {
                std::ofstream raw(baseFn + "_aux.raw", std::ios::binary);
                raw.write(reinterpret_cast<const char*>(m.barkAuxTex.data()), static_cast<std::streamsize>(m.barkAuxTex.size()));
                std::string afn = baseFn + "_aux.ppm";
                std::ofstream af(afn, std::ios::binary);
                af << "P6\n" << m.barkTexW << " " << m.barkTexH << "\n255\n";
                for (size_t p = 0; p + 3 < m.barkAuxTex.size(); p += 4) {
                    af.put(static_cast<char>(m.barkAuxTex[p]));
                    af.put(static_cast<char>(m.barkAuxTex[p + 1]));
                    af.put(static_cast<char>(m.barkAuxTex[p + 2]));
                }
            }
        }
        std::cout << "bark dumped to " << args[i + 1] << "\n";
        return 0;
    }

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
    vgui_widget* btnNative = vgui_widget_add(toolbar, VGUI_BUTTON, "原生库: 关");
    vgui_widget_set_size(btnNative, 98, 28);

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
    vgui_widget_set_size(right, 384, 600);
    vgui_widget_set_padding(right, 8, 8, 8, 8);
    vgui_widget_set_gap(right, 4);
    vgui_widget_set_background(right, kPanel2);
    vgui_widget* inspectorTitle = vgui_widget_add(right, VGUI_LABEL, "参数检查器");
    vgui_widget_set_text_color(inspectorTitle, kAccent);
    app.statsLabel = vgui_widget_add(right, VGUI_LABEL, "");
    vgui_widget_set_text_color(app.statsLabel, kMuted);

    app.ui = ui;
    vgui_widget* tabs = vgui_widget_add(right, VGUI_TABVIEW, nullptr);
    vgui_widget_set_grow(tabs, 1.0f);
    vgui_widget_set_align_self(tabs, VGUI_ALIGN_STRETCH);
    vgui_widget_set_size(tabs, 368, 600);
    auto makePage = [&ui]() {
        vgui_widget* page = vgui_widget_create(ui, VGUI_PANEL, nullptr);
        vgui_widget_set_layout(page, VGUI_LAYOUT_COLUMN);
        vgui_widget_set_align_items(page, VGUI_ALIGN_STRETCH);
        vgui_widget_set_padding(page, 6, 6, 6, 6);
        vgui_widget_set_gap(page, 4);
        vgui_panel_set_scrollable(page, 0, 1);
        return page;
    };
    vgui_widget* shapePage = makePage();
    vgui_widget* matPage = makePage();
    vgui_item_id shapeTab = vgui_tab_add(tabs, "形状", shapePage);
    vgui_item_id matTab = vgui_tab_add(tabs, "材质", matPage);
    vgui_tab_set_closeable(tabs, shapeTab, 0);
    vgui_tab_set_closeable(tabs, matTab, 0);

    auto tnum = [&app](vgui_widget* parent, const char* label, float Recipe::* member,
        float lo, float hi, float step, const char* unit = nullptr, bool withSlider = true) {
        addNumberRow(parent, app, label, lo, hi, step,
            [&app, member]() { return app.recipe.*member; },
            [&app, member](float v) { app.recipe.*member = v; app.dirty = true; },
            unit, withSlider);
    };
    auto tcol = [&app](vgui_widget* parent, const char* label, Vec3 Recipe::* member) {
        addColorRow(parent, app, label,
            [&app, member]() { return app.recipe.*member; },
            [&app, member](const Vec3& c) { app.recipe.*member = c; app.dirty = true; });
    };
    auto pnum = [&app](vgui_widget* parent, const char* label, float PlantRecipe::* member,
        float lo, float hi, float step, const char* unit = nullptr, bool withSlider = true) {
        addNumberRow(parent, app, label, lo, hi, step,
            [&app, member]() { return app.plant.recipe.*member; },
            [&app, member](float v) { app.plant.recipe.*member = v; app.dirty = true; },
            unit, withSlider);
    };
    auto pcol = [&app](vgui_widget* parent, const char* label, Vec3 PlantRecipe::* member) {
        addColorRow(parent, app, label,
            [&app, member]() { return app.plant.recipe.*member; },
            [&app, member](const Vec3& c) { app.plant.recipe.*member = c; app.dirty = true; });
    };

    auto makePane = [](vgui_widget* page) {
        vgui_widget* pane = vgui_widget_add(page, VGUI_PANEL, nullptr);
        vgui_widget_set_layout(pane, VGUI_LAYOUT_COLUMN);
        vgui_widget_set_align_items(pane, VGUI_ALIGN_STRETCH);
        vgui_widget_set_align_self(pane, VGUI_ALIGN_STRETCH);
        vgui_widget_set_gap(pane, 3);
        return pane;
    };
    auto addActionRow = [](vgui_widget* parent, const char* leftText, const char* rightText,
        vgui_widget** outLeft, vgui_widget** outRight) {
        vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
        vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
        vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
        vgui_widget_set_gap(row, 6);
        vgui_widget_set_padding(row, 4, 2, 4, 2);
        vgui_widget* a = vgui_widget_add(row, VGUI_BUTTON, leftText);
        vgui_widget_set_size(a, 170, 26);
        vgui_widget* b = vgui_widget_add(row, VGUI_BUTTON, rightText);
        vgui_widget_set_size(b, 170, 26);
        if (outLeft) *outLeft = a;
        if (outRight) *outRight = b;
    };

    static const TreeHabit kHabitValues[] = { TreeHabit::Natural, TreeHabit::Sapling, TreeHabit::Old,
        TreeHabit::Windswept, TreeHabit::Pollarded, TreeHabit::Pruned, TreeHabit::Storm, TreeHabit::Charred };
    static const float kDetailValues[] = { 0.55f, 0.78f, 1.0f, 1.25f };
    struct BarkChoice { BarkStyle style; const char* label; };
    static const BarkChoice kBarkChoices[] = {
        { BarkStyle::Furrowed, "沟裂 furrowed" },
        { BarkStyle::Reticulate, "网状 reticulate" },
        { BarkStyle::Plate, "片状 plate" },
        { BarkStyle::Shaggy, "蓬松 shaggy" },
        { BarkStyle::Scaly, "鳞片 scaly" },
        { BarkStyle::Paper, "纸质 paper" },
        { BarkStyle::Mottled, "斑驳 mottled" },
        { BarkStyle::Lace, "拼布 lace" },
        { BarkStyle::Fibrous, "纤维 fibrous" },
        { BarkStyle::Lenticel, "皮孔 lenticel" },
        { BarkStyle::Smooth, "平滑 smooth" },
        { BarkStyle::Fine, "细纹 fine" },
        { BarkStyle::Diamond, "菱形 diamond" },
        { BarkStyle::Block, "块状 block" },
        { BarkStyle::Cork, "软木 cork" },
    };

    // —— 形状页 · 树种 ——
    vgui_widget* shapeTree = makePane(shapePage);
    app.shapeTreePane = shapeTree;
    {
        std::vector<std::string> labels = { "自然生长 natural", "幼树 sapling", "老树 old", "风袭 windswept",
            "截顶 pollarded", "修剪 pruned", "风暴 storm", "焦枯 charred" };
        addChoiceRow(shapeTree, app, "生长形态", labels,
            [&app]() { return static_cast<int>(app.recipe.habit); },
            [&app](int idx) {
                idx = std::clamp(idx, 0, 7);
                app.recipe = applyHabit(app.baseRecipe, kHabitValues[idx]);
                app.dirty = true;
                syncAllParams(app);
            });
    }
    addNumberRow(shapeTree, app, "种子", 0, 999999, 1,
        [&app]() { return static_cast<float>(app.recipe.seed); },
        [&app](float v) { app.recipe.seed = static_cast<uint32_t>(std::lround(v)); app.dirty = true; },
        nullptr, false);
    vgui_widget* btnCollapse = nullptr;
    vgui_widget* btnReset = nullptr;
    addActionRow(shapeTree, "全部折叠", "恢复预设", &btnCollapse, &btnReset);

    {
        vgui_widget* sec = addSection(shapeTree, "树干", true);
        tnum(sec, "高度", &Recipe::height, 1.0f, 100.0f, 0.1f, "m");
        addChoiceRow(sec, app, "高度模式", { "自然增长 natural", "遗产缩放 legacy" },
            [&app]() { return app.recipe.heightMode; },
            [&app](int idx) { app.recipe.heightMode = std::clamp(idx, 0, 1); app.dirty = true; });
        tnum(sec, "基地半径", &Recipe::radius, 0.02f, 2.5f, 0.01f, "m");
        tnum(sec, "弯曲", &Recipe::bend, 0.0f, 2.0f, 0.01f);
        tnum(sec, "倾斜", &Recipe::lean, -1.0f, 1.0f, 0.01f);
        tnum(sec, "主干噪声", &Recipe::trunkNoise, 0.0f, 2.0f, 0.01f);
        tnum(sec, "噪声比例", &Recipe::trunkNoiseScale, 0.25f, 8.0f, 0.01f);
        tnum(sec, "路径平滑", &Recipe::trunkSmooth, 0.0f, 1.0f, 0.01f);
    }
    {
        vgui_widget* sec = addSection(shapeTree, "树根", false);
        tnum(sec, "根颈外扩", &Recipe::flare, 0.0f, 2.5f, 0.01f);
        tnum(sec, "地表根头", &Recipe::surfaceRoots, 0.0f, 1.0f, 0.01f);
    }
    {
        vgui_widget* sec = addSection(shapeTree, "树枝", false);
        addNumberRow(sec, app, "树枝数", 1.0f, 56.0f, 1.0f,
            [&app]() { return static_cast<float>(app.recipe.branches); },
            [&app](float v) { app.recipe.branches = static_cast<int>(std::lround(v)); app.dirty = true; });
        addNumberRow(sec, app, "每枝分叉", 1.0f, 10.0f, 1.0f,
            [&app]() { return static_cast<float>(app.recipe.forks); },
            [&app](float v) { app.recipe.forks = static_cast<int>(std::lround(v)); app.dirty = true; });
        tnum(sec, "冠层起始", &Recipe::start, 0.02f, 0.85f, 0.01f);
        tnum(sec, "冠幅", &Recipe::spread, 0.05f, 1.5f, 0.01f);
        tnum(sec, "主枝上扬", &Recipe::lift, 0.0f, 1.5f, 0.01f);
        tnum(sec, "扭转", &Recipe::twist, 0.0f, 2.0f, 0.01f);
        tnum(sec, "不规则度", &Recipe::irregularity, 0.0f, 2.0f, 0.01f);
        tnum(sec, "末梢半径", &Recipe::tipRadius, 0.01f, 0.5f, 0.001f);
    }
    {
        vgui_widget* sec = addSection(shapeTree, "枝叶", false);
        tnum(sec, "叶密度", &Recipe::density, 0.0f, 1.8f, 0.01f);
        tnum(sec, "最低叶片", &Recipe::leafLow, 0.0f, 100.0f, 1.0f, "%");
        tnum(sec, "最高叶片", &Recipe::leafHigh, 0.0f, 100.0f, 1.0f, "%");
        tnum(sec, "叶尺寸", &Recipe::leafSize, 0.04f, 0.8f, 0.01f);
        addNumberRow(sec, app, "叶片不透明度", 0.0f, 100.0f, 1.0f,
            [&app]() { return app.recipe.leafOpacity * 100.0f; },
            [&app](float v) { app.recipe.leafOpacity = std::clamp(v / 100.0f, 0.0f, 1.0f); app.dirty = true; },
            "%");
        tnum(sec, "枝梢下垂", &Recipe::droop, 0.0f, 2.0f, 0.01f);
        tnum(sec, "叶片扭转", &Recipe::leafTwist, -1.0f, 1.0f, 0.01f);
        tnum(sec, "叶片折叠", &Recipe::leafFold, -0.45f, 0.65f, 0.01f);
        tnum(sec, "叶片卷曲", &Recipe::leafCurl, -0.4f, 0.45f, 0.01f);
        tnum(sec, "叶片杯状", &Recipe::leafCup, -0.45f, 0.55f, 0.01f);
    }
    {
        vgui_widget* sec = addSection(shapeTree, "高级网格", false);
        addChoiceRow(sec, app, "网格细节", { "移动端 mobile", "游戏 game", "均衡 balanced", "3D 特写 closeup" },
            [&app]() {
                int best = 2;
                float bestD = 1e9f;
                for (int i = 0; i < 4; ++i) {
                    float d = std::fabs(app.detailLevel - kDetailValues[i]);
                    if (d < bestD) { bestD = d; best = i; }
                }
                return best;
            },
            [&app](int idx) { app.detailLevel = kDetailValues[std::clamp(idx, 0, 3)]; app.dirty = true; });
        tnum(sec, "沿曲线细分", &Recipe::curveRes, 0.25f, 2.0f, 0.01f);
        tnum(sec, "环向细分", &Recipe::ringRes, 0.25f, 2.0f, 0.01f);
    }
    {
        vgui_widget* sec = addSection(shapeTree, "场景与风效", false);
        addNumberRow(sec, app, "风力", 0.0f, 2.0f, 0.01f,
            [&app]() { return app.windStrength; },
            [&app](float v) { app.windStrength = v; },
            nullptr, true);
        addNumberRow(sec, app, "风向", 0.0f, 360.0f, 1.0f,
            [&app]() { return app.windDir; },
            [&app](float v) { app.windDir = v; },
            "°", true);
    }

    // —— 形状页 · 植株 ——
    vgui_widget* shapePlant = makePane(shapePage);
    app.shapePlantPane = shapePlant;
    addNumberRow(shapePlant, app, "种子", 0, 999999, 1,
        [&app]() { return static_cast<float>(app.plant.recipe.seed); },
        [&app](float v) { app.plant.recipe.seed = static_cast<uint32_t>(std::lround(v)); app.dirty = true; },
        nullptr, false);
    vgui_widget* btnResetPlant = nullptr;
    {
        vgui_widget* row = vgui_widget_add(shapePlant, VGUI_PANEL, nullptr);
        vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
        vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
        vgui_widget_set_gap(row, 6);
        vgui_widget_set_padding(row, 4, 2, 4, 2);
        btnResetPlant = vgui_widget_add(row, VGUI_BUTTON, "恢复植株预设");
        vgui_widget_set_size(btnResetPlant, 200, 26);
    }
    {
        vgui_widget* sec = addSection(shapePlant, "植株", true);
        pnum(sec, "株高", &PlantRecipe::height, 0.01f, 5.0f, 0.01f, "m");
        pnum(sec, "展幅", &PlantRecipe::spread, 0.1f, 2.5f, 0.01f);
        pnum(sec, "花头尺寸", &PlantRecipe::size, 0.02f, 1.5f, 0.01f);
        addNumberRow(sec, app, "花被数", 1.0f, 30.0f, 1.0f,
            [&app]() { return static_cast<float>(app.plant.recipe.count); },
            [&app](float v) { app.plant.recipe.count = static_cast<int>(std::lround(v)); app.dirty = true; });
        addNumberRow(sec, app, "花茎数", 1.0f, 30.0f, 1.0f,
            [&app]() { return static_cast<float>(app.plant.recipe.stems); },
            [&app](float v) { app.plant.recipe.stems = static_cast<int>(std::lround(v)); app.dirty = true; });
        pnum(sec, "基生叶长", &PlantRecipe::bladeLength, 0.05f, 2.0f, 0.01f);
        pnum(sec, "基生叶宽", &PlantRecipe::bladeWidth, 0.002f, 0.2f, 0.001f);
        pnum(sec, "茎高比例", &PlantRecipe::stature, 0.05f, 1.5f, 0.01f);
        pnum(sec, "变化", &PlantRecipe::variation, 0.0f, 1.0f, 0.01f);
        pnum(sec, "密度", &PlantRecipe::density, 0.2f, 3.0f, 0.01f);
        pnum(sec, "倾斜", &PlantRecipe::lean, -0.6f, 0.6f, 0.01f);
    }

    // —— 材质页 · 树种 ——
    vgui_widget* matTree = makePane(matPage);
    app.matTreePane = matTree;
    {
        vgui_widget* sec = addSection(matTree, "树皮", true);
        std::vector<std::string> barkLabels;
        for (const auto& bc : kBarkChoices) barkLabels.emplace_back(bc.label);
        addChoiceRow(sec, app, "树皮样式", barkLabels,
            [&app]() {
                for (size_t i = 0; i < std::size(kBarkChoices); ++i)
                    if (kBarkChoices[i].style == app.recipe.barkStyle) return static_cast<int>(i);
                return 0;
            },
            [&app](int idx) {
                idx = std::clamp(idx, 0, static_cast<int>(std::size(kBarkChoices)) - 1);
                app.recipe.barkStyle = kBarkChoices[idx].style;
                app.dirty = true;
            });
        tcol(sec, "基础颜色", &Recipe::bark);
        tcol(sec, "嫩树皮", &Recipe::youngBark);
        tnum(sec, "树皮缩放", &Recipe::barkScale, 0.45f, 2.5f, 0.01f);
        tnum(sec, "树皮凹凸", &Recipe::ridges, 0.1f, 2.0f, 0.01f);
        tnum(sec, "树皮粗糙度", &Recipe::barkRoughness, 0.25f, 1.0f, 0.01f);
    }
    {
        vgui_widget* sec = addSection(matTree, "树皮结构", false);
        tnum(sec, "图案缩放", &Recipe::grooveScale, 0.4f, 2.5f, 0.01f);
        tnum(sec, "沟槽深度", &Recipe::grooveDepth, 0.0f, 2.0f, 0.01f);
        tnum(sec, "纹理倾斜", &Recipe::grainTilt, -0.5f, 0.5f, 0.01f);
        tnum(sec, "风化", &Recipe::weathering, 0.0f, 1.0f, 0.01f);
        tnum(sec, "地衣", &Recipe::lichen, 0.0f, 1.0f, 0.01f);
        tnum(sec, "枝疤", &Recipe::scars, 0.0f, 1.0f, 0.01f);
        tnum(sec, "粗糙基部", &Recipe::roughBase, 0.04f, 1.0f, 0.01f);
        tnum(sec, "细枝平滑", &Recipe::twigSmooth, 0.0f, 1.0f, 0.01f);
        addChoiceRow(sec, app, "纹理分辨率", { "256 px", "512 px" },
            [&app]() { return app.recipe.barkRes >= 512 ? 1 : 0; },
            [&app](int idx) { app.recipe.barkRes = idx == 0 ? 256 : 512; app.dirty = true; });
    }
    {
        vgui_widget* sec = addSection(matTree, "叶片", false);
        addChoiceRow(sec, app, "叶形", { "椭圆 oval", "橡叶 oak", "枫叶 maple", "针叶 needle",
                "鳞叶 scale", "披针 lance", "圆叶 round", "复叶 compound" },
            [&app]() { return std::clamp(static_cast<int>(app.recipe.leafShape), 0, 7); },
            [&app](int idx) { app.recipe.leafShape = static_cast<LeafShape>(std::clamp(idx, 0, 7)); app.dirty = true; });
        tcol(sec, "叶片颜色", &Recipe::leaf);
        tcol(sec, "新梢颜色", &Recipe::tips);
        addNumberRow(sec, app, "叶片不透明度", 0.0f, 100.0f, 1.0f,
            [&app]() { return app.recipe.leafOpacity * 100.0f; },
            [&app](float v) { app.recipe.leafOpacity = std::clamp(v / 100.0f, 0.0f, 1.0f); app.dirty = true; },
            "%");
        tnum(sec, "叶片粗糙度", &Recipe::leafRoughness, 0.0f, 1.0f, 0.01f);
        tnum(sec, "透光强度", &Recipe::transmission, 0.0f, 3.0f, 0.01f);
        addNumberRow(sec, app, "秋季进展", 0.0f, 100.0f, 1.0f,
            [&app]() { return app.recipe.autumn * 100.0f; },
            [&app](float v) { app.recipe.autumn = std::clamp(v / 100.0f, 0.0f, 1.0f); app.dirty = true; },
            "%");
        tcol(sec, "后期颜色", &Recipe::autumnColor);
        tnum(sec, "叶片扭转", &Recipe::leafTwist, -1.0f, 1.0f, 0.01f);
        tnum(sec, "叶片折叠", &Recipe::leafFold, -0.45f, 0.65f, 0.01f);
        tnum(sec, "叶片卷曲", &Recipe::leafCurl, -0.4f, 0.45f, 0.01f);
        tnum(sec, "叶片杯状", &Recipe::leafCup, -0.45f, 0.55f, 0.01f);
    }
    {
        vgui_widget* sec = addSection(matTree, "叶背与透光", false);
        tcol(sec, "叶背颜色", &Recipe::underside);
        tnum(sec, "叶背混合", &Recipe::undersideMix, 0.0f, 1.0f, 0.01f);
    }

    // —— 材质页 · 植株 ——
    vgui_widget* matPlant = makePane(matPage);
    app.matPlantPane = matPlant;
    {
        vgui_widget* sec = addSection(matPlant, "植株材质", true);
        pcol(sec, "叶片颜色", &PlantRecipe::leaf);
        pcol(sec, "花/梢颜色", &PlantRecipe::tips);
        pcol(sec, "花心颜色", &PlantRecipe::core);
    }

    // —— 形状页 · 原生（treegen-native） ——
    vgui_widget* shapeNative = makePane(shapePage);
    app.shapeNativePane = shapeNative;
    {
        vgui_widget* sec = addSection(shapeNative, "原生配方 treegen-native", true);
        std::vector<std::string> habitLabels;
        for (const auto& h : kNativeHabits) habitLabels.emplace_back(h.label);
        addChoiceRow(sec, app, "生长形态", habitLabels,
            [&app]() { return app.nativeHabit; },
            [&app](int idx) {
                app.nativeHabit = std::clamp(idx, 0, static_cast<int>(std::size(kNativeHabits)) - 1);
                app.dirty = true;
            });
        addNumberRow(sec, app, "种子", 0, 999999, 1,
            [&app]() { return static_cast<float>(app.nativeSeed); },
            [&app](float v) { app.nativeSeed = static_cast<uint32_t>(std::lround(v)); app.dirty = true; },
            nullptr, false);
        addNumberRow(sec, app, "高度", 0.02f, 120.0f, 0.01f,
            [&app]() { return app.nativeHeight; },
            [&app](float v) { app.nativeHeight = v; app.dirty = true; }, "m");
        addNumberRow(sec, app, "叶密度", 0.0f, 2.5f, 0.01f,
            [&app]() { return app.nativeDensity; },
            [&app](float v) { app.nativeDensity = v; app.dirty = true; });
        addNumberRow(sec, app, "叶尺寸", 0.02f, 0.8f, 0.01f,
            [&app]() { return app.nativeLeafSize; },
            [&app](float v) { app.nativeLeafSize = v; app.dirty = true; });
        std::vector<std::string> detailLabels = { kNativeDetailLabels[0], kNativeDetailLabels[1] };
        addChoiceRow(sec, app, "网格细节", detailLabels,
            [&app]() { return app.nativeDetail; },
            [&app](int idx) { app.nativeDetail = std::clamp(idx, 0, 1); app.dirty = true; });
        addChoiceRow(sec, app, "纹理分辨率", { "256 px", "512 px" },
            [&app]() { return app.nativeRes; },
            [&app](int idx) { app.nativeRes = std::clamp(idx, 0, 1); app.dirty = true; });
    }

    // —— 材质页 · 原生 ——
    vgui_widget* matNative = makePane(matPage);
    app.matNativePane = matNative;
    {
        vgui_widget* sec = addSection(matNative, "原生材质", true);
        addColorRow(sec, app, "叶片颜色",
            [&app]() { return app.nativeLeafColor; },
            [&app](const Vec3& c) { app.nativeLeafColor = c; app.dirty = true; });
        addColorRow(sec, app, "新梢颜色",
            [&app]() { return app.nativeTipsColor; },
            [&app](const Vec3& c) { app.nativeTipsColor = c; app.dirty = true; });
        addNumberRow(sec, app, "树皮凹凸深度", 0.0f, 0.05f, 0.001f,
            [&app]() { return app.nativeBarkDepth; },
            [&app](float v) { app.nativeBarkDepth = v; app.dirty = true; });
    }

    vgui_widget* footer = vgui_widget_add(right, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(footer, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_self(footer, VGUI_ALIGN_STRETCH);
    vgui_widget_set_gap(footer, 5);
    vgui_widget_set_padding(footer, 0, 2, 0, 0);
    vgui_widget* btnWind = vgui_widget_add(footer, VGUI_BUTTON, "风效: 开");
    vgui_widget_set_size(btnWind, 118, 26);
    vgui_widget* btnGrid = vgui_widget_add(footer, VGUI_BUTTON, "网格: 开");
    vgui_widget_set_size(btnGrid, 118, 26);
    vgui_widget* btnFrame = vgui_widget_add(footer, VGUI_BUTTON, "重置视角");
    vgui_widget_set_size(btnFrame, 118, 26);
    updateModePanes(app);
    vgui_widget_on_event(btnCollapse, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        bool anyOpen = false;
        for (auto& s : gSections) if (s.open) { anyOpen = true; break; }
        for (auto& s : gSections) {
            s.open = !anyOpen;
            vgui_widget_set_visible(s.content, s.open ? 1 : 0);
            updateSectionHeader(s);
        }
        notify(*app, anyOpen ? "已折叠全部分组" : "已展开全部分组");
    }, &app);
    auto onResetPreset = [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        if (app->plantMode) {
            app->plant.recipe = plantPreset(app->plant.recipe.name);
            notify(*app, "已恢复植株预设");
        } else {
            app->recipe = app->baseRecipe;
            notify(*app, "已恢复树种预设");
        }
        syncAllParams(*app);
        frameCamera(*app);
        app->dirty = true;
    };
    vgui_widget_on_event(btnReset, onResetPreset, &app);
    vgui_widget_on_event(btnResetPlant, onResetPreset, &app);

    app.statusLabel = vgui_widget_add(root, VGUI_LABEL, "就绪");
    vgui_widget_set_size(app.statusLabel, 1200, 22);
    vgui_widget_set_text_color(app.statusLabel, kMuted);

    refreshLibrary(app);
    vgui_list_on_activate(app.libraryList, [](vgui_widget*, vgui_item_id item, void* user) {
        selectSpecies(*static_cast<AppState*>(user), item);
    }, &app);
    vgui_list_on_select(app.libraryList, [](vgui_widget*, vgui_item_id item, int selected, void* user) {
        auto* a = static_cast<AppState*>(user);
        if (!selected || a->libraryBusy) return;
        selectSpecies(*a, item);
    }, &app);

    auto onFilter = [](vgui_widget* widget, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        int idx = 0;
        for (int i = 0; i < 5; ++i) if (app->filterButtons[i] == widget) { idx = i; break; }
        app->libraryFilter = idx;
        updateFilterChips(*app);
        if (app->nativeMode) {
            refreshLibrary(*app);
            return;
        }
        bool wasPlant = app->plantMode;
        app->plantMode = (idx == 4);
        if (app->plantMode && !wasPlant) app->plant.recipe = plantPreset(plantPresetNames().front());
        updateModePanes(*app);
        syncAllParams(*app);
        refreshLibrary(*app);
        frameCamera(*app);
        app->dirty = true;
    };
    for (int i = 0; i < 5; ++i) vgui_widget_on_event(app.filterButtons[i], onFilter, &app);
    vgui_widget_on_event(btnNative, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->nativeMode = !app->nativeMode;
        app->libraryFilter = 0;
        app->plantMode = false;
        if (app->nativeMode) {
            if (app->nativeSpecies.empty()) {
                const auto& cat = nativeSpeciesCatalog();
                std::string pick = cat.empty() ? std::string() : cat.front().name;
                for (const auto& s : cat) if (s.name == "English Oak") { pick = s.name; break; }
                if (!pick.empty()) applyNativeDefaults(*app, pick);
            } else {
                applyNativeDefaults(*app, app->nativeSpecies);
            }
        }
        vgui_widget_set_text(w, app->nativeMode ? "原生库: 开" : "原生库: 关");
        updateFilterChips(*app);
        updateModePanes(*app);
        syncAllParams(*app);
        refreshLibrary(*app);
        frameCamera(*app);
        app->dirty = true;
        notify(*app, app->nativeMode ? ("已切换到原生库: " + app->nativeSpecies) : std::string("已切回内置物种库"));
    }, &app);

    vgui_widget_on_event(btnSeed, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        uint32_t seed = static_cast<uint32_t>(SDL_GetTicks() * 2654435761u % 999983u + 1u);
        if (app->nativeMode) app->nativeSeed = seed;
        else if (app->plantMode) app->plant.recipe.seed = seed;
        else app->recipe.seed = seed;
        syncAllParams(*app);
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
        vgui_widget_set_text(w, app->showGrid ? "网格: 开" : "网格: 关");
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
            const float h = app.nativeMode ? app.nativeHeight
                : (app.plantMode ? app.plant.recipe.height : app.recipe.height);
            const bool tall = app.nativeMode ? (app.nativeKind == "tree" || app.nativeKind == "shrub")
                                             : !app.plantMode;
            const float lo = tall ? h * 0.25f : std::max(0.08f, h * 0.6f);
            const float hi = tall ? h * 8.0f : h * 14.0f;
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
        view.farPlane = std::max(400.0f, (app.nativeMode ? app.nativeHeight : app.recipe.height) * 12.0f);
        view.position = glm::vec3(eye.x, eye.y, eye.z);
        view.target = glm::vec3(app.orbitTarget.x, app.orbitTarget.y, app.orbitTarget.z);
        view.up = glm::vec3(0.0f, 1.0f, 0.0f);
        renderer.setViewportView(*viewport, view, error);
        // 原版 gM.updateWind：草本植株的 tgStrength 先乘 min(1, height*.55)，
        // 着色器内的 sway 再乘一次 min(1, height*.55)，叶颤则用缩放后的 tgStrength。
        const bool nativeTall = app.nativeKind == "tree" || app.nativeKind == "shrub";
        const float herbHeight = app.nativeMode ? (nativeTall ? 1.0f : app.nativeHeight)
                                                : app.plant.recipe.height;
        const bool herb = app.nativeMode ? !nativeTall : app.plantMode;
        const float windForce = app.windOn
            ? app.windStrength * (herb ? std::min(1.0f, herbHeight * 0.55f) : 1.0f)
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
        if (app.nativeMode) {
            std::snprintf(stats, sizeof(stats),
                "%s | 原生·%s | 种子 %u | %zu 三角形 | %.0f FPS | treegen-native",
                app.nativeSpecies.c_str(), nativeKindZh(app.nativeKind), app.nativeSeed,
                app.renderedTriangles, app.fps);
        } else {
            std::snprintf(stats, sizeof(stats),
                "%s | %s | 种子 %u | %zu 三角形 | %.0f FPS | vgui + mr",
                app.plantMode ? app.plant.recipe.name.c_str() : presetZhName(app.recipe.name),
                app.plantMode ? "植株" : formLabel(app.recipe.form),
                app.plantMode ? app.plant.recipe.seed : app.recipe.seed,
                app.renderedTriangles, app.fps);
        }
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
