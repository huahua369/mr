// 植株系统第一期：叶莲座构建器（一比一还原 TreeGen.html）
//
// 原版结构（反混淆 970935-1206000 区域）：
//   Tf(e,t,n)   —— 植株几何原语族：tube（茎管）/ bead（果实/花萼珠）/ blade（叶片网格）
//                  strip / compassLeaf / fanLeaf（后续期实现）；所有顶点法线恒为 (0,1,0)，
//                  位置在出口统一乘实体高度（株高分数空间构建）。
//   Pf(e,t,n,s) —— 基生叶莲座构建器：黄金角 jf=π(3-√5) 叶序，按 form 分支
//                  （periwinkle/oxalis/twin/bunchberry/mayflower/dahlia/starGlobe/
//                   whorl/opposite/divided/default）。
//   _ie(e,t,n,r)—— 通用花构建器：goblet/fritillary/harebell/comfrey/forget 五分支，
//                  支持 dry/buds/faded 变体；茎为 7 段管链，莲座叶沿茎基散布。
//   W(id,...)   —— 物种包装：seed = 420000 + id*193。
//
// 与原版差异（已在注释标明）：宿主 wind/hang 属性由本项目按 Pye 植株语义填写
// （叶片 wind=[行分数*.9+.1, 相位, 柔韧, 尺寸*2.4]，hang=[自由长/4, 相位]），
// 复用现有树体着色器；原版植株材质走叶图集 UV 着色，本项目用顶点色。

#include "treegen/PlantGen.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>

namespace treegen {
namespace {

constexpr float kPi = 3.14159265f;
// 黄金角（原版 jf/Hf/Op/Fp... = π*(3-√5) = 2.39996323）
constexpr float kGoldenAngle = 2.39996323f;
constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};

Vec3 hex(const char* s) {
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    return Vec3(static_cast<float>(nib(s[1]) * 16 + nib(s[2])) / 255.0f,
                static_cast<float>(nib(s[3]) * 16 + nib(s[4])) / 255.0f,
                static_cast<float>(nib(s[5]) * 16 + nib(s[6])) / 255.0f);
}

Vec3 mix3(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

Vec3 clamp01(const Vec3& c) {
    return Vec3(std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f), std::clamp(c.z, 0.0f, 1.0f));
}

// 原版 wf(e)：返回 angle→向量 的环向基函数（垂直于 e 的平面圆）
struct RingBasis {
    Vec3 u, v;
    explicit RingBasis(const Vec3& dir) {
        Vec3 t = std::abs(dir.x) < 0.9f ? Vec3{1, 0, 0} : kUp;
        u = glm::normalize(glm::cross(dir, t));
        v = glm::cross(dir, u);
    }
    Vec3 operator()(float angle) const { return u * std::cos(angle) + v * std::sin(angle); }
};

Vec3 rotY(const Vec3& p, float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return Vec3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
}

// 叶片参数包，对应原版 blade 的 options 对象
struct BladeOpts {
    int panel = 0;
    float notch = 0.0f;
    float teeth = 0.0f;
    float serration = 0.0f;
    float shape = 0.72f;
    float fold = 0.18f;
    float flare = 0.0f;
    float ripple = 0.0f;
    int rows = 8;
    int cols = 4;
    float phase = 0.0f;
    float torsion = 0.0f;
    std::optional<Vec3> tipColour;
    std::optional<Vec3> margin;
};

// 顶点风场/悬挂环境（本项目宿主语义，对应原版 Pye 植株 wind/hang 契约）
struct VertEnv {
    Vec2 hang{0.0f, 0.0f}; // x=自由长度/4(m) y=相位
    float phase = 0.0f;    // 叶颤相位 0..1
    float flex = 0.45f;    // 柔韧度（rate=8+flex*7）
    float flutter = 0.0f;  // 尺寸权重 clamp(size*2.4)
};

// 植株几何宿主，对应原版 Nye() + Tf.r：位置乘 recipe.height，法线恒向上
struct Builder {
    float height = 1.0f;
    Mesh* wood = nullptr;
    Mesh* foliage = nullptr;
    Bounds bounds;
    size_t leafCount = 0; // 叶莲座构建器发出的叶片数（统计用）

    Mesh& target(bool woodMesh) { return woodMesh ? *wood : *foliage; }

    // 对应 Tf.r：uv 图集象限编码原样保留
    void vertex(Mesh& m, const Vec3& p, int kind, float u, float v, const Vec3& col,
                const Vec4& wind, const Vec2& hang) {
        Vertex out;
        out.pos = p * height;
        out.normal = kUp;
        out.color = clamp01(col);
        out.uv = Vec2{0.5f + 0.25f * (static_cast<float>(kind % 2) + 0.055f + 0.89f * u),
                      0.5f + 0.25f * (static_cast<float>(kind >> 1) + 0.055f + 0.89f * v)};
        out.wind = wind;
        out.hang = Vec4{hang.x, hang.y, 0.0f, 0.0f};
        m.vertices.push_back(out);
        bounds.expand(out.pos);
    }
    static void quad(Mesh& m, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        m.indices.push_back(a);
        m.indices.push_back(b);
        m.indices.push_back(c);
        m.indices.push_back(a);
        m.indices.push_back(c);
        m.indices.push_back(d);
    }

    // 对应 Tf.a —— tube(base, tip, rBase, rTip, colour, segs)：两圈环 + 侧壁
    void tube(const Vec3& base, const Vec3& tip, float r0, float r1, const Vec3& colour,
              int segs = 6, const VertEnv& env = {}) {
        Mesh& m = *wood;
        RingBasis ring(glm::normalize(base - tip));
        for (int n = 0; n <= 1; ++n) {
            for (int d = 0; d <= segs; ++d) {
                Vec3 p = (n ? tip : base) + ring(d * 2.0f * kPi / segs) * (n ? r1 : r0);
                Vec4 wind{0, 0, 0, 0};
                Vec2 hang{env.hang.x * n, env.hang.y};
                vertex(m, p, 0, static_cast<float>(d) / segs, 0.03f * n, colour, wind, hang);
                if (n && d) {
                    uint32_t y = static_cast<uint32_t>(m.vertices.size() - 1);
                    quad(m, y - segs - 2, y - segs - 1, y, y - 1);
                }
            }
        }
    }

    // 对应 Tf.o —— bead(center, axis, radius, heightScale, colour, rings, segs, shape)
    // shape 仅实现原版用到的 'ribbed'；其余果形（apple/pear/...）后续期补充
    void bead(const Vec3& center, const Vec3& axis, float radius, float heightScale,
              const Vec3& colour, int rings = 7, int segs = 4, const char* shape = nullptr) {
        Mesh& m = *foliage;
        RingBasis ring(axis);
        for (int n = 0; n <= segs; ++n) {
            float p = kPi * ((n + 0.016f) / (segs + 0.032f) - 0.5f);
            float h = std::sin(p);
            Vec3 g = center + axis * (h * heightScale);
            for (int t = 0; t <= rings; ++t) {
                float a = 2.0f * kPi * t / rings;
                float profile = 1.0f;
                if (shape && std::strcmp(shape, "ribbed") == 0)
                    profile = 1.0f + 0.14f * std::cos(8.0f * a) - 0.11f * h * h;
                Vec3 col = colour * (0.74f + 0.4f * static_cast<float>(n) / static_cast<float>(segs));
                vertex(m, g + ring(a) * (radius * std::cos(p) * profile), 3,
                       static_cast<float>(t) / rings, static_cast<float>(n) / segs, col,
                       Vec4{0, 0, 0, 0}, Vec2{0, 0});
                if (t && n) {
                    uint32_t y = static_cast<uint32_t>(m.vertices.size() - 1);
                    quad(m, y - rings - 2, y - rings - 1, y, y - 1);
                }
            }
        }
    }

    // 对应 Tf.s —— blade(base, dir, face, length, width, droop, extraDroop, colour, opts)
    // 叶展沿 face 轴（length*行分数），下垂沿 dir 轴，宽度沿 side=face×dir
    void blade(const Vec3& base, const Vec3& dir, const Vec3& face, float length, float width,
               float droop, float extraDroop, const Vec3& colour, const BladeOpts& o = {},
               const VertEnv& env = {}) {
        Mesh& m = *foliage;
        Vec3 side = glm::normalize(glm::cross(face, dir));
        float flutter = std::clamp(length * height * 2.4f, 0.0f, 1.0f);
        for (int n = 0; n <= o.rows; ++n) {
            float row = static_cast<float>(n) / o.rows;
            float k = o.serration > 0 ? 1.0f - static_cast<float>(n % 2) * o.serration
                      : o.teeth > 0 ? 1.0f - 0.16f * std::fmod(o.teeth * row, 1.0f)
                                    : 1.0f;
            float half = width * (0.022f + std::pow(std::max(0.0f, std::sin(kPi * row)), o.shape) *
                                                 (1.0f + o.flare * (row - 0.5f))) *
                         k;
            Vec3 j = base + face * (length * row) +
                     dir * (droop * row + extraDroop * 4.0f * row * (1.0f - row));
            for (int a = 0; a <= o.cols; ++a) {
                float col = static_cast<float>(a) / o.cols * 2.0f - 1.0f;
                if (o.margin && std::abs(col) == 0.5f) col *= 1.36f;
                float camber = o.fold * col * col +
                               o.ripple * (std::sin(12.0f * row + o.phase + 6.0f * col) +
                                           0.41f * std::sin(27.0f * row + 13.0f * col)) *
                                   row;
                float tor = o.torsion * row * row;
                Vec3 p = j + side * (col * half * std::cos(tor)) + dir * (half * (camber + col * std::sin(tor)));
                if (o.notch > 0) p += face * (-length * o.notch * std::pow(row, 6.0f) * (1.0f - col * col));
                float shade = (0.65f + 0.48f * std::sqrt(row)) *
                              (1.0f - 0.11f * std::abs(col) +
                               0.045f * std::sin(col * 12.0f + o.phase + row * 6.0f));
                Vec3 c = colour * shade;
                if (o.margin && std::abs(col) > 0.9f) c = mix3(c, *o.margin, 0.92f);
                if (o.tipColour) c = mix3(c, *o.tipColour, std::min(1.0f, std::pow(row, 1.4f) * 1.3f));
                Vec4 wind{row * 0.9f + 0.1f, env.phase, env.flex, flutter};
                vertex(m, p, o.panel, static_cast<float>(a) / o.cols, row, c, wind, env.hang);
                if (n && a) {
                    uint32_t y = static_cast<uint32_t>(m.vertices.size() - 1);
                    quad(m, y - o.cols - 2, y - o.cols - 1, y, y - 1);
                }
            }
        }
    }
};

// 原版 Pf —— 叶莲座构建器。posFn：株高分数空间位置函数（沿茎/基点）；
// spin：逐茎角偏移；whorled/opposite/divided 对应原版配方扩展标记；
// form 用字符串以覆盖全部原版分支（twin 走原版 lie 函数，后续期实现，暂落默认）。
void leafRosette(Builder& b, const std::function<Vec3(float)>& posFn, float bladeLength,
                 float bladeWidth, const Vec3& leafColour, Rng& rng, const std::string& form,
                 float spin, const VertEnv& env, bool whorled = false, bool opposite = false,
                 bool divided = false) {
    auto inList = [](const std::string& s, std::initializer_list<const char*> list) {
        for (const char* e : list)
            if (s == e) return true;
        return false;
    };
    b.leafCount++; // 每进入一次莲座构建计一株莲座叶簇
    // Nf 集合（原版 cie）
    bool c = inList(form, {"smoke", "candelabra", "primrose", "pasque", "snowdrop", "corona",
                           "goblet", "reflex", "orchid", "ball", "lilyStar", "lilyGlobe",
                           "starGlobe", "chalice", "cup"});
    // periwinkle
    if (form == "periwinkle") {
        for (int o = 0; o < 6; ++o) {
            Vec3 at = posFn(0.11f + o * 0.15f);
            for (float n : {0.0f, kPi}) {
                float l = spin * kGoldenAngle + o * kPi / 2.0f + n + 0.11f * rng.next();
                Vec3 dir(std::cos(l), 0.0f, std::sin(l));
                float len = bladeLength * (0.9f + 0.18f * rng.next());
                b.blade(at, kUp, dir, len, bladeWidth, 0.052f, 0.021f, leafColour,
                        BladeOpts{.shape = 0.7f, .flare = 0.27f}, env);
                b.tube(at, at + dir * (len * 0.73f) + kUp * 0.054f, 0.002f, 0.001f,
                       mix3(leafColour, hex("#ebeca9"), 0.64f), 6, env);
            }
        }
        return;
    }
    // oxalis（三叶草：三小叶同点放射）
    if (form == "oxalis") {
        for (int o = 0; o < 3; ++o) {
            float ang = spin * kGoldenAngle + o * 2.0f * kPi / 3.0f;
            Vec3 dir(std::cos(ang), 0.0f, std::sin(ang));
            Vec3 base = posFn(0.03f);
            Vec3 tip = base + dir * 0.176f + kUp * (0.19f + 0.18f * rng.next());
            b.tube(base, tip, 0.005f, 0.003f, leafColour, 6, env);
            for (int t = 0; t < 3; ++t)
                b.blade(tip, kUp, rotY(dir, t * 2.0f * kPi / 3.0f), bladeLength, bladeWidth, 0.052f,
                        0.013f, leafColour,
                        BladeOpts{.notch = 0.32f, .shape = 0.57f, .flare = 1.07f}, env);
        }
        return;
    }
    // twin（原版走 lie 函数，后续期实现）→ 落到默认莲座
    // bunchberry / mayflower / dahlia
    if (form == "bunchberry" || form == "mayflower" || form == "dahlia") {
        bool cc = form == "bunchberry";
        bool dahlia = form == "dahlia";
        int u = cc ? 6 : dahlia ? 8 : 2;
        for (int o = 0; o < u; ++o) {
            float at = cc ? 0.83f : dahlia ? 0.09f + 0.185f * (o / 2) : 0.37f + o * 0.37f;
            float ang = spin * kGoldenAngle + (cc ? o * kPi / 3.0f : kPi * o + 0.5f * kPi * (o / 2));
            Vec3 dir(std::cos(ang), 0.0f, std::sin(ang));
            float len = bladeLength * (0.91f + 0.18f * rng.next()) * (dahlia ? 1.32f - 0.74f * at : 1.0f);
            Vec3 base = posFn(at);
            Vec3 col = leafColour * (0.78f + 0.3f * rng.next());
            if (dahlia) {
                Vec3 tip = base + dir * len + kUp * (len * 0.31f);
                b.tube(base, tip, 0.003f, 0.001f, col, 4, env);
                for (int t = 0; t < 3; ++t)
                    for (float side : {-1.0f, 1.0f})
                        b.blade(glm::mix(base, tip, 0.23f + 0.29f * t), kUp,
                                rotY(dir, side * (1.14f - 0.29f * t)), len * 0.49f, bladeWidth * 0.64f,
                                0.012f, 0.014f, col, BladeOpts{.teeth = 7, .rows = 9}, env);
            } else {
                b.blade(base, kUp, dir, len, bladeWidth, len * (cc ? 0.031f : 0.35f), len * 0.18f, col,
                        BladeOpts{.fold = 0.14f, .flare = cc ? 0.44f : -0.39f}, env);
            }
        }
        return;
    }
    // starGlobe 特例（茎粗叶壮）
    if (form == "starGlobe" && bladeWidth > 0.1f) {
        for (int o = 0; o < 2; ++o) {
            float ang = spin * kGoldenAngle + o * kPi;
            Vec3 dir(std::cos(ang), 0.0f, std::sin(ang));
            Vec3 base = posFn(0.021f);
            Vec3 tip = base + dir * 0.088f + kUp * 0.132f;
            b.tube(base, tip, 0.007f, 0.0044f, leafColour, 6, env);
            b.blade(tip, kUp, dir, bladeLength * (0.69f + 0.29f * rng.next()), bladeWidth, 0.221f,
                    0.142f, leafColour, BladeOpts{.fold = 0.341f, .rows = 9, .cols = 5}, env);
        }
        return;
    }
    // 默认莲座：whorl 轮生 / opposite 对生 / divided 掌状分裂 / 螺旋
    bool l = form == "whorl";
    bool u = opposite || inList(form, {"whorlTube", "lip", "gentian", "dianthus", "felicia"});
    bool d = divided || inList(form, {"star", "meadowRue", "buttercup", "swan", "flannel", "hat",
                                      "spur", "pasque", "smoke", "anemone"});
    int f = whorled ? 16 : l ? 3 : form == "snowdrop" ? 2 : c ? 5 : u ? 10 : 7;
    for (int t = 0; t < f; ++t) {
        float ang = whorled ? spin * kGoldenAngle + kPi * t / 2.0f + (t / 4) * kGoldenAngle
                            : spin * kGoldenAngle +
                                  (l ? 2.0f * kPi * t / 3.0f
                                     : u ? kPi * t + kPi / 2.0f * (t / 2)
                                         : static_cast<float>(t) * kGoldenAngle);
        Vec3 dir(std::cos(ang), 0.0f, std::sin(ang));
        float at = whorled ? 0.15f + 0.19f * (t / 4)
                           : l ? 0.69f : c ? 0.026f : u ? 0.12f + 0.15f * (t / 2) : 0.06f + t * 0.109f;
        Vec3 base = posFn(at);
        float len = bladeLength * (0.84f + 0.3f * rng.next()) * ((c || l) ? 1.0f : 1.0f - 0.045f * t);
        Vec3 col = leafColour * (0.72f + 0.51f * rng.next());
        bool narrow = c && bladeWidth < 0.056f;
        if (d) {
            for (int k = -2; k <= 2; ++k)
                b.blade(base, kUp, rotY(dir, k * 0.47f), len * (1.0f - 0.134f * std::abs(k)),
                        bladeWidth * 0.68f, len * 0.22f, len * 0.16f, col,
                        BladeOpts{.flare = 0.83f, .rows = 5, .cols = 3}, env);
        } else {
            float taper = narrow ? 0.23f + 0.45f * rng.next() : 1.0f;
            BladeOpts o;
            o.fold = narrow ? 0.53f : 0.21f;
            o.shape = narrow ? 0.36f : 0.75f;
            o.flare = (form == "ball" || form == "primrose") ? 0.75f : 0.0f;
            o.teeth = form == "primrose" ? 9.0f : 0.0f;
            o.rows = form == "primrose" ? 25 : 8;
            o.ripple = 0.048f;
            o.phase = ang;
            b.blade(base, kUp, dir, len * taper, bladeWidth,
                    len * (narrow ? 0.92f - 0.4f * taper : l ? 0.09f : 0.31f),
                    len * (narrow ? 0.19f : 0.23f), col, o, env);
        }
    }
}

// 原版 vie —— 贝母花被（主被片 + 边缘细齿；原版函数本体不使用随机数）
void fritillaryTepal(Builder& b, const Vec3& base, const Vec3& axis, const Vec3& radial,
                     float size, const Vec3& colour, const VertEnv& env) {
    Vec3 sideAxis = glm::cross(axis, radial);
    Vec3 tipCol = mix3(colour, hex("#ffd4ed"), 0.44f);
    auto chequer = [](float e) { return 0.263f * (0.022f + std::pow(std::sin(kPi * e), 0.43f)); };
    BladeOpts main;
    main.panel = 1;
    main.shape = 0.43f;
    main.fold = -0.31f;
    main.rows = 16;
    main.cols = 8;
    main.tipColour = colour * 1.6f;
    b.blade(base, radial, axis, size, 0.263f * size, 0.367f * size, 0.147f * size, colour, main, env);
    for (int a = 1; a < 15; ++a) {
        float l = a / 16.0f;
        for (int u = -3 + a % 2; u <= 3; u += 2) {
            float d = u * 0.26f;
            auto edge = [&](float e) {
                return base + axis * (size * e) + sideAxis * (d * chequer(e) * size) +
                       radial * (size * (0.367f * e + 0.588f * e * (1.0f - e) -
                                         0.31f * chequer(e) * d * d + 0.003f));
            };
            Vec3 p = edge(l);
            Vec3 m = edge(l + 1.0f / 16.0f) - p;
            Vec3 h = glm::normalize(radial + sideAxis * (0.62f * d));
            Vec3 g = tipCol * (0.73f + 0.37f * l + 0.21f * std::cos(3.0f * u + a));
            BladeOpts tooth;
            tooth.panel = 1;
            tooth.shape = 0.28f;
            tooth.rows = 3;
            tooth.cols = 2;
            tooth.fold = -0.054f;
            b.blade(p, h, m, 1.0f, 0.136f * chequer(l) * size, 0.0f, 0.0f, g, tooth, env);
        }
    }
}

} // namespace

struct PlantJob {
    Builder b;
    const PlantRecipe* r = nullptr;
    Rng rng;
    PlantModel* out = nullptr;
};

namespace {

// 原版 _ie —— 通用花构建器（五分支）
void drawGenericFlower(PlantJob& job) {
    const PlantRecipe& e = *job.r;
    Builder& B = job.b;
    Rng& rng = job.rng;
    PlantForm form = e.form;
    bool c = form == PlantForm::Goblet;      // goblet 番红花
    bool l = form == PlantForm::Fritillary;  // fritillary 贝母
    bool u = form == PlantForm::Harebell;    // harebell 风铃草
    bool d = form == PlantForm::Comfrey;     // comfrey 聚合草
    bool f = form == PlantForm::Forget;      // forget 勿忘我
    bool m = e.variant == PlantVariant::Dry;
    bool h = e.variant == PlantVariant::Buds;
    float g = m && c ? 0.14f : m && l ? 0.9f : e.stature;
    float fade = m ? 0.91f : e.variant == PlantVariant::Faded ? 0.53f : 0.0f;
    Vec3 v = mix3(e.leaf, hex("#b99b59"), fade);
    Vec3 y = mix3(e.tips, hex("#eac9a9"), fade);
    Vec3 bCol = e.core;
    float x = e.variant == PlantVariant::Sparse ? 0.5f : e.variant == PlantVariant::Peak ? 1.4f : 1.0f;
    int S = e.density > 0 ? std::max(1, static_cast<int>(std::lround(e.stems * e.density * x))) : 0;
    float C = rng.next() * 2.0f * kPi;
    float w = 1.14f * std::max(1.0f, 2.0f * e.spread) / 512.0f; // resolution 512
    float T = c ? 0.015f : d ? 0.008f : u ? 0.0033f : 0.0046f;
    auto E = [&](float seg) { return std::max(w, T * (1.0f - seg / 15.0f)); };
    Vec3 D = c && !m ? mix3(v, hex("#fff7ea"), 0.75f) : v;

    // 原版 A —— 干枯花萼（珠 + 萼片刷）
    auto calyx = [&](const Vec3& at, const Vec3& axis, float r) {
        VertEnv env;
        RingBasis ring(axis);
        B.bead(at, axis, 0.15f * r, 0.132f * r, v, 6, 3);
        for (int o = 0; o < e.count; ++o) {
            Vec3 dir = ring(o * 2.0f * kPi / e.count);
            B.blade(at, dir, axis, (u ? 0.24f : 0.43f) * r, (u ? 0.046f : 0.13f) * r,
                    (u ? 0.44f : 0.21f) * r, 0.079f * r, v, BladeOpts{.rows = 4, .cols = 2}, env);
        }
    };

    // 原版 j —— 风铃草钟形花 / 聚合草筒花
    auto bell = [&](const Vec3& at, const Vec3& axis, float r, const Vec3& col) {
        VertEnv env;
        RingBasis ring(axis);
        float c2 = d ? 0.26f : 0.476f;
        Vec3 l1 = at + axis * (r * 0.26f);
        Vec3 f1 = at + axis * (r * 0.74f);
        B.tube(at, l1, 0.128f * r, 0.75f * c2 * r, col, 15, env);
        B.tube(l1, f1, 0.75f * c2 * r, c2 * r, col, 15, env);
        if (u) B.tube(at, at + axis * (0.94f * r), 0.036f * r, 0.024f * r, bCol, 6, env);
        for (int o = 0; o < e.count; ++o) {
            Vec3 dir = ring(o * 2.0f * kPi / e.count);
            Vec3 l2 = f1 + axis * (-0.145f * r) + dir * (c2 * r * 0.86f);
            BladeOpts o2;
            o2.panel = 1;
            o2.tipColour = d ? std::optional<Vec3>(bCol) : std::nullopt;
            o2.shape = 0.72f;
            o2.fold = -0.39f;
            o2.rows = 6;
            B.blade(l2, dir, axis, r * (d ? 0.29f : 0.425f), c2 * r * 0.76f, (d ? 0.074f : 0.269f) * r,
                    -0.018f * r, col, o2, env);
        }
    };

    // 原版 M —— 花头（按 form 分支）
    std::size_t flowers = 0;
    auto M = [&](const Vec3& n, const Vec3& i, float p, bool bud = false) {
        ++flowers;
        Vec3 _ = y * (1.0f + (rng.next() - 0.5f) * e.variation);
        float x2 = c ? 0.66f + rng.next() * 0.46f : 0.0f;
        VertEnv env;
        env.hang = Vec2{e.stature * e.height / 4.0f, 0.0f};
        env.phase = rng.next();
        env.flutter = std::clamp(p * e.height * 2.4f, 0.0f, 1.0f);
        Vec3 S = n + i * (p * (m ? 0.18f : 0.47f));
        if ((d || u || (f && (h || bud || m)))) calyx(n, i, p);
        if (m) {
            if (c || l) B.bead(n + i * (0.28f * p), i, 0.158f * p, 0.3f * p, v, 12, 6, "ribbed");
            if (u) B.bead(S, i, 0.078f * p, 0.126f * p, v, 7, 4);
            if (f) {
                RingBasis ring(i);
                for (int t = 0; t < 4; ++t)
                    B.bead(S + ring(t * kPi / 2.0f) * (0.096f * p), i, 0.072f * p, 0.134f * p,
                           hex("#49372b"), 5, 3);
            }
            return;
        }
        if (h || bud) {
            if (f || bud) _ = mix3(_, hex("#eb90b5"), 0.71f);
            if (f || d) {
                B.bead(n + i * ((d ? 0.33f : 0.207f) * p), i, 0.185f * p, (d ? 0.33f : 0.207f) * p, _, 8, 5);
                return;
            }
            RingBasis ring(i);
            float r2 = c ? 0.113f : 0.197f;
            for (int o = 0; o < e.count; ++o) {
                BladeOpts o2;
                o2.panel = 1;
                o2.tipColour = _;
                o2.shape = 0.79f;
                o2.fold = -0.38f;
                o2.rows = 9;
                B.blade(n, ring(o * 2.0f * kPi / e.count), i, p * (0.87f + o % 2 * 0.039f), p * r2,
                        0.018f * p, p * r2, mix3(v, _, 0.37f), o2, env);
            }
            return;
        }
        if (d || u) {
            bell(n, i, p, _);
            return;
        }
        RingBasis ring(i);
        for (int o = 0; o < e.count; ++o) {
            Vec3 r3 = ring(o * 2.0f * kPi / e.count);
            if (c) {
                BladeOpts o2;
                o2.panel = 1;
                o2.tipColour = _;
                o2.shape = 0.86f;
                o2.flare = 0.24f;
                o2.fold = 0.48f;
                o2.rows = 12;
                B.blade(n, i, r3, x2 * p, 0.367f * p, (o % 2 ? 1.02f : 0.86f) * p, -0.16f * p,
                        hex("#e8c7fa"), o2, env);
                if (o % 2) {
                    Vec3 e2 = S + r3 * (p * 0.19f);
                    B.tube(n, e2, p * 0.026f, p * 0.022f, bCol, 6, env);
                    B.bead(e2, i, p * 0.047f, p * 0.22f, hex("#ffbe17"), 7, 4);
                    B.tube(S, S + i * (0.49f * p) + r3 * (0.081f * p), p * 0.018f, p * 0.044f, bCol, 6, env);
                }
            } else if (l) {
                fritillaryTepal(B, n, i, r3, p * (o % 2 ? 1.0f : 0.95f), _, env);
                Vec3 t2 = S + r3 * (p * 0.14f);
                B.tube(n, t2, 0.012f * p, 0.009f * p, bCol, 4, env);
                B.bead(t2, i, p * 0.033f, p * 0.14f, bCol, 7, 4);
            } else {
                BladeOpts o2;
                o2.panel = 1;
                o2.shape = 0.48f;
                o2.flare = 1.22f;
                o2.rows = 8;
                B.blade(n, i, r3, p, 0.393f * p, 0.15f * p, 0.044f * p, _, o2, env);
                BladeOpts o3;
                o3.panel = 1;
                o3.rows = 4;
                o3.cols = 2;
                B.blade(n, i, r3, 0.422f * p, 0.095f * p, 0.16f * p, 0.053f * p, hex("#fffbe9"), o3, env);
            }
        }
        if (c) B.tube(n, S, 0.035f * p, 0.033f * p, bCol, 6, env);
        if (f) {
            B.bead(n + i * (p * 0.12f), i, 0.28f * p, 0.098f * p, bCol, 7, 4);
            B.bead(n + i * (p * 0.19f), i, 0.093f * p, 0.054f * p, hex("#775122"), 7, 4);
        }
    };

    // 原版 N —— 基生叶（forget 走 Pf 叶莲座，其余沿茎基螺旋）
    auto N = [&](const std::function<Vec3(float)>& posFn, int stemIdx, float stemAngle) {
        if (f) {
            VertEnv env;
            env.phase = rng.next();
            leafRosette(B, posFn, e.bladeLength, e.bladeWidth, v, rng, "forget",
                        static_cast<float>(stemIdx), env);
            return;
        }        int leaves = d ? 10 : 6;
        for (int n = 0; n < leaves; ++n) {
            Vec3 dir(std::cos(stemAngle + n * kGoldenAngle), 0.0f,
                     std::sin(stemAngle + n * kGoldenAngle));
            float at = c ? 0.018f : d ? std::max(0.02f, (n - 2) * 0.13f) : 0.08f + n * 0.14f;
            float len = e.bladeLength * (0.76f + 0.24f * rng.next()) * (1.0f - at * 0.58f);
            Vec3 col = v * (0.79f + 0.47f * rng.next());
            VertEnv env;
            env.hang = Vec2{len * e.height * 0.5f / 4.0f, 0.0f};
            env.phase = rng.next();
            env.flutter = std::clamp(len * e.height * 2.4f, 0.0f, 1.0f);
            if (c) {
                float n2 = len * (0.18f + 0.49f * rng.next());
                BladeOpts o2;
                o2.shape = 0.23f;
                B.blade(posFn(at), kUp, dir, n2, e.bladeWidth, len, 0.07f, col, o2, env);
                BladeOpts o3;
                o3.rows = 8;
                o3.cols = 2;
                B.blade(posFn(at), kUp, dir, n2, 0.0022f, len, 0.071f,
                        m ? hex("#cbbb93") : hex("#ddedc6"), o3, env);
            } else {
                if (u && n < 2) {
                    BladeOpts o2;
                    o2.shape = 0.45f;
                    o2.teeth = 6.0f;
                    B.blade(posFn(0.016f), kUp, dir, 0.086f, 0.035f, 0.023f, 0.018f, col, o2, env);
                }
                BladeOpts o2;
                o2.shape = d ? 0.69f : 0.46f;
                o2.flare = -0.36f;
                o2.ripple = d ? 0.16f : 0.035f;
                o2.phase = stemAngle + n;
                B.blade(posFn(at), kUp, dir, len, e.bladeWidth * (1.0f - at * 0.67f),
                        len * (d ? 0.17f : 0.71f), len * 0.27f, col, o2, env);
            }
            ++job.out->leafCount;
        }
    };

    // 茎循环
    for (int n = 0; n < S; ++n) {
        float i = C + n * kGoldenAngle + rng.next() * 0.24f;
        Vec3 fDir(std::cos(i), 0.0f, std::sin(i));
        float p = e.spread * std::sqrt((n + 0.24f) / S);
        float stemH = g * (0.78f + 0.22f * rng.next()) * (h ? 0.81f : 1.0f);
        Vec3 y2(std::cos(i + kPi / 2.0f), 0.0f, std::sin(i + kPi / 2.0f));
        float stemPhase = rng.next();
        auto b = [&](float t) {
            Vec3 out = fDir * (p * (c ? 0.31f + (m ? 0.04f : 0.25f) * t : 0.15f + 0.41f * t));
            out += y2 * (0.12f * e.variation * p * std::sin(t * kPi));
            out.y = stemH * t;
            out.x += e.lean * out.y;
            return out;
        };
        float hangFree = stemH * e.height / 4.0f;
        for (int seg = 0; seg < 7; ++seg) {
            VertEnv env;
            env.hang = Vec2{hangFree, stemPhase};
            B.tube(b(seg / 7.0f), b((seg + 1) / 7.0f), E(static_cast<float>(seg)),
                   E(static_cast<float>(seg) + 1.0f), D, 6, env);
        }
        auto stemEnv = [&](float flutterLen) {
            VertEnv env;
            env.hang = Vec2{hangFree, stemPhase};
            env.phase = rng.next();
            env.flutter = std::clamp(flutterLen * e.height * 2.4f, 0.0f, 1.0f);
            return env;
        };
        N(b, n, i);
        if (c) {
            VertEnv env = stemEnv(e.size);
            M(b(1.0f), glm::normalize(kUp + fDir * (0.31f * rng.next())), e.size);
        } else if (m && l) {
            VertEnv env = stemEnv(e.size);
            M(b(1.0f), kUp, e.size * (0.89f + 0.11f * rng.next()));
        } else if (l || u) {
            for (int e2 = 0; e2 < (u ? 2 + n % 2 : 1); ++e2) {
                Vec3 n2 = b(1.0f - e2 * 0.126f);
                Vec3 c3(std::cos(i + e2 * kGoldenAngle), 0.0f, std::sin(i + e2 * kGoldenAngle));
                Vec3 l3 = n2;
                for (int t3 = 1; t3 <= 7; ++t3) {
                    float r4 = t3 / 7.0f;
                    Vec3 i2 = n2 + c3 * (0.095f * r4) +
                              kUp * (0.21f * r4 * (1.0f - r4) + (e2 ? 0.083f * r4 : 0.0f));
                    VertEnv env;
                    env.hang = Vec2{hangFree * std::max(0.3f, 1.0f - e2 * 0.3f), stemPhase};
                    B.tube(l3, i2, E(7), E(7), v, 5, env);
                    l3 = i2;
                }
                Vec3 c4 = glm::normalize(c3 + kUp * (u ? -0.84f - rng.next() : -5.0f));
                M(l3, c4, e.size * (0.89f + 0.11f * rng.next()));
            }
        } else {
            for (int e2 = 0; e2 < 2; ++e2) {
                Vec3 n2 = b(1.0f - e2 * 0.126f);
                Vec3 c3(std::cos(i + e2 * kGoldenAngle), 0.0f, std::sin(i + e2 * kGoldenAngle));
                Vec3 l3 = n2;
                if (d) {
                    VertEnv env = stemEnv(0.085f);
                    BladeOpts o2;
                    o2.ripple = 0.14f;
                    B.blade(n2, kUp, c3, 0.085f, 0.019f, 0.028f, 0.034f, v, o2, env);
                }
                int u2 = d ? 9 : 8;
                for (int e3 = 0; e3 < u2; ++e3) {
                    float a2 = (e3 + 1.0f) / u2;
                    Vec3 s2 = n2 + c3 * ((d ? 0.082f : 0.11f) * std::sin(1.91f * a2)) +
                              kUp * (0.33f * a2 - 0.24f * a2 * a2);
                    VertEnv env;
                    env.hang = Vec2{hangFree * std::max(0.25f, 1.0f - e2 * 0.35f - a2 * 0.2f), stemPhase};
                    B.tube(l3, s2, E(7), E(7), v, 5, env);
                    l3 = s2;
                    Vec3 f2 = d ? glm::cross(c3, kUp) * (e3 % 2 ? 1.0f : -1.0f)
                                : Vec3(std::cos(i + e3 * kGoldenAngle), 0.0f,
                                       std::sin(i + e3 * kGoldenAngle));
                    f2 = glm::normalize(f2 + kUp * (d ? -1.79f : 0.59f + rng.next()));
                    Vec3 p2 = s2 + f2 * (e.size * (d ? 0.7f : m ? 1.65f : 1.12f));
                    B.tube(s2, p2, 0.0019f, 0.0014f, v, 4, env);
                    M(p2, f2, e.size * (1.0f - 0.24f * a2), e3 >= u2 - 2);
                }
                VertEnv env;
                env.hang = Vec2{hangFree * 0.3f, stemPhase};
                B.bead(l3, kUp, E(7), E(7), v, 5, 3);
            }
        }
    }
    job.out->flowerCount = flowers;
}

} // namespace

PlantModel generatePlant(const PlantRecipe& recipe) {
    PlantModel out;
    out.recipe = recipe;
    PlantJob job;
    job.r = &recipe;
    job.out = &out;
    job.rng = Rng(recipe.seed);
    job.b.height = recipe.height;
    job.b.wood = &out.wood;
    job.b.foliage = &out.foliage;
    drawGenericFlower(job);
    out.bounds = job.b.bounds;
    out.leafCount += job.b.leafCount;
    return out;
}

// 原版 gie 表：通用花构建器家族的 5 个物种（W(1538/1540/1545/1555/1564, ..., Zt(...))），
// seed = 420000 + id*193；配方参数与原版逐字一致
namespace {

struct PlantDef {
    int id;
    const char* name;
    const char* latin;
    PlantForm form;
    float height, spread, size, bladeLength, bladeWidth, stature;
    int count, stems;
    const char *leaf, *tips, *core;
};

constexpr PlantDef kPlantDefs[] = {
    {1538, "Early Crocus", "Crocus tommasinianus", PlantForm::Goblet,
     0.098f, 0.85f, 0.245f, 0.67f, 0.015f, 0.618f, 6, 6, "#43723a", "#ba83eb", "#ff8514"},
    {1540, "Russian Comfrey (Bocking 14)", "Symphytum x uplandicum", PlantForm::Comfrey,
     0.977f, 0.451f, 0.024f, 0.351f, 0.071f, 0.88f, 5, 5, "#538138", "#a269db", "#e6bee7"},
    {1545, "Wood Forget-Me-Not", "Myosotis sylvatica", PlantForm::Forget,
     0.224f, 0.586f, 0.024f, 0.196f, 0.038f, 0.794f, 5, 8, "#507841", "#84b4ff", "#ffca19"},
    {1555, "Snake's-Head Fritillary", "Fritillaria meleagris", PlantForm::Fritillary,
     0.288f, 0.532f, 0.156f, 0.301f, 0.01f, 0.936f, 6, 5, "#6b8a70", "#8a3864", "#efca66"},
    {1564, "Harebell", "Campanula rotundifolia", PlantForm::Harebell,
     0.312f, 0.456f, 0.068f, 0.19f, 0.008f, 0.924f, 5, 6, "#628342", "#978efa", "#ede6ff"},
};

} // namespace

std::vector<std::string> plantPresetNames() {
    std::vector<std::string> names;
    for (const auto& def : kPlantDefs) names.emplace_back(def.name);
    return names;
}

PlantRecipe plantPreset(const std::string& name) {
    PlantRecipe r;
    for (const auto& def : kPlantDefs) {
        if (name != def.name) continue;
        r.seed = static_cast<uint32_t>(420000 + def.id * 193);
        r.name = def.name;
        r.latin = def.latin;
        r.height = def.height;
        r.spread = def.spread;
        r.leaf = hex(def.leaf);
        r.tips = hex(def.tips);
        r.form = def.form;
        r.count = def.count;
        r.size = def.size;
        r.core = hex(def.core);
        r.stems = def.stems;
        r.bladeLength = def.bladeLength;
        r.bladeWidth = def.bladeWidth;
        r.stature = def.stature;
        r.variation = 0.6f;
        r.density = 1.0f;
        r.lean = 0.0f;
        r.variant = PlantVariant::Fresh;
        return r;
    }
    return r;
}

} // namespace treegen
