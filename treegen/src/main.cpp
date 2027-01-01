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
#include "NativePathFields.h"
#include "NativeSpeciesTypes.h"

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
#include <vgui/editor/color_picker.h>
#include <vgui/vgui.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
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
#include <memory>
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

// —— 网格 LOD（原版 Tree LOD）：每级一份 CPU 侧上传网格，切换时整份上传 ——
struct LodSlot {
    mr::VegetationMesh mesh;
    size_t triangles = 0;
    bool ready = false;
};
constexpr int kLodMeshLevels = 3;          // LOD 0 / 1 / 2 网格级
constexpr int kLodLevels = 4;              // 含第 4 级「替代模型」（25 视角半球 depth impostor）
constexpr int kLodImpostor = kLodLevels - 1;
constexpr int kLodImpostorTriangles = 2;   // 面向相机的 2 三角形 quad；立体感来自 25 视角图集
// 几何密度系数：LOD0 = 完整模型；LOD1/LOD2 逐级降低木质细分（ringRes/curveRes）
// 与叶片密度（density）。原版 full 档的理论系数为 0.228 / 0.052，上游几何有
// 0.25 的细分下限与叶片下限，这里取实测可达的 0.55 / 0.27（三角面约 55% / 27%）。
// 逐树推导的 LOD detail 系数放在 AppState::lodFactors（原版 fF 按 LOD0 三角数计算）。
// 原版「Switch buffer」选项：切回更细层级所需的额外屏幕高度百分比。
constexpr float kLodHysteresisValues[8] = { 0.0f, 5.0f, 8.0f, 10.0f, 15.0f, 20.0f, 25.0f, 30.0f };
constexpr float kLodHysteresisDefault = 8.0f;

struct AppState {
    Recipe recipe = preset("European Oak");
    Recipe baseRecipe = preset("European Oak"); // 当前物种预设（生长形态/恢复预设基线）
    PlantModel plant;
    bool plantMode = false;
    // treegen-native 后端（默认）；关闭后用内置物种库（Recipe 预设）。
    bool nativeMode = true;
    std::string nativeSpecies;
    std::string nativeKind; // 上游 tg_species_kind 粗类，驱动相机/滑块范围/生长逻辑
    std::string nativeType; // 细分类型（32 类），驱动列表标签与状态栏显示
    // 当前原生配方的全部有效参数（读自 treegen-native，编辑时写回）。
    std::unordered_map<std::string, double> nativeNum;
    std::unordered_map<std::string, std::string> nativeText;
    std::unordered_map<std::string, bool> nativeHas; // 该键在当前物种配方中存在（控制行显隐）
    NativeRecipeSession* nativeSession = nullptr; // 与原生配方绑定的持久会话（切换物种时重建）
    float nativeBarkDepth = 0.016f; // 仅渲染端：树皮 POM 深度
    NativePlantData nativeData;
    bool dirty = true;
    bool windOn = true;
    bool showGrid = true;
    bool showColliders = false;
    float windStrength = 0.78f;   // 强度（原版着色器风效默认 0.78）
    float windSpeed = 1.0f;       // 速度：缩放风效时间倍率
    float windDir = 0.0f;         // 方向（度）
    float windFlutter = 1.0f;     // 叶片颤动倍率
    float windFlutterHz = 0.0f;   // 小蝶发率：颤动频率附加偏移（Hz，0=原频率）
    // —— 网格 LOD（原版 Level of detail：网格级 0..2 + 25 视角替代模型）——
    std::vector<LodSlot> lodSlots;   // 支持 LOD 时固定 kLodLevels 项；slots[0] 每次重建后就绪
    float lodFactors[kLodMeshLevels] = { 1.0f, 0.2095f, 0.0439f }; // 逐树推导（原版 fF）
    bool lodEligible = false;        // 当前模型支持多级 LOD（原生乔木/灌木、内置树种）
    int lodActive = 0;               // 自动/预览选择得到的当前层级（同时作滞回状态）
    int lodShown = -1;               // 已上传到渲染器的层级；-1 表示重建后尚未上传
    float lodScreenPct = 0.0f;       // 最近一帧投影树高（视口高度百分比）
    // 「低于」阈值（视口高度百分比），对应 LOD 1 / LOD 2 / 替代模型；逐级递减。
    int lodBelow[3] = { 59, 19, 6 };
    bool lodAuto = true;             // 自动平衡（按 LOD0 三角形数推导，同原版 fF）
    float lodHysteresis = kLodHysteresisDefault; // 切换缓冲（%）
    int lodForce = 0;                // 0 跟随相机（自动）；1..4 预览 LOD 0..2 / 替代模型
    vgui_widget* lodPreviewBtns[kLodLevels]{}; // 预览列按钮
    vgui_widget* lodTriLabels[kLodLevels]{};   // 三角形列标签
    vgui_widget* lodBelowEdits[3]{};           // 低于列数值框（LOD1/LOD2/替代模型）
    vgui_widget* lodBalanceBtn = nullptr;      // 自动平衡
    vgui_widget* lodFollowBtn = nullptr;       // 跟随相机
    int lodUiBtn[kLodLevels] = { -1, -1, -1, -1 };
    long long lodUiTri[kLodLevels] = { -1, -1, -1, -1 };
    int lodUiBelow[3] = { -1, -1, -1 };
    int lodUiFollow = -1;
    float detailLevel = 1.0f;
    float time = 0.0f;
    float fps = 60.0f;
    size_t renderedTriangles = 0;
    std::string status = "就绪";
    std::string leafDir;
    std::string plantDir;
    Vec3 orbitTarget{ 0.0f, 8.0f, 0.0f };
    float orbitYaw = 0.62f, orbitPitch = 0.14f, orbitDistance = 30.0f;
    int libraryFilter = 0; // 0 全部 1 乔木 2 灌木 3 花草 4 林下 5 内置
    std::string searchQuery;
    std::vector<std::string> visibleNames;
    std::vector<std::string> visibleKinds; // 与 visibleNames 一一对应（原生物种细分类型 / 内置条目类别）
    std::vector<uint8_t> visibleSrc;       // 与 visibleNames 一一对应：0 原生 1 内置树种 2 内置植株
    bool libraryBusy = false; // 刷新列表时忽略 vgui 触发的选择通知
    bool cameraDrag = false;
    int dragButton = 1;
    float dragLastX = 0.0f, dragLastY = 0.0f;
    // vgui widgets
    vgui_context* ui = nullptr;
    vgui_widget* filterButtons[6]{};
    vgui_widget* libraryList = nullptr;
    vgui_widget* searchEdit = nullptr;
    vgui_widget* viewportWidget = nullptr;
    vgui_widget* statusLabel = nullptr;
    vgui_widget* statsLabel = nullptr;
    vgui_widget* tabs = nullptr;           // 形状/材质页签（切语言需重设标题）
    vgui_item_id shapeTab = 0, matTab = 0, windTab = 0, lodTab = 0;
    vgui_widget* btnLang = nullptr;        // 语言下拉按钮（当前语言 + ▼）
    vgui_widget* langMenu = nullptr;       // 语言下拉菜单（简体中文 / English）
    vgui_widget* footerWind = nullptr;     // 底栏开关（文本组合，切语言需重设）
    vgui_widget* footerGrid = nullptr;
    vgui_widget* footerFrame = nullptr;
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

// —— i18n：加载 assets/i18n/{zh-CN,en}.json，接入 vgui 内置的文本 key 绑定机制 ——
// key 一律使用界面源中文串。vgui_context_translate() 缺 key 时回退 "en" 表、最后
// 原样返回 key，因此漏翻译只会显示中文原文，不会显示裸 key 或崩溃。
// vgui_widget_set_text_key() 绑定的控件会在 set_language() 时自动重刷文本；
// 组合文本（分节标题/下拉按钮/状态栏等）由 applyLanguageTexts() 手动重刷。
static vgui_context* gI18nCtx = nullptr;

// 选项值/物种名的中文表：key 为英文名（原生库返回值），zh 模式显示中文，en 模式显示原文
static std::unordered_map<std::string, std::string> gSpeciesZh;
static std::unordered_map<std::string, std::string> gOptZh;

static bool i18nEn() {
    return gI18nCtx && std::string_view(vgui_context_get_language(gI18nCtx)) == "en";
}

static const char* tr(const char* key) {
    if (!gI18nCtx) return key;
    // 中文模式下，参数下拉的英文选项值（balanced/native/oak…）先查选项中文表；
    // 普通界面 key 均为中文串，不会命中，直接走 vgui 翻译链。
    if (!i18nEn()) {
        static const std::string kNotFound;
        auto it = gOptZh.find(key);
        if (it != gOptZh.end()) return it->second.c_str();
    }
    return vgui_context_translate(gI18nCtx, key);
}
static std::string tr(const std::string& key) { return tr(key.c_str()); }

static std::string trSub(std::string s, size_t idx, const std::string& v) {
    const std::string tok = "%" + std::to_string(idx);
    const size_t pos = s.find(tok);
    if (pos == std::string::npos) return s;
    return s.substr(0, pos) + v + s.substr(pos + tok.size());
}
template <typename... Args>
static std::string trf(const char* key, const Args&... args) {
    std::string s = tr(key);
    size_t i = 0;
    ((s = trSub(std::move(s), ++i, std::string(args))), ...);
    return s;
}

static std::string systemLanguage() {
#ifdef _WIN32
    // 中文系统默认简体中文，其余默认英文
    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE) return "zh-CN";
    return "en";
#else
    return "en";
#endif
}

static std::string findI18nDir(const std::string& exeDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> candidates{ fs::path(exeDir) / "i18n" };
    fs::path dir = fs::weakly_canonical(fs::path(exeDir), ec);
    for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
        const fs::path parent = depth == 0 ? dir : dir.parent_path();
        if (parent.empty()) break;
        candidates.push_back(parent / "i18n");
        candidates.push_back(parent / "treegen" / "assets" / "i18n");
        dir = parent;
    }
    for (const fs::path& p : candidates) {
        if (fs::exists(p / "zh-CN.json", ec))
            return fs::weakly_canonical(p, ec).generic_string();
    }
    return {};
}

static std::string loadI18n(vgui_context* ui, const std::string& dir) {
    gI18nCtx = ui;
    namespace fs = std::filesystem;
    auto registerTable = [&](const char* lang, const fs::path& file) {
        std::error_code ec;
        if (!fs::exists(file, ec)) return;
        try {
            std::ifstream in(file, std::ios::binary);
            if (!in) return;
            nlohmann::json j = nlohmann::json::parse(in);
            if (!j.is_object()) return;
            for (auto it = j.begin(); it != j.end(); ++it) {
                if (!it.value().is_string()) continue;
                const std::string text = it.value().get<std::string>();
                vgui_context_set_string(ui, lang, it.key().c_str(), text.c_str());
            }
        } catch (const std::exception& e) {
            std::cerr << "i18n load failed: " << file.generic_string() << ": " << e.what() << "\n";
        }
    };
    registerTable("zh-CN", fs::path(dir) / "zh-CN.json");
    registerTable("en", fs::path(dir) / "en.json");
    // 附加表：物种英文名→中文（列表/状态栏/搜索索引用）、参数选项值→中文（下拉框显示用）
    auto loadMap = [](const fs::path& file, std::unordered_map<std::string, std::string>& dst) {
        std::error_code ec;
        if (!fs::exists(file, ec)) return;
        try {
            std::ifstream in(file, std::ios::binary);
            if (!in) return;
            nlohmann::json j = nlohmann::json::parse(in);
            if (!j.is_object()) return;
            for (auto it = j.begin(); it != j.end(); ++it)
                if (it.value().is_string()) dst[it.key()] = it.value().get<std::string>();
        } catch (const std::exception& e) {
            std::cerr << "i18n map load failed: " << file.generic_string() << ": " << e.what() << "\n";
        }
    };
    loadMap(fs::path(dir) / "species-zh.json", gSpeciesZh);
    loadMap(fs::path(dir) / "options-zh.json", gOptZh);
    std::cerr << "i18n maps: species=" << gSpeciesZh.size() << " options=" << gOptZh.size() << "\n";
    const std::string lang = systemLanguage();
    vgui_context_set_language(ui, lang.c_str());
    return lang;
}

// 内置预设英文名 → 中文名（原始映射，搜索索引始终用它保证中文可检索）。
// 内置映射未命中时回退到全量物种中文表（species-zh.json，覆盖 2137 个原生物种）。
static const char* presetZhRaw(const std::string& name) {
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
    auto it = gSpeciesZh.find(name);
    if (it != gSpeciesZh.end()) return it->second.c_str();
    return name.c_str();
}

// 展示用预设名：英文模式直接显示英文名，中文模式显示中文映射
static const char* presetZhName(const std::string& name) {
    if (i18nEn()) return name.c_str();
    return presetZhRaw(name);
}

static const char* formLabel(TreeForm f) {
    switch (f) {
    case TreeForm::Broadleaf: return tr("阔叶");
    case TreeForm::Conifer: return tr("针叶");
    case TreeForm::Shrub: return tr("灌木");
    }
    return tr("阔叶");
}

static std::string lowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// —— treegen-native 全参数表（对应原生 recipe.cpp 的可写字段）——
enum class NKind : uint8_t { Num, Int, Color, Choice, ChoiceNum, Flag, Text };
struct NativeParamDef {
    std::string key;
    std::string label;
    std::string group;
    NKind kind = NKind::Num;
    float lo = 0.0f, hi = 1.0f, step = 0.01f;
    bool noSlider = false;
    const char* unit = nullptr;
    std::vector<std::string> options;
};

static const std::vector<NativeParamDef>& nativeParamDefs() {
    static const std::vector<NativeParamDef> defs = [] {
        std::vector<NativeParamDef> d;
        auto num = [&d](const char* key, const char* label, const char* group, float lo, float hi, float step,
                        const char* unit = nullptr, bool noSlider = false) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::Num;
            p.lo = lo; p.hi = hi; p.step = step; p.unit = unit; p.noSlider = noSlider;
            d.push_back(std::move(p));
        };
        auto integer = [&d](const char* key, const char* label, const char* group, float lo, float hi) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::Int;
            p.lo = lo; p.hi = hi; p.step = 1.0f;
            d.push_back(std::move(p));
        };
        auto choice = [&d](const char* key, const char* label, const char* group, std::vector<std::string> opts) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::Choice;
            p.options = std::move(opts);
            d.push_back(std::move(p));
        };
        auto choiceNum = [&d](const char* key, const char* label, const char* group, std::vector<std::string> opts) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::ChoiceNum;
            p.options = std::move(opts);
            d.push_back(std::move(p));
        };
        auto color = [&d](const char* key, const char* label, const char* group) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::Color;
            d.push_back(std::move(p));
        };
        auto flag = [&d](const char* key, const char* label, const char* group) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::Flag;
            d.push_back(std::move(p));
        };
        auto text = [&d](const char* key, const char* label, const char* group) {
            NativeParamDef p; p.key = key; p.label = label; p.group = group; p.kind = NKind::Text;
            d.push_back(std::move(p));
        };

        // —— 形状页 ——
        const char* gBasic = "基础";
        const char* gTrunk = "树干";
        const char* gBranch = "树枝";
        const char* gCrown = "叶与树冠";
        const char* gLeaf = "叶片形状";
        const char* gOrgan = "花与果";
        const char* gHerb = "百草与蕨竹";
        const char* gMatLeaf = "叶片与花果";
        const char* gBark = "树皮";
        const char* gMap = "贴图与渲染";
        const char* gRock = "岩石材质";

        integer("seed", "种子", gBasic, 0.0f, 999999.0f); d.back().noSlider = true; d.back().step = 1.0f;
        num("height", "高度", gBasic, 0.002f, 100.0f, 0.01f, "m");
        choice("detail", "网格细节", gBasic, { "balanced", "closeup" });
        choice("habit", "生长形态", gBasic, { "natural", "sapling", "old", "windswept", "winter", "dead", "charred",
            "lightning", "storm", "snow", "moss", "pollarded", "pruned", "uprooted", "compact", "spreading", "sparse",
            "hedge", "fountain", "columnar", "vase", "prostrate", "layered", "cushion", "short", "lush", "dry",
            "seeded", "unfurling", "young", "ripe", "buds", "peak", "faded" });
        choice("variant", "变体", gBasic, { "natural", "windswept", "compact", "spreading", "lush", "sparse", "short",
            "dry", "seeded", "unfurling", "young", "ripe", "buds", "peak", "faded", "hedge", "fractured", "polished", "worn" });
        choice("heightMode", "高度模式", gBasic, { "natural", "legacy" });

        // —— 立地环境：土壤/地形/降水/阳光/肥力/光向，默认值即上游的“通常立地”，不改变原有生长 ——
        const char* gSite = "立地环境";
        choice("soil", "土壤", gSite, { "loam", "sand", "clay", "gravel", "litter", "mud" });
        choice("terrain", "地形", gSite, { "level", "slope", "mound", "hollow" });
        num("water", "降水/周", gSite, 0.0f, 300.0f, 1.0f, "mm");
        num("sun", "阳光", gSite, 0.0f, 1.0f, 0.01f);
        num("fertility", "土壤肥力", gSite, 0.0f, 1.0f, 0.01f);
        num("lightAngle", "光线方向", gSite, 0.0f, 360.0f, 1.0f, "°");

        num("radius", "基部半径", gTrunk, 0.002f, 2.5f, 0.01f, "m");
        num("lean", "倾斜", gTrunk, -1.0f, 1.0f, 0.01f);
        num("bend", "弯曲", gTrunk, 0.0f, 2.0f, 0.01f);
        num("flare", "根颈外扩", gTrunk, 0.0f, 2.5f, 0.01f);
        num("surfaceRoots", "地表根头", gTrunk, 0.0f, 1.0f, 0.01f);
        num("trunkNoise", "主干噪声", gTrunk, 0.0f, 2.0f, 0.01f);
        num("trunkNoiseScale", "噪声比例", gTrunk, 0.25f, 8.0f, 0.01f);
        num("trunkSmooth", "路径平滑", gTrunk, 0.0f, 1.0f, 0.01f);
        num("irregularity", "不规则度", gTrunk, 0.0f, 2.0f, 0.01f);
        num("curveRes", "沿曲线细分", gTrunk, 0.25f, 2.0f, 0.01f);
        num("ringRes", "环向细分", gTrunk, 0.25f, 2.0f, 0.01f);
        num("tipRadius", "末梢半径", gTrunk, 0.01f, 0.5f, 0.001f, "m");

        integer("branches", "树枝数", gBranch, 1.0f, 56.0f);
        integer("forks", "每枝分叉", gBranch, 1.0f, 10.0f);
        num("start", "冠层起始", gBranch, 0.02f, 0.85f, 0.01f);
        num("spread", "冠幅", gBranch, 0.05f, 2.5f, 0.01f);
        num("lift", "主枝上扬", gBranch, 0.0f, 1.5f, 0.01f);
        num("twist", "扭转", gBranch, 0.0f, 2.0f, 0.01f);
        num("droop", "枝梢下垂", gBranch, 0.0f, 2.0f, 0.01f);

        num("density", "叶密度", gCrown, 0.0f, 1.8f, 0.01f);
        num("leafSize", "叶尺寸", gCrown, 0.04f, 0.8f, 0.01f);
        num("variation", "变化", gCrown, 0.0f, 1.0f, 0.01f);
        num("veins", "叶脉", gCrown, 0.0f, 1.0f, 0.01f);
        num("spots", "斑点", gCrown, 0.0f, 1.0f, 0.01f);

        choice("shape", "叶形", gLeaf, { "oak", "maple", "needle", "oval", "pine", "lance", "frond", "compound", "bloom",
            "palmate", "fan", "scale", "sword", "flame", "redbud", "round", "pleated", "star", "magnolia", "floss",
            "raceme", "brush", "silk", "tulip", "fern", "wattle", "firebush", "succulent", "paddle", "seagrape",
            "rhododendron", "apple", "citrus" });
        text("leafSource", "叶形来源", gLeaf);
        num("leafWidth", "叶宽", gLeaf, 0.03f, 0.86f, 0.01f);
        num("leafBend", "叶片弯曲", gLeaf, 0.0f, 0.36f, 0.01f);
        integer("leafRibs", "叶脉数", gLeaf, 2.0f, 36.0f);
        integer("leafTeeth", "叶齿数", gLeaf, 0.0f, 42.0f);
        integer("leafLobes", "裂片数", gLeaf, 3.0f, 11.0f);
        num("lobeDepth", "裂深", gLeaf, 0.06f, 0.88f, 0.01f);
        integer("leafPairs", "叶脉对数", gLeaf, 1.0f, 24.0f);
        integer("pinnae", "羽片数", gLeaf, 0.0f, 16.0f);
        integer("leafFingers", "裂指数", gLeaf, 3.0f, 35.0f);
        integer("needleBundle", "针叶束数", gLeaf, 1.0f, 8.0f);
        num("needleRise", "针叶上扬", gLeaf, 0.05f, 0.8f, 0.01f);
        integer("scaleRows", "鳞叶行数", gLeaf, 4.0f, 20.0f);
        choice("leafForm", "叶形样式", gLeaf, { "native", "ellipse", "ovate", "obovate", "lance", "strap", "oblong",
            "diamond", "triangle", "pointed", "elm", "chestnut", "cordate", "fiddle", "mitten", "lobed", "bilobed", "spoon" });
        choice("margin", "叶缘", gLeaf, { "native", "entire", "serrate", "double", "scalloped", "spiny", "wavy" });
        num("toothDepth", "齿深", gLeaf, 0.0f, 0.23f, 0.001f);
        num("asymmetry", "不对称", gLeaf, -0.23f, 0.23f, 0.001f);
        num("apex", "叶尖", gLeaf, 0.0f, 0.44f, 0.001f);
        num("basalNotch", "基部凹", gLeaf, 0.0f, 0.3f, 0.001f);
        num("splitTip", "叶尖裂", gLeaf, 0.0f, 0.46f, 0.001f);
        num("taper", "渐尖", gLeaf, -0.65f, 0.65f, 0.001f);
        choice("venation", "脉序", gLeaf, { "native", "pinnate", "palmate", "parallel", "arcuate", "marginal", "forked" });
        num("veinWidth", "脉宽", gLeaf, 0.35f, 2.5f, 0.01f);
        choice("arrangement", "叶序", gLeaf, { "native", "alternate", "opposite", "whorled", "spiral" });
        integer("whorlSize", "轮生数", gLeaf, 3.0f, 14.0f);
        num("leafSpacing", "叶间距", gLeaf, 0.55f, 1.8f, 0.01f);
        choice("terminalLeaf", "顶叶", gLeaf, { "native", "present", "absent" });
        num("leafCurl", "叶片卷曲", gLeaf, -0.4f, 0.45f, 0.001f);
        num("leafTwist", "叶片扭转", gLeaf, -1.0f, 1.0f, 0.01f);
        num("leafFold", "叶片折叠", gLeaf, -0.45f, 0.65f, 0.01f);
        num("leafCup", "叶片杯状", gLeaf, -0.45f, 0.55f, 0.01f);
        num("leafAge", "叶片年龄", gLeaf, 0.0f, 1.0f, 0.01f);

        choice("organ", "器官类型", gOrgan, { "native", "none", "flower", "fruit", "cone" });
        num("organDensity", "花果密度", gOrgan, 0.0f, 0.8f, 0.01f);
        num("organSize", "花果尺寸", gOrgan, 0.3f, 2.0f, 0.01f);
        num("bloom", "开花占比", gOrgan, 0.0f, 1.0f, 0.01f);
        num("fruit", "结果密度", gOrgan, 0.0f, 1.0f, 0.01f);

        integer("stemCount", "茎数", gHerb, 1.0f, 30.0f);
        num("stemThickness", "茎粗", gHerb, 0.005f, 0.5f, 0.001f, "m");
        integer("branchCount", "分枝数", gHerb, 1.0f, 60.0f);
        integer("subBranches", "次分枝", gHerb, 0.0f, 12.0f);
        integer("bladeCount", "叶片数", gHerb, 1.0f, 40.0f);
        num("bladeScale", "叶片比例", gHerb, 0.2f, 3.0f, 0.01f);
        num("coastalExposure", "海岸暴露", gHerb, 0.0f, 1.0f, 0.01f);
        num("windAngle", "风角", gHerb, 0.0f, 360.0f, 1.0f, "°");
        num("frondWidth", "蕨叶宽", gHerb, 0.4f, 1.6f, 0.01f);
        num("frondArch", "蕨叶拱度", gHerb, 0.3f, 1.5f, 0.01f);
        num("unfurl", "展开度", gHerb, 0.0f, 1.0f, 0.01f);
        choice("planes", "卡片平面", gHerb, { "flat", "cross", "star", "hash" });
        flag("prairieMesh", "草地网格", gHerb);
        flag("sterile", "不育无花", gHerb);
        flag("arching", "拱形", gHerb);

        // —— 材质页 ——
        color("leaf", "叶片颜色", gMatLeaf);
        color("tips", "新梢颜色", gMatLeaf);
        num("autumn", "秋季进展", gMatLeaf, 0.0f, 1.0f, 0.01f);
        color("autumnColour", "后期颜色", gMatLeaf);
        color("underside", "叶背颜色", gMatLeaf);
        num("undersideMix", "叶背混合", gMatLeaf, 0.0f, 1.0f, 0.01f);
        num("transmission", "透光强度", gMatLeaf, 0.0f, 3.0f, 0.01f);
        num("leafOpacity", "叶片不透明度", gMatLeaf, 0.0f, 1.0f, 0.01f);
        num("leafRoughness", "叶片粗糙度", gMatLeaf, 0.08f, 1.0f, 0.01f);
        color("organColour", "花果颜色", gMatLeaf);

        color("bark", "基础颜色", gBark);
        color("youngBark", "嫩树皮", gBark);
        choice("barkType", "树皮样式", gBark, { "furrowed", "paper", "plate", "mottled", "ringed", "fine", "rainbow",
            "ironbark", "stringybark", "box", "block", "diamond", "cork", "shaggy", "ribbon", "scroll", "smooth",
            "lenticel", "satin", "spotted", "scribbly", "lace", "scaly", "fibrous", "reticulate" });
        text("barkSource", "树皮来源", gBark);
        num("barkScale", "树皮缩放", gBark, 0.45f, 2.5f, 0.01f);
        num("ridges", "树皮凹凸", gBark, 0.1f, 2.0f, 0.01f);
        num("roughness", "树皮粗糙度", gBark, 0.12f, 1.0f, 0.01f);
        num("grooveScale", "图案缩放", gBark, 0.4f, 2.5f, 0.01f);
        num("grooveDepth", "沟槽深度", gBark, 0.0f, 2.0f, 0.01f);
        num("grainLean", "纹理倾斜", gBark, -0.5f, 0.5f, 0.01f);
        num("peelLift", "剥落翘起", gBark, 0.0f, 1.5f, 0.01f);
        num("peelAmount", "剥落量", gBark, 0.0f, 1.0f, 0.01f);
        num("weathering", "风化", gBark, 0.0f, 1.0f, 0.01f);
        num("lichen", "地衣", gBark, 0.0f, 1.0f, 0.01f);
        num("scars", "枝疤", gBark, 0.0f, 1.0f, 0.01f);
        num("barkTransition", "树皮过渡", gBark, 0.04f, 1.0f, 0.01f);
        num("twigSmooth", "细枝平滑", gBark, 0.0f, 1.0f, 0.01f);

        choiceNum("resolution", "贴图分辨率", gMap, { "128", "256", "512", "1024", "2048", "4096" });
        choiceNum("barkResolution", "树皮分辨率", gMap, { "0", "256", "512", "1024", "2048", "4096" });

        choice("pattern", "岩石纹理", gRock, { "strata", "karst", "granite", "slate", "column", "folds", "lava", "clasts",
            "marble", "iron", "pumice", "glass", "schist", "river", "quartz", "chert", "flint", "diorite", "serpentine" });
        color("matrix", "基质颜色", gRock);
        color("mineral", "矿物颜色", gRock);
        num("width", "宽", gRock, 0.3f, 6.0f, 0.01f, "m");
        num("depth", "深", gRock, 0.3f, 6.0f, 0.01f, "m");
        num("roundness", "圆度", gRock, 0.0f, 1.0f, 0.01f);
        num("fractures", "裂隙", gRock, 0.0f, 1.0f, 0.01f);
        num("layers", "层理", gRock, 0.0f, 1.0f, 0.01f);
        num("pores", "孔隙", gRock, 0.0f, 1.0f, 0.01f);
        num("grain", "颗粒", gRock, 0.3f, 3.0f, 0.01f);
        num("relief", "浮雕起伏", gRock, 0.0f, 2.0f, 0.01f);

        return d;
    }();
    return defs;
}

static const std::vector<std::string>& nativeNumberKeys() {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> v;
        for (const auto& d : nativeParamDefs())
            if (d.kind == NKind::Num || d.kind == NKind::Int || d.kind == NKind::Flag || d.kind == NKind::ChoiceNum)
                v.push_back(d.key);
        return v;
    }();
    return keys;
}
static const std::vector<std::string>& nativeTextKeys() {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> v;
        for (const auto& d : nativeParamDefs())
            if (d.kind == NKind::Color || d.kind == NKind::Choice || d.kind == NKind::Text) v.push_back(d.key);
        return v;
    }();
    return keys;
}

static bool parseHexColor(const char* text, Vec3& out);

static double nativeNumVal(const AppState& app, const std::string& key, double fallback = 0.0) {
    auto it = app.nativeNum.find(key);
    return it == app.nativeNum.end() ? fallback : it->second;
}
static std::string nativeTextVal(const AppState& app, const std::string& key) {
    auto it = app.nativeText.find(key);
    return it == app.nativeText.end() ? std::string() : it->second;
}
static float nativeHeightOf(const AppState& app) {
    return static_cast<float>(std::max(0.002, nativeNumVal(app, "height", 10.0)));
}
static uint32_t nativeSeedOf(const AppState& app) {
    return static_cast<uint32_t>(std::lround(std::clamp(nativeNumVal(app, "seed", 1.0), 0.0, 999999.0)));
}
static bool nativeHasKey(const AppState& app, const std::string& key) {
    // 上游按 asset/plantKind 分派到 growTree/growPatch/growNature/growRock 四条路径，
    // 每条路径只读取 Recipe 的部分字段；不在当前路径白名单中的键改了也不会生效。
    if (!treegen::nativePathAllows(treegen::nativePathOf(app.nativeKind), key)) return false;
    // fruit / bloom（fork 新增的游戏阶段参数）只对浆果类有意义：结果点集中在 nature/edible.cpp
    if (key == "fruit" || key == "bloom") return app.nativeType == "berry";
    auto it = app.nativeHas.find(key);
    return it != app.nativeHas.end() && it->second;
}

static void refreshNativeState(AppState& app) {
    NativeRecipeState st;
    std::string err;
    if (!nativeSessionReadAll(app.nativeSession, nativeNumberKeys(), nativeTextKeys(), st, err)) {
        notify(app, trf("原生配方读取失败: %1", err));
        return;
    }
    app.nativeNum.clear();
    app.nativeText.clear();
    app.nativeHas.clear();
    for (const auto& [k, v] : st.numbers) { app.nativeNum[k] = v; app.nativeHas[k] = true; }
    for (const auto& [k, v] : st.texts) { app.nativeText[k] = v; app.nativeHas[k] = true; }
}

static std::string colorHex(const Vec3& c) {
    auto byte = [](float x) { return static_cast<int>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", byte(c.x), byte(c.y), byte(c.z));
    return buf;
}

// 全量 2137 个物种的细分类型中文标签，来源见 NativeSpeciesTypes.h
// 细分类型显示名：key 即中文标签，en 表提供英文翻译（缺 key 时回显中文）
static const char* nativeTypeZh(const std::string& type) {
    if (type == "tree") return tr("乔木");
    if (type == "shrub") return tr("灌木");
    if (type == "flower") return tr("花卉");
    if (type == "fern") return tr("蕨类");
    if (type == "crop") return tr("作物");
    if (type == "grass") return tr("草类");
    if (type == "rock") return tr("岩石");
    if (type == "herb") return tr("草本");
    if (type == "succulent") return tr("多肉");
    if (type == "epiphyte") return tr("附生");
    if (type == "tropical") return tr("热带");
    if (type == "aquatic") return tr("水生");
    if (type == "cactus") return tr("仙人掌");
    if (type == "fungus") return tr("真菌");
    if (type == "debris") return tr("枯落物");
    if (type == "scrub") return tr("灌丛");
    if (type == "bamboo") return tr("竹类");
    if (type == "marsh") return tr("沼泽");
    if (type == "climber") return tr("藤本");
    if (type == "berry") return tr("浆果");
    if (type == "shore") return tr("滨岸");
    if (type == "reef") return tr("礁栖");
    if (type == "plantation") return tr("栽培");
    if (type == "ornamental") return tr("观赏");
    if (type == "carnivorous") return tr("食虫");
    if (type == "moss") return tr("苔藓");
    if (type == "landscaping") return tr("园林");
    if (type == "marine") return tr("海洋");
    if (type == "lichen") return tr("地衣");
    if (type == "broadleaf") return tr("阔叶树");
    if (type == "conifer") return tr("针叶树");
    if (type == "liverwort") return tr("苔类");
    return tr("植物");
}

// 中文搜索别名：覆盖全部细分类型；nature 下的类型都带「自然物 自然」以便整体检索
static const char* nativeTypeAliases(const std::string& type) {
    if (type == "tree" || type == "broadleaf" || type == "conifer")
        return "乔木 树木 树 阔叶 针叶";
    if (type == "shrub") return "灌木";
    if (type == "flower") return "花卉 花 花草";
    if (type == "fern") return "蕨类 蕨 花草";
    if (type == "crop") return "作物 农作物 花草";
    if (type == "grass") return "草类 草 花草";
    if (type == "rock") return "岩石 石头 石块";
    if (type == "herb") return "草本 草药 花草 自然物 自然";
    if (type == "succulent") return "多肉 多肉植物 自然物 自然";
    if (type == "epiphyte") return "附生 附生植物 自然物 自然";
    if (type == "tropical") return "热带 热带植物 自然物 自然";
    if (type == "aquatic") return "水生 水草 水域 自然物 自然";
    if (type == "cactus") return "仙人掌 仙人球 自然物 自然";
    if (type == "fungus") return "真菌 蘑菇 菌类 自然物 自然";
    if (type == "debris") return "枯落物 枯木 倒木 落叶 树枝 松果 自然物 自然";
    if (type == "scrub") return "灌丛 灌木 自然物 自然";
    if (type == "bamboo") return "竹类 竹子 竹 自然物 自然";
    if (type == "marsh") return "沼泽 湿地 自然物 自然";
    if (type == "climber") return "藤本 藤蔓 攀援 自然物 自然";
    if (type == "berry") return "浆果 果实 自然物 自然";
    if (type == "shore") return "滨岸 海岸 沙滩 自然物 自然";
    if (type == "reef") return "礁栖 珊瑚 珊瑚礁 自然物 自然";
    if (type == "plantation") return "栽培 种植 经济作物 自然物 自然";
    if (type == "ornamental") return "观赏 园艺 自然物 自然";
    if (type == "carnivorous") return "食虫 食虫植物 自然物 自然";
    if (type == "moss") return "苔藓 苔 自然物 自然";
    if (type == "landscaping") return "园林 景观 草坪 自然物 自然";
    if (type == "marine") return "海洋 海藻 海草 自然物 自然";
    if (type == "lichen") return "地衣 自然物 自然";
    if (type == "liverwort") return "苔类 地钱 苔藓 自然物 自然";
    return "植物";
}

static void frameCamera(AppState& app) {
    if (app.nativeMode) {
        const float h = std::max(nativeHeightOf(app), 0.05f);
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
    const glm::vec4& underside, const glm::vec4& material, float height,
    const Mesh& cutWood = Mesh{}, const std::vector<uint8_t>& cutTex = {},
    int cutW = 0, int cutH = 0, bool woodLeafAtlas = false) {
    mr::VegetationMesh out;
    auto append = [&out](const Mesh& m, bool leaf, bool bark, bool useLeaf, bool useCut) {
        if (m.indices.empty()) return;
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
        out.draws.push_back({ indexOffset, static_cast<uint32_t>(m.indices.size()), leaf, bark, useLeaf, useCut });
    };
    // 草本植株没有树皮：没给树皮贴图但给了植株图集时，茎管（wood）采样图集
    append(wood, false, !barkTex.empty(), woodLeafAtlas && !leafTex.empty(), false);
    append(cutWood, false, false, false, true);
    append(foliage, true, false, !leafTex.empty(), false);
    out.barkTex = barkTex;
    out.barkAuxTex = barkAuxTex;
    out.barkHeightTex = barkHeightTex;
    out.barkWidth = static_cast<uint32_t>(barkW);
    out.barkHeight = static_cast<uint32_t>(barkH);
    out.leafTex = leafTex;
    out.leafWidth = static_cast<uint32_t>(leafW);
    out.leafHeight = static_cast<uint32_t>(leafH);
    out.cutTex = cutTex;
    out.cutWidth = static_cast<uint32_t>(cutW);
    out.cutHeight = static_cast<uint32_t>(cutH);
    out.underside = underside;
    out.material = material;
    out.height = height;
    return out;
}

// 把原生树生成器给出的逐枝干网格（first/rows/cols/level）挂到植被网格上，供 LOD 重采样按
// 原版 oF 的层级保底规则缩减；非原生路径没有该元数据时重采样退回索引流解析。
static void attachWoodGrids(mr::VegetationMesh& vm, const NativePlantData& data) {
    vm.grids.reserve(data.woodGrids.size());
    for (const auto& g : data.woodGrids)
        vm.grids.push_back({ g.first, g.rows, g.cols, g.level });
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

// —— 网格 LOD（原版 Level of detail / fF + pF）——
// 阈值是「视口高度百分比」（原版 mF.update 的 c = h*scale*50*proj[5]/dist）。
// pF：按投影树高在降序阈值间切档；滞回只作用于回到更细层级，避免阈值附近抖动。
static int lodPickLevel(const float* thresholds, int thresholdCount, float hysteresisPct,
                        float screenPct, int current) {
    int level = std::clamp(current, 0, thresholdCount);
    while (level < thresholdCount && screenPct < thresholds[level]) ++level;
    while (level > 0 && screenPct >= thresholds[level - 1] * (1.0f + hysteresisPct / 100.0f)) --level;
    return level;
}

// 原版 fF：l = clamp((LOD0 三角形数 / 1e5)^0.22, 0.7, 1.35)，
// 自动阈值 e = 58*l、t = 6：阈值[i] = round(e * (t/e)^(i/(c-1))) = [round(58l), round(sqrt(58l*6)), 6]。
// full 预设 d = clamp(.052/l, .025, .09)，网格级 factor = sqrt(d) / d。
static float lodScaleFromTriangles(int tris0) {
    return std::clamp(std::pow(std::max(tris0, 1) / 100000.0f, 0.22f), 0.7f, 1.35f);
}
static void lodComputeFactors(int tris0, float out[kLodMeshLevels]) {
    const float d = std::clamp(0.052f / lodScaleFromTriangles(tris0), 0.025f, 0.09f);
    out[0] = 1.0f;
    out[1] = std::sqrt(d);
    out[2] = d;
}
static void lodComputeAuto(const AppState& app, int out[3]) {
    const int tris = app.lodSlots.empty() ? 1 : static_cast<int>(app.lodSlots[0].triangles);
    const float e = 58.0f * lodScaleFromTriangles(tris);
    out[0] = static_cast<int>(std::lround(e));
    out[1] = static_cast<int>(std::lround(std::sqrt(e * 6.0f)));
    out[2] = 6;
}

// 原版 oF / cF 风格的网格重采样：把 LOD0 的规则 quad 网格按 factor 缩减环段与叶片卡片密度。
// 树皮优先使用树生成器给出的逐枝干网格元数据（VegetationMesh::grids 的 first/rows/cols/level），
// 按原版 E/D 保底（主干 9/8、主枝与根 3/5、分叉与梢 1/3）与 factor<0.03 丢梢规则；没有元数据时
// 退化为从索引流切出 (rows+1)x(cols+1) quad 块并按出现顺序估计层级。叶片卡片从索引流解析。
struct LodGridBlock {
    uint32_t base = 0;
    int rows = 0;
    int cols = 0;
};

static std::vector<LodGridBlock> lodParseBlocks(const mr::VegetationMesh& src,
                                                uint32_t begin, uint32_t end) {
    std::vector<LodGridBlock> out;
    const auto& idx = src.indices;
    uint32_t i = begin;
    while (i + 5 < end) {
        const uint32_t a = idx[i], b = idx[i + 1], c = idx[i + 2], d = idx[i + 5];
        if (!(b == a + 1 && c == d + 1 && d > a + 1)) { i += 3; continue; }
        const int cols = static_cast<int>(d - a - 1);
        LodGridBlock cur{ a, 1, cols };
        uint32_t rowStart = a;
        uint32_t expect = a + 1; // next quad in the same row
        int colInRow = 1;
        i += 6;
        while (i + 5 < end) {
            const uint32_t na = idx[i], nb = idx[i + 1], nc = idx[i + 2], nd = idx[i + 5];
            if (!(nb == na + 1 && nc == nd + 1 && nd > na + 1)) break;
            const int ncols = static_cast<int>(nd - na - 1);
            if (ncols != cols) break;
            if (na == expect) {
                ++colInRow;
                expect = na + 1;
                i += 6;
            } else if (colInRow == cols &&
                       na == rowStart + static_cast<uint32_t>(cols) + 1) {
                ++cur.rows;
                rowStart = na;
                colInRow = 1;
                expect = na + 1;
                i += 6;
            } else break;
        }
        out.push_back(cur);
    }
    return out;
}

static mr::VegetationVertex lodSampleVertex(const mr::VegetationMesh& src,
                                            uint32_t base, int rows, int cols,
                                            float fi, float fj) {
    const float x = std::clamp(fi, 0.0f, static_cast<float>(rows));
    const float y = std::clamp(fj, 0.0f, static_cast<float>(cols));
    const int i0 = static_cast<int>(x), j0 = static_cast<int>(y);
    const int i1 = std::min(rows, i0 + 1), j1 = std::min(cols, j0 + 1);
    const float tx = x - static_cast<float>(i0), ty = y - static_cast<float>(j0);
    const uint32_t p00 = base + static_cast<uint32_t>(i0 * (cols + 1) + j0);
    const uint32_t p01 = base + static_cast<uint32_t>(i0 * (cols + 1) + j1);
    const uint32_t p10 = base + static_cast<uint32_t>(i1 * (cols + 1) + j0);
    const uint32_t p11 = base + static_cast<uint32_t>(i1 * (cols + 1) + j1);
    auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    auto lerpVec3 = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
        return glm::mix(glm::mix(a, b, ty), glm::mix(c, d, ty), tx);
    };
    auto lerpVec4 = [&](glm::vec4 a, glm::vec4 b, glm::vec4 c, glm::vec4 d) {
        return glm::mix(glm::mix(a, b, ty), glm::mix(c, d, ty), tx);
    };
    mr::VegetationVertex o;
    o.position = lerpVec3(src.vertices[p00].position, src.vertices[p01].position,
                          src.vertices[p10].position, src.vertices[p11].position);
    o.normal = glm::normalize(lerpVec3(src.vertices[p00].normal, src.vertices[p01].normal,
                                       src.vertices[p10].normal, src.vertices[p11].normal) + glm::vec3(1e-6f));
    o.color = lerpVec4(src.vertices[p00].color, src.vertices[p01].color,
                       src.vertices[p10].color, src.vertices[p11].color);
    o.uv = glm::vec2(lerp(lerp(src.vertices[p00].uv.x, src.vertices[p01].uv.x, ty),
                          lerp(src.vertices[p10].uv.x, src.vertices[p11].uv.x, ty), tx),
                     lerp(lerp(src.vertices[p00].uv.y, src.vertices[p01].uv.y, ty),
                          lerp(src.vertices[p10].uv.y, src.vertices[p11].uv.y, ty), tx));
    o.wind = lerpVec4(src.vertices[p00].wind, src.vertices[p01].wind,
                      src.vertices[p10].wind, src.vertices[p11].wind);
    o.hang = lerpVec4(src.vertices[p00].hang, src.vertices[p01].hang,
                      src.vertices[p10].hang, src.vertices[p11].hang);
    return o;
}

static mr::VegetationMesh lodResampleMesh(const mr::VegetationMesh& src, float factor) {
    mr::VegetationMesh out;
    out.barkTex = src.barkTex; out.barkAuxTex = src.barkAuxTex; out.barkHeightTex = src.barkHeightTex;
    out.barkWidth = src.barkWidth; out.barkHeight = src.barkHeight;
    out.leafTex = src.leafTex; out.leafWidth = src.leafWidth; out.leafHeight = src.leafHeight;
    out.cutTex = src.cutTex; out.cutWidth = src.cutWidth; out.cutHeight = src.cutHeight;
    out.underside = src.underside; out.material = src.material; out.height = src.height;
    const float S = std::sqrt(factor);
    const bool coarse = factor < 0.03f;
    // 原版 oF：E=[C?5:9, T]，T=C?2:3；D=C?[5,3]:[8,5]；其余层级 E=1、D=3。
    const int T = coarse ? 2 : 3;
    const int E[4] = { coarse ? 5 : 9, T, 1, 1 };
    const int D[4] = { coarse ? 5 : 8, coarse ? 3 : 5, 3, 3 };
    const float leafKeep = std::min(1.0f, std::pow(factor, 0.65f) * 1.3f);
    bool woodDrawSeen = false;
    for (const auto& draw : src.draws) {
        const uint32_t begin = draw.indexOffset;
        const uint32_t end = begin + draw.indexCount;
        const bool woodDraw = !draw.isLeaf && !draw.useCut;
        const bool useGrids = woodDraw && !woodDrawSeen && !src.grids.empty();
        if (woodDraw) woodDrawSeen = true;
        const uint32_t indexOffset = static_cast<uint32_t>(out.indices.size());
        auto emitGrid = [&](uint32_t base, int rows, int cols, int h, int g) {
            if (h <= 0 || g <= 0) return;
            const uint32_t vbase = static_cast<uint32_t>(out.vertices.size());
            for (int i = 0; i <= h; ++i)
                for (int j = 0; j <= g; ++j)
                    out.vertices.push_back(lodSampleVertex(src, base, rows, cols,
                        static_cast<float>(i) * rows / h, static_cast<float>(j) * cols / g));
            for (int i = 0; i < h; ++i)
                for (int j = 0; j < g; ++j) {
                    const uint32_t a = vbase + static_cast<uint32_t>(i * (g + 1) + j);
                    const uint32_t c = a + static_cast<uint32_t>(g + 1) + 1;
                    const uint32_t d = a + static_cast<uint32_t>(g + 1);
                    out.indices.insert(out.indices.end(), { a, a + 1, c, a, c, d });
                }
        };
        if (useGrids) {
            for (const auto& grid : src.grids) {
                const int rows = static_cast<int>(grid.rows), cols = static_cast<int>(grid.cols);
                if (rows <= 0 || cols <= 0) continue;
                const int lvl = std::clamp(static_cast<int>(grid.level), 0, 3);
                if (coarse && lvl >= 3) continue; // 原版 w(e)：粗档丢掉 ringLevel>=3 的梢
                const int h = std::min(rows, std::max(E[lvl], static_cast<int>(std::lround(rows * S))));
                const int g = std::min(cols, std::max(D[lvl], static_cast<int>(std::lround(cols * S))));
                emitGrid(grid.vertexBase, rows, cols, h, g);
            }
        } else {
            const std::vector<LodGridBlock> blocks = lodParseBlocks(src, begin, end);
            int cardIndex = 0;
            int barkIndex = 0;
            for (const auto& b : blocks) {
                if (draw.isLeaf) {
                    const double golden = std::fmod(cardIndex * 0.61803398875, 1.0);
                    ++cardIndex;
                    if (golden >= leafKeep) continue;
                    // 原版 oF 叶片路径：宽卡片 (cols>2) 保底 2 环×6 列，普通卡片在 t<=.35 时只留 1×1。
                    const bool wide = b.cols > 2;
                    const int h = std::max(wide ? 2 : 1,
                        static_cast<int>(std::lround(b.rows * S)));
                    const int g = wide ? std::max(6, static_cast<int>(std::lround(b.cols * S)))
                                       : (factor > 0.35f ? 2 : 1);
                    emitGrid(b.base, b.rows, b.cols, h, g);
                } else {
                    // 无元数据时的退化估计：首块主干、次块主枝，其余按细枝保底。
                    int minH = coarse ? 5 : 9;
                    int minG = coarse ? 5 : 8;
                    if (barkIndex == 1) { minH = coarse ? 2 : 3; minG = coarse ? 3 : 5; }
                    else if (barkIndex > 1) { minH = 1; minG = 3; }
                    ++barkIndex;
                    const int h = std::min(b.rows, std::max(minH,
                        static_cast<int>(std::lround(b.rows * S))));
                    const int g = std::min(b.cols, std::max(minG,
                        static_cast<int>(std::lround(b.cols * S))));
                    emitGrid(b.base, b.rows, b.cols, h, g);
                }
            }
        }
        out.draws.push_back({ indexOffset,
            static_cast<uint32_t>(out.indices.size() - indexOffset),
            draw.isLeaf, draw.useBark, draw.useLeaf, draw.useCut });
    }
    return out;
}

static std::string lodFormatTri(long long n) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld", n);
    const std::string raw(buf);
    std::string out;
    out.reserve(raw.size() + raw.size() / 3);
    for (size_t i = 0; i < raw.size(); ++i) {
        if (i > 0 && (raw.size() - i) % 3 == 0) out.push_back(',');
        out.push_back(raw[i]);
    }
    return out;
}

// 植被通道日光调色板（与主渲染 setVegetationLighting 共用同一组常量）。
static const glm::vec3 kVegSunDir = glm::normalize(glm::vec3(0.0f, 1.0f, 0.45f));
static const glm::vec3 kVegSunColor(1.0f, 0.94f, 0.78f);
static const glm::vec3 kVegSkyColor(0.46f, 0.64f, 0.86f);
static const glm::vec3 kVegGroundColor(0.22f, 0.26f, 0.19f);
static const glm::vec3 kVegLightCal(0.68f, 0.58f, 0.47f);

// 替代模型（原版 depth impostor）：5x5 半球 25 视角正交光栅化，烘焙两张
// 1024x1024 RGBA 图集（pigment: albedo×coverage；details: oct 法线 + 线性深度 + 粗糙度），
// 每视角 204x204（原版默认 tile 192）。渲染端用 2 三角形面向相机的 quad + 三角插值 3 帧 +
// 1 步视差 + 捕获法线重打光。
struct BakedImpostor {
    static constexpr int kGrid = 5;
    static constexpr int kCell = 204;   // 5 * 204 = 1020 <= 1024
    static constexpr int kAtlas = 1024;
    glm::vec3 center = glm::vec3(0.0f);
    float radius = 1.0f;
    float f = 1.0f;
    std::vector<uint8_t> pigment;
    std::vector<uint8_t> details;
};

static glm::vec3 impOctEncode(glm::vec3 n) {
    const float l = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
    n /= std::max(l, 1e-6f);
    glm::vec2 p(n.x, n.z);
    if (n.y < 0.0f) {
        p = glm::vec2(1.0f - std::abs(p.y), 1.0f - std::abs(p.x)) *
            glm::vec2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
    }
    return glm::vec3(p * 0.5f + 0.5f, 0.0f);
}

static glm::vec3 impBasisRight(glm::vec3 d) {
    return std::abs(d.y) > 0.99999f ? glm::vec3(1.0f, 0.0f, 0.0f)
        : glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), d));
}

static BakedImpostor bakeImpostorFromMesh(const mr::VegetationMesh& mesh, int /*unused*/) {
    BakedImpostor img;
    if (mesh.vertices.empty() || mesh.indices.empty()) return img;
    const size_t A = static_cast<size_t>(BakedImpostor::kAtlas);
    img.pigment.assign(A * A * 4u, 0u);
    img.details.assign(A * A * 4u, 0u);

    // 包围盒中心与原版 pivot='bounds' 一致；捕获半径取最远顶点距离。
    glm::vec3 bmin(std::numeric_limits<float>::max()), bmax(-std::numeric_limits<float>::max());
    for (const auto& v : mesh.vertices) {
        bmin = glm::min(bmin, v.position);
        bmax = glm::max(bmax, v.position);
    }
    img.center = (bmin + bmax) * 0.5f;
    const glm::vec3 center = img.center;
    float maxDist = 0.0f;
    for (const auto& v : mesh.vertices)
        maxDist = std::max(maxDist, glm::length(v.position - center));
    img.radius = std::max(maxDist, 0.01f);
    img.f = img.radius * 1.02f;

    // 线性均值贴图色调（原版 GP 的 albedo × tint，光照在 FS 用捕获法线重算）。
    auto avgTex = [](const std::vector<uint8_t>& tex, uint32_t tw, uint32_t th,
                     float minAlpha, const glm::vec3& fallback) -> glm::vec3 {
        if (tex.empty() || !tw || !th || tex.size() < static_cast<size_t>(tw) * th * 4u)
            return fallback;
        double sum[3] = { 0.0, 0.0, 0.0 };
        size_t n = 0;
        for (size_t i = 0; i + 3 < tex.size(); i += 4) {
            if (tex[i + 3] < minAlpha) continue;
            sum[0] += tex[i]; sum[1] += tex[i + 1]; sum[2] += tex[i + 2];
            ++n;
        }
        if (!n) return fallback;
        return glm::vec3(sum[0] / n / 255.0, sum[1] / n / 255.0, sum[2] / n / 255.0);
    };
    const glm::vec3 barkAvg = avgTex(mesh.barkTex, mesh.barkWidth, mesh.barkHeight, 1.0f, glm::vec3(1.0f));
    const glm::vec3 leafAvg = avgTex(mesh.leafTex, mesh.leafWidth, mesh.leafHeight, 128.0f, glm::vec3(1.0f));
    const glm::vec3 cutAvg = avgTex(mesh.cutTex, mesh.cutWidth, mesh.cutHeight, 1.0f, glm::vec3(1.0f));

    // 预计算居中后的顶点与逐三角属性。
    struct ImpVtx { glm::vec3 p, c, n; };
    std::vector<ImpVtx> verts;
    verts.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        ImpVtx o;
        o.p = v.position - center;
        o.c = glm::vec3(v.color);
        o.n = glm::normalize(v.normal);
        verts.push_back(o);
    }
    struct ImpTri { uint32_t a, b, c; float opacity, rough; glm::vec3 tint; };
    std::vector<ImpTri> tris;
    tris.reserve(mesh.indices.size() / 3);
    for (const auto& d : mesh.draws) {
        glm::vec3 tint(1.0f);
        if (d.useCut) tint = cutAvg;
        else if (d.useBark) tint = barkAvg;
        else if (d.useLeaf) tint = leafAvg;
        const float opacity = d.isLeaf ? 0.88f : 1.0f;
        const float rough = d.isLeaf ? 0.62f : 0.86f;
        for (uint32_t i = d.indexOffset; i + 2 < d.indexOffset + d.indexCount; i += 3)
            tris.push_back({ mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2],
                             opacity, rough, tint });
    }
    const int G = BakedImpostor::kGrid;
    const int W = BakedImpostor::kCell;
    const float invF = 1.0f / img.f;
    std::vector<float> zbuf(static_cast<size_t>(W) * W);

    for (int t = 0; t < G; ++t) {
        for (int e = 0; e < G; ++e) {
            const float s = (e + t) / static_cast<float>(G - 1) - 1.0f;
            const float c = (e - t) / static_cast<float>(G - 1);
            const float l = 1.0f - std::abs(s) - std::abs(c);
            const glm::vec3 dir = glm::normalize(glm::vec3(s, std::max(0.0f, l), c));
            const glm::vec3 right = impBasisRight(dir);
            const glm::vec3 up = glm::cross(dir, right);
            std::fill(zbuf.begin(), zbuf.end(), 1e9f);
            // 每格临时像素缓冲，最后拷入 512² 图集。
            std::vector<uint8_t> col(static_cast<size_t>(W) * W * 4u, 0u);
            std::vector<uint8_t> det(static_cast<size_t>(W) * W * 4u, 0u);

            for (const auto& tri : tris) {
                const ImpVtx& v0 = verts[tri.a];
                const ImpVtx& v1 = verts[tri.b];
                const ImpVtx& v2 = verts[tri.c];
                const float u0 = (glm::dot(v0.p, right) * invF * 0.5f + 0.5f) * W - 0.5f;
                const float v0y = (0.5f - glm::dot(v0.p, up) * invF * 0.5f) * W - 0.5f;
                const float u1 = (glm::dot(v1.p, right) * invF * 0.5f + 0.5f) * W - 0.5f;
                const float v1y = (0.5f - glm::dot(v1.p, up) * invF * 0.5f) * W - 0.5f;
                const float u2 = (glm::dot(v2.p, right) * invF * 0.5f + 0.5f) * W - 0.5f;
                const float v2y = (0.5f - glm::dot(v2.p, up) * invF * 0.5f) * W - 0.5f;
                const float area = (u1 - u0) * (v2y - v0y) - (u2 - u0) * (v1y - v0y);
                if (std::abs(area) < 1e-5f) continue;
                const float invArea = 1.0f / area;
                const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ u0, u1, u2 }))));
                const int x1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({ u0, u1, u2 }))));
                const int y0 = std::max(0, static_cast<int>(std::floor(std::min({ v0y, v1y, v2y }))));
                const int y1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({ v0y, v1y, v2y }))));
                if (x0 > x1 || y0 > y1) continue;
                const float d0 = 2.0f * img.f - glm::dot(v0.p, dir);
                const float d1 = 2.0f * img.f - glm::dot(v1.p, dir);
                const float d2 = 2.0f * img.f - glm::dot(v2.p, dir);
                for (int y = y0; y <= y1; ++y) {
                    const float py = static_cast<float>(y) + 0.5f;
                    for (int x = x0; x <= x1; ++x) {
                        const float px = static_cast<float>(x) + 0.5f;
                        float w1 = ((px - u0) * (v2y - v0y) - (u2 - u0) * (py - v0y)) * invArea;
                        float w2 = ((u1 - u0) * (py - v0y) - (px - u0) * (v1y - v0y)) * invArea;
                        float w0 = 1.0f - w1 - w2;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                        const float depth = w0 * d0 + w1 * d1 + w2 * d2;
                        const size_t o = (static_cast<size_t>(y) * W + x);
                        if (depth >= zbuf[o]) continue;
                        zbuf[o] = depth;
                        const glm::vec3 colr = (v0.c * w0 + v1.c * w1 + v2.c * w2) * tri.tint;
                        const glm::vec3 norm = glm::normalize(
                            v0.n * std::max(0.0f, w0) + v1.n * std::max(0.0f, w1) +
                            v2.n * std::max(0.0f, w2) + glm::vec3(0.0f, 1e-5f, 0.0f));
                        const float along = glm::dot(v0.p * w0 + v1.p * w1 + v2.p * w2, dir) * invF;
                        const glm::vec3 oct = impOctEncode(norm);
                        col[o * 4u + 0u] = static_cast<uint8_t>(std::clamp(colr.r, 0.0f, 1.0f) * 255.0f);
                        col[o * 4u + 1u] = static_cast<uint8_t>(std::clamp(colr.g, 0.0f, 1.0f) * 255.0f);
                        col[o * 4u + 2u] = static_cast<uint8_t>(std::clamp(colr.b, 0.0f, 1.0f) * 255.0f);
                        col[o * 4u + 3u] = static_cast<uint8_t>(std::clamp(tri.opacity, 0.0f, 1.0f) * 255.0f);
                        det[o * 4u + 0u] = static_cast<uint8_t>(std::clamp(oct.x, 0.0f, 1.0f) * 255.0f);
                        det[o * 4u + 1u] = static_cast<uint8_t>(std::clamp(oct.y, 0.0f, 1.0f) * 255.0f);
                        det[o * 4u + 2u] = static_cast<uint8_t>(std::clamp(0.5f - 0.5f * along, 0.0f, 1.0f) * 255.0f);
                        det[o * 4u + 3u] = static_cast<uint8_t>(std::clamp(tri.rough, 0.0f, 1.0f) * 255.0f);
                    }
                }
            }
            // 两遍 3x3 膨胀补针孔（邻域 ≥5 才填，避免轮廓变胖）。
            for (int pass = 0; pass < 2; ++pass) {
                const std::vector<uint8_t> c0 = col, d0buf = det;
                for (int y = 1; y < W - 1; ++y) {
                    for (int x = 1; x < W - 1; ++x) {
                        const size_t o = (static_cast<size_t>(y) * W + x) * 4u;
                        if (c0[o + 3u] > 0) continue;
                        int count = 0;
                        float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f, nx = 0.0f, ny = 0.0f, dp = 0.0f;
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) {
                                const size_t k = (static_cast<size_t>(y + dy) * W + x + dx) * 4u;
                                if (c0[k + 3u] == 0) continue;
                                r += c0[k]; g += c0[k + 1u]; b += c0[k + 2u]; a += c0[k + 3u];
                                nx += d0buf[k]; ny += d0buf[k + 1u]; dp += d0buf[k + 2u];
                                ++count;
                            }
                        if (count < 8) continue;
                        const float inv = 1.0f / count;
                        for (int ch = 0; ch < 3; ++ch)
                            col[o + ch] = static_cast<uint8_t>((ch == 0 ? r : ch == 1 ? g : b) * inv);
                        col[o + 3u] = static_cast<uint8_t>(std::min(150.0f, a * inv));
                        det[o] = static_cast<uint8_t>(nx * inv);
                        det[o + 1u] = static_cast<uint8_t>(ny * inv);
                        det[o + 2u] = static_cast<uint8_t>(dp * inv);
                        det[o + 3u] = 160u;
                    }
                }
            }
            const size_t ox = static_cast<size_t>(e) * W;
            const size_t oy = static_cast<size_t>(t) * W;
            for (int y = 0; y < W; ++y) {
                const size_t dst = ((oy + y) * A + ox) * 4u;
                const size_t src = static_cast<size_t>(y) * W * 4u;
                std::memcpy(img.pigment.data() + dst, col.data() + src, static_cast<size_t>(W) * 4u);
                std::memcpy(img.details.data() + dst, det.data() + src, static_cast<size_t>(W) * 4u);
            }
        }
    }
    return img;
}

static mr::VegetationMesh makeImpostorMesh(const BakedImpostor& img) {
    mr::VegetationMesh out;
    if (img.pigment.empty()) return out;
    const float r = img.radius;
    // 原版 rF：PlaneGeometry(2r, 2r) 只有 2 个三角形。position 携带树中心，
    // uv 携带 ±1 局部坐标，VS 按 basis(towardEye) 展开面向相机的 quad。
    const glm::vec2 uv[4] = { { -1.0f, -1.0f }, { 1.0f, -1.0f },
                              { 1.0f, 1.0f }, { -1.0f, 1.0f } };
    for (int i = 0; i < 4; ++i) {
        mr::VegetationVertex v;
        v.position = img.center;
        v.normal = glm::vec3(0.0f, 0.0f, 1.0f);
        v.color = glm::vec4(1.0f);
        v.uv = uv[i];
        out.vertices.push_back(v);
    }
    out.indices = { 0, 1, 2, 0, 2, 3 };
    mr::VegetationDraw d;
    d.indexOffset = 0;
    d.indexCount = 6;
    d.isLeaf = false;
    d.useBark = false;
    d.useLeaf = true;
    d.useCut = false;
    out.draws.push_back(d);
    out.impostorPigment = img.pigment;
    out.impostorDetails = img.details;
    out.underside = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
    out.material = glm::vec4(1.0f, 0.57f, 1.26f, 0.0f);
    out.height = 2.0f * r;
    return out;
}

// 内置树种的叶片/树皮材质参数（与 rebuildSceneGeometry 共用，避免两处漂移）
static void builtinTreeMaterial(const AppState& app, glm::vec4& underside, glm::vec4& material) {
    const Vec3 under = app.recipe.underside;
    underside = glm::vec4(std::pow(under.x, 2.2f), std::pow(under.y, 2.2f),
                          std::pow(under.z, 2.2f), app.recipe.undersideMix);
    // material.w 现在承载原版 POM 深度：barkDepth = (H1.has(barkType) ? .022 : .011) * ridges
    const BarkStyle bs = app.recipe.barkStyle;
    const bool deepBark = bs == BarkStyle::Reticulate || bs == BarkStyle::Furrowed ||
        bs == BarkStyle::Plate || bs == BarkStyle::Shaggy || bs == BarkStyle::Scaly ||
        bs == BarkStyle::Fibrous || bs == BarkStyle::Diamond || bs == BarkStyle::Block ||
        bs == BarkStyle::Cork;
    const float barkDepth = (deepBark ? 0.022f : 0.011f) * app.recipe.ridges;
    material = glm::vec4(app.recipe.leafOpacity, app.recipe.leafRoughness,
                         app.recipe.transmission, barkDepth);
}

// 生成并缓存某一级 LOD 网格。LOD1/LOD2/替代模型只在真正切到该档时才生成：
// 参数编辑默认视角下只付 LOD0 的代价，缩放/预览后再按需补生成。
static bool ensureLodSlot(AppState& app, int level) {
    if (!app.lodEligible || level < 0 || level >= static_cast<int>(app.lodSlots.size())) return false;
    LodSlot& slot = app.lodSlots[static_cast<size_t>(level)];
    if (slot.ready) return true;
    if (level == kLodImpostor) {
        if (app.lodSlots.empty() || !app.lodSlots[0].ready) return false;
        const BakedImpostor img = bakeImpostorFromMesh(app.lodSlots[0].mesh, BakedImpostor::kCell);
        slot.mesh = makeImpostorMesh(img);
        slot.triangles = static_cast<int>(slot.mesh.indices.size() / 3);
        slot.ready = !slot.mesh.vertices.empty();
        return slot.ready;
    }
    if (level >= kLodMeshLevels) return false;
    // 原版 fF/lF 是对 LOD0 生成的网格按 factor 重采样（保留贴图与材质），
    // 而不是重新解释 recipe 参数；重采样后共用 LOD0 的树皮/叶图集。
    slot.mesh = lodResampleMesh(app.lodSlots[0].mesh, app.lodFactors[level]);
    slot.triangles = static_cast<int>(slot.mesh.indices.size() / 3);
    slot.ready = !slot.mesh.vertices.empty();
    return slot.ready;
}

// 刷新 LOD 表：预览按钮高亮、三角形数（千分位）、低于百分比输入框、跟随相机按钮。
static void lodRefreshUi(AppState& app) {
    const bool ready = app.lodEligible && app.lodSlots.size() == static_cast<size_t>(kLodLevels);
    for (int i = 0; i < kLodLevels; ++i) {
        vgui_widget* b = app.lodPreviewBtns[i];
        if (b) {
            const int active = (ready && i == app.lodActive) ? 1 : 0;
            if (app.lodUiBtn[i] != active) {
                app.lodUiBtn[i] = active;
                vgui_widget_set_background(b, active ? kRgb(32, 74, 58) : kRgb(28, 41, 38));
                vgui_widget_set_text_color(b, active ? kAccent : kRgb(190, 204, 196));
                vgui_widget_set_border(b, active ? kAccent : kRgb(46, 64, 58), 1.0f);
            }
        }
        vgui_widget* lbl = app.lodTriLabels[i];
        if (lbl) {
            long long tri = -2; // -2：不可用；-1：尚未生成
            if (ready) {
                if (i == kLodImpostor) tri = kLodImpostorTriangles;
                else if (app.lodSlots[static_cast<size_t>(i)].ready)
                    tri = static_cast<long long>(app.lodSlots[static_cast<size_t>(i)].triangles);
            }
            if (app.lodUiTri[i] != tri) {
                app.lodUiTri[i] = tri;
                const std::string text = tri >= 0 ? lodFormatTri(tri) : std::string("—");
                vgui_widget_set_text(lbl, text.c_str());
            }
        }
    }
    for (int j = 0; j < 3; ++j) {
        vgui_widget* e = app.lodBelowEdits[j];
        if (!e) continue;
        const int v = ready ? app.lodBelow[j] : -1;
        if (app.lodUiBelow[j] != v) {
            app.lodUiBelow[j] = v;
            if (v >= 0) {
                char buf[16];
                std::snprintf(buf, sizeof(buf), "%d", v);
                vgui_edit_set_text(e, buf);
            } else {
                vgui_edit_set_text(e, "—");
            }
        }
    }
    if (app.lodFollowBtn) {
        const int following = (app.lodForce == 0) ? 1 : 0;
        if (app.lodUiFollow != following) {
            app.lodUiFollow = following;
            vgui_widget_set_background(app.lodFollowBtn, following ? kRgb(42, 96, 74) : kRgb(33, 48, 44));
            vgui_widget_set_text_color(app.lodFollowBtn, following ? kAccent : kRgb(190, 204, 196));
        }
    }
}

// 模型重建后重置 LOD 状态：自动平衡阈值 + 回到跟随相机 + 从头选档。
static void lodResetForModel(AppState& app) {
    app.lodAuto = true;
    lodComputeFactors(app.lodSlots.empty() ? 1 : static_cast<int>(app.lodSlots[0].triangles), app.lodFactors);
    lodComputeAuto(app, app.lodBelow);
    app.lodForce = 0;
    app.lodActive = 0;
    lodRefreshUi(app);
}

// 每帧按当前相机投影树高选档并上传对应网格（原版 mF.update + pF），并刷新 LOD 表。
// 树高按竖直投影近似为视口高度百分比：pct = height * 50 / (tan(fov/2) * dist)。
static void updateLodFrame(AppState& app, float viewportH, float fovY, float distance, float height) {
    (void)viewportH;
    const bool ready = app.lodEligible && app.lodSlots.size() == static_cast<size_t>(kLodLevels);
    if (ready) {
        const float f = 1.0f / std::tan(fovY * 0.5f);
        const float pct = height * f * 50.0f / std::max(distance, 0.05f);
        app.lodScreenPct = pct;
        const float thr[3] = { static_cast<float>(app.lodBelow[0]),
                               static_cast<float>(app.lodBelow[1]),
                               static_cast<float>(app.lodBelow[2]) };
        int target = 0;
        if (app.lodForce > 0) {
            target = std::clamp(app.lodForce - 1, 0, kLodLevels - 1);
        } else {
            target = lodPickLevel(thr, 3, app.lodHysteresis, pct, app.lodActive);
        }
        app.lodActive = target;
        if (app.lodShown != target && ensureLodSlot(app, target)) {
            std::string error;
            if (app.renderer->setVegetationMesh(app.lodSlots[static_cast<size_t>(target)].mesh, error)) {
                app.lodShown = target;
                app.renderedTriangles = app.lodSlots[static_cast<size_t>(target)].triangles;
            } else {
                notify(app, trf("原生树体上传失败: %1", error));
            }
        }
    }
    lodRefreshUi(app);
}


// —— LOD 表事件绑定（预览按钮 / 「低于」数值框 / 自动平衡 / 跟随相机）——
struct LodPreviewBinding { AppState* app; int level; };
static std::deque<LodPreviewBinding> gLodPreviews;
static void onLodPreviewClick(vgui_widget*, const vgui_event* e, void* user) {
    if (e->type != VGUI_EVENT_CLICK) return;
    auto* b = static_cast<LodPreviewBinding*>(user);
    if (!b || !b->app->lodEligible) return;
    // 点预览即离开自动跟随，固定显示该级别（原版 Preview 表格行）。
    b->app->lodForce = b->level + 1;
    lodRefreshUi(*b->app);
}

struct LodBelowBinding { AppState* app; int index; };
static std::deque<LodBelowBinding> gLodBelows;
static void onLodBelowEdit(vgui_widget* w, const vgui_event* e, void* user) {
    auto* b = static_cast<LodBelowBinding*>(user);
    if (!b) return;
    AppState& app = *b->app;
    const int j = b->index;
    if (e->type == VGUI_EVENT_CANCEL) {
        app.lodUiBelow[j] = -2;
        lodRefreshUi(app);
        return;
    }
    if (e->type != VGUI_EVENT_SUBMIT) return;
    if (!app.lodEligible) {
        app.lodUiBelow[j] = -2;
        lodRefreshUi(app);
        return;
    }
    const char* txt = vgui_edit_get_text(w);
    char* end = nullptr;
    const long v = txt ? std::strtol(txt, &end, 10) : 0;
    bool ok = txt && end && end != txt && v >= 1 && v <= 100;
    if (ok) {
        const int next = (j < 2) ? app.lodBelow[j + 1] : 0;
        const int prev = (j > 0) ? app.lodBelow[j - 1] : 101;
        ok = v > next && v < prev;
    }
    if (!ok) {
        notify(app, tr("百分比需在 1–100 之间且逐级递减"));
        app.lodUiBelow[j] = -2;
        lodRefreshUi(app);
        return;
    }
    app.lodBelow[j] = static_cast<int>(v);
    app.lodAuto = false;
    app.lodUiBelow[0] = app.lodUiBelow[1] = app.lodUiBelow[2] = -2;
    lodRefreshUi(app);
}

struct LodButtonBinding { AppState* app; int action; }; // 0 自动平衡 1 跟随相机
static std::deque<LodButtonBinding> gLodButtons;
static void onLodAction(vgui_widget*, const vgui_event* e, void* user) {
    if (e->type != VGUI_EVENT_CLICK) return;
    auto* b = static_cast<LodButtonBinding*>(user);
    if (!b) return;
    AppState& app = *b->app;
    if (!app.lodEligible) return;
    if (b->action == 0) {
        app.lodAuto = true;
        lodComputeAuto(app, app.lodBelow);
        app.lodUiBelow[0] = app.lodUiBelow[1] = app.lodUiBelow[2] = -2;
        lodRefreshUi(app);
    } else {
        if (app.lodForce == 0) {
            app.lodForce = std::clamp(app.lodActive + 1, 1, kLodLevels);
        } else {
            app.lodForce = 0;
        }
        lodRefreshUi(app);
    }
}

static void rebuildSceneGeometry(AppState& app) {
    if (!app.renderer) return;
    std::string error;
    app.sceneLines.clear();
    if (app.nativeMode) {
        NativePlantData data;
        std::string nativeError;
        if (!nativeGrowSession(app.nativeSession, data, nativeError)) {
            notify(app, trf("原生生长失败: %1", nativeError));
            return;
        }
        // 原生顶点色即原版顶点色（已含树皮/叶片亮度），贴图为原版烘焙的 sRGB 图片；
        // 材质参数沿用原版 MeshStandard 语义：叶片 1.0/0.57/1.26，树皮 POM 深度可调。
        mr::VegetationMesh vm = toVegetationMesh(data.wood, data.foliage,
            data.barkTex, data.barkAuxTex, data.barkHeightTex, data.barkW, data.barkH,
            data.leafTex, data.leafW, data.leafH, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f),
            glm::vec4(1.0f, 0.57f, 1.26f, app.nativeBarkDepth), data.height,
            data.cutWood, data.cutTex, data.cutW, data.cutH, false);
        attachWoodGrids(vm, data);
        app.nativeData = std::move(data);
        const size_t tris0 = app.nativeData.wood.triangleCount() + app.nativeData.foliage.triangleCount();
        // 乔木/灌木走 3 级网格 LOD：LOD0 就绪，LOD1/LOD2 切到时再生成；上传交给每帧的
        // updateLodFrame，避免重建时先传 LOD0 又立刻换档的重复上传。
        const bool treeLike = app.nativeKind == "tree" || app.nativeKind == "shrub";
        if (treeLike) {
            app.lodEligible = true;
            app.lodSlots.assign(kLodLevels, LodSlot{});
            app.lodSlots[0].mesh = std::move(vm);
            app.lodSlots[0].triangles = tris0;
            app.lodSlots[0].ready = true;
            app.lodShown = -1;
            app.renderedTriangles = tris0;
            lodResetForModel(app);
        } else {
            app.lodEligible = false;
            app.lodSlots.clear();
            app.lodShown = 0;
            app.lodActive = 0;
            app.lodForce = 0;
            app.lodAuto = true;
            lodRefreshUi(app);
            if (!app.renderer->setVegetationMesh(vm, error)) {
                notify(app, trf("原生树体上传失败: %1", error));
                return;
            }
            app.renderedTriangles = tris0;
        }
        if (app.showGrid) {
            const float s = std::max(4.0f, nativeHeightOf(app) * 1.5f);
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
            presetZhName(app.nativeSpecies), nativeTypeZh(app.nativeType), nativeSeedOf(app),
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
            glm::vec4(1.0f, 0.57f, 1.26f, 0.88f), app.plant.recipe.height,
            Mesh{}, {}, 0, 0, true);
        if (!app.renderer->setVegetationMesh(vm, error)) {
            notify(app, trf("植株上传失败: %1", error));
            return;
        }
        app.lodEligible = false;
        app.lodSlots.clear();
        app.lodShown = 0;
        app.lodActive = 0;
        app.lodForce = 0;
        app.lodAuto = true;
        lodRefreshUi(app);
        app.renderedTriangles = app.plant.triangleCount();
    } else {
        TreeModel model = generateTree(app.recipe, app.detailLevel);
        LeafAtlasEntry& leaf = leafAtlasFor(app.leafDir, app.recipe.name);
        glm::vec4 underside, material;
        builtinTreeMaterial(app, underside, material);
        mr::VegetationMesh vm = toVegetationMesh(model.wood, model.foliage,
            model.barkTex, model.barkAuxTex, model.barkHeightTex, model.barkTexW, model.barkTexH,
            leaf.data, leaf.w, leaf.h, underside, material, app.recipe.height);
        // 内置树种同样走 3 级 LOD + 替代模型（detailLevel 乘档位系数），上传交给每帧 updateLodFrame。
        app.lodEligible = true;
        app.lodSlots.assign(kLodLevels, LodSlot{});
        app.lodSlots[0].mesh = std::move(vm);
        app.lodSlots[0].triangles = model.triangleCount();
        app.lodSlots[0].ready = true;
        app.lodShown = -1;
        app.renderedTriangles = model.triangleCount();
        lodResetForModel(app);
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

static void exportCurrent(AppState& app) {
    std::string path = "treegen_export.glb";
    std::string error;
    bool ok = false;
    if (app.nativeMode) {
        TreeModel proxy;
        proxy.recipe.name = app.nativeSpecies;
        proxy.recipe.seed = nativeSeedOf(app);
        proxy.recipe.height = nativeHeightOf(app);
        proxy.wood = app.nativeData.wood;
        proxy.cutWood = app.nativeData.cutWood;
        proxy.foliage = app.nativeData.foliage;
        proxy.barkTex = app.nativeData.barkTex;
        proxy.barkTexW = app.nativeData.barkW;
        proxy.barkTexH = app.nativeData.barkH;
        proxy.leafTex = app.nativeData.leafTex;
        proxy.leafTexW = app.nativeData.leafW;
        proxy.leafTexH = app.nativeData.leafH;
        proxy.cutTex = app.nativeData.cutTex;
        proxy.cutTexW = app.nativeData.cutW;
        proxy.cutTexH = app.nativeData.cutH;
        ok = exportGLB(proxy, path, error);
    } else if (app.plantMode) {
        TreeModel proxy;
        proxy.recipe = preset("European Oak");
        proxy.wood = app.plant.wood;
        proxy.foliage = app.plant.foliage;
        LeafAtlasEntry& leaf = plantAtlasFor(app.plantDir, app.plant.recipe.name);
        proxy.leafTex = leaf.data;
        proxy.leafTexW = leaf.w;
        proxy.leafTexH = leaf.h;
        proxy.woodUsesLeafTex = true; // 草本植株无树皮：茎管采样植株图集
        ok = exportGLB(proxy, path, error);
    } else {
        TreeModel model = generateTree(app.recipe, 1.0f);
        LeafAtlasEntry& leaf = leafAtlasFor(app.leafDir, app.recipe.name);
        model.leafTex = leaf.data;
        model.leafTexW = leaf.w;
        model.leafTexH = leaf.h;
        ok = exportGLB(model, path, error);
    }
    notify(app, ok ? trf("已导出 %1", path) : trf("导出失败: %1", error));
}

// 导出 LOD 包（对齐原版 Export LOD bundle）：treegen_lod_bundle/ 下 3 个 GLB
// （LOD0/1/2，各自内嵌贴图）+ lod.json（档位系数、三角面数、阈值设置）。
static void exportLodBundle(AppState& app) {
    if (!app.lodEligible) {
        notify(app, tr("当前模型不支持 LOD 导出"));
        return;
    }
    namespace fs = std::filesystem;
    const std::string dir = "treegen_lod_bundle";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const char* files[kLodMeshLevels] = { "lod0.glb", "lod1.glb", "lod2.glb" };
    size_t tris[kLodMeshLevels] = { 0, 0, 0 };
    const std::string species = app.nativeMode ? app.nativeSpecies : app.recipe.name;
    TreeModel baseModel;
    std::vector<NativeWoodGrid> baseGrids;
    for (int i = 0; i < kLodMeshLevels; ++i) {
        TreeModel model;
        if (i == 0) {
            if (app.nativeMode) {
                NativePlantData d;
                std::string err;
                if (!nativeGrowLod(app.nativeSession, 1.0f, d, err)) {
                    notify(app, trf("LOD 导出失败: %1", err));
                    return;
                }
                model.recipe.name = app.nativeSpecies;
                model.recipe.seed = nativeSeedOf(app);
                model.recipe.height = nativeHeightOf(app);
                baseGrids = d.woodGrids;
                model.wood = std::move(d.wood);
                model.foliage = std::move(d.foliage);
                model.cutWood = std::move(d.cutWood);
                model.barkTex = app.nativeData.barkTex;
                model.barkTexW = app.nativeData.barkW;
                model.barkTexH = app.nativeData.barkH;
                model.barkAuxTex = app.nativeData.barkAuxTex;
                model.barkHeightTex = app.nativeData.barkHeightTex;
                model.leafTex = app.nativeData.leafTex;
                model.leafTexW = app.nativeData.leafW;
                model.leafTexH = app.nativeData.leafH;
                model.cutTex = app.nativeData.cutTex;
                model.cutTexW = app.nativeData.cutW;
                model.cutTexH = app.nativeData.cutH;
            } else {
                model = generateTree(app.recipe, std::max(0.2f, app.detailLevel));
                LeafAtlasEntry& leaf = leafAtlasFor(app.leafDir, app.recipe.name);
                model.leafTex = leaf.data;
                model.leafTexW = leaf.w;
                model.leafTexH = leaf.h;
            }
            baseModel = model;
        } else {
            // 与界面表格一致：对 LOD0 网格按逐树 factor 重采样。
            mr::VegetationMesh src = toVegetationMesh(baseModel.wood, baseModel.foliage,
                baseModel.barkTex, baseModel.barkAuxTex, baseModel.barkHeightTex,
                baseModel.barkTexW, baseModel.barkTexH, baseModel.leafTex,
                baseModel.leafTexW, baseModel.leafTexH, glm::vec4(1.0f), glm::vec4(1.0f),
                baseModel.recipe.height, baseModel.cutWood, baseModel.cutTex,
                baseModel.cutTexW, baseModel.cutTexH, false);
            src.grids.reserve(baseGrids.size());
            for (const auto& g : baseGrids) src.grids.push_back({ g.first, g.rows, g.cols, g.level });
            const mr::VegetationMesh lod = lodResampleMesh(src, app.lodFactors[i]);
            model = baseModel;
            model.wood.clear(); model.foliage.clear(); model.cutWood.clear();
            for (const auto& d : lod.draws) {
                uint32_t minV = std::numeric_limits<uint32_t>::max(), maxV = 0;
                for (uint32_t k = d.indexOffset; k < d.indexOffset + d.indexCount; ++k) {
                    minV = std::min(minV, lod.indices[k]);
                    maxV = std::max(maxV, lod.indices[k]);
                }
                if (minV > maxV) continue;
                Mesh* dst = d.isLeaf ? &model.foliage : (d.useCut ? &model.cutWood : &model.wood);
                const uint32_t off = static_cast<uint32_t>(dst->vertices.size());
                for (uint32_t v = minV; v <= maxV; ++v) {
                    const auto& in = lod.vertices[v];
                    Vertex out;
                    out.pos = Vec3(in.position.x, in.position.y, in.position.z);
                    out.normal = Vec3(in.normal.x, in.normal.y, in.normal.z);
                    out.color = Vec3(in.color.r, in.color.g, in.color.b);
                    out.uv = Vec2(in.uv.x, in.uv.y);
                    out.wind = Vec4(in.wind.x, in.wind.y, in.wind.z, in.wind.w);
                    out.hang = Vec4(in.hang.x, in.hang.y, in.hang.z, in.hang.w);
                    out.skin = in.color.a;
                    dst->vertices.push_back(out);
                }
                for (uint32_t k = d.indexOffset; k < d.indexOffset + d.indexCount; ++k)
                    dst->indices.push_back(off + lod.indices[k] - minV);
            }
        }
        tris[i] = model.triangleCount();
        std::string err;
        if (!exportGLB(model, dir + "/" + files[i], err)) {
            notify(app, trf("LOD 导出失败: %1", err));
            return;
        }
    }
    nlohmann::json j;
    j["kind"] = "treegen-lod-bundle";
    j["version"] = 1;
    j["species"] = species;
    j["seed"] = app.nativeMode ? nativeSeedOf(app) : app.recipe.seed;
    j["controls"] = {
        { "thresholdsPct", { app.lodBelow[0], app.lodBelow[1], app.lodBelow[2] } },
        { "autoBalanced", app.lodAuto },
        { "hysteresisPct", app.lodHysteresis },
        { "preview", app.lodForce == 0 ? "follow" : "manual" },
    };
    nlohmann::json levels = nlohmann::json::array();
    for (int i = 0; i < kLodMeshLevels; ++i) {
        levels.push_back({ { "level", i }, { "file", files[i] },
            { "factor", static_cast<double>(std::lround(app.lodFactors[i] * 1000.0f)) / 1000.0 },
            { "triangles", tris[i] } });
    }
    j["levels"] = levels;
    j["impostor"] = {
        { "level", kLodImpostor }, { "system", "depth" },
        { "triangles", kLodImpostorTriangles }, { "views", 25 },
        { "atlas", "5x5 204x204" }, { "parallax", 1 }, { "belowPct", app.lodBelow[2] },
    };
    j["note"] = "LOD factors are derived per tree from LOD0 triangles (l=clamp((tris0/1e5)^0.22,0.7,1.35), "
                "d=clamp(0.052/l,0.025,0.09), factors=[1,sqrt(d),d]); LOD1/2 resample the LOD0 mesh with reduced "
                "ring and leaf density, and textures are embedded per GLB. The impostor is a 2-triangle quad reconstructing "
                "a 25-view hemisphere atlas with parallax and relighting from captured octahedral normals. "
                "Switch levels below the listed percentage of the viewport height with hysteresis.";
    std::ofstream f(dir + "/lod.json");
    if (!f) {
        notify(app, trf("LOD 导出失败: %1", "cannot write lod.json"));
        return;
    }
    f << j.dump(2);
    notify(app, trf("LOD 包已导出: %1（3 个 GLB + lod.json）", dir));
}

// —— 参数面板绑定：数字框 + 滑块双向同步、下拉、颜色、折叠分组 ——
// 所有绑定存放在 std::deque 中，保证回调持有的指针在追加控件时不会失效。
static void syncAllParams(AppState& app);

struct ParamBinding {
    vgui_widget* row = nullptr;
    vgui_widget* slider = nullptr;
    vgui_widget* edit = nullptr;
    std::function<float()> get;
    std::function<void(float)> set;
    std::function<bool()> visible;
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
        if (visible && row) vgui_widget_set_visible(row, visible() ? 1 : 0);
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
        const float shown = get ? std::clamp(get(), lo, hi) : v;
        if (slider) vgui_widget_set_value(slider, shown);
        if (rewriteEdit) writeEdit(shown);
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
    vgui_widget* row = nullptr;
    vgui_widget* button = nullptr;
    vgui_widget* menu = nullptr;
    std::vector<std::string> labels;
    std::function<int()> get;
    std::function<void(int)> set;
    std::function<bool()> visible;
    bool busy = false;
    void sync() {
        if (visible && row) vgui_widget_set_visible(row, visible() ? 1 : 0);
        if (!button || !get || labels.empty()) return;
        int idx = std::clamp(get(), 0, static_cast<int>(labels.size()) - 1);
        busy = true;
        std::string text = tr(labels[static_cast<size_t>(idx)]) + "  ▼";
        vgui_widget_set_text(button, text.c_str());
        busy = false;
    }
};
static std::deque<ChoiceBinding> gChoices;

// —— 参数行标签列：按所有标签中实测最宽者统一列宽，避免固定宽度在长标签或非整数缩放时截断文字 ——
static std::vector<vgui_widget*> gCaptions;
static float gCaptionWidth = 96.0f;

// —— 参数行行高：按实际字体行高动态计算。行/编辑框都会把内容裁剪到自身矩形内，
// 固定 22px 高在本机中文字体行高（约 20~24px，叠加编辑框上下 padding）下会垂直裁字，
// 因此控件高度取 ceil(行高)+4，编辑框/按钮上下留白压到 2px，使内部文本区不小于行高。——
static float gRowH = 24.0f;
static float gRowLineH = 20.0f;

static void ensureRowMetrics(vgui_widget* any) {
    if (!any) return;
    vgui_context* ctx = vgui_widget_get_context(any);
    const float scale = ctx ? std::max(vgui_context_get_ui_scale(ctx), 0.01f) : 1.0f;
    const float lh = vgui_widget_get_line_height(any) / scale;
    if (!(lh > 0.0f) || !std::isfinite(lh)) return;
    gRowLineH = lh;
    gRowH = std::max(22.0f, std::ceil(lh) + 4.0f);
}

static void styleRowEdit(vgui_widget* edit) {
    vgui_widget_set_padding(edit, 6, 2, 6, 2);
}

static vgui_widget* addRowCaption(vgui_widget* row, const char* label) {
    vgui_widget* caption = vgui_widget_add(row, VGUI_LABEL, label);
    vgui_widget_set_text_key(caption, label); // i18n：key 即中文标签，切语言自动重刷
    ensureRowMetrics(caption);
    vgui_widget_set_size(caption, gCaptionWidth, gRowH);
    vgui_widget_set_text_color(caption, kMuted);
    gCaptions.push_back(caption);
    return caption;
}

static void finalizeCaptionWidth() {
    float need = 96.0f;
    for (vgui_widget* c : gCaptions) {
        if (!c) continue;
        vgui_context* ctx = vgui_widget_get_context(c);
        const float scale = ctx ? std::max(vgui_context_get_ui_scale(ctx), 0.01f) : 1.0f;
        const char* text = vgui_widget_get_text(c);
        const float w = text && *text ? vgui_widget_measure_text(c, text) / scale : 0.0f;
        need = std::max(need, std::ceil(w) + 14.0f);
    }
    gCaptionWidth = std::min(need, 140.0f);
    for (vgui_widget* c : gCaptions) {
        if (c) vgui_widget_set_size(c, gCaptionWidth, gRowH);
    }
}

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
    std::vector<std::string> labels, std::function<int()> get, std::function<void(int)> set,
    std::function<bool()> visible = {}) {
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 4);
    vgui_widget* caption = addRowCaption(row, label);
    (void)caption;
    vgui_widget* button = vgui_widget_add(row, VGUI_BUTTON, "");
    vgui_widget_set_size(button, 180, gRowH);
    vgui_widget_set_padding(button, 10, 2, 10, 2);
    // 最小宽度按最长选项实测（含下拉箭头与左右各 10px padding），
    // 面板被压窄时按钮收缩也不会截断选项文字。
    float widestLabel = 0.0f;
    {
        vgui_context* bctx = vgui_widget_get_context(button);
        const float bscale = bctx ? std::max(vgui_context_get_ui_scale(bctx), 0.01f) : 1.0f;
        for (const auto& l : labels) {
            const std::string t = tr(l) + "  ▼";
            widestLabel = std::max(widestLabel, std::ceil(vgui_widget_measure_text(button, t.c_str()) / bscale));
        }
    }
    const float minBtnW = std::max(120.0f, widestLabel + 24.0f);
    vgui_widget_set_min_size(button, minBtnW, gRowH);
    vgui_widget_set_grow(button, 1.0f);
    if (minBtnW > 180.0f) vgui_widget_set_size(button, minBtnW, gRowH);
    gChoices.emplace_back();
    ChoiceBinding* b = &gChoices.back();
    b->row = row;
    b->button = button;
    b->labels = std::move(labels);
    b->get = std::move(get);
    b->set = std::move(set);
    b->visible = std::move(visible);
    b->menu = vgui_widget_create(app.ui, VGUI_MENU, nullptr);
    for (size_t i = 0; i < b->labels.size(); ++i) {
        vgui_item_id id = vgui_menu_add_item(b->menu, tr(b->labels[i]).c_str());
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

// —— 颜色行：vgui 原生色盘（vgui_editor_kit::color_picker）弹窗 + 预设色板 ——
static const char* const kColorPalette[] = {
    "#8e887a", "#70604b", "#d4cec2", "#b9aa8c", "#81604b", "#895640",
    "#4d6f2f", "#a4ba55", "#285342", "#7aa68a", "#c3ce98", "#d8ebbc",
    "#658438", "#c7d46d", "#e5b149", "#c43e16", "#ffffff", "#000000"
};

struct ColorBinding {
    vgui_widget* row = nullptr;
    vgui_widget* swatch = nullptr;
    vgui_widget* edit = nullptr;
    std::function<Vec3()> get;
    std::function<void(const Vec3&)> set;
    std::function<bool()> visible;
    bool busy = false;
    void sync() {
        if (visible && row) vgui_widget_set_visible(row, visible() ? 1 : 0);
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
    void apply(const Vec3& c) {
        if (!set) return;
        busy = true;
        set(c);
        busy = false;
        sync();
    }
};
static std::deque<ColorBinding> gColors;

static std::unique_ptr<vgui_editor_kit::color_picker> gColorPicker;
static ColorBinding* gColorPickerOwner = nullptr;
static Vec3 gColorPickerStart{ 0.5f, 0.5f, 0.5f };

static void onColorPickerClose(void*, int reason) {
    ColorBinding* b = gColorPickerOwner;
    gColorPickerOwner = nullptr;
    // Esc 取消整次取色会话，恢复打开前的颜色；点外/滚动/显式关闭保留已应用的值。
    if (b && reason == VGUI_POPUP_CLOSE_ESCAPE) b->apply(gColorPickerStart);
}

static void onColorPickerApply(ColorBinding* b, const std::string& hex) {
    if (!b) return;
    Vec3 c;
    if (!parseHexColor(hex.c_str(), c)) return;
    b->apply(c);
}

static void openColorPicker(vgui_context* ctx, ColorBinding* b) {
    if (!ctx || !b || !b->swatch) return;
    if (!gColorPicker) {
        gColorPicker = std::make_unique<vgui_editor_kit::color_picker>();
        gColorPicker->set_id("treegen.color-picker");
        gColorPicker->build(ctx);
        vgui_widget_set_background(gColorPicker->widget(), kPanel2);
        vgui_widget_set_border(gColorPicker->widget(), kRgb(58, 78, 70), 1.0f);
        std::vector<std::string> presets;
        for (const char* hex : kColorPalette) presets.emplace_back(hex);
        gColorPicker->set_presets(presets);
        vgui_popup_on_close(ctx, onColorPickerClose, nullptr);
    }
    if (vgui_popup_active(ctx)) vgui_popup_close(ctx);
    const Vec3 cur = b->get ? b->get() : Vec3(0.5f, 0.5f, 0.5f);
    const std::string hex = colorHex(cur);
    gColorPicker->set_on_change([b](const std::string& h) { onColorPickerApply(b, h); });
    gColorPicker->set_on_commit([b](const std::string& h) { onColorPickerApply(b, h); });
    gColorPicker->set_value(hex);
    gColorPicker->set_current(hex);
    gColorPickerOwner = b;
    gColorPickerStart = cur;
    float ax = 0, ay = 0, aw = 0, ah = 0;
    vgui_widget_get_rect(b->swatch, &ax, &ay, &aw, &ah);
    if (!vgui_popup_open_anchored(ctx, gColorPicker->widget(), ax, ay, aw, ah, 4.0f))
        gColorPickerOwner = nullptr;
}

static void onColorSwatchClick(vgui_widget*, const vgui_event* e, void* user) {
    auto* b = static_cast<ColorBinding*>(user);
    if (!b || b->busy || !b->swatch || e->type != VGUI_EVENT_CLICK) return;
    vgui_context* ctx = vgui_widget_get_context(b->swatch);
    if (ctx) openColorPicker(ctx, b);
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
    std::function<Vec3()> get, std::function<void(const Vec3&)> set, std::function<bool()> visible = {}) {
    (void)app;
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 4);
    vgui_widget* caption = addRowCaption(row, label);
    (void)caption;
    vgui_widget* swatch = vgui_widget_add(row, VGUI_BUTTON, nullptr);
    vgui_widget_set_size(swatch, 46, gRowH);
    vgui_widget_set_tooltip(swatch, tr("点击打开色盘"));
    vgui_widget* edit = vgui_widget_add(row, VGUI_EDIT, nullptr);
    vgui_widget_set_size(edit, 150, gRowH);
    vgui_widget_set_min_size(edit, 96, gRowH);
    styleRowEdit(edit);
    vgui_widget_set_grow(edit, 1.0f);
    gColors.emplace_back();
    ColorBinding* b = &gColors.back();
    b->row = row;
    b->swatch = swatch;
    b->edit = edit;
    b->get = std::move(get);
    b->set = std::move(set);
    b->visible = std::move(visible);
    vgui_widget_on_event(swatch, onColorSwatchClick, b);
    vgui_widget_on_event(edit, onColorEdit, b);
    b->sync();
    return b;
}

static ParamBinding* addNumberRow(vgui_widget* parent, AppState& app, const char* label,
    float lo, float hi, float step, std::function<float()> get, std::function<void(float)> set,
    const char* unit = nullptr, bool withSlider = true, std::function<bool()> visible = {}) {
    (void)app;
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 4);
    vgui_widget* caption = addRowCaption(row, label);
    (void)caption;
    const bool hasUnit = unit && *unit;
    vgui_widget* slider = nullptr;
    if (withSlider) {
        slider = vgui_widget_add(row, VGUI_SLIDER, nullptr);
        vgui_widget_set_size(slider, hasUnit ? 128.0f : 142.0f, gRowH);
        vgui_widget_set_min_size(slider, 56, gRowH);
        vgui_widget_set_grow(slider, 1.0f);
        vgui_widget_set_range(slider, lo, hi);
        vgui_widget_set_step(slider, step);
    }
    // 数值框宽 72：可完整显示 “-0.000” 这类 6 字符负数；无滑块行改为自适应填充。
    vgui_widget* edit = vgui_widget_add(row, VGUI_EDIT, nullptr);
    vgui_widget_set_size(edit, withSlider ? 72.0f : 142.0f, gRowH);
    styleRowEdit(edit);
    if (withSlider) {
        vgui_widget_set_min_size(edit, 72, gRowH);
    } else {
        vgui_widget_set_min_size(edit, 120, gRowH);
        vgui_widget_set_grow(edit, 1.0f);
    }
    if (hasUnit) {
        vgui_widget* unitLabel = vgui_widget_add(row, VGUI_LABEL, unit);
        vgui_widget_set_size(unitLabel, 16, gRowH);
        vgui_widget_set_text_color(unitLabel, kMuted);
    }
    gParams.emplace_back();
    ParamBinding* b = &gParams.back();
    b->row = row;
    b->slider = slider;
    b->edit = edit;
    b->get = std::move(get);
    b->set = std::move(set);
    b->visible = std::move(visible);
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

struct TextBinding {
    vgui_widget* row = nullptr;
    vgui_widget* edit = nullptr;
    std::function<std::string()> get;
    std::function<bool(const std::string&)> set; // false: 拒绝并还原显示
    std::function<bool()> visible;
    bool busy = false;
    void sync() {
        if (visible && row) vgui_widget_set_visible(row, visible() ? 1 : 0);
        if (!edit || !get) return;
        busy = true;
        vgui_edit_set_text(edit, get().c_str());
        busy = false;
    }
};
static std::deque<TextBinding> gTexts;

static void onTextEdit(vgui_widget* w, const vgui_event* e, void* user) {
    auto* b = static_cast<TextBinding*>(user);
    if (!b || b->busy) return;
    if (e->type == VGUI_EVENT_CANCEL) { b->sync(); return; }
    if (e->type != VGUI_EVENT_SUBMIT) return;
    const char* text = vgui_edit_get_text(w);
    std::string value = text ? text : "";
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
    if (value.empty() || !b->set || !b->set(value)) { b->sync(); return; }
    b->sync();
}

static TextBinding* addTextRow(vgui_widget* parent, AppState& app, const char* label,
    std::function<std::string()> get, std::function<bool(const std::string&)> set,
    std::function<bool()> visible = {}) {
    vgui_widget* row = vgui_widget_add(parent, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
    vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(row, 4, 1, 4, 1);
    vgui_widget_set_gap(row, 4);
    vgui_widget* caption = addRowCaption(row, label);
    (void)caption;
    vgui_widget* edit = vgui_widget_add(row, VGUI_EDIT, nullptr);
    vgui_widget_set_size(edit, 180, gRowH);
    vgui_widget_set_min_size(edit, 120, gRowH);
    styleRowEdit(edit);
    vgui_widget_set_grow(edit, 1.0f);
    (void)app;
    gTexts.emplace_back();
    TextBinding* b = &gTexts.back();
    b->row = row;
    b->edit = edit;
    b->get = std::move(get);
    b->set = std::move(set);
    b->visible = std::move(visible);
    b->sync();
    vgui_widget_on_event(edit, onTextEdit, b);
    return b;
}

struct Section {
    vgui_widget* header = nullptr;
    vgui_widget* content = nullptr;
    std::string title;
    bool open = true;
    bool nativeOwned = false;
    std::vector<vgui_widget*> rows;
};
static std::deque<Section> gSections;
// 花果参数生效条件提示：native/none 时上游 treegen-native 不使用密度/尺寸/颜色
static vgui_widget* gOrganHint = nullptr;

static void updateSectionHeader(Section& s) {
    std::string text = (s.open ? "▼ " : "» ") + tr(s.title);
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
    ensureRowMetrics(header);
    vgui_widget_set_size(header, 340, gRowH + 2.0f);
    vgui_widget_set_min_size(header, 160, gRowH + 2.0f);
    vgui_widget_set_padding(header, 10, 2, 10, 2);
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

// 分节内的说明行：弱化颜色、换行高度、绑定 i18n key（可随语言切换重刷）
static vgui_widget* addHintLabel(vgui_widget* parent, const char* key) {
    vgui_widget* l = vgui_widget_add(parent, VGUI_LABEL, tr(key));
    vgui_widget_set_text_key(l, key);
    ensureRowMetrics(l);
    vgui_widget_set_size(l, 340, gRowH);
    vgui_widget_set_align_self(l, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(l, 4, 0, 4, 0);
    vgui_widget_set_text_color(l, kMuted);
    return l;
}

static std::vector<std::pair<std::string, ParamBinding*>> gNativeParamRows;

static void nativeKindRange(const std::string& kind, const std::string& key, float& lo, float& hi) {
    if (key == "height") {
        if (kind == "tree") { lo = 1.0f; hi = 100.0f; }
        else if (kind == "shrub") { lo = 0.15f; hi = 6.0f; }
        else if (kind == "nature") { lo = 0.002f; hi = 40.0f; }
        else if (kind == "rock") { lo = 0.005f; hi = 12.0f; }
        else { lo = 0.08f; hi = 3.0f; }
    } else if (key == "radius") {
        if (kind == "tree") { lo = 0.02f; hi = 2.5f; }
        else { lo = 0.002f; hi = 0.2f; }
    } else if (key == "spread") {
        if (kind == "fern" || kind == "crop") { lo = 0.08f; hi = 2.4f; }
        else if (kind == "nature") { lo = 0.25f; hi = 2.5f; }
        else { lo = 0.05f; hi = 1.5f; }
    }
}

static void syncAllParams(AppState& app) {
    for (auto& [key, b] : gNativeParamRows) {
        float lo = b->lo, hi = b->hi;
        nativeKindRange(app.nativeKind, key, lo, hi);
        if (lo != b->lo || hi != b->hi) {
            b->lo = lo;
            b->hi = hi;
            if (b->slider) vgui_widget_set_range(b->slider, lo, hi);
        }
    }
    for (auto& b : gParams) b.sync();
    for (auto& c : gChoices) c.sync();
    for (auto& c : gColors) c.sync();
    for (auto& t : gTexts) t.sync();
    if (gOrganHint) {
        const auto path = treegen::nativePathOf(app.nativeKind);
        if (path == treegen::NativePath::Rock) {
            vgui_widget_set_visible(gOrganHint, 0);
        } else if (path != treegen::NativePath::Tree) {
            vgui_widget_set_visible(gOrganHint, 1);
            vgui_widget_set_text(gOrganHint, path == treegen::NativePath::Nature
                ? (app.nativeType == "berry"
                       ? tr("生长阶段：结果密度 0 为营养期；开花占比 1 为盛花期；成熟转色调「新梢颜色」")
                       : tr("花果由原生配方固定；颜色请调「新梢颜色」"))
                : tr("花部由原生配方固定；颜色请调「新梢颜色」"));
        } else {
            vgui_widget_set_visible(gOrganHint, 1);
            const std::string organ = nativeTextVal(app, "organ");
            const bool active = organ == "flower" || organ == "fruit" || organ == "cone";
            vgui_widget_set_text(gOrganHint, active
                ? tr("花果已启用：可调整密度/尺寸/颜色")
                : tr("器官类型设为 花 / 果 / 球果 才生效"));
        }
    }
    for (auto& s : gSections) {
        if (!s.nativeOwned) continue;
        bool any = false;
        for (vgui_widget* w : s.rows) if (vgui_widget_get_visible(w)) { any = true; break; }
        vgui_widget_set_visible(s.header, any ? 1 : 0);
        vgui_widget_set_visible(s.content, (any && s.open) ? 1 : 0);
    }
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
        std::string json = recipeToJson(r);
        Recipe loaded;
        bool jsonOk = recipeFromJson(json, loaded, err) && loaded.name == r.name &&
                      std::abs(loaded.height - r.height) < 1e-4f;
        bool growthOk = true;
        if (r.growth.enabled) {
            GrowthResult g = simulateGrowth(r);
            growthOk = g.height > 0.0f && g.radius > 0.0f;
        }
        std::printf("[%s] tri=%zu wood=%zu leaf=%zu branch=%zu colliders=%zu | det=%d bounds=%d lod=%d/%d imp=%d glb=%d json=%d growth=%d\n",
                    name.c_str(), a.triangleCount(), a.wood.vertices.size(), a.foliage.vertices.size(),
                    a.branchCount, a.colliders.size(), deterministic, boundsOk, lodOk, lodSelect,
                    impOk, glb, jsonOk, growthOk);
        ok = ok && deterministic && boundsOk && lodOk && lodSelect && impOk && glb && jsonOk && growthOk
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
        gp.detail = "balanced";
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
        // 全参数读写：所有 UI 字段键都能从原生读取，数值可写回并读回
        bool stateOk = false;
        {
            NativeRecipeState st;
            std::string e2;
            NativeRecipeSession* sess = nativeSessionCreate("Silver Birch", e2);
            stateOk = sess != nullptr;
            if (sess) {
                stateOk = stateOk && nativeSessionReadAll(sess, nativeNumberKeys(), nativeTextKeys(), st, e2) &&
                    st.numbers.size() >= 50 && st.texts.size() >= 15;
                double actual = 0.0;
                stateOk = stateOk && nativeSessionSetNumber(sess, "height", 7.5, actual, e2) &&
                    std::fabs(actual - 7.5) < 0.01;
                stateOk = stateOk && nativeSessionSetText(sess, "barkType", "paper", e2);
                nativeSessionDestroy(sess);
            }
        }
        // 网格 LOD：原生三级几何密度递减 + 百分比阈值四档选择（含替代模型）与滞回
        bool lodChainOk = false;
        {
            // 原版 fF 默认阈值：109,304 三角形 -> l=1.0198 -> 59 / 19 / 6 %
            int autoThr[3] = { 0, 0, 0 };
            {
                AppState probe;
                probe.lodSlots.assign(1, LodSlot{});
                probe.lodSlots[0].triangles = 109304;
                lodComputeAuto(probe, autoThr);
            }
            bool autoOk = autoThr[0] == 59 && autoThr[1] == 19 && autoThr[2] == 6;
            float thr[3] = { 59.0f, 19.0f, 6.0f };
            const bool pickOk = lodPickLevel(thr, 3, 8.0f, 70.0f, 0) == 0 &&
                          lodPickLevel(thr, 3, 8.0f, 50.0f, 0) == 1 &&
                          lodPickLevel(thr, 3, 8.0f, 21.0f, 1) == 1 &&
                          lodPickLevel(thr, 3, 8.0f, 15.0f, 1) == 2 &&
                          lodPickLevel(thr, 3, 8.0f, 5.0f, 2) == 3 &&
                          // 滞回：从粗档回到细档需要超过阈值 8%
                          lodPickLevel(thr, 3, 8.0f, 60.0f, 1) == 1 &&
                          lodPickLevel(thr, 3, 8.0f, 64.0f, 1) == 0 &&
                          lodPickLevel(thr, 3, 8.0f, 20.0f, 2) == 2 &&
                          lodPickLevel(thr, 3, 8.0f, 22.0f, 2) == 1 &&
                          lodPickLevel(thr, 3, 8.0f, 6.3f, 3) == 3 &&
                          lodPickLevel(thr, 3, 8.0f, 6.6f, 3) == 2;
            std::string e3;
            NativeRecipeSession* lsess = nativeSessionCreate("Silver Birch", e3);
            size_t tri[3] = { 0, 0, 0 };
            float derived[3] = { 1.0f, 0.2095f, 0.0439f };
            bool grewAll = lsess != nullptr;
            if (grewAll) {
                NativePlantData d0;
                grewAll = nativeGrowLod(lsess, 1.0f, d0, e3) &&
                          !d0.wood.vertices.empty() && !d0.foliage.vertices.empty();
                tri[0] = d0.wood.triangleCount() + d0.foliage.triangleCount();
                lodComputeFactors(static_cast<int>(tri[0]), derived);
                float oakFactors[3] = { 0.0f, 0.0f, 0.0f };
                lodComputeFactors(216196, oakFactors);
                const bool factorOk = derived[0] == 1.0f && derived[1] > 0.0f &&
                                      derived[1] < 1.0f && derived[2] < derived[1] &&
                                      std::abs(derived[1] * derived[1] - derived[2]) < 1e-6f &&
                                      std::abs(oakFactors[1] - 0.209492f) < 1e-4f &&
                                      std::abs(oakFactors[2] - 0.043887f) < 1e-4f;
                autoOk = autoOk && factorOk;
                mr::VegetationMesh vm = toVegetationMesh(d0.wood, d0.foliage,
                    {}, {}, {}, 0, 0, {}, 0, 0, glm::vec4(1.0f), glm::vec4(1.0f), d0.height);
                for (const auto& wg : d0.woodGrids)
                    vm.grids.push_back({ wg.first, wg.rows, wg.cols, wg.level });
                tri[0] = vm.indices.size() / 3;
                for (int i = 1; i < 3 && grewAll; ++i) {
                    mr::VegetationMesh lm = lodResampleMesh(vm, derived[i]);
                    grewAll = grewAll && !lm.indices.empty();
                    tri[i] = lm.indices.size() / 3;
                }
            }
            if (lsess) nativeSessionDestroy(lsess);
            const bool decOk = grewAll && tri[0] > tri[1] && tri[1] > tri[2];
            lodChainOk = autoOk && pickOk && grewAll && decOk;
            std::printf("网格 LOD: 自动阈值=%d 阈值与滞回=%d 递减=%d (%zu > %zu > %zu)\n",
                        autoOk, pickOk, decOk, tri[0], tri[1], tri[2]);
        }
        bool nativeOk = catOk && hasOak && hasBirch && defaultsOk && texOk && meshOk && stateOk && lodChainOk;
        std::printf("原生库: 目录=%zu oak=%d birch=%d 默认=%d 生长=%d 贴图=%d 网格=%d 参数=%d LOD=%d | %s\n",
                    catalog.size(), hasOak, hasBirch, defaultsOk, grew, texOk, meshOk, stateOk, lodChainOk,
                    nativeOk ? "OK" : "FAIL");
        ok = ok && nativeOk;
    }
    std::printf("字体集: vgui | 字体名=%s\n", fontSpec.c_str());
    std::printf("SELFTEST %s\n", ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}

static const char* kFilterLabels[6] = { "全部", "乔木", "灌木", "花草", "林下", "内置" };
static float gChipH = 28.0f; // 芯片高度（创建工具栏时记录，切语言加宽时沿用）

static void updateFilterChips(AppState& app) {
    for (int i = 0; i < 6; ++i) {
        if (!app.filterButtons[i]) continue;
        vgui_widget_set_text(app.filterButtons[i], tr(kFilterLabels[i]));
        // 英文标签比中文宽（Flowers/Undergrowth…）：按实测文本加宽芯片，
        // 避免固定 56px 时相邻芯片文字重叠。
        vgui_context* ctx = vgui_widget_get_context(app.filterButtons[i]);
        const float scale = ctx ? std::max(vgui_context_get_ui_scale(ctx), 0.01f) : 1.0f;
        const char* t = vgui_widget_get_text(app.filterButtons[i]);
        const float need = t && *t
            ? std::ceil(vgui_widget_measure_text(app.filterButtons[i], t) / scale) + 14.0f
            : 56.0f;
        vgui_widget_set_size(app.filterButtons[i], std::max(56.0f, need), gChipH);
        vgui_widget_set_background(app.filterButtons[i], i == app.libraryFilter ? kRgb(42, 96, 74) : kPanel2);
    }
}

static std::string nativeKindOf(const std::string& name) {
    for (const auto& s : nativeSpeciesCatalog())
        if (s.name == name) return s.kind;
    return "";
}

// 固定宽度按钮注册表：英文文本比中文宽，切语言后按当前文本自适应加宽防止溢出。
// registerFitButton 在创建按钮时登记（minW 为中文下的原始宽度），refitButtons 在切语言后统一重测。
struct FitButton { vgui_widget* w; float minW; float h; float padX; };
static std::vector<FitButton> gFitButtons;
static void registerFitButton(vgui_widget* w, float minW, float h, float padX) {
    if (w) gFitButtons.push_back({w, minW, h, padX});
}
static void refitButtons() {
    for (const FitButton& fb : gFitButtons) {
        if (!fb.w) continue;
        vgui_context* ctx = vgui_widget_get_context(fb.w);
        const float scale = ctx ? std::max(vgui_context_get_ui_scale(ctx), 0.01f) : 1.0f;
        const char* t = vgui_widget_get_text(fb.w);
        const float need = t && *t
            ? std::ceil(vgui_widget_measure_text(fb.w, t) / scale) + fb.padX * 2.0f
            : fb.minW;
        vgui_widget_set_size(fb.w, std::max(fb.minW, need), fb.h);
    }
    // 参数下拉按钮：按当前语言重测所有选项的最宽标签（含下拉箭头与左右 padding），更新最小宽度
    for (auto& c : gChoices) {
        if (!c.button || c.labels.empty()) continue;
        vgui_context* ctx = vgui_widget_get_context(c.button);
        const float scale = ctx ? std::max(vgui_context_get_ui_scale(ctx), 0.01f) : 1.0f;
        float widestLabel = 0.0f;
        for (const auto& l : c.labels) {
            const std::string t = std::string(tr(l.c_str())) + "  ▼";
            widestLabel = std::max(widestLabel, std::ceil(vgui_widget_measure_text(c.button, t.c_str()) / scale));
        }
        const float minBtnW = std::max(120.0f, widestLabel + 24.0f);
        vgui_widget_set_min_size(c.button, minBtnW, gRowH);
        if (minBtnW > 180.0f) vgui_widget_set_size(c.button, minBtnW, gRowH);
    }
}

// 细分类型：目录顺序与 tg_species_name 一致，按名称查表得到上游真实类型
static std::string nativeTypeOf(const std::string& name) {
    const auto& catalog = nativeSpeciesCatalog();
    for (uint32_t i = 0; i < catalog.size(); ++i)
        if (catalog[i].name == name) return treegen::nativeSpeciesType(i);
    return "tree";
}

// 每个条目最近一次编辑后的状态：切换离开时保存，切回来时恢复；点「恢复预设」时清除。
// 内置树/植株直接缓存整份配方（含未暴露给 UI 的字段）；原生配方缓存读回的全部键值。
struct NativeEditSnapshot {
    std::unordered_map<std::string, double> numbers;
    std::unordered_map<std::string, std::string> texts;
};
static std::unordered_map<std::string, NativeEditSnapshot> gNativeEdits;
static std::unordered_map<std::string, Recipe> gBuiltinTreeEdits;
static std::unordered_map<std::string, PlantRecipe> gBuiltinPlantEdits;

static void saveCurrentEdits(AppState& app) {
    if (app.nativeMode) {
        if (!app.nativeSpecies.empty() && app.nativeSession)
            gNativeEdits[app.nativeSpecies] = { app.nativeNum, app.nativeText };
    } else if (app.plantMode) {
        if (!app.plant.recipe.name.empty())
            gBuiltinPlantEdits[app.plant.recipe.name] = app.plant.recipe;
    } else if (!app.recipe.name.empty()) {
        gBuiltinTreeEdits[app.recipe.name] = app.recipe;
    }
}

static void restoreNativeSnapshot(AppState& app, const NativeEditSnapshot& snap) {
    std::string err;
    // leafSource / barkSource 被写入时会借用供体的叶形/树皮字段（顺带改写一批键），
    // 必须先写它们，再用快照里的其余字段覆盖，才能准确还原保存时那份配方。
    for (const char* key : { "leafSource", "barkSource" }) {
        auto it = snap.texts.find(key);
        if (it != snap.texts.end())
            (void)nativeSessionSetText(app.nativeSession, key, it->second, err);
    }
    for (const auto& [key, value] : snap.texts) {
        if (key == "leafSource" || key == "barkSource") continue;
        (void)nativeSessionSetText(app.nativeSession, key, value, err);
    }
    for (const auto& [key, value] : snap.numbers) {
        double actual = value;
        (void)nativeSessionSetNumber(app.nativeSession, key, value, actual, err);
    }
    refreshNativeState(app);
}

// 读取原生物种默认配方，写入编辑器状态（切换原生物种 / 回到原生模式时调用）；
// restoreSaved 为真且该物种有缓存编辑状态时，恢复缓存而不是默认配方。
static void applyNativeDefaults(AppState& app, const std::string& name, bool restoreSaved = false) {
    app.nativeSpecies = name;
    app.nativeKind = nativeKindOf(name);
    app.nativeType = nativeTypeOf(name);
    nativeSessionDestroy(app.nativeSession);
    std::string err;
    app.nativeSession = nativeSessionCreate(name, err);
    if (!app.nativeSession) {
        app.nativeNum.clear(); app.nativeText.clear(); app.nativeHas.clear();
        notify(app, trf("原生配方创建失败: %1", err));
        return;
    }
    refreshNativeState(app);
    if (restoreSaved) {
        auto it = gNativeEdits.find(name);
        if (it != gNativeEdits.end()) {
            restoreNativeSnapshot(app, it->second);
            return;
        }
    }
    // 草本在 balanced 下只是一张整株绘画卡片，编辑器中默认用 closeup 才是 3D 植株。
    if (app.nativeKind != "tree" && app.nativeKind != "shrub" &&
        nativeTextVal(app, "detail") == "balanced" &&
        nativeSessionSetText(app.nativeSession, "detail", "closeup", err)) {
        app.nativeText["detail"] = "closeup";
        app.nativeHas["detail"] = true;
    }
}

static float setNativeNumber(AppState& app, const std::string& key, float value) {
    double actual = static_cast<double>(value);
    std::string err;
    if (!nativeSessionSetNumber(app.nativeSession, key, static_cast<double>(value), actual, err)) {
        notify(app, trf("设置失败(%1): %2", key, err));
        return static_cast<float>(nativeNumVal(app, key, value));
    }
    app.nativeNum[key] = actual;
    app.nativeHas[key] = true;
    app.dirty = true;
    return static_cast<float>(actual);
}

static bool setNativeText(AppState& app, const std::string& key, const std::string& value, bool refreshAll) {
    std::string err;
    if (!nativeSessionSetText(app.nativeSession, key, value, err)) {
        notify(app, trf("设置失败(%1): %2", key, err));
        return false;
    }
    app.nativeText[key] = value;
    app.nativeHas[key] = true;
    if (refreshAll) {
        // 叶形/树皮借用会连带改动大量字段，重新读取整份配方；其余保持编辑器当前值。
        const std::string keepDetail = key == "detail" ? std::string() : nativeTextVal(app, "detail");
        refreshNativeState(app);
        if (!keepDetail.empty() && key != "detail") {
            if (nativeTextVal(app, "detail") != keepDetail &&
                nativeSessionSetText(app.nativeSession, "detail", keepDetail, err)) {
                app.nativeText["detail"] = keepDetail;
                app.nativeHas["detail"] = true;
            }
        }
        syncAllParams(app);
    }
    app.dirty = true;
    return true;
}

// 统一筛选：原生与内置条目共用五个类别芯片（0 全部 1 乔木 2 灌木 3 花草 4 林下 5 内置）
static bool nativeFilterPass(const std::string& kind, int filter) {
    switch (filter) {
    case 1: return kind == "tree";
    case 2: return kind == "shrub";
    case 3: return kind == "flower" || kind == "fern" || kind == "crop";
    case 4: return kind == "grass" || kind == "nature" || kind == "rock";
    case 5: return false; // 内置芯片只显示内置条目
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
    app.visibleKinds.clear();
    app.visibleSrc.clear();
    const std::string query = lowerAscii(app.searchQuery);
    // 原生库 2137 物种
    const auto& catalog = nativeSpeciesCatalog();
    for (uint32_t i = 0; i < catalog.size(); ++i) {
        const auto& s = catalog[i];
        if (!nativeFilterPass(s.kind, app.libraryFilter)) continue;
        const std::string tag = treegen::nativeSpeciesType(i);
        if (!query.empty()) {
            std::string hay = lowerAscii(s.name + " " + s.kind + " " + tag + " "
                + presetZhRaw(s.name) + " " + nativeTypeAliases(tag));
            if (hay.find(query) == std::string::npos) continue;
        }
        app.visibleNames.push_back(s.name);
        app.visibleKinds.push_back(tag);
        app.visibleSrc.push_back(0);
    }
    // 内置库（树种预设 + 植株预设）作为选项与原生库共存，标签以 [内置·树种]/[内置·植株] 区分
    // （内置 44 个预设名与原生目录物种同名，必须用来源前缀避免与原生条目混淆）
    for (const auto& n : presetNames()) {
        Recipe pr = preset(n);
        bool pass = app.libraryFilter == 0 || app.libraryFilter == 5 ||
            (app.libraryFilter == 1 && pr.form != TreeForm::Shrub) ||
            (app.libraryFilter == 2 && pr.form == TreeForm::Shrub);
        if (!pass) continue;
        if (!query.empty()) {
            std::string hay = lowerAscii(n + " " + pr.species + " " + presetZhRaw(n) + " 内置 树种 builtin");
            if (hay.find(query) == std::string::npos) continue;
        }
        app.visibleNames.push_back(n);
        app.visibleKinds.push_back(pr.form == TreeForm::Shrub ? "shrub" : "tree");
        app.visibleSrc.push_back(1);
    }
    for (const auto& n : plantPresetNames()) {
        bool pass = app.libraryFilter == 0 || app.libraryFilter == 3 || app.libraryFilter == 5;
        if (!pass) continue;
        if (!query.empty()) {
            std::string hay = lowerAscii(n + " " + presetZhRaw(n) + " 内置 植株 builtin plant");
            if (hay.find(query) == std::string::npos) continue;
        }
        app.visibleNames.push_back(n);
        app.visibleKinds.push_back("plant");
        app.visibleSrc.push_back(2);
    }
    for (size_t i = 0; i < app.visibleNames.size(); ++i) {
        const std::string& n = app.visibleNames[i];
        const uint8_t src = app.visibleSrc[i];
        std::string label;
        if (src == 0) label = trf("[%1] %2", nativeTypeZh(app.visibleKinds[i]), presetZhName(n));
        else if (src == 1) label = trf("[内置·树种] %1", presetZhName(n));
        else label = trf("[内置·植株] %1", presetZhName(n));
        vgui_item_id id = vgui_list_add_item(app.libraryList,
            label.c_str(), reinterpret_cast<void*>(i + 1));
        bool selected = src == 0 ? (app.nativeMode && app.nativeSpecies == n)
            : src == 1 ? (!app.nativeMode && !app.plantMode && app.recipe.name == n)
                       : (!app.nativeMode && app.plantMode && app.plant.recipe.name == n);
        if (selected) vgui_list_select(app.libraryList, id, 1);
    }
    app.libraryBusy = wasBusy;
}

// 键入走 VGUI_EVENT_TEXT，粘贴/撤销走 vgui_widget_on_text；统一入口并按文本去重，
// 避免同一改动触发两条路径时重复重建 2137 项列表。
static void onSearchTextChanged(vgui_widget* w, const char* text, void* user) {
    (void)w;
    auto* app = static_cast<AppState*>(user);
    std::string next = text ? text : "";
    if (next == app->searchQuery) return;
    app->searchQuery = std::move(next);
    refreshLibrary(*app);
}

static void selectSpecies(AppState& app, vgui_item_id item) {
    void* user = vgui_list_get_item_user(app.libraryList, item);
    intptr_t idx = reinterpret_cast<intptr_t>(user) - 1;
    if (idx < 0 || static_cast<size_t>(idx) >= app.visibleNames.size()) return;
    const std::string name = app.visibleNames[static_cast<size_t>(idx)];
    const uint8_t src = app.visibleSrc[static_cast<size_t>(idx)];
    const bool same = (src == 0 && app.nativeMode && app.nativeSpecies == name) ||
                      (src == 1 && !app.nativeMode && !app.plantMode && app.recipe.name == name) ||
                      (src == 2 && !app.nativeMode && app.plantMode && app.plant.recipe.name == name);
    if (same) {
        notify(app, trf("当前已是该条目: %1", presetZhName(name)));
        return;
    }
    // 离开当前条目前保存它的编辑状态，之后切回来时恢复
    saveCurrentEdits(app);
    if (src == 0) {
        // 原生物种：切换回原生模式（与内置库共存，按条目来源自动切换）
        const bool wasNative = app.nativeMode;
        app.nativeMode = true;
        app.plantMode = false;
        applyNativeDefaults(app, name, true);
        app.lodActive = 0; // 切物种后 LOD 从最细档重新按滞回选择
        syncAllParams(app);
        updateModePanes(app);
        frameCamera(app);
        app.dirty = true;
        notify(app, wasNative ? trf("已切换原生物种: %1", name) : trf("已切换到原生库: %1", name));
        return;
    }
    app.nativeMode = false;
    if (src == 2) {
        auto it = gBuiltinPlantEdits.find(name);
        app.plant.recipe = it != gBuiltinPlantEdits.end() ? it->second : plantPreset(name);
        app.recipe.name = app.plant.recipe.name;
        app.recipe.species = app.plant.recipe.name;
        app.recipe.height = app.plant.recipe.height;
        app.plantMode = true;
        notify(app, trf("已切换内置植株: %1", presetZhName(name)));
    } else {
        app.plantMode = false;
        app.baseRecipe = preset(name);
        auto it = gBuiltinTreeEdits.find(name);
        app.recipe = it != gBuiltinTreeEdits.end() ? it->second : app.baseRecipe;
        notify(app, trf("已切换内置树种: %1", presetZhName(name)));
    }
    updateModePanes(app);
    app.lodActive = 0;
    syncAllParams(app);
    frameCamera(app);
    app.dirty = true;
}

// 语言切换后手动重刷的组合文本：vgui 只自动重刷 set_text_key 绑定的控件，
// 分节标题/下拉按钮/菜单项/提示行/列表条目等拼装文本在这里统一重刷。
static void applyLanguageTexts(AppState& app) {
    for (auto& s : gSections) updateSectionHeader(s);
    for (auto& c : gChoices) {
        if (c.menu) {
            const int count = vgui_menu_get_count(c.menu);
            for (int i = 0; i < count && i < static_cast<int>(c.labels.size()); ++i) {
                vgui_item_id id = vgui_menu_get_item_at(c.menu, i);
                if (id) vgui_menu_set_item_text(c.menu, id, tr(c.labels[static_cast<size_t>(i)]).c_str());
            }
        }
        c.sync();
    }
    for (auto& c : gColors)
        if (c.swatch) vgui_widget_set_tooltip(c.swatch, tr("点击打开色盘"));
    if (app.tabs) {
        vgui_tab_set_title(app.tabs, app.shapeTab, tr("形状"));
        vgui_tab_set_title(app.tabs, app.matTab, tr("材质"));
        vgui_tab_set_title(app.tabs, app.windTab, tr("风效"));
        vgui_tab_set_title(app.tabs, app.lodTab, tr("LOD"));
    }
    // LOD 状态行是动态文本：清掉缓存，下一帧按新语言重写
    if (app.searchEdit) vgui_edit_set_placeholder(app.searchEdit, tr("搜索物种…"));
    if (app.footerWind) vgui_widget_set_text(app.footerWind, app.windOn ? tr("风效: 开") : tr("风效: 关"));
    if (app.footerGrid) vgui_widget_set_text(app.footerGrid, app.showGrid ? tr("网格: 开") : tr("网格: 关"));
    if (app.btnLang) {
        // 下拉按钮显示当前语言；语言名始终用自身语言书写，不参与翻译
        vgui_widget_set_text(app.btnLang, i18nEn() ? "English  ▼" : "简体中文  ▼");
    }
    updateFilterChips(app);   // 芯片文本
    refitButtons();           // 固定宽度按钮与参数下拉按钮按新语言文本自适应加宽
    syncAllParams(app);       // 花果提示行
    finalizeCaptionWidth();   // 英文标签宽度可能不同，重测统一列宽
    refreshLibrary(app);      // 列表条目（细分类型/预设中文名随语言变化）
}

static void setLanguage(AppState& app, const char* lang) {
    if (!gI18nCtx || !lang || !*lang) return;
    vgui_context_set_language(gI18nCtx, lang); // vgui 自动重刷所有 text_key 绑定
    applyLanguageTexts(app);
    notify(app, std::string_view(lang) == "zh-CN" ? tr("语言：简体中文") : tr("语言：English"));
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
    // UI 的 2D 矢量上下文按 8x MSAA 创建；设备不支持时后端向下钳制
    backend->msaa_samples = 8;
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
    const int uiMsaa = backend->samplecount == SDL_GPU_SAMPLECOUNT_8 ? 8
                     : backend->samplecount == SDL_GPU_SAMPLECOUNT_4 ? 4
                     : backend->samplecount == SDL_GPU_SAMPLECOUNT_2 ? 2 : 1;
    std::cerr << "UI MSAA: " << uiMsaa << "x\n";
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
    const glm::vec3 vegSunDir = kVegSunDir;
    const glm::vec3 vegSunColor = kVegSunColor;
    const glm::vec3 vegSkyColor = kVegSkyColor;
    const glm::vec3 vegGroundColor = kVegGroundColor;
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
    // i18n：加载 zh-CN / en 双语文本表并按系统语言激活（须在建 UI 前注册）
    const std::string i18nLang = loadI18n(ui, findI18nDir(exeDir));
    std::cerr << "UI language: " << i18nLang << "\n";

    AppState app;
    app.leafDir = findLeafDir(exeDir);
    app.plantDir = findPlantDir(exeDir);
    app.renderer = &renderer;
    app.viewport = viewport;
    // 默认原生模式：启动即载入默认物种（English Oak）的完整配方
    {
        std::string pick;
        const auto& cat = nativeSpeciesCatalog();
        for (const auto& s : cat) if (s.name == "English Oak") { pick = s.name; break; }
        if (pick.empty() && !cat.empty()) pick = cat.front().name;
        if (!pick.empty()) applyNativeDefaults(app, pick);
    }
    frameCamera(app);

    // ---- vgui tree ----
    vgui_widget* root = vgui_root(ui);
    vgui_widget_set_grow(root, 1.0f);
    vgui_widget_set_align_items(root, VGUI_ALIGN_STRETCH);
    vgui_widget_set_layout(root, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_padding(root, 6, 6, 6, 6);
    vgui_widget_set_gap(root, 6);
    vgui_widget_set_background(root, kPanel);
    ensureRowMetrics(root);
    const float toolH = std::max(28.0f, std::ceil(gRowLineH) + 10.0f);
    gChipH = toolH;

    vgui_widget* toolbar = vgui_widget_add(root, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(toolbar, VGUI_LAYOUT_ROW);
    vgui_widget_set_padding(toolbar, 6, 4, 6, 4);
    vgui_widget_set_gap(toolbar, 6);
    vgui_widget* title = vgui_widget_add(toolbar, VGUI_LABEL, "TreeGen · vgui + mr");
    vgui_widget_set_size(title, 170, toolH);
    vgui_widget_set_text_color(title, kAccent);

    const char* filterNames[6] = { "全部", "乔木", "灌木", "花草", "林下", "内置" };
    for (int i = 0; i < 6; ++i) {
        vgui_widget* chip = vgui_widget_add(toolbar, VGUI_BUTTON, tr(filterNames[i]));
        vgui_widget_set_size(chip, 56, toolH);
        vgui_widget_set_padding(chip, 6, 2, 6, 2);
        vgui_widget_set_background(chip, i == 0 ? kRgb(42, 96, 74) : kPanel2);
        app.filterButtons[i] = chip;
    }
    vgui_widget* btnSeed = vgui_widget_add(toolbar, VGUI_BUTTON, tr("随机种子"));
    vgui_widget_set_text_key(btnSeed, "随机种子");
    vgui_widget_set_size(btnSeed, 84, toolH);
    vgui_widget_set_padding(btnSeed, 8, 2, 8, 2);
    registerFitButton(btnSeed, 84, toolH, 8);
    vgui_widget* btnGlb = vgui_widget_add(toolbar, VGUI_BUTTON, tr("导出 GLB"));
    vgui_widget_set_text_key(btnGlb, "导出 GLB");
    vgui_widget_set_size(btnGlb, 84, toolH);
    vgui_widget_set_padding(btnGlb, 8, 2, 8, 2);
    registerFitButton(btnGlb, 84, toolH, 8);
    app.btnLang = vgui_widget_add(toolbar, VGUI_BUTTON, i18nEn() ? "English  ▼" : "简体中文  ▼");
    vgui_widget_set_size(app.btnLang, 104, toolH);
    vgui_widget_set_padding(app.btnLang, 8, 2, 8, 2);
    registerFitButton(app.btnLang, 104, toolH, 8);
    // 语言下拉菜单：语言名固定用各自语言书写，不经过翻译表
    app.langMenu = vgui_widget_create(ui, VGUI_MENU, nullptr);
    {
        vgui_item_id idZh = vgui_menu_add_item(app.langMenu, "简体中文");
        vgui_menu_set_item_user(app.langMenu, idZh, reinterpret_cast<void*>(static_cast<intptr_t>(0)));
        vgui_item_id idEn = vgui_menu_add_item(app.langMenu, "English");
        vgui_menu_set_item_user(app.langMenu, idEn, reinterpret_cast<void*>(static_cast<intptr_t>(1)));
    }
    updateFilterChips(app);

    vgui_widget* mainRow = vgui_widget_add(root, VGUI_PANEL, nullptr);
    vgui_widget_set_grow(mainRow, 1.0f);
    vgui_widget_set_align_items(mainRow, VGUI_ALIGN_STRETCH);
    vgui_widget_set_layout(mainRow, VGUI_LAYOUT_ROW);
    vgui_widget_set_gap(mainRow, 6);

    vgui_widget* left = vgui_widget_add(mainRow, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(left, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_size(left, 304, 0);
    vgui_widget_set_align_self(left, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(left, 8, 8, 8, 8);
    vgui_widget_set_gap(left, 6);
    vgui_widget_set_background(left, kPanel2);
    app.searchEdit = vgui_widget_add(left, VGUI_EDIT, nullptr);
    vgui_widget_set_size(app.searchEdit, 288, gRowH + 6.0f);
    styleRowEdit(app.searchEdit);
    vgui_edit_set_placeholder(app.searchEdit, tr("搜索物种…"));
    app.libraryList = vgui_widget_add(left, VGUI_LIST, nullptr);
    vgui_widget_set_grow(app.libraryList, 1.0f);
    vgui_widget_set_align_self(app.libraryList, VGUI_ALIGN_STRETCH);
    vgui_widget_set_size(app.libraryList, 288, 600);

    app.viewportWidget = vgui_widget_add(mainRow, VGUI_CUSTOM, nullptr);
    vgui_widget_set_grow(app.viewportWidget, 1.0f);
    vgui_widget_set_align_self(app.viewportWidget, VGUI_ALIGN_STRETCH);
    vgui_widget_set_background(app.viewportWidget, kRgb(10, 15, 18));

    vgui_widget* right = vgui_widget_add(mainRow, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(right, VGUI_LAYOUT_COLUMN);
    vgui_widget_set_size(right, 384, 0);
    vgui_widget_set_align_self(right, VGUI_ALIGN_STRETCH);
    vgui_widget_set_padding(right, 8, 8, 8, 8);
    vgui_widget_set_gap(right, 4);
    vgui_widget_set_background(right, kPanel2);
    vgui_widget* inspectorTitle = vgui_widget_add(right, VGUI_LABEL, tr("参数检查器"));
    vgui_widget_set_text_key(inspectorTitle, "参数检查器");
    vgui_widget_set_size(inspectorTitle, 340, gRowH);
    vgui_widget_set_text_color(inspectorTitle, kAccent);
    app.statsLabel = vgui_widget_add(right, VGUI_LABEL, "");
    vgui_widget_set_size(app.statsLabel, 340, gRowH);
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
    vgui_widget* windPage = makePage();
    vgui_widget* lodPage = makePage();
    app.tabs = tabs;
    app.shapeTab = vgui_tab_add(tabs, tr("形状"), shapePage);
    app.matTab = vgui_tab_add(tabs, tr("材质"), matPage);
    app.windTab = vgui_tab_add(tabs, tr("风效"), windPage);
    app.lodTab = vgui_tab_add(tabs, tr("LOD"), lodPage);
    vgui_tab_set_closeable(tabs, app.shapeTab, 0);
    vgui_tab_set_closeable(tabs, app.matTab, 0);
    vgui_tab_set_closeable(tabs, app.windTab, 0);
    vgui_tab_set_closeable(tabs, app.lodTab, 0);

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
        vgui_widget_set_text_key(a, leftText);
        vgui_widget_set_size(a, 170, gRowH + 4.0f);
        vgui_widget_set_padding(a, 8, 2, 8, 2);
        registerFitButton(a, 170, gRowH + 4.0f, 8);
        vgui_widget* b = vgui_widget_add(row, VGUI_BUTTON, rightText);
        vgui_widget_set_text_key(b, rightText);
        vgui_widget_set_size(b, 170, gRowH + 4.0f);
        vgui_widget_set_padding(b, 8, 2, 8, 2);
        registerFitButton(b, 170, gRowH + 4.0f, 8);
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
        btnResetPlant = vgui_widget_add(row, VGUI_BUTTON, tr("恢复植株预设"));
        vgui_widget_set_text_key(btnResetPlant, "恢复植株预设");
        vgui_widget_set_size(btnResetPlant, 200, gRowH + 4.0f);
        vgui_widget_set_padding(btnResetPlant, 8, 2, 8, 2);
        registerFitButton(btnResetPlant, 200, gRowH + 4.0f, 8);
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

    // —— 形状页 / 材质页 · 原生（treegen-native）：全部可写配方参数 ——
    vgui_widget* shapeNative = makePane(shapePage);
    app.shapeNativePane = shapeNative;
    vgui_widget* matNative = makePane(matPage);
    app.matNativePane = matNative;

    // —— 风效页 · 着色器风效（对全部模式生效；原版 HTML 面板 5 参数） ——
    {
        vgui_widget* windPane = makePane(windPage);
        vgui_widget* sec = addSection(windPane, "着色器风效", true);
        addNumberRow(sec, app, "强度", 0.0f, 2.0f, 0.01f,
            [&app]() { return app.windStrength; },
            [&app](float v) { app.windStrength = v; });
        addNumberRow(sec, app, "速度", 0.0f, 4.0f, 0.01f,
            [&app]() { return app.windSpeed; },
            [&app](float v) { app.windSpeed = v; });
        addNumberRow(sec, app, "方向", 0.0f, 360.0f, 1.0f,
            [&app]() { return app.windDir; },
            [&app](float v) { app.windDir = v; },
            "°");
        addNumberRow(sec, app, "叶片颤动", 0.0f, 2.0f, 0.01f,
            [&app]() { return app.windFlutter; },
            [&app](float v) { app.windFlutter = v; });
        addNumberRow(sec, app, "小蝶发率", 0.0f, 10.0f, 0.1f,
            [&app]() { return app.windFlutterHz; },
            [&app](float v) { app.windFlutterHz = v; },
            "Hz");
        auto addHint = [](vgui_widget* parent, const char* key) {
            vgui_widget* l = vgui_widget_add(parent, VGUI_LABEL, tr(key));
            vgui_widget_set_text_key(l, key);
            ensureRowMetrics(l);
            vgui_widget_set_size(l, 340, gRowH);
            vgui_widget_set_align_self(l, VGUI_ALIGN_STRETCH);
            vgui_widget_set_padding(l, 4, 0, 4, 0);
            vgui_widget_set_text_color(l, kMuted);
        };
        addHint(sec, "调整预览网格上的风效（GLB 导出不含风效动画）");
        addHint(sec, "摇摆 0.27 / 0.39 Hz · 颤动 1.27–2.39 Hz");
        addHint(sec, "小蝶发率叠加在颤动频率上，0 表示保持原频率");
    }
    // —— LOD 页 · 细节层级（参考原版 Level of detail：预览 / 三角形 / 低于 表格） ——
    vgui_widget* btnLodReset = nullptr;
    vgui_widget* btnLodBundle = nullptr;
    {
        vgui_widget* lodPane = makePane(lodPage);
        vgui_widget* sec = addSection(lodPane, "细节层级", true);
        const float kColPreview = 118.0f, kColTri = 100.0f, kColBelow = 92.0f;
        {
            vgui_widget* head = vgui_widget_add(sec, VGUI_PANEL, nullptr);
            vgui_widget_set_layout(head, VGUI_LAYOUT_ROW);
            vgui_widget_set_align_items(head, VGUI_ALIGN_CENTER);
            vgui_widget_set_align_self(head, VGUI_ALIGN_STRETCH);
            vgui_widget_set_padding(head, 4, 2, 4, 0);
            vgui_widget_set_gap(head, 4);
            auto header = [&head](const char* key, float w, float alignX) {
                vgui_widget* l = vgui_widget_add(head, VGUI_LABEL, tr(key));
                vgui_widget_set_text_key(l, key);
                ensureRowMetrics(l);
                vgui_widget_set_size(l, w, gRowH);
                vgui_widget_set_padding(l, 6, 0, 6, 0);
                vgui_widget_set_text_color(l, kMuted);
                vgui_widget_set_text_align(l, alignX, 0.5f);
                return l;
            };
            header("预览", kColPreview, 0.0f);
            header("三角形", kColTri, 1.0f);
            header("低于", kColBelow, 1.0f);
        }
        const char* rowKeys[kLodLevels] = { "LOD 0", "LOD 1", "LOD 2", "替代模型" };
        for (int i = 0; i < kLodLevels; ++i) {
            vgui_widget* row = vgui_widget_add(sec, VGUI_PANEL, nullptr);
            vgui_widget_set_layout(row, VGUI_LAYOUT_ROW);
            vgui_widget_set_align_items(row, VGUI_ALIGN_CENTER);
            vgui_widget_set_align_self(row, VGUI_ALIGN_STRETCH);
            vgui_widget_set_padding(row, 4, 1, 4, 1);
            vgui_widget_set_gap(row, 4);
            vgui_widget* btn = vgui_widget_add(row, VGUI_BUTTON, tr(rowKeys[i]));
            vgui_widget_set_text_key(btn, rowKeys[i]);
            vgui_widget_set_size(btn, kColPreview, gRowH + 8.0f);
            vgui_widget_set_padding(btn, 8, 2, 8, 2);
            vgui_widget_set_rounding(btn, 10.0f);
            vgui_widget_set_background(btn, kRgb(28, 41, 38));
            vgui_widget_set_text_color(btn, kRgb(190, 204, 196));
            vgui_widget_set_border(btn, kRgb(46, 64, 58), 1.0f);
            app.lodPreviewBtns[i] = btn;
            gLodPreviews.push_back({ &app, i });
            vgui_widget_on_event(btn, onLodPreviewClick, &gLodPreviews.back());

            vgui_widget* tri = vgui_widget_add(row, VGUI_LABEL, "—");
            ensureRowMetrics(tri);
            vgui_widget_set_size(tri, kColTri, gRowH);
            vgui_widget_set_padding(tri, 4, 0, 8, 0);
            vgui_widget_set_text_align(tri, 1.0f, 0.5f);
            vgui_widget_set_text_color(tri, kRgb(226, 235, 230));
            app.lodTriLabels[i] = tri;

            if (i == 0) {
                vgui_widget* base = vgui_widget_add(row, VGUI_LABEL, tr("基数"));
                vgui_widget_set_text_key(base, "基数");
                ensureRowMetrics(base);
                vgui_widget_set_size(base, kColBelow, gRowH);
                vgui_widget_set_padding(base, 4, 0, 8, 0);
                vgui_widget_set_text_align(base, 1.0f, 0.5f);
                vgui_widget_set_text_color(base, kRgb(226, 235, 230));
            } else {
                vgui_widget* edit = vgui_widget_add(row, VGUI_EDIT, "0");
                vgui_widget_set_size(edit, 68, gRowH);
                vgui_widget_set_min_size(edit, 46, gRowH);
                styleRowEdit(edit);
                vgui_widget_set_text_align(edit, 1.0f, 0.5f);
                app.lodBelowEdits[i - 1] = edit;
                gLodBelows.push_back({ &app, i - 1 });
                vgui_widget_on_event(edit, onLodBelowEdit, &gLodBelows.back());
                vgui_widget* pct = vgui_widget_add(row, VGUI_LABEL, "%");
                ensureRowMetrics(pct);
                vgui_widget_set_size(pct, 18, gRowH);
                vgui_widget_set_text_color(pct, kMuted);
            }
        }
        addHintLabel(sec, "当树占据视口高度低于所列百分比时切换。");
        addHintLabel(sec, "替代模型为 25 视角半球、带视差与重打光。");
        vgui_widget* btnLodBalance = nullptr;
        vgui_widget* btnLodFollow = nullptr;
        addActionRow(sec, "自动平衡", "跟随相机", &btnLodBalance, &btnLodFollow);
        gLodButtons.push_back({ &app, 0 });
        vgui_widget_on_event(btnLodBalance, onLodAction, &gLodButtons.back());
        gLodButtons.push_back({ &app, 1 });
        vgui_widget_on_event(btnLodFollow, onLodAction, &gLodButtons.back());
        app.lodBalanceBtn = btnLodBalance;
        app.lodFollowBtn = btnLodFollow;
        addChoiceRow(sec, app, "切换缓冲", { "0%", "5%", "8%", "10%", "15%", "20%", "25%", "30%" },
            [&app]() {
                int idx = 0;
                for (int i = 0; i < 8; ++i)
                    if (std::fabs(app.lodHysteresis - kLodHysteresisValues[i]) < 0.01f) idx = i;
                return idx;
            },
            [&app](int idx) { app.lodHysteresis = kLodHysteresisValues[std::clamp(idx, 0, 7)]; });
        addActionRow(lodPane, "重置 LOD", "导出 LOD 包", &btnLodReset, &btnLodBundle);
    }
    // 原生物种参数很多，顶部同样提供折叠/恢复默认入口（此前 onResetPreset 有 nativeMode 分支但没有按钮可达）
    vgui_widget* btnCollapseNative = nullptr;
    vgui_widget* btnResetNative = nullptr;
    addActionRow(shapeNative, "全部折叠", "恢复原生配方", &btnCollapseNative, &btnResetNative);
    {
        auto sectionFor = [](vgui_widget* parent, const char* title, bool open) -> Section* {
            addSection(parent, title, open);
            Section* s = &gSections.back();
            s->nativeOwned = true;
            return s;
        };
        auto isMatGroup = [](const std::string& g) {
            return g == "叶片与花果" || g == "树皮" || g == "贴图与渲染" || g == "岩石材质";
        };
        const size_t defCount = nativeParamDefs().size();
        Section* curSec = nullptr;
        std::string currentGroup;
        for (size_t di = 0; di < defCount; ++di) {
            const std::string key = nativeParamDefs()[di].key;
            const std::string group = nativeParamDefs()[di].group;
            if (group != currentGroup) {
                currentGroup = group;
                const bool open = group == "基础" || group == "叶片形状" || group == "花与果" ||
                    group == "叶片与花果" || group == "树皮";
                curSec = sectionFor(isMatGroup(group) ? matNative : shapeNative, group.c_str(), open);
            }
            auto vis = [&app, key]() { return nativeHasKey(app, key); };
            const NKind kind = nativeParamDefs()[di].kind;
            if (kind == NKind::Num || kind == NKind::Int) {
                ParamBinding* b = addNumberRow(curSec->content, app, nativeParamDefs()[di].label.c_str(),
                    nativeParamDefs()[di].lo, nativeParamDefs()[di].hi, nativeParamDefs()[di].step,
                    [&app, key]() { return static_cast<float>(nativeNumVal(app, key)); },
                    [&app, key](float v) { (void)setNativeNumber(app, key, v); },
                    nativeParamDefs()[di].unit, !nativeParamDefs()[di].noSlider, vis);
                curSec->rows.push_back(b->row);
                gNativeParamRows.emplace_back(key, b);
            } else if (kind == NKind::Flag) {
                ChoiceBinding* c = addChoiceRow(curSec->content, app, nativeParamDefs()[di].label.c_str(),
                    { "关", "开" },
                    [&app, key]() { return nativeNumVal(app, key, 0.0) >= 0.5 ? 1 : 0; },
                    [&app, key](int idx) { (void)setNativeNumber(app, key, idx ? 1.0f : 0.0f); }, vis);
                curSec->rows.push_back(c->row);
            } else if (kind == NKind::Color) {
                ColorBinding* cbind = addColorRow(curSec->content, app, nativeParamDefs()[di].label.c_str(),
                    [&app, key]() {
                        Vec3 c(0.5f, 0.5f, 0.5f);
                        parseHexColor(nativeTextVal(app, key).c_str(), c);
                        return c;
                    },
                    [&app, key](const Vec3& c) { (void)setNativeText(app, key, colorHex(c), false); }, vis);
                curSec->rows.push_back(cbind->row);
            } else if (kind == NKind::Choice) {
                const std::vector<std::string> opts = nativeParamDefs()[di].options;
                ChoiceBinding* c = addChoiceRow(curSec->content, app, nativeParamDefs()[di].label.c_str(), opts,
                    [&app, di]() {
                        const auto& d = nativeParamDefs()[di];
                        const std::string cur = nativeTextVal(app, d.key);
                        for (size_t i = 0; i < d.options.size(); ++i) if (d.options[i] == cur) return static_cast<int>(i);
                        return 0;
                    },
                    [&app, di](int idx) {
                        const auto& d = nativeParamDefs()[di];
                        if (idx < 0 || idx >= static_cast<int>(d.options.size())) return;
                        setNativeText(app, d.key, d.options[static_cast<size_t>(idx)], true);
                    }, vis);
                curSec->rows.push_back(c->row);
                if (key == "organ") {
                    gOrganHint = vgui_widget_add(curSec->content, VGUI_LABEL, "");
                    ensureRowMetrics(gOrganHint);
                    vgui_widget_set_size(gOrganHint, 340, gRowH);
                    vgui_widget_set_align_self(gOrganHint, VGUI_ALIGN_STRETCH);
                    vgui_widget_set_padding(gOrganHint, 4, 0, 4, 0);
                    vgui_widget_set_text_color(gOrganHint, kMuted);
                    curSec->rows.push_back(gOrganHint);
                }
            } else if (kind == NKind::ChoiceNum) {
                std::vector<std::string> opts = nativeParamDefs()[di].options;
                ChoiceBinding* c = addChoiceRow(curSec->content, app, nativeParamDefs()[di].label.c_str(), opts,
                    [&app, di]() {
                        const auto& d = nativeParamDefs()[di];
                        const double cur = nativeNumVal(app, d.key);
                        int best = 0;
                        double bestD = 1e300;
                        for (size_t i = 0; i < d.options.size(); ++i) {
                            const double ov = std::atof(d.options[i].c_str());
                            const double diff = std::fabs(ov - cur);
                            if (diff < bestD) { bestD = diff; best = static_cast<int>(i); }
                        }
                        return best;
                    },
                    [&app, di](int idx) {
                        const auto& d = nativeParamDefs()[di];
                        if (idx < 0 || idx >= static_cast<int>(d.options.size())) return;
                        (void)setNativeNumber(app, d.key, static_cast<float>(std::atof(d.options[static_cast<size_t>(idx)].c_str())));
                    }, vis);
                curSec->rows.push_back(c->row);
            } else { // Text
                TextBinding* tb = addTextRow(curSec->content, app, nativeParamDefs()[di].label.c_str(),
                    [&app, key]() { return nativeTextVal(app, key); },
                    [&app, key](const std::string& v) { return setNativeText(app, key, v, true); }, vis);
                curSec->rows.push_back(tb->row);
            }
        }
        Section* mapSec = nullptr;
        for (auto& s : gSections) if (s.nativeOwned && s.title == "贴图与渲染") mapSec = &s;
        if (mapSec) {
            ParamBinding* b = addNumberRow(mapSec->content, app, "树皮凹凸深度", 0.0f, 0.05f, 0.001f,
                [&app]() { return app.nativeBarkDepth; },
                [&app](float v) { app.nativeBarkDepth = v; app.dirty = true; });
            mapSec->rows.push_back(b->row);
        }
    }

    vgui_widget* footer = vgui_widget_add(right, VGUI_PANEL, nullptr);
    vgui_widget_set_layout(footer, VGUI_LAYOUT_ROW);
    vgui_widget_set_align_self(footer, VGUI_ALIGN_STRETCH);
    vgui_widget_set_gap(footer, 5);
    vgui_widget_set_padding(footer, 0, 2, 0, 0);
    vgui_widget* btnWind = vgui_widget_add(footer, VGUI_BUTTON, tr("风效: 开"));
    app.footerWind = btnWind;
    vgui_widget_set_size(btnWind, 118, gRowH + 4.0f);
    vgui_widget_set_padding(btnWind, 8, 2, 8, 2);
    registerFitButton(btnWind, 118, gRowH + 4.0f, 8);
    vgui_widget* btnGrid = vgui_widget_add(footer, VGUI_BUTTON, tr("网格: 开"));
    app.footerGrid = btnGrid;
    vgui_widget_set_size(btnGrid, 118, gRowH + 4.0f);
    vgui_widget_set_padding(btnGrid, 8, 2, 8, 2);
    registerFitButton(btnGrid, 118, gRowH + 4.0f, 8);
    vgui_widget* btnFrame = vgui_widget_add(footer, VGUI_BUTTON, tr("重置视角"));
    app.footerFrame = btnFrame;
    vgui_widget_set_text_key(btnFrame, "重置视角");
    vgui_widget_set_size(btnFrame, 118, gRowH + 4.0f);
    vgui_widget_set_padding(btnFrame, 8, 2, 8, 2);
    registerFitButton(btnFrame, 118, gRowH + 4.0f, 8);
    finalizeCaptionWidth();
    syncAllParams(app);
    updateModePanes(app);
    auto onCollapseAll = [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        bool anyOpen = false;
        for (auto& s : gSections)
            if (s.open && vgui_widget_get_visible(s.header)) { anyOpen = true; break; }
        for (auto& s : gSections) {
            if (!vgui_widget_get_visible(s.header)) continue; // 无可见参数的原生分组不参与
            s.open = !anyOpen;
            vgui_widget_set_visible(s.content, s.open ? 1 : 0);
            updateSectionHeader(s);
        }
        notify(*app, anyOpen ? tr("已折叠全部分组") : tr("已展开全部分组"));
    };
    vgui_widget_on_event(btnCollapse, onCollapseAll, &app);
    vgui_widget_on_event(btnCollapseNative, onCollapseAll, &app);
    auto onResetPreset = [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        if (app->nativeMode) {
            gNativeEdits.erase(app->nativeSpecies);
            applyNativeDefaults(*app, app->nativeSpecies);
            notify(*app, trf("已恢复原生默认配方: %1", presetZhName(app->nativeSpecies)));
        } else if (app->plantMode) {
            gBuiltinPlantEdits.erase(app->plant.recipe.name);
            app->plant.recipe = plantPreset(app->plant.recipe.name);
            notify(*app, tr("已恢复植株预设"));
        } else {
            gBuiltinTreeEdits.erase(app->recipe.name);
            app->recipe = app->baseRecipe;
            notify(*app, tr("已恢复树种预设"));
        }
        syncAllParams(*app);
        frameCamera(*app);
        app->dirty = true;
    };
    vgui_widget_on_event(btnReset, onResetPreset, &app);
    vgui_widget_on_event(btnResetPlant, onResetPreset, &app);
    vgui_widget_on_event(btnResetNative, onResetPreset, &app);

    app.statusLabel = vgui_widget_add(root, VGUI_LABEL, tr("就绪"));
    vgui_widget_set_size(app.statusLabel, 1200, gRowH);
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
        for (int i = 0; i < 6; ++i) if (app->filterButtons[i] == widget) { idx = i; break; }
        app->libraryFilter = idx;
        updateFilterChips(*app);
        refreshLibrary(*app);
    };
    for (int i = 0; i < 6; ++i) vgui_widget_on_event(app.filterButtons[i], onFilter, &app);

    vgui_widget_on_event(btnSeed, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        uint32_t seed = static_cast<uint32_t>(SDL_GetTicks() * 2654435761u % 999983u + 1u);
        if (app->nativeMode) { (void)setNativeNumber(*app, "seed", static_cast<float>(seed)); }
        else if (app->plantMode) app->plant.recipe.seed = seed;
        else app->recipe.seed = seed;
        syncAllParams(*app);
        app->dirty = true;
    }, &app);
    vgui_widget_on_event(btnGlb, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type == VGUI_EVENT_CLICK) exportCurrent(*static_cast<AppState*>(user));
    }, &app);
    vgui_widget_on_event(app.btnLang, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        if (app->langMenu) vgui_menu_open_below(app->langMenu, app->btnLang);
    }, &app);
    vgui_menu_on_activate(app.langMenu, [](vgui_widget* menu, vgui_item_id item, void* user) {
        auto* app = static_cast<AppState*>(user);
        const intptr_t idx = reinterpret_cast<intptr_t>(vgui_menu_get_item_user(menu, item));
        setLanguage(*app, idx == 1 ? "en" : "zh-CN");
    }, &app);
    vgui_widget_on_event(btnWind, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->windOn = !app->windOn;
        vgui_widget_set_text(w, app->windOn ? tr("风效: 开") : tr("风效: 关"));
    }, &app);
    vgui_widget_on_event(btnGrid, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->showGrid = !app->showGrid;
        vgui_widget_set_text(w, app->showGrid ? tr("网格: 开") : tr("网格: 关"));
        app->dirty = true;
    }, &app);
    vgui_widget_on_event(btnFrame, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type == VGUI_EVENT_CLICK) frameCamera(*static_cast<AppState*>(user));
    }, &app);
    vgui_widget_on_event(btnLodReset, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_CLICK) return;
        auto* app = static_cast<AppState*>(user);
        app->lodAuto = true;
        lodComputeAuto(*app, app->lodBelow);
        app->lodHysteresis = kLodHysteresisDefault;
        app->lodForce = 0;
        app->lodActive = 0;
        app->lodUiBelow[0] = app->lodUiBelow[1] = app->lodUiBelow[2] = -2;
        syncAllParams(*app);
        lodRefreshUi(*app);
        notify(*app, tr("已重置 LOD 设置"));
    }, &app);
    vgui_widget_on_event(btnLodBundle, [](vgui_widget*, const vgui_event* e, void* user) {
        if (e->type == VGUI_EVENT_CLICK) exportLodBundle(*static_cast<AppState*>(user));
    }, &app);
    vgui_widget_on_text(app.searchEdit, onSearchTextChanged, &app);
    vgui_widget_on_event(app.searchEdit, [](vgui_widget* w, const vgui_event* e, void* user) {
        if (e->type != VGUI_EVENT_VALUE_CHANGED && e->type != VGUI_EVENT_TEXT) return;
        onSearchTextChanged(w, vgui_widget_get_text(w), user);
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
            const float h = app.nativeMode ? nativeHeightOf(app)
                : (app.plantMode ? app.plant.recipe.height : app.recipe.height);
            const bool tall = app.nativeMode ? (app.nativeKind == "tree" || app.nativeKind == "shrub")
                                             : !app.plantMode;
            const float lo = tall ? h * 0.25f : std::max(0.08f, h * 0.6f);
            // 乔木/灌木最大拉远到 20 倍株高：足以让树在视口里缩到 <6% 高度，
            // 自动 LOD 的 LOD 1→2 档（默认·预算的 6% 视口高阈值）也能用滚轮触达。
            const float hi = tall ? h * 32.0f : h * 14.0f;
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
        if (app.windOn) app.time += dt * app.windSpeed;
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
        // 内置植株的高度以 plant.recipe 为准（app.recipe.height 只是切换时拷了一次副本，
        // 之后拉高植株不会同步）；原生模式读会话实时值，内置树种读当前配方。
        const float camHeight = app.nativeMode ? nativeHeightOf(app)
            : (app.plantMode ? app.plant.recipe.height : app.recipe.height);
        view.farPlane = std::max(400.0f, camHeight * 12.0f);
        // 网格 LOD：按本帧相机投影树高选档并上传（须在 renderViewport 之前）
        // LOD 页可见时提前生成 LOD1/LOD2，让表格三角形数立即完整（未打开时仍懒生成）。
        if (app.lodEligible && app.tabs && vgui_tab_get_active(app.tabs) == app.lodTab &&
            app.lodSlots.size() == static_cast<size_t>(kLodLevels)) {
            for (int li = 1; li < kLodMeshLevels; ++li) {
                if (!app.lodSlots[static_cast<size_t>(li)].ready) ensureLodSlot(app, li);
            }
        }
        updateLodFrame(app, static_cast<float>(vh), view.fovY, dist, camHeight);
        view.position = glm::vec3(eye.x, eye.y, eye.z);
        view.target = glm::vec3(app.orbitTarget.x, app.orbitTarget.y, app.orbitTarget.z);
        view.up = glm::vec3(0.0f, 1.0f, 0.0f);
        renderer.setViewportView(*viewport, view, error);
        // 原版 gM.updateWind：草本植株的 tgStrength 先乘 min(1, height*.55)，
        // 着色器内的 sway 再乘一次 min(1, height*.55)，叶颤则用缩放后的 tgStrength。
        const bool nativeTall = app.nativeKind == "tree" || app.nativeKind == "shrub";
        const float herbHeight = app.nativeMode ? (nativeTall ? 1.0f : nativeHeightOf(app))
                                                : app.plant.recipe.height;
        const bool herb = app.nativeMode ? !nativeTall : app.plantMode;
        const float windForce = app.windOn
            ? app.windStrength * (herb ? std::min(1.0f, herbHeight * 0.55f) : 1.0f)
            : 0.0f;
        renderer.setVegetationWind(app.time, windForce,
            glm::vec2(std::cos(glm::radians(app.windDir)), std::sin(glm::radians(app.windDir))),
            app.windFlutter, app.windFlutterHz);
        bool rendered = renderer.renderViewport(*viewport, error);
        if (!rendered || !renderer.waitViewport(error)) {
            std::cerr << "viewport render failed: " << error << "\n";
            running = false;
        } else {
            vpUser.source = viewport->color.get();
        }

        char fpsText[16];
        std::snprintf(fpsText, sizeof(fpsText), "%.0f", app.fps);
        char triText[24];
        std::snprintf(triText, sizeof(triText), "%zu", app.renderedTriangles);
        char seedText[16];
        if (app.nativeMode) {
            std::snprintf(seedText, sizeof(seedText), "%u", nativeSeedOf(app));
            const std::string stats = trf("%1 | 原生·%2 | 种子 %3 | %4 三角形 | %5 FPS | treegen-native",
                presetZhName(app.nativeSpecies), nativeTypeZh(app.nativeType), seedText, triText, fpsText);
            vgui_widget_set_text(app.statsLabel, stats.c_str());
        } else {
            std::snprintf(seedText, sizeof(seedText), "%u",
                app.plantMode ? app.plant.recipe.seed : app.recipe.seed);
            const std::string stats = trf("%1 | %2 | 种子 %3 | %4 三角形 | %5 FPS | vgui + mr",
                app.plantMode ? app.plant.recipe.name : std::string(presetZhName(app.recipe.name)),
                app.plantMode ? tr("植株") : formLabel(app.recipe.form),
                seedText, triText, fpsText);
            vgui_widget_set_text(app.statsLabel, stats.c_str());
        }

        frames.draw_all();
        frames.end_frame();
    }

    if (vpUser.texture) vgui_texture_destroy(vpUser.texture);
    if (gColorPicker) {
        if (vgui_popup_active(ui) && vgui_popup_content(ui) == gColorPicker->widget()) vgui_popup_close(ui);
        vgui_widget_destroy(gColorPicker->widget());
        gColorPicker.reset();
    }
    nativeSessionDestroy(app.nativeSession);
    app.nativeSession = nullptr;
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
