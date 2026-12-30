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
// 风效属性与原版 nv() 对齐：35 种原版植株均为 planes:'star' 的草本花卉，
// nv(foliage, leaves, parameters) 在 n.planes 分支统一写入
// wind=[clamp(y/height,0,1), .4, .62, min(1,height)]；树干无 wind 属性，
// 且原版独立植株没有 _hang（_hang 只用于场景悬挂资产）。植株材质同样走
// closeup 叶图集 UV 着色（右下象限四子象限的近白叶脉/花瓣纹理乘顶点色），
// 本项目由 QA(recipe,'leaf') 烘焙 plant_atlas.png 并接入同一植被管线。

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

// 原版 ap：角度→水平方向向量 (cos,0,sin)（kie/植物区约定）
Vec3 dirH(float a) { return Vec3{std::cos(a), 0.0f, std::sin(a)}; }
// 原版 dp/Hp/jp = wf(up)：环向基 (-sin,0,-cos)
const RingBasis kWf{kUp};
Vec3 dirW(float a) { return kWf(a); }
// 原版 op：极坐标定位（基点 + 方向向量 × 半径 + 向上偏移）
Vec3 polarV(const Vec3& base, const Vec3& dir, float radial, float up = 0.0f) {
    return base + dir * radial + kUp * up;
}
// 原版 pp/Gp/Ip：极坐标定位（基点 + 角度）
Vec3 polarA(const Vec3& base, float angle, float radial, float up = 0.0f) {
    return polarV(base, dirW(angle), radial, up);
}
// 原版 applyAxisAngle：Rodrigues 旋转
Vec3 axisRot(const Vec3& v, const Vec3& axis, float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return v * c + glm::cross(axis, v) * s + axis * (glm::dot(axis, v) * (1.0f - c));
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

// 环境字段保留以维持配方结构；风效属性统一由 Builder::windFor 按原版 nv() 推导
struct VertEnv {
    Vec2 hang{0.0f, 0.0f};
    float phase = 0.0f;
    float flex = 0.45f;
    float flutter = 0.0f;
};

// 植株几何宿主，对应原版 Nye() + Tf.r：位置乘 recipe.height，法线恒向上
struct Builder {
    float height = 1.0f;
    Mesh* wood = nullptr;
    Mesh* foliage = nullptr;
    Bounds bounds;
    size_t leafCount = 0; // 叶莲座构建器发出的叶片数（统计用）
    size_t bladeCount = 0; // blade 调用计数（新家族的叶片统计）

    Mesh& target(bool woodMesh) { return woodMesh ? *wood : *foliage; }

    // 原版 nv(e,t,n) 的 n.planes 分支：wind=[clamp(y/height), .4, .62, min(1,height)]。
    // 所有 35 种草本植株的实测 wind.x 与该公式误差 <= 0.002（仅 8-bit 量化误差），
    // 且 y/height 连续，保证管段/叶片/花朵在共享位置位移一致，不会断截。
    static Vec4 windFor(const Vec3& pos, float height) {
        const float h = std::max(0.001f, height);
        return Vec4{std::clamp(pos.y / h, 0.0f, 1.0f), 0.4f, 0.62f, std::min(1.0f, h)};
    }

    // 对应 Tf.r：uv 图集象限编码原样保留
    void vertex(Mesh& m, const Vec3& p, int kind, float u, float v, const Vec3& col,
                const Vec4& wind, const Vec2& hang) {
        (void)wind;
        (void)hang;
        Vertex out;
        out.pos = p * height;
        out.normal = kUp;
        out.color = clamp01(col);
        out.uv = Vec2{0.5f + 0.25f * (static_cast<float>(kind % 2) + 0.055f + 0.89f * u),
                      0.5f + 0.25f * (static_cast<float>(kind >> 1) + 0.055f + 0.89f * v)};
        // 原版仅 foliage 有 wind 属性，wood 无 wind（仅随高度摆动、无叶颤）
        out.wind = (&m == wood) ? Vec4{0, 0, 0, 0} : windFor(out.pos, height);
        out.hang = Vec4{0, 0, 0, 0};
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
                    quad(m, y - segs - 1, y - segs - 2, y - 1, y);
                }
            }
        }
    }

    // 对应 Tf.o —— bead(center, axis, radius, heightScale, colour, rings, segs, shape)
    // shape 支持原版全部果形变体：apple/gooseberry/ribbed/cone/persimmon/pear/
    // avocado/lemon/peach/apricot/almond/scaled（含逐形状剖面与着色微扰）
    void bead(const Vec3& center, const Vec3& axis, float radius, float heightScale,
              const Vec3& colour, int rings = 7, int segs = 4, const char* shape = nullptr) {
        Mesh& m = *foliage;
        RingBasis ring(axis);
        auto isShape = [&](const char* s) { return shape && std::strcmp(shape, s) == 0; };
        bool apple = isShape("apple");
        bool peach = isShape("peach");
        bool apricot = isShape("apricot");
        bool scaled = isShape("scaled");
        bool pear = isShape("pear");
        bool avocado = isShape("avocado");
        auto cos64 = [](float a) { return std::pow(std::max(0.0f, std::cos(a)), 64.0f); };
        for (int n = 0; n <= segs; ++n) {
            float p = kPi * ((n + 0.016f) / (segs + 0.032f) - 0.5f);
            float h = std::sin(p);
            Vec3 g = center + axis * (h * heightScale * (apple ? 1.0f - 0.19f * std::pow(h, 10.0f) : 1.0f));
            for (int t = 0; t <= rings; ++t) {
                float a = 2.0f * kPi * t / rings;
                float profile = 1.0f;
                if (isShape("gooseberry")) profile = 1.0f + 0.049f * std::cos(6.0f * a) * (1.0f - h * h);
                else if (isShape("ribbed")) profile = 1.0f + 0.14f * std::cos(8.0f * a) - 0.11f * h * h;
                else if (isShape("cone")) profile = 1.0f - 0.29f * h + 0.061f * std::cos(a * 6.0f + 14.0f * p);
                else if (isShape("persimmon")) profile = 1.0f + 0.042f * std::cos(4.0f * a) - 0.09f * h;
                else if (pear) profile = 1.0f + 0.36f * h - 0.109f * std::cos(h * 4.0f);
                else if (isShape("lemon")) profile = 1.0f - 0.115f * h * h + 0.032f * std::cos(9.0f * a);
                else if (peach || apricot) profile = 1.0f - 0.126f * cos64(a);
                else if (isShape("almond")) profile = 0.87f + 0.1f * std::cos(2.0f * a) - 0.16f * h * h;
                bool scaledOdd = scaled && t % rings % 2 == n % 2;
                if (scaled) profile = (1.0f - 0.1f * h) * (scaledOdd ? 1.07f : 0.93f);
                if (pear || avocado) profile *= 1.0f + 0.19f * h;
                Vec3 col = colour * (0.74f + 0.4f * static_cast<float>(n) / static_cast<float>(segs));
                if (apple)
                    col = mix3(col, hex("#f3ae46"),
                               0.16f * (1.0f - h) * (0.5f + 0.5f * std::cos(a * 3.0f + std::sin(a * 17.0f))));
                if (peach) {
                    col = mix3(col, hex("#f0b443"), 0.72f * (0.5f - 0.5f * std::cos(a + 0.9f)));
                    col = mix3(col, hex("#a92820"), 0.62f * std::max(0.0f, std::cos(a + 0.9f + 0.5f * h)) +
                                                            0.35f * cos64(a));
                }
                if (scaled) col = mix3(col, hex("#4a3a20"), scaledOdd ? 0.0f : 0.62f);
                vertex(m, g + ring(a) * (radius * std::cos(p) * profile), 3,
                       static_cast<float>(t) / rings, static_cast<float>(n) / segs, col,
                       Vec4{0, 0, 0, 0}, Vec2{0, 0});
                if (t && n) {
                    uint32_t y = static_cast<uint32_t>(m.vertices.size() - 1);
                    if (scaledOdd)
                        quad(m, y - 1, y - rings - 2, y - rings - 1, y);
                    else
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
        ++bladeCount;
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

// ==================== 第二期：科属 draw 函数 ====================

// 花头公用色包（原版 kie 内的 S 对象）
struct HeadColors {
    Vec3 leaf, tips, core;
    bool dry = false, buds = false;
};

// 原版 Eie —— 豆科蝶形花（野豌豆 vetch 的小花）
void peaFlower(Builder& B, const PlantRecipe& r, const Vec3& base, float angle, float scale,
               const Vec3& colour, float minWidth) {
    float c = r.bladeLength * scale;
    VertEnv env;
    Vec3 l = polarV(base, dirH(angle), c, 0.54f * c);
    B.tube(base, l, std::max(0.002f, minWidth), std::max(0.001f, minWidth * 0.76f), colour, 4, env);
    for (int e = 1; e <= 5; ++e) {
        Vec3 s = glm::mix(base, l, e / 5.6f);
        for (int side : {-1, 1}) {
            BladeOpts o;
            o.rows = 5;
            o.cols = 2;
            o.shape = 0.51f;
            o.flare = 0.33f;
            B.blade(s, kUp, dirH(angle + side * (1.19f - 0.085f * e)), 0.29f * c, r.bladeWidth * scale,
                    0.16f * c, 0.005f, colour, o, env);
        }
    }
    Vec3 u = l;
    for (int t = 1; t <= 14; ++t) {
        float n = t / 14.0f;
        Vec3 r2 = polarV(l, dirH(angle), c * (0.28f * n + 0.1f * std::sin(8.0f * n)),
                         c * (0.31f * n + 0.1f * (1.0f - std::cos(8.0f * n))));
        B.tube(u, r2, 0.001f, 0.0008f, colour, 3, env);
        u = r2;
    }
}

// 原版 Die —— 唇形花头（deadNettle/groundIvy 轮生花 + vetch 蝶形花头）
Vec3 lipFlower(Builder& B, const PlantRecipe& r, const Vec3& base, float angle,
               const HeadColors& S, float d) {
    bool f = r.form == PlantForm::Vetch;
    bool p = r.form == PlantForm::GroundIvy;
    VertEnv env;
    Vec3 m = dirH(angle);
    Vec3 h = polarV(base, m, (p ? 0.91f : 0.58f) * d, (f ? 0.61f : 0.73f) * d);
    B.tube(base, h, 0.084f * d, 0.177f * d, S.dry || S.buds || f ? S.leaf : S.tips, 6, env);
    if (S.dry && f) {
        Vec3 e2 = polarV(h, m, d, -0.33f * d);
        B.bead(e2, glm::normalize(e2 - h), 0.19f * d, 1.11f * d, S.leaf * 0.26f);
    } else if (S.dry || S.buds) {
        B.bead(h, m, 0.19f * d, 0.31f * d, S.buds ? mix3(S.leaf, S.tips, 0.24f) : S.leaf);
    } else if (f) {
        BladeOpts o;
        o.panel = 1;
        o.notch = 0.09f;
        o.shape = 0.51f;
        o.fold = 0.31f;
        o.flare = 0.6f;
        o.ripple = 0.11f;
        o.tipColour = S.core;
        B.blade(h, m, kUp, 0.81f * d, 0.45f * d, 0.13f * d, -0.12f * d, S.tips, o, env);
        B.bead(polarV(h, m, 0.28f * d), m, 0.13f * d, 0.31f * d, S.core);
        for (int side : {-1, 1}) {
            BladeOpts o2;
            o2.panel = 1;
            o2.torsion = side * 1.23f;
            o2.tipColour = S.core * 1.35f;
            B.blade(h, kUp, dirH(angle + side * 0.24f), 0.68f * d, 0.19f * d, 0.18f * d, 0.11f * d,
                    S.core, o2, env);
        }
    } else {
        BladeOpts o;
        o.panel = 1;
        o.shape = 0.44f;
        o.fold = -0.67f;
        o.flare = 0.53f;
        o.ripple = 0.08f;
        o.cols = 6;
        B.blade(h, kUp, m, 0.54f * d, 0.23f * d, 0.08f * d, (p ? 0.11f : 0.28f) * d, S.tips, o, env);
        for (int e : {-1, 0, 1}) {
            BladeOpts o2;
            o2.panel = 1;
            o2.shape = 0.45f;
            o2.flare = 0.4f;
            o2.rows = 6;
            o2.tipColour = S.tips;
            B.blade(h, kUp, dirH(angle + e * 0.76f), (e ? 0.41f : 0.59f) * d,
                    (p && !e ? 0.27f : 0.13f) * d, -0.22f * d, -0.043f * d, p ? S.core : S.tips, o2, env);
        }
        B.bead(h, m, 0.143f * d, 0.17f * d, p ? S.core : S.tips * 0.69f, 6, 4);
        for (int side : {-1, 1}) {
            if (p) {
                BladeOpts o3;
                o3.panel = 1;
                o3.rows = 3;
                o3.cols = 2;
                B.blade(h, kUp, dirH(angle + side * 0.18f), 0.38f * d, 0.037f * d, -0.16f * d, 0.0f,
                        S.core, o3, env);
            } else {
                Vec3 t2 = polarV(h, dirH(angle + side * 0.23f), 0.33f * d, 0.19f * d);
                B.tube(h, t2, 0.028f * d, 0.019f * d, S.tips, 4, env);
                B.bead(t2, m, 0.046f * d, 0.085f * d, S.core, 5, 3);
            }
        }
    }
    return h;
}

// 原版 Oie —— 毛蕊花密穗（mullein）
void mulleinSpike(Builder& B, PlantJob& job, const Vec3& base, float angle, const HeadColors& S,
                  Rng& rng) {
    const PlantRecipe& r = *job.r;
    VertEnv env;
    B.tube(base, polarV(base, kUp, 0.31f), 0.014f, 0.007f, S.leaf, 9, env);
    for (int e = 0; e < 160; ++e) {
        float f = e / 160.0f;
        Vec3 p = dirH(angle + e * kGoldenAngle);
        float m = r.size * (1.0f - 0.48f * std::pow(f, 5.0f));
        Vec3 h = polarV(base, p, 1.18f * m, 0.31f * f);
        bool g = f > 0.23f && f < 0.69f && (e % 7 == 0 || rng.next() < 0.24f);
        B.bead(h, kUp, 0.51f * m, 0.78f * m, S.leaf * (0.74f + rng.next() * 0.58f), 6, 4);
        if (!g || S.buds || S.dry) {
            BladeOpts o;
            o.rows = 4;
            o.cols = 2;
            B.blade(h, kUp, p, 0.54f * m, 0.38f * m, m, -0.18f * m, S.leaf, o, env);
            continue;
        }
        Vec3 ax = glm::normalize(p + kUp * 0.37f);
        RingBasis ring(ax);
        Vec3 y = polarV(h, ax, 0.48f * m);
        for (int e2 = 0; e2 < r.count; ++e2) {
            Vec3 i2 = ring(e2 * 2.0f * kPi / r.count);
            BladeOpts o;
            o.panel = 1;
            o.shape = 0.46f;
            o.rows = 6;
            B.blade(y, ax, i2, m, 0.53f * m, 0.33f * m, -0.08f * m, S.tips, o, env);
            B.bead(polarV(y, i2, 0.21f * m) + ax * (0.24f * m), ax, 0.068f * m, 0.17f * m, S.core, 4, 3);
        }
        B.bead(y, ax, 0.24f * m, 0.31f * m, S.core, 5, 3);
        ++job.out->flowerCount;
    }
}

// 原版 lp —— 川续断刺头（teasel）
void teaselHead(Builder& B, PlantJob& job, const Vec3& base, float angle, float size,
                const HeadColors& S, const VertEnv& env) {
    const PlantRecipe& r = *job.r;
    Vec3 d = polarV(base, kUp, 1.93f * size);
    Vec3 f = S.dry ? S.leaf : mix3(S.leaf, S.core, S.buds ? 0.23f : 0.67f);
    B.bead(d, kUp, size, 2.0f * size, f, 13, 10);
    for (int e = 0; e < r.count; ++e) {
        BladeOpts o;
        o.cols = 2;
        o.flare = -0.81f;
        B.blade(base, kUp, dirH(angle + e * kGoldenAngle), (2.46f + 0.62f * std::sin(static_cast<float>(e))) * size,
                0.151f * size, (3.2f + 1.55f * std::cos(static_cast<float>(e))) * size, -1.09f * size,
                S.leaf * 1.27f, o, env);
    }
    for (int n = 0; n < 480; ++n) {
        float r2 = n / 240.0f - 1.0f;
        Vec3 o = dirH(angle + n * kGoldenAngle);
        Vec3 c = polarV(d, o, 0.91f * size * std::sqrt(std::max(0.0f, 1.0f - r2 * r2)), 1.92f * size * r2);
        bool p = !S.dry && !S.buds && std::abs(r2 + 0.043f * std::sin(static_cast<float>(n))) < 0.28f;
        BladeOpts o2;
        o2.rows = 3;
        o2.cols = 1;
        o2.flare = -1.5f;
        B.blade(c, kUp, o, (0.46f - 0.21f * r2 * r2 + 0.08f * std::sin(19.0f * n)) * size,
                0.059f * size, (0.22f + 0.45f * r2) * size, 0.0f,
                f * (1.54f + 0.46f * std::sin(static_cast<float>(n))), o2, env);
        if (p)
            B.bead(polarV(c, o, 0.31f * size), o, 0.132f * size, 0.31f * size,
                   S.tips * (1.0f + 0.32f * std::sin(static_cast<float>(n))), 4, 3);
    }
    ++job.out->flowerCount;
}

// 原版 kie —— 直立茎家族（Tie 表：vetch/groundIvy/deadNettle/mullein/teasel）
void drawStemFamily(PlantJob& job) {
    const PlantRecipe& e = *job.r;
    Builder& B = job.b;
    Rng& rng = job.rng;
    bool s = e.form == PlantForm::GroundIvy;
    bool c = e.form == PlantForm::Vetch;
    bool l = e.form == PlantForm::Mullein;
    bool u = e.form == PlantForm::Teasel;
    bool d = s || e.form == PlantForm::DeadNettle;
    bool p = e.variant == PlantVariant::Sparse;
    bool m = e.variant == PlantVariant::Dry;
    bool h = e.variant == PlantVariant::Windswept;
    float g = e.density * (p ? 0.5f : e.variant == PlantVariant::Peak ? 1.55f : 1.0f);
    int S = g > 0 ? std::max(1, static_cast<int>(std::lround(e.stems * g))) : 0;
    float v = 0.0f; // closeup 模式
    float y = std::max(v, s ? 0.011f : l ? 0.009f : c ? 0.004f : 0.006f);
    float b = m ? 0.92f : e.variant == PlantVariant::Faded ? 0.49f : 0.0f;
    Vec3 x = mix3(e.leaf, hex("#af894d"), b);
    HeadColors hc;
    hc.leaf = x;
    hc.tips = mix3(e.tips, hex("#d0a56d"), b);
    hc.core = e.core;
    hc.dry = m;
    hc.buds = e.variant == PlantVariant::Buds;
    float C = rng.next() * 2.0f * kPi;
    int flowerBase = static_cast<int>(job.out->flowerCount);
    (void)flowerBase;
    for (int n = 0; n < S; ++n) {
        float f = C + n * kGoldenAngle + rng.next() * 0.26f;
        float m2 = std::sqrt(static_cast<float>(n) / S) * e.spread * (h ? 0.87f : 1.0f);
        float g2 = e.stature * (1.0f - rng.next() * e.variation * (n ? 0.56f : 0.07f));
        int b2 = l ? 24 : u ? 9 : 8;
        VertEnv stemEnv;
        stemEnv.hang = Vec2{g2 * e.height / 4.0f, rng.next()};
        auto w = [&](float t) {
            float n3 = l || u ? 0.19f : s ? 0.09f + 0.57f * std::min(1.0f, 2.0f * t) : 0.24f + 0.39f * t;
            Vec3 r = polarV(dirH(f) * (m2 * n3), dirH(f + kPi / 2.0f),
                            (c ? 0.064f : 0.018f) * std::sin(2.0f * kPi * t),
                            g2 * (s ? std::max(0.1f * t, t * t) : t));
            r.x += e.lean * r.y + (h ? 0.1f * t * t : 0.0f);
            return r;
        };
        Vec3 top = w(0.0f);
        for (int n4 = 1; n4 <= b2; ++n4) {
            float m4 = static_cast<float>(n4) / b2;
            Vec3 h2 = w(l ? std::max(0.007f * n4, (n4 - 8) / 16.0f) : u ? std::pow(m4, 1.43f) : m4);
            B.tube(top, h2, y, y, x, d ? 4 : 6, stemEnv);
            float g3 = f + n4 * (u || d ? kPi / 2.0f : kGoldenAngle) + 0.36f * rng.next() +
                       (s ? kPi / 5.0f : 0.0f);
            Vec3 leafCol = x * (0.83f + 0.39f * rng.next());
            if (u) {
                for (int e2 = 1; e2 < 13; ++e2) {
                    BladeOpts o;
                    o.rows = 2;
                    o.cols = 2;
                    o.flare = -1.5f;
                    B.blade(glm::mix(top, h2, e2 / 13.0f), kUp, dirH(g3 + e2 * kGoldenAngle), 0.01f,
                            0.0019f, -0.005f, 0.0f, leafCol, o, stemEnv);
                }
            }
            top = h2;
            if (l) {
                float len = e.bladeLength * (1.0f - 0.72f * m4) * (0.91f + 0.21f * rng.next());
                if (!p || n4 % 3) {
                    BladeOpts o;
                    o.rows = 14;
                    o.cols = 6;
                    o.fold = 0.34f;
                    o.ripple = 0.16f;
                    o.shape = 0.56f;
                    B.blade(h2, kUp, dirH(g3), len * (1.0f - 0.55f * m4),
                            e.bladeWidth * (1.0f - 0.75f * m4), len * (0.09f + 0.89f * m4), 0.17f * len,
                            leafCol, o, stemEnv);
                }
                continue;
            }
            if (u && n4 == b2) continue;
            float C2 = (1.11f - 0.59f * m4 * m4) * (0.89f + rng.next() * 0.21f);
            if (c) {
                peaFlower(B, e, h2, g3, C2, leafCol, v);
                ++job.out->flowerCount;
            } else {
                for (float c2 : {g3, g3 + kPi}) {
                    Vec3 l2 = dirH(c2);
                    float d2 = e.bladeLength * C2;
                    Vec3 f3 = u ? h2 : polarV(h2, l2, d2 * 0.32f, d2 * (s ? 0.22f : 0.09f));
                    if (!u) B.tube(h2, f3, y * 0.62f, y * 0.45f, x, 4, stemEnv);
                    float g4 = std::max(-f3.y * 0.86f, d2 * (0.29f * m4 - 0.21f + 0.24f * (rng.next() - 0.5f)));
                    if (s) {
                        BladeOpts o;
                        o.rows = 16;
                        o.cols = 6;
                        o.notch = 0.2f;
                        o.serration = 0.12f;
                        o.shape = 0.41f;
                        o.fold = 0.18f;
                        o.flare = 0.67f;
                        o.ripple = 0.09f;
                        B.blade(polarV(f3, l2, d2, g4), kUp, l2 * -1.0f, 1.25f * d2,
                                e.bladeWidth * C2, -g4, 0.12f * d2, leafCol, o, stemEnv);
                    } else {
                        BladeOpts o;
                        o.rows = 18;
                        o.serration = 0.17f;
                        o.shape = 0.72f;
                        o.fold = u ? 0.4f : 0.18f;
                        o.flare = u ? -0.26f : -0.77f;
                        o.ripple = 0.11f;
                        o.torsion = 0.78f * (rng.next() - 0.5f);
                        B.blade(f3, kUp, l2, d2, e.bladeWidth * C2, g4, 0.17f * d2, leafCol, o, stemEnv);
                    }
                    if (u && (n4 == 6 || (n4 == 5 && !p))) {
                        Vec3 n5 = polarV(h2, l2, e.spread * 0.36f, 0.108f);
                        Vec3 s5 = polarV(n5, l2, e.spread * (0.13f + rng.next() * 0.13f),
                                         0.145f + rng.next() * 0.1f);
                        float u2 = std::max(v, 0.0034f);
                        B.tube(h2, n5, u2 * 1.24f, u2, x, 6, stemEnv);
                        B.tube(n5, s5, u2, u2, x, 6, stemEnv);
                        for (int side : {-1, 1}) {
                            BladeOpts o;
                            o.serration = 0.15f;
                            o.rows = 8;
                            o.cols = 4;
                            B.blade(n5, kUp, dirH(c2 + side * 1.44f), d2 * 0.53f, 0.013f, 0.043f, 0.02f,
                                    leafCol, o, stemEnv);
                        }
                        VertEnv env;
                        teaselHead(B, job, s5, c2, e.size * 0.79f, hc, env);
                    }
                }
            }
            if (!u && n4 >= 5 && n4 < b2) {
                for (int e2 = 0; e2 < e.count; ++e2) {
                    float n6 = s ? f + 0.71f * (e2 - 1) + 0.39f * std::cos(g3)
                               : c ? g3 + (e2 ? 0.84f : -0.84f)
                                   : g3 + (e2 + 0.25f) * 2.0f * kPi / e.count;
                    lipFlower(B, e, h2, n6, hc, e.size * (0.87f + rng.next() * 0.23f));
                    ++job.out->flowerCount;
                }
            }
        }
        if (l) mulleinSpike(B, job, top, f, hc, rng);
        if (u) {
            VertEnv env;
            teaselHead(B, job, top, f, e.size, hc, env);
        }
    }
}

// 原版 jie —— 唇形/总状/伞形茎家族（Aie 表：lip/raceme/umbel）
void drawLipUmbelFamily(PlantJob& job) {
    const PlantRecipe& e = *job.r;
    Builder& B = job.b;
    Rng& rng = job.rng;
    bool s = e.latin == "Foeniculum vulgare";
    bool c = e.latin == "Myrrhis odorata";
    bool l = e.form == PlantForm::Lip;
    bool u = e.form == PlantForm::Raceme;
    bool f = e.variant == PlantVariant::Dry;
    bool p = e.variant == PlantVariant::Buds || e.variant == PlantVariant::Young;
    bool m = e.variant == PlantVariant::Ripe;
    float h = f ? 0.9f : e.variant == PlantVariant::Faded ? 0.48f : m ? 0.26f : 0.0f;
    Vec3 g = mix3(e.leaf, hex("#b49351"), h);
    Vec3 tipCol = mix3(e.tips, hex("#e3bc8b"), h);
    Vec3 v = mix3(e.core, hex("#815632"), h);
    Vec3 y = mix3(g, l ? hex("#7b3549") : hex("#bdd681"), l ? 0.7f : 0.31f);
    auto b = [&](float t = 0.57f) { return 1.0f + (rng.next() - 0.5f) * e.variation * t; };
    float x = e.density * (e.variant == PlantVariant::Sparse ? 0.5f
                          : e.variant == PlantVariant::Peak ? 1.45f : 1.0f);
    int S = x > 0 ? std::max(1, static_cast<int>(std::lround(e.stems * x))) : 0;
    int C = l || u ? 0 : s || c ? 2 : 1;
    float w = 0.0f; // closeup 模式
    VertEnv curEnv;

    // 原版 T —— 叶刷/分枝刷（递归）
    std::function<void(const Vec3&, float, float, float, int)> T =
        [&](const Vec3& e2, float n2, float a2, float l2, int d2) {
        if (d2) {
            Vec3 t2 = polarA(e2, n2, a2 * 0.76f, l2);
            B.tube(e2, t2, d2 == C ? 0.0026f : 0.0013f, 0.0006f, y, 4, curEnv);
            int o = s || d2 == 2 ? 4 : 3;
            for (int i = 0; i <= o; ++i) {
                float c2 = 1.0f - 0.76f * i / o;
                Vec3 l3 = glm::mix(e2, t2, c2);
                float u2 = a2 * (0.27f + (C == 2 ? 0.34f : 0.16f) * (1.0f - c2));
                int sides[3] = {0, -1, 1};
                for (int si = 0; si < (i ? 2 : 1); ++si) {
                    int e3 = i ? sides[si + 1] : 0;
                    T(l3, n2 + e3 * (1.4f - 0.62f * c2) * b(), u2,
                      u2 * ((s ? 0.9f : 0.36f) + rng.next() - 0.5f), d2 - 1);
                }
            }
            return;
        }
        float fw = e.bladeWidth * std::min(1.0f, a2 / (C ? 0.052f : e.bladeLength * 0.81f));
        VertEnv env = curEnv;
        env.phase = rng.next();
        BladeOpts o;
        o.shape = s ? 0.25f : u ? 0.47f : 0.61f;
        o.flare = u ? (e2.y < 0.18f ? 0.55f : -1.45f) : -0.32f;
        o.torsion = 1.4f * (rng.next() - 0.5f);
        o.serration = c ? 0.48f : C == 1 ? 0.13f : 0.0f;
        o.rows = s ? 3 : c ? 8 : 10;
        o.cols = C ? 2 : 4;
        B.blade(e2, kUp, dirW(n2), a2, s ? e.bladeWidth : fw, l2, a2 * 0.15f, g * b(), o, env);
    };

    // 原版 E —— 总状/伞形单花
    auto E = [&](const Vec3& e2, float t2, float n2, float r2) {
        VertEnv env = curEnv;
        env.phase = rng.next();
        Vec3 axis = glm::normalize(dirW(t2) * r2 + kUp);
        Vec3 dd = dirW(t2) - axis * glm::dot(dirW(t2), axis);
        dd = glm::normalize(dd);
        B.bead(e2, axis, 0.25f * n2, 0.27f * n2, v, 5, C ? 2 : 3);
        int petals = u ? 4 : 5;
        for (int t3 = 0; t3 < petals; ++t3) {
            Vec3 r3 = axisRot(dd, axis, 2.0f * kPi * t3 / petals);
            bool lip = l && (t3 == 2 || t3 == 3);
            BladeOpts o;
            o.panel = 1;
            o.shape = 0.45f;
            o.flare = 1.22f;
            o.rows = C ? 3 : 6;
            o.cols = 2;
            B.blade(e2, axis, r3, lip ? 0.54f * n2 : n2, n2 * (l ? 0.45f : 0.35f),
                    n2 * (lip ? 0.95f : s ? 0.54f : 0.2f), -0.08f * n2, tipCol, o, env);
            if (l && lip) {
                Vec3 t4 = e2 + r3 * (n2 * 0.42f) + axis * (n2 * 1.46f);
                B.tube(e2, t4, 0.00046f, 0.00029f, tipCol, 3, env);
                B.bead(t4, kUp, 0.00094f, 0.00063f, tipCol, 5, 3);
            }
        }
    };

    // 原版 D —— 唇形花头（牛至）
    auto D = [&](const Vec3& e2, float n2, float r2) {
        VertEnv env = curEnv;
        Vec3 s2 = f ? v : glm::mix(tipCol, v, 0.79f);
        B.bead(e2, kUp, 0.52f * r2, 0.68f * r2, v, 9, 5, "cone");
        for (int t2 = 0; t2 < 4; ++t2) {
            Vec3 i2 = polarA(e2, n2 + kGoldenAngle * t2, r2 * 0.21f, r2 * (0.62f + t2 * 0.06f));
            B.bead(i2, kUp, r2 * 0.19f, r2 * 0.33f, s2, 6, 4);
        }
        for (int s3 = 0; s3 < e.count; ++s3) {
            float l2 = n2 + kGoldenAngle * s3;
            Vec3 u2 = polarA(e2, l2, 0.42f * r2, r2 * (static_cast<float>(s3) / e.count - 0.52f));
            B.bead(u2, kUp, 0.29f * r2, 0.39f * r2, v, 6, 3);
            BladeOpts c3;
            c3.fold = 0.45f;
            c3.shape = 0.58f;
            c3.rows = 5;
            c3.cols = 3;
            c3.tipColour = s2;
            B.blade(polarA(u2, l2, -0.15f * r2, -0.32f * r2), kUp, dirW(l2), 0.54f * r2, 0.37f * r2,
                    0.77f * r2, -0.14f * r2, v, c3, env);
            Vec3 d2 = polarA(u2, l2, 0.34f * r2, r2 * 0.65f * b());
            if (!p && !f) {
                B.tube(u2, d2, r2 * 0.15f, r2 * 0.19f, tipCol, 6, env);
                E(d2, l2, r2 * 0.39f, 0.82f - 0.59f * s3 / e.count);
            }
        }
        ++job.out->flowerCount;
    };

    // 原版 O —— 总状花序
    auto O = [&](const Vec3& e2, float n2, float r2) {
        B.tube(e2, polarA(e2, n2, 0.0f, 8.0f * r2), 0.0021f, 0.0007f, y, 4, curEnv);
        for (int o2 = 0; o2 < e.count; ++o2) {
            float t2 = n2 + kGoldenAngle * o2;
            bool open = f || (!p && o2 < 3);
            Vec3 c2 = polarA(e2, t2, 0.0f, r2 * o2 * 0.8f);
            Vec3 l2 = polarA(c2, t2, r2 * (3.0f - 0.22f * o2),
                             open ? -0.45f * r2 : r2 * (2.0f + 0.53f * (9 - o2)));
            B.tube(c2, l2, 0.0011f, 0.0007f, y, 3, curEnv);
            if (open) B.bead(l2, dirW(t2), r2 * 0.87f, 0.16f * r2, y, 9, 3);
            else if (p || o2 > 7) B.bead(l2, kUp, r2 * 0.41f, r2 * 0.55f, y, 5, 3);
            else E(l2, t2, r2, 1.13f - 0.1f * o2);
        }
        ++job.out->flowerCount;
    };

    // 原版 k —— 伞形花序
    auto umbel = [&](const Vec3& e2, float n2, float r2) {
        int rays = static_cast<int>(std::lround(e.count * r2 / e.size));
        Vec3 u2 = m ? Vec3(hex("#a18b45")) : f ? v : p ? y : tipCol;
        float d2 = r2 * (f && c ? 0.18f : 0.08f);
        for (int t2 = 0; t2 < rays; ++t2) {
            float c2 = n2 + kGoldenAngle * t2;
            float h2 = std::sqrt((t2 + 0.5f) / rays);
            Vec3 at = polarA(e2, c2, r2 * h2 * (p ? 0.45f : 1.0f),
                             r2 * (1.0f - 0.34f * h2 * h2) * b());
            B.tube(e2, at, 0.0011f, 0.0007f, y, 3, curEnv);
            if (C == 1) {
                BladeOpts o;
                o.rows = 4;
                o.cols = 2;
                B.blade(e2, kUp, dirW(c2), r2 * 0.32f, 0.0015f, -0.004f, 0.002f, g, o, curEnv);
            }
            for (int e3 = 0; e3 < 7; ++e3) {
                float t3 = c2 + kGoldenAngle * e3;
                Vec3 n3 = polarA(at, t3, 0.08f * r2 * std::sqrt(static_cast<float>(e3)),
                                 r2 * (0.24f - 0.018f * e3));
                B.tube(at, n3, 0.00055f, 0.00035f, y, 3, curEnv);
                if (m || f || p || e3 < 2)
                    B.bead(n3, kUp, r2 * 0.056f, d2, u2, 5, 3);
                else
                    E(n3, t3, r2 * (s ? 0.082f : 0.105f), 0.1f * e3);
            }
        }
        ++job.out->flowerCount;
    };
    auto A = [&](const Vec3& e2, float n2, float size2) {
        if (l) D(e2, n2, size2);
        else if (u) O(e2, n2, size2);
        else umbel(e2, n2, size2);
    };

    float j = rng.next() * 2.0f * kPi;
    float M = e.variant == PlantVariant::Windswept ? 0.21f * e.spread : 0.0f;
    for (int n = 0; n < S; ++n) {
        float a = j + kGoldenAngle * n + 0.34f * rng.next();
        float o = e.spread * std::sqrt((n + 0.1f) / S) * b(0.28f);
        float s2 = e.stature * (n ? 0.67f + 0.31f * rng.next() : 1.0f);
        float wob = 0.085f * (rng.next() - 0.5f);
        curEnv = VertEnv{};
        curEnv.hang = Vec2{s2 * e.height / 4.0f, rng.next()};
        auto stemAt = [&](float t) {
            Vec3 n2 = dirW(a) * (o * (0.12f + 0.43f * t + 0.09f * std::sin(kPi * t)));
            n2 += dirW(a + kPi / 2.0f) * (wob * std::sin(kPi * t));
            n2.y = s2 * t;
            n2.x += e.lean * s2 * t + M * t * t;
            return n2;
        };
        float f2 = l ? 12.0f : 9.0f;
        auto minR = [&](float e2) { return std::max(w, 0.0055f - 0.003f * e2 / f2); };
        for (int e2 = 0; e2 < static_cast<int>(f2); ++e2) {
            float n2 = e2 / f2;
            B.tube(stemAt(n2), stemAt((e2 + 1.0f) / f2), minR(static_cast<float>(e2)),
                   minR(e2 + 1.0f), y, l ? 4 : 6, curEnv);
            if (e2 >= static_cast<int>(f2) - 2) continue;
            float o2 = e.bladeLength * (1.0f - (l ? 0.53f : 0.87f) * n2) * b(0.22f);
            float s3 = a + e2 * (l ? kPi / 2.0f : kGoldenAngle);
            Vec3 c3 = stemAt(0.036f + n2);
            float u2 = o2 * (0.04f + 0.44f * n2 + 0.42f * rng.next());
            T(c3, s3, o2, u2, e2 > 4 ? std::min(C, 1) : C);
            if (l) T(c3, s3 + kPi, o2, u2, C);
        }
        Vec3 m2 = stemAt(1.0f);
        A(m2, a, e.size);
        for (int n3 : {-1, 1}) {
            Vec3 o2 = stemAt(l ? 0.7f : 0.6f + n3 * 0.09f);
            float s4 = a + n3 * 1.36f * b();
            Vec3 c4 = polarA(o2, s4, e.spread * 0.27f * b(0.32f),
                             (m2.y - o2.y) * (0.64f + 0.3f * rng.next()));
            Vec3 u2 = glm::mix(o2, c4, 0.64f) + dirW(s4) * 0.026f;
            B.tube(o2, u2, std::max(w, 0.003f), std::max(w, 0.0024f), y, 5, curEnv);
            B.tube(u2, c4, std::max(w, 0.0024f), std::max(w, 0.0017f), y, 5, curEnv);
            T(u2, s4, e.bladeLength * 0.36f, 0.037f, std::min(1, C));
            if (l) T(u2, s4 + kPi, 0.034f, 0.026f, C);
            A(c4, static_cast<float>(a + n3), e.size * 0.79f);
        }
    }
}

// 原版 Yie —— 伞形科大伞序家族（Jie 表：umbel/bract，12 物种）
void drawUmbelFamily(PlantJob& job) {
    const PlantRecipe& e = *job.r;
    Builder& B = job.b;
    Rng& rng = job.rng;
    bool s = e.latin == "Orlaya grandiflora";
    bool c = e.latin == "Levisticum officinale";
    bool l = e.latin == "Conopodium majus";
    bool u = e.latin == "Angelica sylvestris";
    bool d = e.latin == "Anthriscus sylvestris";
    bool f = e.latin == "Sanicula europaea";
    bool p = e.latin == "Heracleum sphondylium";
    bool m = e.form == PlantForm::Bract;
    bool h = e.latin == "Bupleurum rotundifolium";
    bool g = e.latin == "Silaum silaus";
    bool ch = e.latin == "Chaerophyllum temulum";
    bool v = e.latin == "Torilis japonica";
    bool y = f || m;
    bool b = c || u || p;
    bool buds = e.variant == PlantVariant::Buds || e.variant == PlantVariant::Young;
    bool C = e.variant == PlantVariant::Dry || e.variant == PlantVariant::Ripe;
    float w = e.variant == PlantVariant::Dry ? 0.94f
              : e.variant == PlantVariant::Faded ? 0.48f : C ? 0.25f : 0.0f;
    Vec3 leaf = mix3(e.leaf, hex("#ad9050"), w);
    Vec3 tips = mix3(e.tips, hex("#e7cd9e"), w);
    Vec3 core = mix3(e.core, hex("#885832"), w);
    Vec3 O = mix3(leaf, hex("#c6da86"), 0.29f);
    Vec3 k = mix3(hex("#80394e"), O, w);
    Vec3 A = u ? k : ch ? mix3(O, k, 0.41f) : O;
    auto j = [&](float t = 0.55f) { return 1.0f + (rng.next() - 0.5f) * e.variation * t; };
    float M = e.density * (e.variant == PlantVariant::Sparse ? 0.5f
                           : e.variant == PlantVariant::Peak ? 1.4f : 1.0f);
    int N = M > 0 ? std::max(1, static_cast<int>(std::lround(e.stems * M))) : 0;
    float P = 2.32f * e.spread / 512.0f;
    float F = b ? 0.0072f : l || v ? 0.0029f : 0.0042f;
    int I = l ? 1 : y || v ? 2 : s || d ? 4 : 3;
    int L = b && !c || y ? 14 : 8;
    float ee = s || l ? 0.0f : d || ch ? 0.46f : c ? 0.33f : g ? 0.04f : 0.17f;
    VertEnv curEnv;

    // 原版 R —— 基础叶刷
    auto R = [&](const Vec3& e2, float t2, float n2, float a2, float o2, const Vec3& s2) {
        VertEnv env = curEnv;
        env.phase = rng.next();
        BladeOpts o;
        o.rows = L;
        o.cols = b || y ? 4 : 2;
        o.shape = y ? 0.49f : c ? 1.04f : 0.71f;
        o.flare = y || c ? 0.13f : -0.46f;
        o.serration = ee;
        o.torsion = (rng.next() - 0.5f) * 1.52f;
        o.ripple = b ? 0.067f : 0.03f;
        B.blade(e2, kUp, dirW(t2), n2, std::max(o2, 0.38f * P), a2, n2 * 0.153f, s2, o, env);
    };

    // 原版 z —— 分枝叶递归
    std::function<void(const Vec3&, float, float, float, int)> z =
        [&](const Vec3& e2, float n2, float i2, float o2, int d2) {
        Vec3 fv = polarA(e2, n2, i2 * 0.61f, o2);
        B.tube(e2, fv, std::max(0.37f * P, i2 * 0.012f), i2 * 0.004f, O, 4, curEnv);
        int m2 = u && d2 == 1 ? 1 : b || v ? 2 : 3;
        for (int a2 = 0; a2 <= m2; ++a2) {
            float u2 = static_cast<float>(a2) / m2;
            Vec3 h2 = glm::mix(fv, e2, 0.56f * u2);
            int sides[3] = {0, -1, 1};
            int sideCount = a2 ? 2 : 1;
            for (int si = 0; si < sideCount; ++si) {
                int e3 = a2 ? sides[si + 1] : 0;
                float a3 = n2 + e3 * (0.68f + u2 * 0.59f) * j();
                float f2 = i2 * (v ? 0.52f - 0.15f * u2 : 0.43f + 0.095f * u2);
                float m3 = f2 * (0.64f * rng.next() - 0.53f + 0.28f * o2 / i2);
                if (d2 > 1) {
                    z(h2, a3, f2, m3, d2 - 1);
                    continue;
                }
                float _2 = std::min(e.bladeWidth, f2 * (l || g || s ? 0.123f : b ? 0.44f : 0.29f));
                Vec3 y2 = leaf * j();
                R(h2, a3, f2, m3, _2, y2);
                if (p || c && !e3) {
                    float e4 = std::round(L * 0.21f) / L;
                    Vec3 t2 = polarA(h2, a3, f2 * e4, m3 * e4 + 0.153f * f2 * 4.0f * e4 * (1.0f - e4));
                    for (int side : {-1, 1}) R(t2, a3 + side * 0.83f, f2 * 0.61f, m3 * 0.54f, _2 * 0.61f, y2);
                }
            }
        }
    };

    // 原版 B —— 叶/叶簇
    auto Bf = [&](const Vec3& e2, float n2, float o2, bool s2) {
        float l2 = o2 * (0.35f + rng.next() * 0.43f + (s2 ? 0.18f : 0.0f));
        if (h) {
            Vec3 a2 = polarA(e2, n2, -0.25f * o2, -0.185f * l2 + 0.0525f * o2);
            VertEnv env = curEnv;
            env.phase = rng.next();
            BladeOpts o;
            o.shape = 0.53f;
            o.flare = -0.58f;
            o.fold = 0.32f;
            o.rows = 12;
            o.cols = 6;
            o.torsion = rng.next() - 0.5f;
            B.blade(a2, kUp, dirW(n2), o2, o2 * e.bladeWidth / e.bladeLength, 0.74f * l2, -0.07f * o2,
                    leaf * j(), o, env);
        } else if (y) {
            Vec3 i2 = polarA(e2, n2, o2 * 0.51f, l2);
            B.tube(e2, i2, std::max(0.0025f, P * 0.66f), std::max(0.0015f, P * 0.48f), O, 4, curEnv);
            int c2 = s2 ? 1 : 2;
            for (int e3 = -c2; e3 <= c2; ++e3) {
                float a3 = o2 * (0.52f - 0.065f * std::abs(static_cast<float>(e3)));
                R(i2, static_cast<float>(n2 + e3 * 0.86f), a3, a3 * (0.36f * rng.next() - 0.57f),
                  std::min(e.bladeWidth, a3 * 0.61f), leaf * j());
            }
        } else {
            z(e2, n2, o2, l2, s2 || p || c || (u && e2.y > 0.22f) ? 1 : 2);
        }
    };

    // 原版 te —— 伞序单花
    auto te = [&](const Vec3& e2, const Vec3& t2, const Vec3& n2, float r2, bool l2, bool g2) {
        VertEnv env = curEnv;
        if (C || g2) {
            bool c2 = d || ch;
            float l3 = r2 * (c2 ? 0.41f : 0.73f);
            Vec3 u3 = g2 ? O : core;
            B.bead(e2, t2, l3, c2 && C ? r2 * 1.64f : r2 * 0.83f, u3, 7, 4, "ribbed");
            if (C && p) {
                BladeOpts o;
                o.rows = 7;
                o.cols = 4;
                o.shape = 0.56f;
                o.fold = 0.08f;
                B.blade(e2 - t2 * r2, n2, t2, 2.0f * r2, r2, 0.0f, 0.0f, u3, o, env);
            }
            if (C && (f || v || s)) {
                RingBasis ring(t2);
                for (int i2 = 0; i2 < 8; ++i2) {
                    Vec3 o2 = e2 + ring(i2 * kGoldenAngle) * (r2 * 1.13f) +
                              t2 * (r2 * (i2 / 5.0f - 0.52f));
                    B.tube(e2, o2, r2 * 0.19f, r2 * 0.017f, u3, 3, env);
                }
            }
        } else {
            B.bead(e2, t2, 0.34f * r2, 0.32f * r2, core, 5, 2);
            for (int a2 = -2; a2 <= 2; ++a2) {
                Vec3 o2 = axisRot(n2, t2, 2.0f * kPi * a2 / 5.0f);
                if (l2 && a2 == 0) {
                    float n3 = r2 * (s ? 3.88f : 1.94f);
                    for (int side : {-1, 1}) {
                        Vec3 a4 = axisRot(o2, t2, side * 0.235f);
                        BladeOpts o;
                        o.panel = 1;
                        o.shape = 0.43f;
                        o.flare = 1.24f;
                        o.rows = 7;
                        o.cols = 4;
                        o.ripple = 0.088f;
                        B.blade(e2, t2, a4, n3, 0.262f * n3, 0.26f * n3, -0.07f * n3, tips, o, env);
                    }
                } else {
                    BladeOpts o;
                    o.panel = 1;
                    o.shape = 0.48f;
                    o.flare = 1.04f;
                    o.rows = 4;
                    o.cols = 2;
                    B.blade(e2, t2, o2, r2, 0.432f * r2, r2 * (c ? 0.58f : 0.23f), -0.09f * r2,
                            h ? core : tips, o, env);
                }
            }
            if (m || u) {
                Vec3 i3 = e2 + t2 * (r2 * (m ? 1.86f : 0.85f)) + n2 * (0.43f * r2);
                B.tube(e2, i3, 0.095f * r2, 0.068f * r2, tips, 3, env);
                B.bead(i3, t2, 0.21f * r2, 0.155f * r2, core, 4, 2);
            }
        }
    };

    // 原版 ne —— 大花瓣环（Thorow-Wax / bract）
    auto ne = [&](const Vec3& e2, const Vec3& n2, float r2, float a2) {
        RingBasis ring(n2);
        int petals = h ? 5 : e.count;
        Vec3 c2 = h ? tips : mix3(tips, hex("#fffef5"), 0.77f);
        Vec3 l2 = mix3(c2, O, 0.7f);
        for (int t2 = 0; t2 < petals; ++t2) {
            float u2 = a2 + 2.0f * kPi * t2 / petals;
            float d2 = r2 * (1.0f + 0.084f * std::sin(t2 * kGoldenAngle + a2));
            VertEnv env = curEnv;
            env.phase = rng.next();
            BladeOpts o;
            o.rows = 9;
            o.cols = 4;
            o.fold = 0.36f;
            o.shape = 0.81f;
            o.ripple = 0.058f;
            o.tipColour = h ? std::optional<Vec3>() : std::optional<Vec3>(l2);
            B.blade(e2, n2, ring(u2), d2 * (buds ? 0.33f : 1.0f), d2 * (h ? 0.43f : 0.17f),
                    d2 * (buds ? 0.83f : 0.23f + t2 % 2 * 0.19f), -0.12f * d2, buds ? O : c2, o, env);
        }
    };

    // 原版 re —— 单伞（umbel unit）
    std::function<void(const Vec3&, float, float)> re =
        [&](const Vec3& e2, float n2, float r2) {
        Vec3 axis = glm::normalize(dirW(n2) * (0.21f * j()) + kUp);
        RingBasis ring(axis);
        int d2 = m ? 1 : static_cast<int>(std::lround(e.count * std::sqrt(r2 / e.size)));
        int g2 = static_cast<int>(std::ceil(d2 * 0.64f));
        float _2 = u || c ? 0.55f : p || s ? 0.11f : 0.27f;
        for (int t2 = 0; t2 < d2; ++t2) {
            float y2 = n2 + (t2 < g2 ? 2.0f * kPi * t2 / g2 : kGoldenAngle * t2);
            float b2 = t2 < g2 ? 1.0f : 0.54f * std::sqrt((t2 - g2 + 0.3f) / (d2 - g2));
            float x2 = r2 * b2 * (buds ? 0.39f : h || s ? 0.67f : 0.82f) * j(0.31f);
            Vec3 w2 = m ? e2
                        : e2 + ring(y2) * x2 + axis * (r2 * (0.81f - _2 * b2 * b2) * j(0.28f));
            if (!m) {
                B.tube(e2, w2, std::max(P * 0.46f, r2 * 0.021f), std::max(P * 0.31f, r2 * 0.011f),
                       O, 4, curEnv);
                if (v || s || c) {
                    VertEnv env = curEnv;
                    env.phase = rng.next();
                    BladeOpts o;
                    o.rows = 4;
                    o.cols = 2;
                    B.blade(e2, axis, ring(y2), r2 * 0.52f, r2 * 0.043f, -r2 * 0.21f, 0.002f, leaf,
                            o, env);
                }
            }
            Vec3 D2 = glm::normalize(axis + ring(y2) * (m ? 0.0f : _2 * b2));
            if (h || m) ne(w2, D2, h ? 0.46f * r2 : r2, y2);
            Vec3 k2 = glm::normalize(ring(y2) - D2 * glm::dot(ring(y2), D2));
            int A2 = m ? 36 : f || u ? 12 : 8;
            float M2 = r2 * (m ? 0.54f : h || f ? 0.18f : u ? 0.193f : 0.23f);
            for (int e3 = 0; e3 < A2; ++e3) {
                bool n3 = (s || p) && t2 < g2 && e3 > 0;
                float r3 = n3 ? 2.0f * kPi * (e3 - 1) / (A2 - 1) : e3 * kGoldenAngle + y2;
                float i3 = n3 ? 0.89f : std::sqrt((e3 + 0.26f) / A2);
                Vec3 o2 = axisRot(k2, D2, r3);
                Vec3 c3 = w2 + o2 * (M2 * i3 * (buds ? 0.55f : 1.0f)) +
                          D2 * (M2 * (1.24f - (f ? 1.58f : 0.59f) * i3 * i3));
                float l3 = std::max(0.65f * P, M2 * (m ? 0.172f : 0.401f) * j());
                B.tube(w2, c3, l3 * 0.17f, l3 * 0.11f, m ? tips : O, 3, curEnv);
                Vec3 u3 = glm::normalize(D2 + o2 * (i3 * (f ? 2.0f : n3 ? 0.26f : 0.53f)));
                te(c3, u3, glm::normalize(o2 - u3 * glm::dot(o2, u3)), l3, n3 && std::cos(r3) > 0.5f,
                   buds || !C && e3 == 0);
            }
        }
        ++job.out->flowerCount;
    };

    float ie = rng.next() * 2.0f * kPi;
    float ae = e.variant == PlantVariant::Windswept ? 0.19f * e.spread : 0.0f;
    for (int n = 0; n < N; ++n) {
        float i = ie + kGoldenAngle * n + rng.next() * 0.31f;
        float s2 = e.stature * (n ? 0.67f + rng.next() * 0.29f : 1.0f);
        float c2 = e.spread * std::sqrt((n + 0.18f) / N) * (b ? 0.37f : 0.52f);
        float d2 = (rng.next() - 0.5f) * 0.12f;
        curEnv = VertEnv{};
        curEnv.hang = Vec2{s2 * e.height / 4.0f, rng.next()};
        auto stemAt = [&](float t) {
            Vec3 base = dirW(i + kPi / 2.0f) * (d2 * std::sin(t * kPi));
            Vec3 pos = polarA(base, i, c2 * (0.18f + 0.82f * t), s2 * t);
            pos.x += e.lean * s2 * t + ae * t * t;
            return pos;
        };
        auto rad = [&](float t2) { return std::max(P, F * (1.0f - 0.67f * t2)); };
        Vec3 x = stemAt(0.04f);
        B.tube(stemAt(0.0f), x, rad(0.0f), rad(0.04f), A, 6, curEnv);
        if (y || b || ch) Bf(x, i - kGoldenAngle, e.bladeLength * 0.86f, false);
        for (int n2 = 0; n2 < 10; ++n2) {
            float c3 = n2 == 0 ? 0.04f : n2 / 10.0f;
            float d3 = (n2 + 1) / 10.0f;
            Vec3 m2 = stemAt(c3);
            float x2 = i + kGoldenAngle * n2;
            B.tube(m2, stemAt(d3), rad(c3), rad(d3), A, b ? 8 : 5, curEnv);
            if (ch && n2) {
                B.bead(m2, kUp, rad(c3) * 1.48f, 0.012f, k, 6, 4);
                for (int e3 = 1; e3 <= 5; ++e3)
                    B.bead(polarA(stemAt(c3 - e3 * 0.016f), x2 + e3 * kGoldenAngle, rad(c3), 0.0f),
                           kUp, 0.0012f, 0.0026f, k, 4, 2);
            }
            if (n2 < 8 && (!y || n2 < 2 || n2 == 6)) {
                float e4 = e.bladeLength * (1.0f - c3 * (h ? 0.59f : 0.92f)) * j(0.35f);
                if ((u || p) && n2 >= 2)
                    B.bead(polarA(m2, x2, 0.008f, 0.016f), kUp, 0.012f, 0.029f, O, 8, 5, "cone");
                Bf(m2, x2, e4, n2 >= (l || g ? 3 : 5));
            }
            if (n2 < 8 - I || n2 >= 8) continue;
            float S3 = s2 * (1.0f - c3) * (ch ? 0.92f + rng.next() * 0.14f : 0.54f + rng.next() * 0.36f);
            Vec3 C3 = polarA(m2, x2, e.spread * 0.21f * j(), S3 * 0.39f);
            Vec3 w3 = polarA(C3, x2 + 0.17f, e.spread * 0.104f * j(), S3 * 0.61f);
            w3.x += ae * (1.0f - c3) * 0.6f;
            B.tube(m2, C3, rad(c3) * 0.88f, rad(0.8f) * 0.81f, A, 5, curEnv);
            B.tube(C3, w3, rad(0.8f) * 0.81f, rad(1.0f) * 0.74f, O, 5, curEnv);
            if (!y) Bf(C3, x2, e.bladeLength * 0.38f, true);
            re(w3, x2, e.size * 0.754f * j(0.29f));
        }
    }
}

// 原版 Wie —— 水生植物家族（Uie 表：pennywort/natans/milfoil/starwort/crispus/
// fringeLily/nuphar/frogbit）
void drawWaterFamily(PlantJob& job) {
    const PlantRecipe& e = *job.r;
    Builder& B = job.b;
    Rng& rng = job.rng;
    bool s = e.form == PlantForm::Pennywort;
    bool c = e.form == PlantForm::Frogbit;
    bool l = e.form == PlantForm::Nuphar;
    bool u = e.form == PlantForm::Natans;
    bool d = e.form == PlantForm::Milfoil;
    bool f = e.form == PlantForm::Crispus;
    bool p = e.form == PlantForm::Starwort;
    bool m = e.form == PlantForm::FringeLily;
    bool g = e.variant == PlantVariant::Buds || e.variant == PlantVariant::Young;
    bool dry = e.variant == PlantVariant::Dry || e.variant == PlantVariant::Ripe;
    float v = e.variant == PlantVariant::Dry ? 0.93f
              : e.variant == PlantVariant::Faded ? 0.51f
              : e.variant == PlantVariant::Ripe ? 0.25f : 0.0f;
    Vec3 y = mix3(e.leaf, hex("#a78945"), v);
    Vec3 b = mix3(e.tips, hex("#d9b376"), v);
    Vec3 x = mix3(e.core, hex("#7a492a"), v);
    Vec3 S = mix3(y, d || f ? hex("#b45947") : hex("#c3c970"), 0.47f);
    Vec3 C = hex("#662d41");
    auto w = [&](float t = 0.46f) { return 1.0f + (rng.next() - 0.5f) * e.variation * t; };
    float T = e.density * (e.variant == PlantVariant::Sparse ? 0.5f
                           : e.variant == PlantVariant::Peak ? 1.32f : 1.0f);
    int E = T > 0 ? std::max(1, static_cast<int>(std::lround(e.stems * T))) : 0;
    float D = e.lean + (e.variant == PlantVariant::Windswept ? e.spread * 0.13f : 0.0f);
    float O = 2.0f / 504.0f; // 2/(resolution-8)
    float k = (p ? 0.98f : 1.22f) * e.spread * O;
    auto tubeA = [&](const Vec3& e2, const Vec3& t2, float n2, const Vec3& col) {
        VertEnv env;
        env.hang = Vec2{std::max(e2.y, t2.y) * B.height / 4.0f, rng.next()};
        B.tube(e2, t2, std::max(k, n2), std::max(k, 0.8f * n2), col, 5, env);
    };

    // 原版 N —— 浮水叶垫网格（直接顶点写出的 9×81 参数化网格）
    auto padGrid = [&](const Vec3& i2, float a2, float o2) {
        float c2 = e.bladeLength * o2;
        float u2 = e.bladeWidth * o2;
        Vec3 d2 = y * w(0.86f);
        float f2 = (rng.next() - 0.5f) * (s ? 0.86f : 0.35f);
        float p2 = s ? kPi : kPi - (l ? 0.15f : 0.065f);
        float h2 = s ? 0.0f : l ? 0.46f : 0.28f;
        Vec3 g2 = dirW(a2);
        Vec3 _2 = dirW(a2 + kPi / 2.0f);
        Mesh& mesh = *B.foliage;
        for (int t2 = 0; t2 <= 8; ++t2) {
            float r2 = 0.002f + 0.998f * t2 / 8.0f;
            for (int o3 = 0; o3 <= 80; ++o3) {
                float l3 = p2 * (1.0f - 2.0f * o3 / 80.0f);
                float v2 = std::cos(10.0f * l3);
                float y2 = s ? 1.0f - 0.08f * std::pow((1.0f - v2) / 2.0f, 3.0f)
                             : 1.0f + 0.02f * std::sin(9.0f * l3 + a2);
                float b3 = std::sin(l3) * y2 * r2;
                float x3 = (std::cos(l3) + h2) * y2 * r2;
                float S2 = s ? 0.065f * v2 : (m ? 0.082f : 0.03f) * std::sin(l3 * 7.0f + a2);
                Vec3 w2 = i2 + g2 * (x3 * c2) + _2 * (b3 * u2);
                w2.y += c2 * (f2 * b3 + r2 * (0.26f - 0.23f * r2 + S2 * r2)) + O * 0.82f * x3;
                float T2 = (o3 % 8 == 0 ? 0.22f : 0.0f) * (1.0f - 0.67f * r2);
                Vec3 E2 = d2 * (0.78f + 0.29f * r2 + 0.035f * v2 + T2 +
                                0.07f * std::sin(6.0f * x3 + a2));
                if (m && std::sin(18.0f * b3 + a2) * std::cos(13.0f * x3) > 0.74f)
                    E2 = mix3(E2, C, 0.45f);
                Vertex out;
                out.pos = w2 * B.height;
                out.normal = kUp;
                out.color = clamp01(E2);
                out.uv = Vec2{0.5f + 0.25f * (1.0f + 0.055f + 0.89f * (0.5f + 0.1f * b3)),
                              0.5f + 0.25f * (1.0f + 0.055f + 0.89f * (0.5f + 0.085f * x3))};
                out.wind = Builder::windFor(out.pos, B.height);
                out.hang = Vec4{0, 0, 0, 0};
                mesh.vertices.push_back(out);
                B.bounds.expand(out.pos);
                uint32_t idx = static_cast<uint32_t>(mesh.vertices.size() - 1);
                if (o3 && t2) Builder::quad(mesh, idx - 80 - 2, idx - 80 - 1, idx, idx - 1);
            }
        }
    };

    // 原版 P —— 大花头（nuphar/fringeLily/frogbit）
    auto P = [&](const Vec3& e2, float n2, float r2) {
        VertEnv env;
        env.phase = rng.next();
        env.flutter = std::clamp(r2 * B.height * 2.4f, 0.0f, 1.0f);
        if (g || dry) {
            B.bead(polarA(e2, n2, 0.0f, r2 * 0.37f), kUp, 0.48f * r2, 0.68f * r2, dry ? S : y, 12, 8,
                   "ribbed");
            if (l && dry) B.bead(polarA(e2, n2, 0.0f, r2), kUp, 0.32f * r2, 0.09f * r2, x, 14);
            ++job.out->flowerCount;
            return;
        }
        for (int i2 = 0; i2 < e.count; ++i2) {
            float a2 = n2 + i2 * 2.0f * kPi / e.count;
            if (!l)
                B.blade(e2, kUp, dirW(a2 + kPi / e.count), r2 * 0.56f, r2 * 0.12f, -0.18f * r2,
                        0.08f * r2, S, BladeOpts{}, env);
            BladeOpts o;
            o.panel = 1;
            o.shape = 0.48f;
            o.flare = 0.81f;
            o.fold = l ? 0.47f : 0.24f;
            o.ripple = l ? 0.03f : 0.095f;
            o.rows = m ? 48 : 17;
            o.cols = 8;
            o.serration = m ? 0.105f : 0.0f;
            o.tipColour = b;
            o.phase = a2;
            o.torsion = 0.11f * std::cos(a2);
            B.blade(e2, kUp, dirW(a2), r2 * (1.0f + 0.048f * std::cos(a2)),
                    r2 * (c ? 0.63f : l ? 0.62f : 0.36f),
                    r2 * (l ? 1.04f : 0.26f) * (1.0f + 0.12f * std::cos(3.0f * a2)),
                    -r2 * (l ? 0.33f : 0.09f), l ? b : x, o, env);
        }
        Vec3 i3 = polarA(e2, n2, 0.0f, r2 * (l ? 0.58f : 0.08f));
        if (l) B.bead(polarA(e2, n2, 0.0f, 0.28f * r2), kUp, 0.32f * r2, 0.32f * r2, x, 16, 7);
        B.bead(i3, kUp, 0.255f * r2, 0.18f * r2, x, 16, 6);
        for (int e3 = 0; e3 < (l ? 28 : 9); ++e3) {
            float t2 = n2 + kGoldenAngle * e3;
            Vec3 o2 = polarA(i3, t2, r2 * (l ? 0.39f : 0.18f), r2 * (0.07f + 0.025f * std::cos(t2)));
            Vec3 s2 = glm::normalize(dirW(t2) * 0.4f + kUp);
            B.bead(o2, s2, 0.057f * r2, r2 * (l ? 0.32f : 0.14f), l ? b : x, 6, 4);
        }
        if (l) {
            Vec3 e4 = polarA(i3, n2, 0.0f, 0.17f * r2);
            B.bead(e4, kUp, 0.31f * r2, 0.081f * r2, b, 24);
            for (int t3 = 0; t3 < 12; ++t3) {
                BladeOpts o;
                o.rows = 4;
                o.cols = 2;
                B.blade(polarA(e4, n2, 0.0f, 0.081f * r2), kUp, dirW(n2 + t3 * kPi / 6.0f), 0.29f * r2,
                        0.019f * r2, -0.045f * r2, 0.013f * r2, x, o, env);
            }
        }
        ++job.out->flowerCount;
    };

    // 原版 F —— 单株（茎 + 叶垫 + 花）
    auto F = [&](const Vec3& e2, float n2, int i2) {
        Vec3 u2 = c ? e2 : polarA(e2, n2 + std::sin(4.0f * i2), 0.14f * w(), 0.28f);
        if (c) {
            for (int e3 = 0; e3 < 7; ++e3) {
                VertEnv env;
                env.phase = rng.next();
                BladeOpts o;
                o.cols = 2;
                o.shape = 0.29f;
                o.torsion = 0.42f;
                B.blade(u2, kUp, dirW(n2 + e3 * kGoldenAngle), 0.11f * w(),
                        std::max(0.006f, k * 0.61f), -0.47f * (0.45f + 0.55f * rng.next()), -0.1f, S,
                        o, env);
            }
        } else {
            Vec3 u3 = u2;
            u3.x += D * u3.y;
            tubeA(e2, u3, l ? 0.014f : 0.009f, S);
        }
        if (s) {
            Vec3 s2 = polarA(u2, n2, 0.14f, e.stature * (0.61f + 0.39f * rng.next()) - u2.y);
            s2.x += D * (s2.y - u2.y);
            tubeA(u2, s2, 0.006f, S);
            padGrid(s2, n2, w());
            if (i2 % 3) return;
            Vec3 c3 = polarA(e2, n2 + 0.92f, 0.23f, 0.42f * w());
            tubeA(e2, c3, 0.004f, S);
            for (int e4 = 0; e4 < 9; ++e4) {
                float r2 = n2 + kGoldenAngle * e4;
                Vec3 i3 = polarA(c3, r2, 0.021f, 0.004f * e4);
                tubeA(c3, i3, 0.002f, S);
                B.bead(i3, kUp, 0.007f, 0.007f, g ? S : x, 9, 6);
                if (!g && !dry) {
                    for (int e5 = 0; e5 < e.count; ++e5) {
                        VertEnv env;
                        env.phase = rng.next();
                        BladeOpts o;
                        o.panel = 1;
                        o.cols = 4;
                        o.rows = 6;
                        o.shape = 0.51f;
                        o.flare = 0.8f;
                        B.blade(polarA(i3, r2, 0.0f, 0.006f), kUp,
                                dirW(r2 + e5 * 2.0f * kPi / e.count), e.size, 0.005f, 0.005f, -0.001f,
                                b, o, env);
                    }
                }
            }
            ++job.out->flowerCount;
            return;
        }
        for (int e6 = 0; e6 < (c ? 5 : 1); ++e6) {
            float a3 = n2 + e6 * kGoldenAngle + std::sin(7.0f * i2) * 1.1f;
            Vec3 o2 = polarA(u2, a3, c ? 0.21f * w() : 0.23f,
                             e.stature - u2.y + 0.05f * (rng.next() - 0.5f));
            o2.x += D * (o2.y - u2.y);
            tubeA(u2, o2, l ? 0.011f : 0.007f, S);
            padGrid(o2, a3, w());
        }
        if (i2 % (l ? 5 : m ? 3 : 2)) return;
        Vec3 d3 = l ? e2 : u2;
        for (int e7 = 0; e7 < (l || c ? 1 : 2); ++e7) {
            float i4 = n2 + (l ? 0.91f : kPi) + e7 * 1.65f;
            Vec3 a4 = polarA(d3, i4, c ? 0.062f : 0.21f,
                             0.89f - d3.y - 0.08f * rng.next() - 0.073f * e7);
            a4.x += D * (a4.y - d3.y);
            tubeA(d3, a4, l ? 0.015f : 0.009f, S);
            P(a4, i4, e.size * (1.0f - 0.18f * e7));
        }
    };

    // 原版 I —— 穗状花序（natans/milfoil/crispus）
    auto I = [&](const Vec3& e2, float n2) {
        float r2 = e.size;
        VertEnv env;
        env.phase = rng.next();
        Vec3 i2 = polarA(e2, n2, 0.012f, f ? 0.061f : 0.021f);
        Vec3 s2 = polarA(i2, n2, 0.0f, r2 * (1.0f - 1.0f / e.count));
        tubeA(e2, i2, 0.002f, S);
        tubeA(i2, s2, 0.0022f, g ? y : d ? S : x);
        for (int e3 = 0; e3 < e.count; ++e3) {
            float s3 = (d ? 0.0038f : 0.0028f) * (g ? 0.61f : 1.0f) *
                       (1.0f - 0.23f * std::pow(static_cast<float>(e3) / e.count, 3.0f));
            for (int c2 = 0; c2 < 4; ++c2) {
                float l2 = n2 + e3 * 0.78f + c2 * kPi / 2.0f;
                Vec3 u2 = polarA(i2, l2, s3, r2 * e3 / e.count);
                B.bead(u2, kUp, s3, s3 * 1.15f, g ? S : dry ? x : b, 8, 5);
                if (d) {
                    BladeOpts o;
                    o.rows = 4;
                    o.cols = 2;
                    B.blade(u2, kUp, dirW(l2), 0.003f, 0.0014f, 0.008f, -0.002f, S, o, env);
                }
                if (!g && !dry && (!d || e3 > 3))
                    B.bead(polarA(u2, l2, s3 * 0.79f, s3 * 0.45f), kUp, 0.44f * s3, 0.58f * s3, x, 5, 3);
            }
        }
        ++job.out->flowerCount;
    };

    // 原版 L —— 狐尾藻轮生羽叶
    auto L = [&](const Vec3& e2, float n2, float r2, float a2) {
        VertEnv env;
        Vec3 s2 = polarA(e2, n2, r2 * std::cos(a2), r2 * std::sin(a2));
        B.tube(e2, s2, 0.00094f, 0.00045f, S, 4, env);
        for (int r3 = 0; r3 < 13; ++r3) {
            float i2 = (r3 + 1) / 14.0f;
            Vec3 c2 = glm::mix(e2, s2, i2);
            float l2 = e.bladeWidth * (1.1f - 0.68f * i2 * i2) * w();
            for (int side : {-1, 1}) {
                VertEnv env2;
                env2.phase = rng.next();
                BladeOpts o;
                o.rows = 3;
                o.cols = 1;
                o.shape = 0.27f;
                o.torsion = side * 0.7f;
                B.blade(c2, kUp, dirW(n2 + side * (1.01f - 0.38f * i2)), l2,
                        std::max(0.00072f, k * 0.37f), l2 * (0.54f + a2), -0.09f * l2, y, o, env2);
            }
        }
    };

    // 原版 ee —— 蔓生株（沉水叶链）
    std::function<void(const Vec3&, float, float, bool)> ee =
        [&](const Vec3& n2, float s2, float c2, bool l2) {
        int m2 = l2 ? 7 : p ? 6 : d ? 15 : f ? 19 : 12;
        float v2 = l2 ? 0.33f
                      : e.stature -
                            rng.next() * (u ? 0.01f : p ? 0.034f : c ? 0.12f : 0.0f);
        float C2 = e.spread * (p ? 0.102f : 0.14f) * w();
        float T2 = rng.next() * kPi;
        Vec3 E2 = n2;
        Vec3 j2 = n2;
        for (int i2 = 1; i2 <= m2; ++i2) {
            float a2 = static_cast<float>(i2) / m2;
            Vec3 h2 = polarA(n2, s2, e.spread * (l2 ? 0.36f : 0.061f) * a2, v2 * a2);
            h2 += dirW(s2 + T2) * (C2 * std::sin(5.0f * a2) * (1.0f - 0.76f * a2));
            h2.x += D * v2 * a2;
            tubeA(E2, h2, p ? 0.006f : 0.0023f, S);
            j2 = E2;
            E2 = h2;
            if (d) {
                for (int e3 = 0; e3 < 4; ++e3)
                    L(h2, s2 + 0.51f * i2 + e3 * kPi / 2.0f, e.bladeLength * w(),
                      0.1f + 0.82f * std::pow(a2, 4.0f) + 0.21f * rng.next());
            } else if (p && i2 < m2) {
                for (float e3 : {0.0f, kPi}) {
                    VertEnv env;
                    env.phase = rng.next();
                    BladeOpts o;
                    o.shape = 0.42f;
                    o.cols = 2;
                    B.blade(h2, kUp, dirW(s2 + i2 * kPi / 2.0f + e3), 0.123f, 0.013f,
                            0.045f + 0.027f * std::sin(static_cast<float>(i2)), 0.025f, y, o, env);
                }
            } else if (f || (u && i2 < m2 - 2)) {
                if (f && !l2 && i2 == 9) ee(h2, s2 + kPi, c2, true);
                float e3 = s2 + kPi * i2 + 0.15f * i2 + rng.next() * 0.32f;
                float n3 = e.bladeLength * w() * (f ? 1.0f - 0.49f * std::pow(a2, 4.0f) : 1.63f);
                VertEnv env;
                env.phase = rng.next();
                BladeOpts o;
                o.shape = f ? 0.24f : 0.4f;
                o.rows = f ? 38 : 9;
                o.cols = f ? 6 : 2;
                o.torsion = w() * std::sin(static_cast<float>(i2));
                o.phase = static_cast<float>(i2);
                o.ripple = f ? 0.81f : 0.0f;
                o.serration = f ? 0.1f : 0.0f;
                B.blade(h2, kUp, dirW(e3), n3, f ? e.bladeWidth : std::max(0.0022f, k * 0.9f),
                        n3 * (0.1f + (f ? 0.34f : 0.61f) * a2), n3 * 0.14f, y * w(), o, env);
            }
        }
        if (l2) {
            if (dry || e.variant == PlantVariant::Faded) {
                for (int e3 = 0; e3 < 7; ++e3) {
                    VertEnv env;
                    BladeOpts o;
                    o.serration = 0.22f;
                    B.blade(E2, kUp, dirW(s2 + e3 * kGoldenAngle), 0.012f, 0.006f, 0.034f, -0.009f, x,
                            o, env);
                }
            }
        } else if (p) {
            for (int e3 = 0; e3 < e.count; ++e3) {
                for (float n3 : {0.0f, kPi}) {
                    float r2 = s2 + e3 * 1.36f + n3;
                    float c3 = e.bladeLength * (1.0f - e3 * 0.13f) * w() * (g ? 0.73f : 1.0f);
                    VertEnv env;
                    env.phase = rng.next();
                    BladeOpts o;
                    o.shape = 0.61f;
                    o.flare = 1.55f;
                    o.rows = 9;
                    o.cols = 4;
                    B.blade(E2, kUp, dirW(r2), c3, e.bladeWidth * c3 / e.bladeLength,
                            0.016f * e3 + 0.023f * std::sin(r2), 0.007f + O * 0.73f, y * w(), o, env);
                    if (e3 == 2) {
                        Vec3 e4 = polarA(E2, r2, 0.016f, 0.027f);
                        B.tube(E2, e4, 0.002f, 0.001f, S, 4, env);
                        B.bead(e4, kUp, e.size, 0.008f, g ? y : dry ? x : b, 9, 5);
                        ++job.out->flowerCount; // starwort 的花即叶腋小珠
                    }
                }
            }
        } else {
            if (u) {
                for (int e3 = 0; e3 < 6; ++e3) {
                    float n3 = s2 + kGoldenAngle * e3 + 0.36f * rng.next();
                    Vec3 a5 = glm::mix(E2, j2, e3 / 6.0f);
                    Vec3 c3 = polarA(a5, n3, 0.033f + 0.029f * rng.next(), E2.y - a5.y - 0.005f);
                    tubeA(a5, c3, 0.0016f, S);
                    Vec3 l3 = polarA(c3, n3, 0.008f, 0.005f + 0.008f * (rng.next() - 0.5f));
                    VertEnv env;
                    env.phase = rng.next();
                    B.tube(c3, l3, 0.002f, 0.002f, S * 1.47f, 6, env);
                    BladeOpts o;
                    o.shape = 0.55f;
                    o.flare = -0.61f;
                    o.fold = 0.14f;
                    o.rows = 14;
                    o.cols = 8;
                    o.torsion = 0.19f * std::cos(n3);
                    B.blade(l3, kUp, dirW(n3), e.bladeLength * w(), e.bladeWidth * w(),
                            (0.012f + 1.47f * O) * std::sin(n3), 0.004f + 0.52f * O, y * w(), o, env);
                }
            }
            I(E2, s2);
        }
    };

    float R = rng.next() * 2.0f * kPi;
    bool z = u || d || f || p;
    float B2 = p ? 0.68f : s ? 0.58f : z || c ? 0.51f : 0.36f;
    std::vector<Vec3> anchors;
    for (int t = 0; t < E; ++t) {
        float n = R + kGoldenAngle * t + 0.24f * rng.next();
        float i = e.spread * std::sqrt((t + 0.14f) / E) * B2;
        Vec3 o = dirW(n) * i;
        if (z) {
            ee(o, n, static_cast<float>(t), false);
        } else {
            if (c) {
                o.y = 0.49f;
                o.x += D * o.y;
            }
            if (t) {
                Vec3 e2 = anchors[0];
                float best = glm::dot(o - anchors[0], o - anchors[0]);
                for (const Vec3& a2 : anchors) {
                    float d2 = glm::dot(o - a2, o - a2);
                    if (d2 < best) {
                        best = d2;
                        e2 = a2;
                    }
                }
                Vec3 t2 = glm::mix(e2, o, 0.5f) + dirW(n + 1.1f) * 0.072f;
                t2.y += 0.037f * std::sin(n);
                float r3 = l ? 0.036f : 0.009f;
                tubeA(e2, t2, r3, S);
                tubeA(t2, o, r3, S);
                B.bead(o, kUp, r3 * 1.36f, r3, S, 8);
            }
            anchors.push_back(o);
            F(o, n, t);
        }
    }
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
    switch (recipe.family) {
        case PlantFamily::Stem: drawStemFamily(job); break;
        case PlantFamily::LipUmbel: drawLipUmbelFamily(job); break;
        case PlantFamily::Apiaceae: drawUmbelFamily(job); break;
        case PlantFamily::Water: drawWaterFamily(job); break;
        default: drawGenericFlower(job); break;
    }
    out.bounds = job.b.bounds;
    out.leafCount += job.b.leafCount;
    if (recipe.family != PlantFamily::Generic) out.leafCount = job.b.bladeCount;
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
    PlantFamily family;
    float height, spread, size, bladeLength, bladeWidth, stature;
    int count, stems;
    const char *leaf, *tips, *core;
};

constexpr PlantDef kPlantDefs[] = {
    // 原版 gie 表（draw=_ie 通用花构建器）
    {1538, "Early Crocus", "Crocus tommasinianus", PlantForm::Goblet, PlantFamily::Generic,
     0.098f, 0.85f, 0.245f, 0.67f, 0.015f, 0.618f, 6, 6, "#43723a", "#ba83eb", "#ff8514"},
    {1540, "Russian Comfrey (Bocking 14)", "Symphytum x uplandicum", PlantForm::Comfrey,
     PlantFamily::Generic, 0.977f, 0.451f, 0.024f, 0.351f, 0.071f, 0.88f, 5, 5, "#538138",
     "#a269db", "#e6bee7"},
    {1545, "Wood Forget-Me-Not", "Myosotis sylvatica", PlantForm::Forget, PlantFamily::Generic,
     0.224f, 0.586f, 0.024f, 0.196f, 0.038f, 0.794f, 5, 8, "#507841", "#84b4ff", "#ffca19"},
    {1555, "Snake's-Head Fritillary", "Fritillaria meleagris", PlantForm::Fritillary,
     PlantFamily::Generic, 0.288f, 0.532f, 0.156f, 0.301f, 0.01f, 0.936f, 6, 5, "#6b8a70",
     "#8a3864", "#efca66"},
    {1564, "Harebell", "Campanula rotundifolia", PlantForm::Harebell, PlantFamily::Generic,
     0.312f, 0.456f, 0.068f, 0.19f, 0.008f, 0.924f, 5, 6, "#628342", "#978efa", "#ede6ff"},
    // 原版 Tie 表（draw=kie 直立茎家族）
    {1552, "Common Vetch", "Vicia sativa", PlantForm::Vetch, PlantFamily::Stem,
     0.58f, 0.55f, 0.041f, 0.16f, 0.012f, 0.87f, 2, 5, "#629336", "#e381d3", "#9c288e"},
    {1556, "Ground Ivy", "Glechoma hederacea", PlantForm::GroundIvy, PlantFamily::Stem,
     0.155f, 1.18f, 0.134f, 0.202f, 0.132f, 0.73f, 3, 7, "#537d2d", "#a18af6", "#532585"},
    {1557, "White Dead-nettle", "Lamium album", PlantForm::DeadNettle, PlantFamily::Stem,
     0.432f, 0.57f, 0.067f, 0.182f, 0.064f, 0.92f, 7, 5, "#548327", "#fffef0", "#737037"},
    {1563, "Great Mullein", "Verbascum thapsus", PlantForm::Mullein, PlantFamily::Stem,
     1.54f, 0.29f, 0.012f, 0.228f, 0.055f, 0.64f, 5, 1, "#91a762", "#ffdf22", "#cd7610"},
    {1567, "Teasel", "Dipsacus fullonum", PlantForm::Teasel, PlantFamily::Stem,
     1.47f, 0.33f, 0.017f, 0.217f, 0.033f, 0.91f, 10, 1, "#638537", "#c39af8", "#918157"},
    // 原版 Aie 表（draw=jie 唇形/总状/伞形茎家族）
    {1539, "Wild Marjoram", "Origanum vulgare", PlantForm::Lip, PlantFamily::LipUmbel,
     0.54f, 0.405f, 0.032f, 0.085f, 0.028f, 0.939f, 8, 9, "#648c41", "#ffa8df", "#85365d"},
    {1541, "Skirret", "Sium sisarum", PlantForm::Umbel, PlantFamily::LipUmbel,
     1.23f, 0.345f, 0.049f, 0.229f, 0.019f, 0.929f, 10, 5, "#588633", "#fffef5", "#c8ce78"},
    {1546, "Garlic Cress", "Peltaria alliacea", PlantForm::Raceme, PlantFamily::LipUmbel,
     0.45f, 0.395f, 0.012f, 0.157f, 0.041f, 0.856f, 10, 7, "#629252", "#fffefa", "#d4c648"},
    {1551, "Fennel", "Foeniculum vulgare", PlantForm::Umbel, PlantFamily::LipUmbel,
     1.83f, 0.387f, 0.059f, 0.258f, 0.0015f, 0.918f, 15, 4, "#699354", "#ffda18", "#edb318"},
    {1566, "Sweet Cicely", "Myrrhis odorata", PlantForm::Umbel, PlantFamily::LipUmbel,
     1.16f, 0.476f, 0.064f, 0.336f, 0.014f, 0.911f, 12, 4, "#63953f", "#fffbe1", "#c2ca77"},
    // 原版 Jie 表（draw=Yie 伞形科大伞序家族）
    {1576, "Orlaya grandiflora", "Orlaya grandiflora", PlantForm::Umbel, PlantFamily::Apiaceae,
     0.84f, 0.39f, 0.052f, 0.222f, 0.005f, 0.943f, 9, 4, "#649247", "#fffefd", "#bcc976"},
    {1582, "Lovage", "Levisticum officinale", PlantForm::Umbel, PlantFamily::Apiaceae,
     2.12f, 0.36f, 0.034f, 0.292f, 0.038f, 0.959f, 13, 3, "#568532", "#e5e34a", "#e3ad25"},
    {1599, "Pignut", "Conopodium majus", PlantForm::Umbel, PlantFamily::Apiaceae,
     0.37f, 0.38f, 0.056f, 0.211f, 0.004f, 0.938f, 10, 4, "#628b37", "#fffef9", "#c2be6d"},
    {1639, "Wild Angelica", "Angelica sylvestris", PlantForm::Umbel, PlantFamily::Apiaceae,
     1.93f, 0.398f, 0.061f, 0.312f, 0.031f, 0.924f, 21, 2, "#547f3b", "#fff1f2", "#bc797f"},
    {1657, "Cow Parsley", "Anthriscus sylvestris", PlantForm::Umbel, PlantFamily::Apiaceae,
     1.12f, 0.419f, 0.037f, 0.314f, 0.009f, 0.965f, 9, 4, "#558931", "#fffefa", "#d5ca80"},
    {1660, "Sanicle", "Sanicula europaea", PlantForm::Umbel, PlantFamily::Apiaceae,
     0.47f, 0.41f, 0.061f, 0.249f, 0.056f, 0.933f, 4, 4, "#42723b", "#ffdee4", "#b77b7f"},
    {1683, "Common Hogweed", "Heracleum sphondylium", PlantForm::Umbel, PlantFamily::Apiaceae,
     1.72f, 0.407f, 0.064f, 0.314f, 0.053f, 0.927f, 17, 2, "#63863b", "#fffdf1", "#bcb56c"},
    {1696, "Astrantia 'Buckland'", "Astrantia major", PlantForm::Bract, PlantFamily::Apiaceae,
     0.72f, 0.389f, 0.032f, 0.245f, 0.05f, 0.971f, 16, 6, "#537e40", "#ffccd7", "#a34e6b"},
    {1724, "Thorow-Wax 'Griffithii'", "Bupleurum rotundifolium", PlantForm::Umbel,
     PlantFamily::Apiaceae, 0.54f, 0.339f, 0.048f, 0.119f, 0.046f, 0.948f, 6, 5, "#699777",
     "#c6e659", "#ffd522"},
    {1732, "Pepper-Saxifrage", "Silaum silaus", PlantForm::Umbel, PlantFamily::Apiaceae,
     0.86f, 0.359f, 0.035f, 0.244f, 0.006f, 0.959f, 10, 4, "#557638", "#f0df82", "#d7af4c"},
    {1733, "Rough Chervil", "Chaerophyllum temulum", PlantForm::Umbel, PlantFamily::Apiaceae,
     0.91f, 0.374f, 0.041f, 0.252f, 0.013f, 0.931f, 8, 3, "#50713a", "#fffaf3", "#c9bc81"},
    {1736, "Upright Hedge-Parsley", "Torilis japonica", PlantForm::Umbel, PlantFamily::Apiaceae,
     0.875f, 0.332f, 0.032f, 0.226f, 0.014f, 0.962f, 6, 4, "#5e823c", "#fff7f6", "#cd9586"},
    // 原版 Uie 表（draw=Wie 水生植物家族）
    {1606, "Marsh Pennywort", "Hydrocotyle vulgaris", PlantForm::Pennywort, PlantFamily::Water,
     0.1f, 1.04f, 0.013f, 0.18f, 0.18f, 0.89f, 5, 23, "#53973d", "#ffefe2", "#b8826d"},
    {1646, "Broad-Leaved Pondweed", "Potamogeton natans", PlantForm::Natans, PlantFamily::Water,
     1.09f, 0.39f, 0.067f, 0.09f, 0.024f, 0.89f, 16, 6, "#517734", "#acaa4d", "#80522e"},
    {1661, "Spiked Water-Milfoil", "Myriophyllum spicatum", PlantForm::Milfoil, PlantFamily::Water,
     0.64f, 0.28f, 0.124f, 0.057f, 0.019f, 0.81f, 9, 5, "#568035", "#b35648", "#f4c57c"},
    {1667, "Water Starwort", "Callitriche stagnalis", PlantForm::Starwort, PlantFamily::Water,
     0.08f, 0.98f, 0.009f, 0.163f, 0.04f, 0.91f, 5, 17, "#69a54b", "#eee8ab", "#a58a39"},
    {1674, "Curled Pondweed", "Potamogeton crispus", PlantForm::Crispus, PlantFamily::Water,
     0.61f, 0.47f, 0.04f, 0.139f, 0.011f, 0.885f, 7, 5, "#7b8138", "#ae5c43", "#733929"},
    {1688, "Fringed Water-Lily", "Nymphoides peltata", PlantForm::FringeLily, PlantFamily::Water,
     0.142f, 1.36f, 0.129f, 0.285f, 0.276f, 0.57f, 5, 10, "#517c38", "#ffe328", "#e59910"},
    {1692, "Yellow Water-Lily", "Nuphar lutea", PlantForm::Nuphar, PlantFamily::Water,
     0.32f, 1.48f, 0.087f, 0.372f, 0.284f, 0.63f, 5, 10, "#447542", "#ffd620", "#ec9512"},
    {1709, "Frogbit", "Hydrocharis morsus-ranae", PlantForm::Frogbit, PlantFamily::Water,
     0.087f, 1.38f, 0.134f, 0.197f, 0.204f, 0.58f, 3, 6, "#779543", "#fffffa", "#ffbf17"},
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
        r.family = def.family;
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
