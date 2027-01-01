#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <glm/glm.hpp>

namespace treegen {

using Vec2 = glm::vec2;
using Vec3 = glm::vec3;
using Vec4 = glm::vec4;

// mulberry32 —— 与 TreeGen.html 中 fr() 完全一致的确定性伪随机数发生器
class Rng {
public:
    explicit Rng(uint32_t seed = 734) noexcept : state_(seed) {}
    float next() noexcept;
    float signedNext() noexcept { return next() * 2.0f - 1.0f; }
    int rangeInt(int lo, int hi) noexcept;
    void reseed(uint32_t seed) noexcept { state_ = seed; }
    uint32_t state() const noexcept { return state_; }
private:
    uint32_t state_;
};

// 与 TreeGen.html g6() 一致的 2D 值噪声
float valueNoise2D(float x, float y, int seed = 0) noexcept;
float smoothstep(float a, float b, float x) noexcept;
inline Vec3 radial(float angle) noexcept { return Vec3(std::cos(angle), 0.0f, std::sin(angle)); }

enum class TreeForm { Broadleaf, Conifer, Shrub };
enum class LeafShape { Oval, Oak, Maple, Needle, Scale, Lance, Round, Compound };
enum class TreeHabit { Natural, Sapling, Old, Windswept, Pollarded, Pruned, Storm, Charred };
// 树皮纹理样式，对应原版 Gk()/s_e()/Lk 的 barkType（reticulate/plate/shaggy/scaly/paper/lace/fibrous/lenticel 等）
enum class BarkStyle { Plain, Reticulate, Furrowed, Plate, Shaggy, Scaly, Paper, Mottled, Lace, Fibrous, Lenticel, Smooth, Fine, Diamond, Block, Cork };
BarkStyle barkStyleFromKey(const std::string& key);
const char* barkStyleKey(BarkStyle style);
// 叶缘形态，对应原版 margin 枚举（native/entire/serrate/double/scalloped/spiny/wavy）
enum class LeafMargin { Native, Entire, Serrate, Double, Scalloped, Spiny, Wavy };

struct CrownProfile {
    float stem = 0.97f;                       // 主干占树高比例
    std::array<float, 5> widths{0.85f, 1.0f, 0.94f, 0.76f, 0.34f}; // 沿高度的树冠相对宽度
    float arch = 0.08f;                       // 主枝拱形（正上扬 / 负下垂）
    float forkLift = 0.85f;                   // 分叉上扬倍率
    bool spire = false;                       // 尖塔针叶
    int tiers = 0;                            // 主枝层化数量（0 为连续）
    float dome = 0.0f;                        // 圆顶冠形强度
};

struct GrowthParams {
    bool enabled = false;
    int age = 45;
    float sunlight = 72.0f;
    float water = 62.0f;
    float fertility = 60.0f;
    float wind = 18.0f;
    float sunAngle = 180.0f;
};

// 与 TreeGen.html St() 的物种参数一一对应，并补齐通用形态参数
struct Recipe {
    uint32_t seed = 734;
    std::string name = "European Oak";
    std::string species = "Quercus robur";
    std::string barkSpecies = "English Oak"; // 原版树皮物种名（i_e/Lk/Tk/qge 物种覆盖表使用；内置预设默认 English Oak）
    TreeForm form = TreeForm::Broadleaf;
    TreeHabit habit = TreeHabit::Natural;
    LeafShape leafShape = LeafShape::Oak;

    float height = 18.0f;        // m
    float radius = 0.56f;        // 主干基部半径 m
    float start = 0.25f;         // 冠层起始高度比例
    float spread = 0.56f;        // 冠幅 / 树高
    float lift = 0.64f;          // 主枝上扬
    int branches = 22;           // 主枝数
    int forks = 7;               // 每根主枝的分叉数
    float bend = 0.46f;          // 主干弯曲（原版引擎默认 s3.bend=.46）
    float twist = 0.54f;         // 枝条扭转（s3.twist=.54）
    float droop = 0.22f;         // 枝梢/叶片下垂
    float irregularity = 0.5f;   // 形态不规则度（s3.irregularity=.5）
    float lean = 0.0f;           // 主干倾斜
    float leanZ = 0.0f;
    float flare = 0.65f;         // 根颈外扩 / 板根（s3.flare=.65）
    float density = 1.25f;       // 叶密度
    float leafSize = 0.20f;      // 叶片基准长度 m
    float tipRadius = 0.027f;    // 末梢最小半径比例
    float barkScale = 1.0f;      // 树皮纹理尺度
    float ridges = 1.3f;         // 树皮沟壑强度
    float lichen = 0.28f;        // 地衣覆盖
    float variation = 0.6f;      // 颜色/尺寸随机变化（s3.variation=.6）
    float windFlex = 0.65f;      // 风柔韧度

    Vec3 bark{0.36f, 0.30f, 0.24f};
    Vec3 youngBark{0.725f, 0.667f, 0.549f}; // #b9aa8c，原版外观默认 youngBark
    Vec3 leaf{0.24f, 0.42f, 0.16f};
    Vec3 tips{0.62f, 0.72f, 0.30f};

    // 树皮纹理参数，对应原版 Iy(bark, grooveScale, grooveDepth, lichen, scars)
    float grooveScale = 1.0f;
    float grooveDepth = 1.0f;
    float scars = 0.0f;
    // 叶片细节形变，对应原版 ti() 的 leafTwist/leafCup/leafFold/leafCurl
    float leafTwist = 0.0f;
    float leafCup = 0.0f;
    float leafFold = 0.0f;
    float leafCurl = 0.0f;
    // 叶缘锯齿，对应原版 margin/toothDepth + 齿数 a.teeth||12
    LeafMargin margin = LeafMargin::Native;
    float toothDepth = 0.0f;
    int teeth = 12;
    // 叶面斑点，对应原版 spots（暗红棕色斑点的噪声强度）
    float spots = 0.0f;
    // 叶背色，对应原版 underside/undersideMix（zy(色, mix) 展开项）
    Vec3 underside{0.847f, 0.922f, 0.737f}; // #d8ebbc，原版外观默认 underside
    float undersideMix = 0.15f;             // 原版外观默认 undersideMix=.15
    // rge 尺寸缩放：heightMode=natural 时按 height/speciesBaseHeight 缩放冠幅/叶尺寸/叶密度
    // 0 = 未提供物种基准高（缩放系数 1，与垂柳 11/11=1 等效）
    float speciesBaseHeight = 0.0f;
    // 垂枝形态（Weeping Willow / w.curtain，原版主循环 qt 分支）
    bool curtain = false;
    // 冠形三作用点修正，对应原版 Vy Dy(lower, upper, fork, tip)
    float crownLower = 1.0f;
    float crownUpper = 1.0f;
    float crownFork = 1.0f;
    float crownTip = 0.0f;

    // 树干/树根原版参数（Trunk/Roots 分组）
    float trunkNoise = 0.0f;       // 主干噪声
    float trunkNoiseScale = 4.0f;  // 噪声比例
    float trunkSmooth = 1.0f;      // 路径平滑
    float surfaceRoots = 0.0f;     // 地表根头
    float grainTilt = 0.0f;        // 树皮纹理倾斜（原版 grainLean）
    float weathering = 0.62f;      // 风化强度（原版 weathering）
    float roughBase = 1.0f;        // 树皮粗糙基部（原版 roughBase）
    float twigSmooth = 0.39f;      // 细枝平滑（原版 twigSmooth）
    float barkTransition = 1.0f;   // 幼枝皮过渡高度比例（原版 barkTransition，1=不启用）
    float barkDevelopment = 1.0f;  // 树皮发育度（原版 barkDevelopment，1=成熟，<1 更幼嫩）
    float barkRoughness = 0.88f;   // 树皮粗糙度（原版 roughness）
    float curveRes = 1.0f;         // 沿曲线细分倍率
    float ringRes = 1.0f;          // 环向细分倍率
    float leafLow = 0.0f;          // 最低叶片百分比 0..100
    float leafHigh = 100.0f;       // 最高叶片百分比 0..100
    float leafOpacity = 1.0f;      // 叶片不透明度 0..1
    float leafRoughness = 0.57f;   // 叶片粗糙度
    float transmission = 1.26f;    // 透光强度
    float autumn = 0.0f;           // 秋季进展 0..1（原版 autumn）
    Vec3 autumnColor{0.72f, 0.36f, 0.08f}; // 后期秋色（原版 autumnColor）
    int barkRes = 512;             // 树皮贴图分辨率（256/512）
    int heightMode = 0;            // 0 = natural（按高度缩放冠幅/叶），1 = legacy
    // 外观基线色（用于颜色选择器相对预设的染色比例）
    Vec3 leafBase{0.0f};
    Vec3 tipsBase{0.0f};

    BarkStyle barkStyle = BarkStyle::Plain;
    CrownProfile crown;
    GrowthParams growth;
};

struct Vertex {
    Vec3 pos{0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec3 color{1.0f};
    Vec2 uv{0.0f};
    Vec4 wind{0.0f}; // x=高度权重 y=相位 z=柔韧度 w=跨度(m)，对应 TreeGen _WIND
    Vec4 hang{0.0f}; // x=自由长度/4 y=每枝相位，对应原版 _HANG（垂枝悬挂摆动，>0 生效）
    float skin = 0.0f; // 原版 youngSkin 顶点属性：0=成熟树皮，1=幼枝皮（关闭 POM/细节）
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    void clear() { vertices.clear(); indices.clear(); }
    size_t triangleCount() const noexcept { return indices.size() / 3; }
};

struct Capsule {
    Vec3 a{0.0f};
    Vec3 b{0.0f};
    float radius = 0.0f;
};

struct SkeletonNode {
    Vec3 start{0.0f};
    Vec3 end{0.0f};
    float radius = 0.0f;
    int depth = 0;
};

struct Bounds {
    Vec3 min{0.0f};
    Vec3 max{0.0f};
    void expand(const Vec3& p) noexcept {
        min = glm::min(min, p);
        max = glm::max(max, p);
    }
    Vec3 center() const noexcept { return (min + max) * 0.5f; }
    Vec3 size() const noexcept { return max - min; }
};

struct TreeModel {
    Recipe recipe;
    Mesh wood;
    Mesh foliage;
    std::vector<Capsule> colliders;
    std::vector<SkeletonNode> skeleton;
    Bounds bounds;
    size_t branchCount = 0;
    size_t leafCount = 0;
    // 烘焙树皮纹理（RGBA8，u/v 双向无缝平铺），对应原版逐像素树皮绘制（§9）
    std::vector<unsigned char> barkTex;
    // 树皮辅助贴图（RGBA8，线性）：r=切线空间法线 x  g=法线 y  b=粗糙度  a=AO
    std::vector<unsigned char> barkAuxTex;
    // 树皮高度（单通道，A 通道 POM 高度 0.23+0.61*Be，对应原版 ORM.a）
    std::vector<unsigned char> barkHeightTex;
    int barkTexW = 0;
    int barkTexH = 0;
    // 叶片图集（RGBA8，sRGB 颜色 + 覆盖率 alpha），导出 GLB 时作为叶片贴图嵌入
    std::vector<unsigned char> leafTex;
    int leafTexW = 0;
    int leafTexH = 0;
    // 草本植株没有树皮：茎管（wood）采样植株图集（leafTex）而非树皮贴图
    bool woodUsesLeafTex = false;
    // 断枝/截顶端面（原生 habit = dead/charred/lightning/storm/pollarded 等）：
    // 上游把它们放在独立部件里并自带年轮贴图，导出时单独成网格与材质
    Mesh cutWood;
    std::vector<unsigned char> cutTex;
    int cutTexW = 0;
    int cutTexH = 0;
    size_t triangleCount() const noexcept { return wood.triangleCount() + foliage.triangleCount(); }
};

struct LodLevel {
    float factor = 1.0f;      // 几何密度系数
    float distance = 0.0f;    // 进入下一级的距离阈值（m）
    TreeModel model;
};

struct LodChain {
    Recipe recipe;
    float hysteresis = 0.08f;
    std::vector<LodLevel> levels;
    int select(float distance, int current = 0) const noexcept;
};

struct Impostor {
    int width = 128;
    int height = 128;
    std::vector<uint8_t> rgba; // 树冠剪影 + 树干颜色的交叉面片贴图
};

struct GrowthResult {
    float height = 0.0f;
    float radius = 0.0f;
    float mature = 0.0f;
    float old = 0.0f;
    float stress = 0.0f;
    float vigour = 0.0f;
    float leanX = 0.0f;
    float leanZ = 0.0f;
    std::string stage;
};

std::vector<std::string> presetNames();
Recipe preset(const std::string& name);
Recipe applyHabit(const Recipe& base, TreeHabit habit);
GrowthResult simulateGrowth(const Recipe& recipe);
Recipe modulateByGrowth(const Recipe& base, const GrowthResult& growth);
TreeModel generateTree(const Recipe& recipe, float detail = 1.0f, bool bakeBark = true);
LodChain buildLodChain(const Recipe& recipe, int levelCount = 3, float detail = 1.0f);
Impostor bakeImpostor(const TreeModel& model, int size = 128);

std::string recipeToJson(const Recipe& recipe);
bool recipeFromJson(const std::string& text, Recipe& out, std::string& error);

bool exportGLB(const TreeModel& model, const std::string& path, std::string& error);

} // namespace treegen
