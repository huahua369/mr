#include "treegen/TreeGen.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <memory>
#include <numeric>

namespace treegen {

namespace {

using json = nlohmann::json;
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTau = 6.28318530717958647692f;
constexpr float kGoldenAngle = 2.39996322972865332f; // 137.508°，TreeGen.html 叶序角

json vec3ToJson(const Vec3& v) { return json::array({v.x, v.y, v.z}); }
Vec3 jsonToVec3(const json& j, const Vec3& fallback) {
    if (!j.is_array() || j.size() < 3) return fallback;
    return Vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
}

float fract(float x) noexcept { return x - std::floor(x); }

// 与 TreeGen.html 一致的双线性值噪声
float hashNoise(float x, float y, int seed) noexcept {
    float v = std::sin(x * 127.1f + y * 311.7f + seed * 74.7f) * 43758.5453f;
    return fract(v);
}

float smoothNoise(float x, float y, int seed) noexcept {
    int xi = static_cast<int>(std::floor(x));
    int yi = static_cast<int>(std::floor(y));
    float fx = x - static_cast<float>(xi);
    float fy = y - static_cast<float>(yi);
    float sx = fx * fx * (3.0f - 2.0f * fx);
    float sy = fy * fy * (3.0f - 2.0f * fy);
    float a = hashNoise(static_cast<float>(xi), static_cast<float>(yi), seed);
    float b = hashNoise(static_cast<float>(xi + 1), static_cast<float>(yi), seed);
    float c = hashNoise(static_cast<float>(xi), static_cast<float>(yi + 1), seed);
    float d = hashNoise(static_cast<float>(xi + 1), static_cast<float>(yi + 1), seed);
    float l0 = a + (b - a) * sx;
    float l1 = c + (d - c) * sx;
    return l0 + (l1 - l0) * sy;
}

Vec3 safeNormalize(const Vec3& v, const Vec3& fallback = Vec3(0.0f, 1.0f, 0.0f)) noexcept {
    float len2 = glm::dot(v, v);
    if (!(len2 > 1e-12f)) return fallback;
    return v / std::sqrt(len2);
}

Vec3 samplePath(const std::vector<Vec3>& path, float t) noexcept {
    if (path.empty()) return Vec3(0.0f);
    if (path.size() == 1) return path.front();
    float x = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(path.size() - 1);
    size_t i = std::min(static_cast<size_t>(x), path.size() - 2);
    float f = x - static_cast<float>(i);
    return glm::mix(path[i], path[i + 1], f);
}

Vec3 pathTangent(const std::vector<Vec3>& path, float t) noexcept {
    if (path.size() < 2) return Vec3(0.0f, 1.0f, 0.0f);
    float x = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(path.size() - 1);
    size_t i = std::min(static_cast<size_t>(x), path.size() - 2);
    Vec3 d = path[i + 1] - path[i];
    float len = glm::length(d);
    return len > 1e-6f ? d / len : Vec3(0.0f, 1.0f, 0.0f);
}

float pathLength(const std::vector<Vec3>& path) noexcept {
    float total = 0.0f;
    for (size_t i = 1; i < path.size(); ++i) total += glm::length(path[i] - path[i - 1]);
    return total;
}

std::vector<Vec3> catmullRomResample(const std::vector<Vec3>& src, int count) noexcept {
    if (src.size() < 2 || count <= 0) return src;
    std::vector<Vec3> out;
    out.reserve(static_cast<size_t>(count) + 1);
    int n = static_cast<int>(src.size()) - 1;
    for (int i = 0; i <= count; ++i) {
        float u = static_cast<float>(i) / static_cast<float>(count) * static_cast<float>(n);
        int seg = std::min(static_cast<int>(u), n - 1);
        float t = u - static_cast<float>(seg);
        Vec3 p0 = src[static_cast<size_t>(std::max(0, seg - 1))];
        Vec3 p1 = src[static_cast<size_t>(seg)];
        Vec3 p2 = src[static_cast<size_t>(seg + 1)];
        Vec3 p3 = src[static_cast<size_t>(std::min(n, seg + 2))];
        Vec3 p = 0.5f * ((2.0f * p1) + (-p0 + p2) * t +
                         (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                         (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
        out.push_back(p);
    }
    return out;
}

struct MeshBuilder {
    Mesh& mesh;
    Bounds& bounds;
    uint32_t pushVertex(const Vertex& v) noexcept {
        uint32_t id = static_cast<uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(v);
        bounds.expand(v.pos);
        return id;
    }
    void quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) noexcept {
        mesh.indices.push_back(a);
        mesh.indices.push_back(b);
        mesh.indices.push_back(c);
        mesh.indices.push_back(a);
        mesh.indices.push_back(c);
        mesh.indices.push_back(d);
    }
};

// 叶片最大半宽比例，对应 TreeGen.html 主循环 gr 表（原版精确值）
float leafWidthFactor(LeafShape shape) noexcept {
    switch (shape) {
        case LeafShape::Oval: return 0.33f;
        case LeafShape::Oak: return 0.345f;
        case LeafShape::Maple: return 0.54f;
        case LeafShape::Needle: return 0.42f;   // needle:.42（针叶卡片经 leafLengthScale 校准）
        case LeafShape::Scale: return 0.35f;    // scale:.35
        case LeafShape::Lance: return 0.153f;   // lance:.153 —— 垂柳细长披针形
        case LeafShape::Round: return 0.42f;    // round:.42
        case LeafShape::Compound: return 0.41f; // compound:.41
    }
    return 0.33f;
}

// 叶片轮廓宽度函数（0..1 沿叶长），程序化模拟原版叶片贴图剪影
[[maybe_unused]] float leafProfile(LeafShape shape, float p) noexcept {
    p = std::clamp(p, 0.0f, 1.0f);
    float s = std::sin(kPi * p);
    if (s < 0.0f) s = 0.0f;
    switch (shape) {
        case LeafShape::Oval:
            return std::pow(s, 0.62f);
        case LeafShape::Oak: {
            float lobes = 0.72f + 0.28f * std::cos(9.0f * kPi * p + 0.6f);
            return std::pow(s, 0.52f) * lobes;
        }
        case LeafShape::Maple: {
            float lobes = 0.64f + 0.36f * std::cos(7.0f * kPi * p - 0.9f);
            return std::pow(s, 0.42f) * lobes;
        }
        case LeafShape::Needle:
        case LeafShape::Scale:
            return std::pow(s, 0.35f);
        case LeafShape::Lance:
            return std::pow(s, 0.85f);
        case LeafShape::Round:
            return std::sqrt(s);
        case LeafShape::Compound: {
            float pinnae = 0.60f + 0.40f * std::fabs(std::sin(9.0f * kPi * p));
            return std::pow(s, 0.5f) * pinnae;
        }
    }
    return s;
}

// 叶缘锯齿位移，对应原版 PD(margin, t, toothDepth)：加在叶半宽上的齿形偏移
// t 为沿叶长的齿相位（p*齿数 + .19*噪声），depth 为相对叶半宽的齿深
[[maybe_unused]] float leafMarginTooth(LeafMargin m, float t, float depth) noexcept {
    if (depth <= 0.0f) return 0.0f;
    float r = t - std::floor(t);
    switch (m) {
        case LeafMargin::Serrate:
            return depth * (r - 0.72f);
        case LeafMargin::Double:
            return depth * (0.66f * r + 0.34f * std::fmod(r * 3.0f, 1.0f) - 0.66f);
        case LeafMargin::Scalloped:
            return depth * (std::cos(r * kPi) - 0.84f);
        case LeafMargin::Spiny:
            return depth * (std::pow(std::fabs(2.0f * r - 1.0f), 0.62f) - 0.64f +
                            std::pow(std::fabs(2.0f * r - 1.0f), 14.0f) * 0.41f);
        case LeafMargin::Wavy:
            return depth * std::cos(t * kPi * 2.0f);
        default: // Native / Entire
            return 0.0f;
    }
}

// 针叶类叶长校准系数（原版通过枝梢卡片模拟针叶束）
float leafLengthScale(LeafShape shape) noexcept {
    switch (shape) {
        case LeafShape::Needle: return 0.58f;
        case LeafShape::Scale: return 0.34f;
        case LeafShape::Lance: return 0.80f;
        default: return 1.0f;
    }
}

// —— 树皮纹理系统：逐函数移植原版 Gk()/o_e()/qge()/s_e()/l_e()/$A() ——
// 原版噪声 v2(seed)：mulberry32 随机表 + 双线性平滑值噪声 + 抖动网格细胞（Worley F2-F1）
struct BarkNoise {
    std::vector<float> tab;
    explicit BarkNoise(int seed) : tab(65536) {
        uint32_t s = static_cast<uint32_t>(seed);
        auto next = [&s]() -> float {
            s = s + 0x6d2b79f5u;
            uint32_t t = s;
            t = (t ^ (t >> 15)) * (t | 1u);
            t ^= t + ((t ^ (t >> 7)) * (t | 61u));
            return static_cast<float>((t ^ (t >> 14))) / 4294967296.0f;
        };
        for (int i = 0; i < 65536; ++i) tab[static_cast<size_t>(i)] = next();
    }
    static int wrapInt(int v, int n) noexcept {
        if (v >= 0 && v < n) return v;
        int m = v % n;
        return m < 0 ? m + n : m;
    }
    static float smooth01(float t) noexcept { return t * t * (3.0f - 2.0f * t); }
    // 对应原版 v2().noise(x,y,fx,fy)
    float noise(float x, float y, int nx, int ny) const {
        float a = x * static_cast<float>(nx), o = y * static_cast<float>(ny);
        float s = std::floor(a), c = std::floor(o);
        float l = smooth01(a - s), u = smooth01(o - c);
        int d = wrapInt(static_cast<int>(s), nx);
        int f = d + 1 == nx ? 0 : d + 1;
        int p = wrapInt(static_cast<int>(c), ny) * 256;
        int m = (p + 256 == ny * 256) ? 0 : p + 256;
        float lo = tab[p + d] + (tab[p + f] - tab[p + d]) * l;
        float hi = tab[m + d] + (tab[m + f] - tab[m + d]) * l;
        return lo + (hi - lo) * u;
    }
    // 对应原版 v2().cells(x,y,nx,ny)
    float cells(float x, float y, int nx, int ny) const {
        float ox = x * static_cast<float>(nx), oy = y * static_cast<float>(ny);
        int cx = static_cast<int>(std::floor(ox)), cy = static_cast<int>(std::floor(oy));
        float u = ox - static_cast<float>(cx), v = oy - static_cast<float>(cy);
        float m1 = 8.0f, m2 = 8.0f;
        for (int sy = -1; sy <= 1; ++sy) {
            for (int sx = -1; sx <= 1; ++sx) {
                int idx = wrapInt(cy + sy, ny) * 256 + wrapInt(cx + sx, nx);
                float jx = static_cast<float>(sx) + tab[static_cast<size_t>(idx)];
                float jy = static_cast<float>(sy) + tab[static_cast<size_t>((idx + 8117) & 65535)];
                float dx = jx - u, dy = jy - v;
                float r = dx * dx + dy * dy;
                if (r < m1) { m2 = m1; m1 = r; }
                else if (r < m2) m2 = r;
            }
        }
        return std::sqrt(m2) - std::sqrt(m1);
    }
};

inline float barkSmooth(float x) noexcept { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
inline float barkTri(float a, float b) noexcept {
    float n = std::clamp(1.0f - std::fabs(a) / b, 0.0f, 1.0f);
    return n * n * (3.0f - 2.0f * n);
}
inline float barkFrac2(float x) noexcept { return std::fabs(x - std::round(x)) * 2.0f; }
inline float clamp01(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }

// 原版 uk()：241x239 特化噪声生成椭圆细胞亮斑（s_e lenticel/smooth 等）
float barkUk(const BarkNoise& nz, float t, float n, int r, int i, float a) noexcept {
    float o = t * static_cast<float>(r), s = n * static_cast<float>(i);
    float c = std::floor(o), l = std::floor(s);
    float u = c - static_cast<float>(r) * std::floor(c / static_cast<float>(r)) +
              static_cast<float>(r) * (l - static_cast<float>(i) * std::floor(l / static_cast<float>(i)));
    auto d = [&](int k) {
        return nz.noise(std::fmod(u, 241.0f) / 241.0f,
                        static_cast<float>(k * 7 + static_cast<int>(std::floor(u / 241.0f))) / 239.0f, 241, 239);
    };
    if (d(1) > a) return 0.0f;
    float f = 0.17f + 0.29f * std::pow(d(2), 1.2f);
    float p = (o - c - f - 0.03f - (0.94f - 2.0f * f) * d(3)) / f;
    float m = (s - l - 0.36f - 0.28f * d(4)) / (0.13f + 0.17f * d(5));
    return barkSmooth(1.9f * (1.0f - p * p - std::fabs(m)));
}

struct BarkSample {
    float relief = 0.0f;  // 几何位移量
    float groove = 0.0f;  // 沟槽明暗
    float stain = 0.0f;   // 色斑
    float fleck = 0.0f;   // 碎片/剥落亮点
    float scar = 0.0f;    // 枝疤/节痕
};

struct BarkFields {
    float x = 0.0f, y = 0.0f, edge = 1.0f, face = 0.0f;
    float drift = 0.0f, grain = 0.0f, chip = 0.0f, grit = 0.0f;
    float groove = 0.0f, relief = 0.0f, stain = 0.0f, fleck = 0.0f;
    float scar = 0.0f, core = 0.0f, collar = 0.0f, rings = 0.0f, wound = 0.0f;
    bool hasStain = false;
    bool hasTint = false;
    float tint[3] = {1.0f, 1.0f, 1.0f};
    float ink = 0.0f, peelRoughness = 0.0f;
};

struct BarkLkParams { float across, along, forks, width, checks, rough; };

BarkLkParams barkLk(const BarkStyle s) noexcept {
    switch (s) {
        case BarkStyle::Furrowed: return {18.0f, 5.0f, 32.0f, 0.235f, 0.24f, 0.83f};
        case BarkStyle::Plate: return {14.0f, 7.0f, 32.0f, 0.235f, 0.88f, 1.22f};
        case BarkStyle::Shaggy: return {17.0f, 3.0f, 34.0f, 0.19f, 0.24f, 0.83f};
        case BarkStyle::Reticulate: return {16.0f, 6.0f, 23.0f, 0.245f, 0.28f, 0.93f};
        case BarkStyle::Diamond: return {13.0f, 5.0f, 16.0f, 0.29f, 0.24f, 0.83f};
        case BarkStyle::Block: return {10.0f, 7.0f, 23.0f, 0.235f, 0.91f, 1.22f};
        case BarkStyle::Cork: return {13.0f, 5.0f, 32.0f, 0.29f, 0.64f, 1.8f};
        default: return {16.0f, 6.0f, 23.0f, 0.245f, 0.28f, 0.93f};
    }
}

// 原版 o_e()：Lk 样式表驱动的通用沟裂样式（plate/furrowed/shaggy/reticulate/diamond/block/cork）
void barkStyleLk(BarkFields& f, BarkStyle style, float grooveDepth, float grooveScale, const BarkNoise& nz) {
    auto rf = [grooveScale](float v) { return std::max(2.0f, std::round(v / grooveScale)); };
    const BarkLkParams u = barkLk(style);
    const bool a = style == BarkStyle::Block;
    const bool o = style == BarkStyle::Cork;
    const bool s = style == BarkStyle::Shaggy;
    const bool c = style == BarkStyle::Reticulate;
    const bool l = style == BarkStyle::Diamond;
    const float m = rf(u.across), h = rf(u.forks), al = rf(u.along);
    const float fx = f.x, fy = f.y, grain = f.grain, chip = f.chip, grit = f.grit, face = f.face, drift = f.drift;
    const float w = nz.noise(fx, fy, 83, 14) - 0.5f;
    const float T = u.rough * (0.15f * chip + 0.078f * grit + 0.16f * w);
    const float E = nz.noise(fx, fy, static_cast<int>(m), static_cast<int>(al)) - 0.5f;
    const float D = l ? 3.0f * fy : (c ? 2.0f * fy : 0.0f);
    const float O = fx * m + 0.94f * E + T + D + 0.33f * grain;
    const float k = std::fabs(O - std::round(O));
    const float A = u.width * (1.13f + 0.78f * grain + 0.52f * chip + 0.6f * w);
    const float j = clamp01(0.78f + 1.55f * (face - 0.5f) + 0.75f * chip);
    const float M = barkTri(k, A) * j;
    const float N = barkTri(k - A, A) * j;
    const float P = barkTri(barkFrac2(fx * h - D + 1.54f * grain - 0.83f * E + T), l ? 0.53f : 0.41f) *
                    clamp01((l || c ? 0.8f : 0.54f) - 1.23f * (face - 0.5f) + 0.62f * chip);
    const float F = nz.noise(fx, fy + 0.016f * E, static_cast<int>(m), a ? 19 : 32) + 0.097f * grit + 0.09f * w;
    const float I = barkTri(F - 0.48f, a ? 0.15f : 0.105f) * clamp01((a ? 0.82f : 0.64f) + 1.08f * chip - 0.63f * grain);
    const float L = std::max(M, std::max((l || c ? 0.97f : 0.63f) * P, u.checks * I));
    const float ee = barkTri(w + 0.19f * grit, 0.127f) * clamp01(0.5f + grain + chip);
    const float R = clamp01(L + (o ? 0.42f : 0.2f) * ee);
    const float z = (s ? 0.43f : 0.18f) * N + 0.23f * w + 0.19f * E + 0.17f * u.rough * chip;
    f.edge = k;
    f.groove = R;
    f.relief = f.scar + grooveDepth * (z + 0.18f * (face - 0.5f) - 0.64f * R);
    f.stain = 0.17f * grain + 0.12f * drift + 0.12f * w + (a ? 0.23f * (F - 0.5f) : 0.0f);
    f.fleck = s ? N : I * u.checks;
    f.hasStain = true;
}

// 原版 qge()：mottled 斑驳树皮（English Oak 走默认色板 Kge）
void barkStyleMottled(BarkFields& f, float grooveDepth, float grooveScale, float u0, float v0, const BarkNoise& nz) {
    static constexpr float kKge[3][3] = {{0.87f, 0.88f, 0.89f}, {1.13f, 1.1f, 1.04f}, {1.01f, 0.97f, 0.92f}};
    auto o = [grooveScale](float v) { return std::clamp(std::round(v / grooveScale), 2.0f, 239.0f); };
    const float grain = f.grain, chip = f.chip, grit = f.grit, drift = f.drift;
    const float mx = u0 + 0.024f * drift + 0.017f * grain + 0.011f * chip;
    const float hy = v0 + 0.021f * grain + 0.013f * chip;
    const float g = 0.5f * nz.noise(mx, hy, static_cast<int>(o(6)), static_cast<int>(o(5))) +
                    0.35f * nz.noise(mx, hy, static_cast<int>(o(15)), static_cast<int>(o(12))) +
                    0.15f * nz.noise(mx, hy, static_cast<int>(o(31)), static_cast<int>(o(25))) +
                    0.07f * chip + 0.05f * grit;
    const float under = barkSmooth((g - 0.565f) * 34.0f);
    const float v = barkSmooth((g - 0.45f) * 30.0f) * (1.0f - under);
    const float y = std::max(barkSmooth(1.0f - std::fabs(g - 0.565f) * 46.0f),
                             0.7f * barkSmooth(1.0f - std::fabs(g - 0.45f) * 52.0f));
    const float b = barkSmooth(1.0f - std::fabs(g - 0.541f) * 50.0f);
    const float xx = barkSmooth(1.0f - 7.0f * nz.cells(mx, hy, static_cast<int>(o(13)), static_cast<int>(o(11)))) *
                     (1.0f - under) * clamp01(0.3f + 2.0f * grain);
    f.groove = 0.42f * y + 0.33f * xx;
    f.relief = f.scar + grooveDepth * (0.13f * (1.0f - under) - 0.05f * v + 0.08f * b + 0.05f * chip -
                                       0.17f * y - 0.1f * xx);
    f.stain = 0.12f * drift + 0.09f * chip + 0.05f * b - 0.1f * y;
    f.fleck = 0.0f;
    const float S = 1.0f - v - under;
    for (int e = 0; e < 3; ++e) f.tint[e] = S * kKge[0][e] + under * kKge[1][e] + v * kKge[2][e];
    f.hasTint = true;
    f.hasStain = true;
    f.peelRoughness = -0.1f * under;
}

// 原版 s_e()：风格/物种分支
void barkStyleS(BarkFields& f, BarkStyle style, float grooveDepth, float grooveScale, float u0, float v0,
                const std::string& species, const BarkNoise& nz) {
    auto u = [grooveScale](float v) { return std::clamp(std::round(v / grooveScale), 2.0f, 255.0f); };
    const float fx = f.x, fy = f.y, grain = f.grain, grit = f.grit, face = f.face, drift = f.drift;
    float T = 0.0f, E = 0.0f, D = 0.0f, O = 0.0f;
    switch (style) {
        case BarkStyle::Scaly: {
            float w = fy * u(9);
            float C = fx * u(13);
            float e = C + 0.26f * std::sin(w * 2.0f * kPi);
            float t = barkFrac2(w + 0.39f * std::pow(barkFrac2(e), 2.0f) + 0.22f * grain);
            T = std::max(barkTri(t, 0.26f), 0.62f * barkTri(barkFrac2(e), 0.23f));
            E = 0.19f * grit + 0.17f * barkTri(t - 0.32f, 0.31f);
            D = 0.14f * std::cos(2.0f * kPi * w);
            break;
        }
        case BarkStyle::Fibrous: {
            // 原版 s_e() 对红杉类物种（Coast Redwood / Giant Sequoia / Dawn Redwood / Bald Cypress）走独立分支
            if (species == "Coast Redwood" || species == "Giant Sequoia" ||
                species == "Dawn Redwood" || species == "Bald Cypress") {
                const bool e = species == "Giant Sequoia";
                const bool t = species == "Dawn Redwood";
                const bool n = species == "Bald Cypress";
                const float i2 = u(e ? 10.0f : (t ? 19.0f : (n ? 22.0f : 14.0f)));
                const float o2 = nz.noise(fx, fy, static_cast<int>(i2), static_cast<int>(u(n ? 4.0f : 2.0f))) - 0.5f;
                const float s2 = nz.noise(fx + 0.006f * f.chip, fy,
                                          static_cast<int>(u(e ? 77.0f : 96.0f)), static_cast<int>(u(t ? 13.0f : 7.0f)));
                const float l2 = barkFrac2(i2 * fx + 0.78f * o2 + 0.29f * (s2 - 0.5f) + 0.14f * f.chip);
                const float p2 = barkTri(l2, e ? 0.57f : (n ? 0.29f : 0.43f)) * clamp01(0.79f + grain + 0.54f * f.chip);
                const float m2 = barkTri(s2 - 0.78f, 0.17f);
                T = clamp01(0.91f * p2 + 0.33f * m2);
                E = 0.14f * barkTri(l2 - 0.31f, 0.3f) + 0.34f * (s2 - 0.5f);
                D = 0.18f * grain + 0.26f * (s2 - 0.5f) - 0.08f * p2;
                break;
            }
            float s = nz.cells(fx, fy, static_cast<int>(u(31)), static_cast<int>(u(3)));
            float l = nz.noise(fx + 0.002f * grit, fy, static_cast<int>(u(64)), static_cast<int>(u(9)));
            T = barkTri(s, 0.2f);
            float e = barkTri(l - 0.53f, 0.24f);
            E = 0.29f * (l - 0.5f) + 0.09f * grit;
            T = clamp01(T * 0.35f + 0.37f * e);
            D = 0.14f * grit;
            break;
        }
        case BarkStyle::Lenticel:
        case BarkStyle::Smooth: {
            float t = v0 + 0.01f * drift + 0.004f * grain + 0.001f * grit;
            bool r = style == BarkStyle::Smooth;
            float i = r ? barkUk(nz, u0, t, static_cast<int>(u(19)), static_cast<int>(u(73)), 0.3f)
                        : barkUk(nz, u0, t, static_cast<int>(u(11)), static_cast<int>(u(37)), 0.55f);
            float o = nz.noise(u0, t, static_cast<int>(u(9)), static_cast<int>(u(83))) - 0.5f;
            float c = r ? 0.3f : 1.0f;
            E = c * (0.09f * i + 0.06f * o) + 0.065f * grain;
            T = 0.3f * i * c;
            D = 0.12f * drift + 0.1f * grain + 0.11f * o - 0.31f * i * c;
            break;
        }
        case BarkStyle::Fine:
            return; // 原版 s_e() 对 fine 直接提前返回：字段保持 Gk 初始值（stain 未定义 → l_e 走通用分支）
        case BarkStyle::Lace:
        default: {
            // 原版 default 分支（lace/spotted/scribbly/scroll/ribbon），English Oak 统一走 lace 系数
            float i = (nz.cells(fx, fy, static_cast<int>(u(13)), static_cast<int>(u(9))) * 0.48f +
                       0.3f * face + 0.14f * grain) * 6.0f;
            float s = barkTri(barkFrac2(i), 0.2f);
            float l = clamp01((std::floor(i) + 0.5f) / 4.0f);
            T = s * 0.115f;
            E = 0.062f * l + 0.12f * barkTri(barkFrac2(i) - 0.27f, 0.2f);
            D = (l - 0.45f) * 1.12f;
            O = 1.0f - l;
            break;
        }
    }
    f.groove = clamp01(T);
    f.relief = f.scar + grooveDepth * (E - 0.56f * T + 0.1f * (face - 0.5f));
    f.stain = D;
    f.fleck = O;
    f.hasStain = true;
}

// 原版 Gk()：域扰动 + 枝疤/节痕 + 样式分派，返回逐纹素字段
void barkFields(float u0, float v0, const Recipe& r, const BarkNoise& nz, BarkFields& f) {
    const BarkStyle style = r.barkStyle;
    const float gs = std::max(0.2f, r.grooveScale);
    const float gd = r.grooveDepth;
    float drift = nz.noise(u0, v0, 5, 3) - 0.5f;
    float grain = nz.noise(u0, v0, 15, 8) - 0.5f;
    float chip = nz.noise(u0, v0, 47, 31) - 0.5f;
    float grit = nz.noise(u0, v0, 133, 119) - 0.5f;
    float x = u0 + 0.061f * drift + 0.024f * grain + 0.009f * chip + 0.003f * grit;
    x += r.grainTilt * std::sin(2.0f * kPi * v0) / kTau;
    float y = v0 + 0.058f * grain + 0.016f * chip + 0.005f * grit;
    float core = 0.0f, collar = 0.0f, rings = 0.0f, wound = 0.0f, scar = 0.0f;
    if (r.scars > 0.0f) {
        struct Blob { float x, y, size, slant, stretch; };
        Blob blobs[12];
        for (int row = 0; row < 3; ++row) {
            for (int i = 0; i < 4; ++i) {
                auto a = [&](int k) {
                    return nz.noise((static_cast<float>(i) + static_cast<float>(k * 5)) / 89.0f,
                                    (static_cast<float>(row) + static_cast<float>(k * 7)) / 67.0f, 89, 67);
                };
                float sz = (0.38f + 0.62f * a(4)) * barkSmooth((r.scars - a(1)) * 6.0f);
                blobs[row * 4 + i] = {0.36f + a(2) * 0.28f, 0.38f + a(3) * 0.24f, sz, (a(5) - 0.5f) * 0.7f,
                                      0.81f + a(6) * 0.34f};
            }
        }
        float tt = (u0 - std::floor(u0)) * 4.0f;
        float rr = (v0 - std::floor(v0)) * 3.0f;
        const Blob& bl = blobs[static_cast<int>(std::floor(rr)) * 4 + static_cast<int>(std::floor(tt))];
        if (bl.size > 0.0f) {
            float e = (rr - std::floor(rr) - bl.y) / bl.size;
            float nn = (tt - std::floor(tt) - bl.x) / bl.size + e * bl.slant;
            float o = 1.44f * nn * nn + bl.stretch * e * e;
            if (o < 0.105f) {
                float t2 = 1.0f - barkSmooth(o / 0.105f);
                x -= nn * t2 * bl.size * 0.188f;
                y += e * t2 * bl.size * 0.054f;
                float rr2 = std::max(0.0f, std::sqrt(o) * 7.6f + chip * 0.29f + grit * 0.17f);
                core = 1.0f - barkSmooth((rr2 - 0.27f) * 2.6f);
                wound = 1.0f - barkSmooth(std::fabs(rr2 - 0.53f) * 6.0f);
                collar = (1.0f - barkSmooth(std::fabs(rr2 - 0.86f) * 2.75f)) * (0.91f + grain);
                rings = std::sin(rr2 * 30.0f + 1.9f * grit) * (1.0f - barkSmooth(rr2 * 0.74f));
                scar = 0.41f * collar - 0.39f * wound - 0.32f * core;
            }
        }
    }
    auto max2round = [gs](float val) { return static_cast<int>(std::max(2.0f, std::round(val / gs))); };
    const float face = nz.noise(x, y, max2round(style == BarkStyle::Plate ? 11.0f : 24.0f),
                                max2round(style == BarkStyle::Plate ? 12.0f : 5.0f));
    f = BarkFields{};
    f.x = x; f.y = y; f.edge = 1.0f; f.face = face;
    f.drift = drift; f.grain = grain; f.chip = chip; f.grit = grit;
    f.wound = wound; f.core = core; f.rings = rings; f.collar = collar; f.scar = scar;
    f.groove = 0.0f; f.relief = scar;
    switch (style) {
        case BarkStyle::Plain:
        case BarkStyle::Paper:
            break;
        case BarkStyle::Mottled:
            barkStyleMottled(f, gd, gs, u0, v0, nz);
            break;
        case BarkStyle::Reticulate:
        case BarkStyle::Furrowed:
        case BarkStyle::Plate:
        case BarkStyle::Shaggy:
        case BarkStyle::Diamond:
        case BarkStyle::Block:
        case BarkStyle::Cork:
            barkStyleLk(f, style, gd, gs, nz);
            break;
        default:
            barkStyleS(f, style, gd, gs, u0, v0, r.barkSpecies, nz);
            break;
    }
}

// 几何位移用：原版 Gk 字段 → relief/groove/stain/fleck/scar
BarkSample barkSample(float u0, float v0, const Recipe& r, const BarkNoise& nz) {
    BarkFields f;
    barkFields(u0, v0, r, nz, f);
    return BarkSample{f.relief, f.groove, f.stain, f.fleck, f.scar};
}

// 原版 $A()：按高度场坡度对 AO（orm.r）做三级模糊压暗
void barkAoFromHeight(const std::vector<float>& h, std::vector<unsigned char>& orm, int n) {
    const int r = n - 1;
    const int lv[3] = {1, std::max(2, n >> 8), std::max(4, n >> 6)};
    for (int a = 0; a < n; ++a) {
        for (int s = 0; s < n; ++s) {
            const int idx = a * n + s;
            const float c = h[static_cast<size_t>(idx)];
            float l = 0.0f;
            for (int t = 0; t < 3; ++t) {
                const int o = lv[t];
                const float u = (h[static_cast<size_t>(a * n + ((s - o) & r))] +
                                 h[static_cast<size_t>(a * n + ((s + o) & r))] +
                                 h[static_cast<size_t>(((a - o) & r) * n + s)] +
                                 h[static_cast<size_t>(((a + o) & r) * n + s)]) * 0.25f;
                l += clamp01((u - c) * static_cast<float>(n) * 0.013f / static_cast<float>(o)) * 0.22f;
            }
            orm[static_cast<size_t>(idx) * 4] = static_cast<unsigned char>(
                std::clamp(std::nearbyint(static_cast<float>(orm[static_cast<size_t>(idx) * 4]) * (1.0f - l)), 0.0f, 255.0f));
        }
    }
}

inline unsigned char barkByte(float v) noexcept {
    return static_cast<unsigned char>(std::clamp(std::nearbyint(v * 255.0f), 0.0f, 255.0f));
}

// 原版 l_e()：逐像素生成树皮 albedo（sRGB，含基色/风化/地衣）、ORM（R=AO,G=roughness,B=metalness）
// 以及高度场 → 法线（RG 打包）与粗糙度/AO，写入 albedo 与 aux（RGBA8：r=normal.x,g=normal.y,b=roughness,a=AO）
void bakeBarkMaps(const Recipe& r, int n, std::vector<unsigned char>& albedo,
                  std::vector<unsigned char>& aux, std::vector<unsigned char>& heightOut) {
    const BarkStyle c = r.barkStyle;
    BarkNoise nz(static_cast<int>(r.seed) + 13);
    std::vector<unsigned char> orm(static_cast<size_t>(n) * n * 4, 0);
    std::vector<float> height(static_cast<size_t>(n) * n, 0.0f);
    albedo.assign(static_cast<size_t>(n) * n * 4, 255);
    heightOut.assign(static_cast<size_t>(n) * n, 0);
    uint32_t rs = static_cast<uint32_t>(r.seed);
    auto rnd = [&rs]() -> float {
        rs = rs + 0x6d2b79f5u;
        uint32_t t = rs;
        t = (t ^ (t >> 15)) * (t | 1u);
        t ^= t + ((t ^ (t >> 7)) * (t | 61u));
        return static_cast<float>(t ^ (t >> 14)) / 4294967296.0f;
    };
    const float b = r.weathering;
    const bool v = c == BarkStyle::Mottled || c == BarkStyle::Smooth || c == BarkStyle::Lenticel ||
                   c == BarkStyle::Lace;
    const float lichen = r.lichen;
    const float devX = 1.0f - barkSmooth(r.barkDevelopment); // 原版 x = 1 - Uk(barkDevelopment ?? 1)
    const float base[3] = {r.bark.x, r.bark.y, r.bark.z};
    for (int C = 0; C < n; ++C) {
        for (int T = 0; T < n; ++T) {
            const size_t w = static_cast<size_t>(C) * n + T;
            const float E = (static_cast<float>(T) + 0.5f) / static_cast<float>(n);
            const float D = (static_cast<float>(C) + 0.5f) / static_cast<float>(n);
            BarkFields f;
            barkFields(E, D, r, nz, f);
            const float O = f.x, k = f.y, grain = f.grain, chip = f.chip, grit = f.grit;
            const float drift = f.drift;
            const float groove = f.groove, relief = f.relief, stain = f.stain, fleck = f.fleck, scar = f.scar;
            const float core = f.core, collar = f.collar, rings = f.rings, wound = f.wound;
            const float peelRoughness = f.peelRoughness;
            const float oe = rnd() - 0.5f;
            const float se = nz.noise(O, k, 98, 18) - 0.5f;
            const float V = nz.noise(O + 0.002f * grit, k, 237, 48) - 0.5f;
            const float ce = nz.noise(O, k, 86, 93) - 0.5f;
            const float le = nz.noise(O, k, 213, 237) - 0.5f;
            const float ue = nz.noise(O, k, 42, 7) - 0.5f;
            const float de = nz.noise(E, D, 7, 10) - 0.5f;
            float fe = 0.0f, pe = 0.0f, me = 0.0f, he = 0.0f, _e = 0.0f;
            float ge[3] = {1.0f, 1.0f, 1.0f};
            bool hasGe = false;
            if (f.hasStain) {
                const float tScale = v ? 0.24f : 1.0f;
                const float nn = barkSmooth((groove - 0.36f) * 2.4f);
                const float rr = (0.21f * se + 0.16f * V + 0.1f * ue) * tScale;
                fe = 0.46f + relief - scar + rr + 0.07f * le - 0.12f * nn;
                he = clamp01(0.51f * groove + 0.39f * nn + 0.1f * tScale * ce);
                me = clamp01(0.48f * groove + 0.72f * fleck + 0.11f * grain);
                _e = clamp01(0.21f + 0.29f * grain + 0.27f * drift - 0.51f * he) * (f.hasTint ? 0.22f : (v ? 0.45f : 0.74f));
                pe = 0.94f + stain + 0.16f * grain + 0.11f * drift + rr + 0.11f * ce + 0.12f * chip + 0.32f * relief;
                if (f.hasTint) { ge[0] = f.tint[0]; ge[1] = f.tint[1]; ge[2] = f.tint[2]; hasGe = true; }
                if (c == BarkStyle::Lace) {
                    ge[0] = f.hasTint ? f.tint[0] : (0.98f + 0.13f * fleck);
                    ge[1] = f.hasTint ? f.tint[1] : 1.0f;
                    ge[2] = f.hasTint ? f.tint[2] : (0.98f - 0.22f * fleck);
                    hasGe = true;
                }
            } else if (c == BarkStyle::Paper) {
                const float e2 = D + 0.022f * drift + 0.008f * grain + 0.002f * grit;
                const float t = barkSmooth((nz.noise(E + 0.01f * chip, e2, 22, 173) + 0.1f * oe + 0.16f * ce - 0.735f) * 7.0f);
                const float n2 = nz.noise(O, e2, 9, 18) + 0.31f * chip + 0.21f * grit + 0.14f * le;
                const float r2 = barkSmooth((n2 - 0.71f) * 11.0f);
                const float i2 = nz.noise(E, e2 + 0.002f * le, 7, 89);
                const float a2 = barkSmooth((i2 + chip * 0.24f - 0.72f) * 12.0f);
                const float o2 = (1.0f - barkSmooth(std::fabs(i2 - 0.77f) * 19.0f)) * barkSmooth(0.47f + grain + chip);
                const float c2 = 1.0f - barkSmooth(std::fabs(n2 - 0.69f) * 22.0f);
                fe = 0.48f + 0.14f * grain - 0.31f * t - 0.4f * r2 + 0.19f * c2 + 0.055f * se + 0.17f * o2 - 0.11f * a2;
                he = clamp01(0.88f * r2 + 0.63f * t + 0.24f * a2);
                me = 0.52f * r2 + 0.24f * t + 0.18f * a2;
                pe = 1.01f + 0.26f * drift + 0.13f * chip + 0.17f * c2 - 0.19f * r2 + 0.19f * o2;
            } else {
                // 原版通用回退分支（兜底，保证 Plain 也有稳定输出）
                const float e = (1.0f - barkSmooth(std::fabs(se + 0.05f * V) * 14.0f)) * barkSmooth(2.0f * chip + 0.57f);
                const float t = barkSmooth((nz.noise(O, k, 14, 92) + 0.12f * grit - 0.77f) * 7.0f);
                fe = 0.44f + 0.16f * grain + 0.19f * ue + 0.09f * se + 0.09f * V - 0.17f * e - 0.14f * t;
                he = 0.34f * e + 0.23f * t;
                _e = 0.31f + 0.43f * drift;
                pe = 0.97f + 0.36f * drift + 0.2f * chip + 0.19f * grain + 0.18f * ue + 0.12f * ce;
            }
            fe += scar;
            const float ve = nz.noise(O * 2.0f, k * 2.0f, 223, 177) - 0.5f;
            const float ye = nz.noise((O + 0.0016f * le) * 3.0f, k, 227, 109) - 0.5f;
            const float be = 0.41f * ve + 0.29f * ye + 0.3f * oe;
            const float xe = barkSmooth((le + 0.63f * be + 0.22f * grit - 0.33f) * 10.0f);
            const float Se = (1.0f - barkSmooth(std::fabs(V + 0.46f * ye + 0.14f * oe) * 10.0f)) *
                             barkSmooth((grain + se + 0.32f) * 2.0f);
            const float Ce = barkSmooth(0.48f + 0.74f * de + 1.1f * chip + 0.97f * ue + 0.61f * be);
            const float we = barkSmooth((ce + 0.6f * le + 0.62f * grit + be * 0.62f - 0.31f) * 10.0f) * Ce;
            const float Te = 0.36f * ye + 0.28f * ve + 0.18f * oe - 0.27f * Se - 0.39f * xe + 0.28f * we;
            // 原版：Ee = (['smooth','lenticel','satin','spotted','scribbly','mottled'].includes(c) || d) ? .25 : paper ? .45 : fine ? .6 : 1
            const float Ee = (c == BarkStyle::Smooth || c == BarkStyle::Lenticel || c == BarkStyle::Mottled)
                                 ? 0.25f : (c == BarkStyle::Paper ? 0.45f : (c == BarkStyle::Fine ? 0.6f : 1.0f));
            const float De = Ee * (0.48f + 0.54f * Ce) * (1.0f - 0.55f * he);
            fe += (0.26f * Te + 0.11f * we) * De + 0.09f * rings;
            pe += (Te + 0.13f * we) * De + 0.13f * rings + 0.17f * collar - 0.21f * core;
            he = clamp01(he + 0.42f * wound + 0.34f * core + 0.18f * xe * Ee);
            me = clamp01(me + 0.24f * we + 0.46f * core + 0.19f * collar);
            if (devX > 0.0f) {
                // 原版 l_e：barkDevelopment < 1 时向幼树皮状态插值
                const float e = barkSmooth((nz.noise(E, D, 24, 180) + 0.08f * grit - 0.73f) * 8.0f);
                const float t = 0.46f + 0.11f * grain + 0.07f * ue + 0.045f * ye + 0.057f * e;
                const float nDev = devX * 0.92f;
                fe += (t - fe) * nDev;
                pe += (0.88f + 0.23f * drift + 0.26f * grain + 0.24f * e - pe) * nDev;
                he *= 1.0f - nDev;
                me *= 1.0f - nDev;
                _e *= 1.0f - nDev;
            }

            const float Oe = 0.61f * nz.noise(E, D, 11, 13) + 0.24f * nz.noise(E, D, 34, 39) +
                             0.15f * nz.noise(E, D, 71, 85) + 0.14f * grit + 0.11f * be + 0.05f * le -
                             (0.83f - lichen * 0.39f);
            const float ke = std::min(1.0f, lichen * 4.0f) * (1.0f - 0.78f * he);
            const float Ae = barkSmooth(Oe * 28.0f) * ke;
            const float je = (1.0f - barkSmooth(std::fabs(Oe - 0.022f) * 29.0f)) * ke;
            const float Me = clamp01(0.41f + 0.9f * ce + 0.42f * le + 0.6f * de + 0.43f * je + 0.7f * be);
            const float Ne = 0.115f * grit + 0.16f * le + 0.09f * oe + 0.09f * ce;
            const float Pe = b * barkSmooth(0.56f + 1.4f * drift + 0.85f * de + 0.66f * V - 0.61f * he);
            const float Fe = (pe + Ne + 0.21f * _e + 0.17f * Pe) * (1.0f - he * 0.58f);
            const float Ie = 0.19f * me - 0.115f * _e - 0.21f * Pe;
            const float Le = 1.0f;
            const float Re = 0.0f;
            for (int e = 0; e < 3; ++e) {
                const float t = base[e] * (1.0f + static_cast<float>(1 - e) * Ie) * (hasGe ? ge[e] : 1.0f);
                const float iC = (e == 0 ? 0.28f : (e == 1 ? 0.34f : 0.18f)) + 0.43f * Me;
                const float aC = (e == 2 ? 0.625f : 0.71f) + 0.13f * be;
                const float oC = Fe * t * (1.0f - 0.89f * Ae) + 0.89f * Ae * (iC + Ne);
                const float sC = (oC + (aC - oC) * je * 0.76f) * Le;
                const float outV = sC + Re * (0.89f - 0.074f * static_cast<float>(e) - sC);
                albedo[w * 4 + static_cast<size_t>(e)] = barkByte(outV);
            }
            albedo[w * 4 + 3] = 255;
            const float Be = fe + 0.14f * Ne + 0.084f * je + 0.138f * Ae;
            height[w] = Be * r.ridges;
            orm[w * 4 + 0] = barkByte(clamp01(0.99f - 0.39f * he + 0.05f * grit));
            orm[w * 4 + 1] = barkByte(clamp01(r.barkRoughness + peelRoughness + 0.16f * he - 0.19f * me +
                                              0.13f * _e + Ne + 0.12f * be - 0.12f * Ae));
            orm[w * 4 + 3] = barkByte(clamp01(0.23f + 0.61f * Be));
            heightOut[w] = orm[w * 4 + 3];
        }
    }
    barkAoFromHeight(height, orm, n);
    // 法线：原版 QA 由高度场中心差分（系数 .008）→ 127/hypot 归一化编码；aux 打包 法线xy + 粗糙度 + AO
    aux.assign(static_cast<size_t>(n) * n * 4, 255);
    for (int e = 0; e < n; ++e) {
        for (int a = 0; a < n; ++a) {
            const size_t idx = static_cast<size_t>(e) * n + a;
            const float sx = (height[static_cast<size_t>(e) * n + (a + n - 1) % n] -
                              height[static_cast<size_t>(e) * n + (a + 1) % n]) * static_cast<float>(n) * 0.008f;
            const float sy = (height[static_cast<size_t>((e + n - 1) % n) * n + a] -
                              height[static_cast<size_t>((e + 1) % n) * n + a]) * static_cast<float>(n) * 0.008f;
            const float d = 127.0f / std::sqrt(sx * sx + sy * sy + 1.0f);
            aux[idx * 4 + 0] = static_cast<unsigned char>(std::clamp(std::nearbyint(128.0f + sx * d), 0.0f, 255.0f));
            aux[idx * 4 + 1] = static_cast<unsigned char>(std::clamp(std::nearbyint(128.0f + sy * d), 0.0f, 255.0f));
            aux[idx * 4 + 2] = orm[idx * 4 + 1];
            aux[idx * 4 + 3] = orm[idx * 4 + 0];
        }
    }
}


struct BuildContext {
    const Recipe& r;
    Rng& rng;
    Rng& rng2;
    float detail;   // 几何细节倍率（1=完整，<1 为 LOD）
    int level;      // 2 常规，3 特写
    int noiseSeed;
    float height;
    MeshBuilder wood;
    MeshBuilder foliage;
    std::vector<Capsule>& colliders;
    std::vector<SkeletonNode>& skeleton;
    size_t& branchCount;
    size_t& leafCount;
    mutable std::unique_ptr<BarkNoise> barkNoise;

    float y() noexcept { return rng.signedNext(); }
    float b() noexcept { return rng2.signedNext(); }

    // 半径曲线：对应 Me() 中 $e+(1-$e)*pow(1-n, exp)
    float profileRadius(float baseRadius, float n, int depth) const noexcept {
        if (depth >= 3) {
            float tip = std::clamp(r.tipRadius, 0.01f, 0.5f);
            return baseRadius * (tip + (1.0f - tip) * std::pow(std::max(0.0f, 1.0f - n), 0.86f));
        }
        float tip = std::clamp(r.tipRadius, 0.01f, 0.5f);
        float collar = depth > 0 ? 1.0f + 0.28f * std::exp(-15.0f * n) : 1.0f;
        float taper = depth > 0 ? tip + (1.0f - tip) * std::pow(std::max(0.0f, 1.0f - n), 0.86f)
                                : 0.027f + (1.0f - 0.027f) * std::pow(std::max(0.0f, 1.0f - n), 0.76f);
        return baseRadius * collar * taper;
    }

    // 管状网格，对应 TreeGen.html 的 Me()
    // 返回路径点；depth: 0 主干，1 主枝，2 分叉，3 末梢小枝
    std::vector<Vec3> tube(const Vec3& start, const Vec3& dir, float baseRadius, int segments,
                           int sides, int depth, float arch, float collar, float phase) {
        segments = std::max(2, segments);
        sides = std::max(3, sides);
        float len = glm::length(dir);
        if (len < 1e-4f) return {start, start + Vec3(0.0f, 0.01f, 0.0f)};
        Vec3 unitDir = dir / len;
        Vec3 sideRef = safeNormalize(glm::cross(unitDir, Vec3(0.0f, 1.0f, 0.0f)), Vec3(1.0f, 0.0f, 0.0f));
        float tw = r.twist * (depth == 0 ? 0.017f : 0.075f);
        float bend = r.bend;

        std::vector<Vec3> raw;
        raw.reserve(static_cast<size_t>(segments) + 1);
        raw.push_back(start);
        for (int n = 1; n <= segments; ++n) {
            float i = static_cast<float>(n) / static_cast<float>(segments);
            Vec3 p = start + dir * i;
            p.y += len * arch * std::sin(kPi * i);
            p += sideRef * (len * tw * (std::sin(5.0f * i + phase) - std::sin(phase)) * 0.65f);
            if (depth == 0) {
                p += radial(phase + 6.0f * i) * (len * bend * 0.098f * i);
            }
            float lateral = (depth ? 1.0f : bend) * len * tw * 0.32f;
            p += Vec3(y(), y() * 0.6f, y()) * lateral;
            if (depth == 0) {
                p.x += len * (std::sin(8.0f * i + phase) - std::sin(phase)) * 0.022f * bend;
            }
            if (depth == 3 && r.curtain) {
                p.x += std::sin(10.0f * i + phase) * len * 0.015f; // 垂柳末梢轻微摆动
            }
            raw.push_back(p);
        }

        // 主干噪声（原版 trunkNoise/trunkNoiseScale）：沿路径叠加横向噪声摆动
        if (depth == 0 && r.trunkNoise > 0.001f) {
            float amp = len * clamp01(r.trunkNoise) * 0.085f;
            for (int n = 1; n <= segments; ++n) {
                float i = static_cast<float>(n) / static_cast<float>(segments);
                float env = std::sin(kPi * std::min(1.0f, i * 1.15f));
                float f1 = smoothNoise(i * r.trunkNoiseScale * 1.7f, phase * 0.5f, noiseSeed + 71) - 0.5f;
                float f2 = smoothNoise(i * r.trunkNoiseScale * 2.9f, phase * 0.5f + 3.0f, noiseSeed + 73) - 0.5f;
                raw[static_cast<size_t>(n)] += sideRef * (amp * env * f1 * 2.0f) +
                                               radial(phase + 6.0f * i) * (amp * env * f2 * 1.5f);
            }
        }

        // 拉普拉斯平滑（主干/主枝/分叉），对应 Me() 中 0.48/0.26/0.26
        // trunkSmooth 控制主干/主枝平滑强度，twigSmooth 控制末梢小枝平滑
        auto laplaceSmooth = [&](float k) {
            k = clamp01(k);
            if (k <= 1e-4f) return;
            std::vector<Vec3> copy = raw;
            for (int t = 1; t < segments; ++t) {
                Vec3 avg = copy[static_cast<size_t>(t)] * 0.48f +
                           copy[static_cast<size_t>(t - 1)] * 0.26f +
                           copy[static_cast<size_t>(t + 1)] * 0.26f;
                raw[static_cast<size_t>(t)] = glm::mix(copy[static_cast<size_t>(t)], avg, k);
            }
        };
        if (depth == 0) laplaceSmooth(r.trunkSmooth);
        else if (depth == 1) laplaceSmooth(0.6f + 0.4f * clamp01(r.trunkSmooth));
        else if (depth == 2) laplaceSmooth(1.0f);
        else if (r.twigSmooth > 0.01f) laplaceSmooth(clamp01(r.twigSmooth) * 0.5f);

        // 主干额外 Catmull-Rom 重采样，对应 Me() 中 !_ 分支；curveRes 控制沿曲线细分
        std::vector<Vec3> path;
        if (depth == 0) {
            int target = std::max(8, static_cast<int>(std::round(static_cast<float>(segments) *
                                                                 (level == 3 ? 4.0f : 2.0f) *
                                                                 std::clamp(detail, 0.35f, 1.0f) *
                                                                 std::clamp(r.curveRes, 0.25f, 2.0f))));
            path = catmullRomResample(raw, target);
        } else {
            path = std::move(raw);
        }
        int m = static_cast<int>(path.size()) - 1;
        if (m < 1) return path;

        std::vector<float> arc(static_cast<size_t>(m) + 1, 0.0f);
        for (int i = 1; i <= m; ++i) {
            arc[static_cast<size_t>(i)] = arc[static_cast<size_t>(i - 1)] +
                                          glm::length(path[static_cast<size_t>(i)] - path[static_cast<size_t>(i - 1)]);
        }

        float loops = std::clamp(std::round(kTau * baseRadius / (0.91f * std::max(0.05f, r.barkScale))), 1.0f, 16.0f);
        float tileHeight = std::max(0.15f, std::min(1.14f * r.barkScale, kTau * baseRadius * 1.6f));
        float phaseNorm = fract(phase / kTau);
        uint32_t baseVertex = static_cast<uint32_t>(wood.mesh.vertices.size());

        Vec3 t0 = pathTangent(path, 0.0f);
        Vec3 prevU = safeNormalize(glm::cross(t0, std::abs(t0.y) > 0.95f ? Vec3(1.0f, 0.0f, 0.0f)
                                                                        : Vec3(0.0f, 1.0f, 0.0f)),
                                   Vec3(1.0f, 0.0f, 0.0f));
        int collarExtra2 = 0;
        (void)collarExtra2;

        for (int e = 0; e <= m; ++e) {
            float n = static_cast<float>(e) / static_cast<float>(m);
            Vec3 tangent = pathTangent(path, n);
            Vec3 U = prevU - tangent * glm::dot(prevU, tangent);
            if (glm::length(U) < 1e-4f) {
                U = glm::cross(tangent, std::abs(tangent.y) > 0.95f ? Vec3(1.0f, 0.0f, 0.0f)
                                                                    : Vec3(0.0f, 1.0f, 0.0f));
            }
            if (glm::length(U) < 1e-4f) U = Vec3(1.0f, 0.0f, 0.0f);
            U = safeNormalize(U, Vec3(1.0f, 0.0f, 0.0f));
            Vec3 V = safeNormalize(glm::cross(tangent, U), Vec3(0.0f, 0.0f, 1.0f));
            prevU = U;

            float o = profileRadius(baseRadius, n, depth);
            if (collar > 0.0f) o = baseRadius * collar + o * (1.0f - collar);
            float flare = depth == 0 ? r.flare * std::exp(-20.0f * n) : 0.0f;

            for (int j = 0; j <= sides; ++j) {
                float s = static_cast<float>(j) / static_cast<float>(sides) * kTau;
                Vec3 radialDir = U * std::cos(s) + V * std::sin(s);

                float barkFold = 0.029f * std::sin(13.0f * s + 5.0f * n + phase) +
                                 0.019f * std::sin(9.0f * s - 6.0f * n + phase);
                float smallNoise = 0.0f;
                if (depth == 0) {
                    smallNoise = 0.012f * std::sin(23.0f * s + std::sin(9.0f * n + phase) * 2.0f +
                                                   std::sin(41.0f * n)) +
                                 0.007f * std::sin(29.0f * s + n * 25.0f + phase) +
                                 0.003f * std::cos(s * 44.0f + 12.0f * n);
                }
                smallNoise += r.ridges * 0.022f * (smoothNoise(s * 2.0f, n * 7.0f, noiseSeed) - 0.5f);
                float mul = 1.0f + 0.056f * std::sin(5.0f * s + 3.0f * n) +
                            0.035f * std::cos(3.0f * s - 2.0f * n) + barkFold + smallNoise;
                if (flare > 0.0f) mul += flare * (1.0f + 0.56f * std::cos(9.0f * s + 2.0f * n));
                mul = std::max(0.25f, mul);

                // 树皮 UV（§4.5：u 带 .12 噪声 + .14*sin(9t+me) 微扰）
                // 微扰项用角度 s 的周期函数表达，保证圆周接缝（j=0 与 j=sides）纹理连续
                float bu = static_cast<float>(j) / static_cast<float>(sides) * loops + phaseNorm +
                           0.12f * std::sin(7.0f * s + 2.3f * n + phase) * (0.6f + 0.4f * smoothNoise(0.0f, n * 5.0f, noiseSeed + 3)) +
                           0.14f * std::sin(9.0f * n + phase);
                float bv = arc[static_cast<size_t>(e)] / tileHeight + phaseNorm;

                Vec3 pos = path[static_cast<size_t>(e)] + radialDir * (o * mul);
                if (depth == 0) pos.y = std::max(pos.y, -0.02f * r.radius);

                // 树皮 relief 径向位移（§9.4：min(.019*bs, r*.065)*relief，roughBase 控制基部粗糙度）
                BarkSample bark;
                if (r.barkStyle != BarkStyle::Plain) {
                    if (!barkNoise) barkNoise = std::make_unique<BarkNoise>(static_cast<int>(r.seed) + 13);
                    bark = barkSample(bu, bv, r, *barkNoise);
                    float baseScale = std::clamp(r.roughBase, 0.04f, 1.0f);
                    pos += radialDir * (std::min(0.019f * r.barkScale * baseScale, o * 0.065f) * bark.relief);
                    if (depth == 0) pos.y = std::max(pos.y, -0.02f * r.radius);
                }

                // 顶点色（原版木网格公式）：纯亮度 se × 近地风化 oe 冷暖偏移，逐通道乘在树皮 albedo 贴图上
                float aboveGround = std::max(0.0f, pos.y);
                float Bn = smoothNoise(static_cast<float>(j) * 2.1f, n * 9.0f, noiseSeed + 7) - 0.5f;
                float se = (0.6f + 0.4f * std::min(1.0f, n * 7.0f)) *
                           (0.68f + 0.32f * std::min(1.0f, aboveGround / std::max(0.05f, 0.06f * r.height))) *
                           (1.0f + Bn * 0.49f);
                float weather = r.weathering * std::max(0.0f, 1.0f - aboveGround / (0.21f * r.height));
                float oe = weather > 0.0f ? weather * (0.6f + 0.4f * std::sin(4.0f * s + phase + 15.0f * n)) : 0.0f;
                Vec3 col(se * (1.0f - 0.52f * oe), se * (1.0f + 0.09f * oe), se * (1.0f - 0.45f * oe));
                // 顶部树皮过渡（barkTransition<1 生效）与幼枝皮混合：乘 youngBark 线性色
                float te = 0.0f;
                if (r.barkTransition < 1.0f) {
                    const float tx = aboveGround / std::max(0.05f, r.height) + 0.062f * Bn;
                    const float tr0 = r.barkTransition - 0.052f, tr1 = r.barkTransition + 0.074f;
                    float t = std::clamp((tx - tr0) / std::max(1e-4f, tr1 - tr0), 0.0f, 1.0f);
                    te = t * t * (3.0f - 2.0f * t);
                }
                float ne = std::max(te, std::min(1.0f, (static_cast<float>(depth) + n) * 0.44f) * r.twigSmooth);
                if (ne > 0.0f) {
                    const float eFac = te > 0.001f ? 1.0f : 0.38f;
                    auto lin = [](float c) {
                        c = std::clamp(c, 0.0f, 1.0f);
                        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                    };
                    const Vec3 yl(lin(r.youngBark.x), lin(r.youngBark.y), lin(r.youngBark.z));
                    const float ym = std::clamp(ne * eFac, 0.0f, 1.0f);
                    col = col * Vec3(1.0f + (yl.x - 1.0f) * ym, 1.0f + (yl.y - 1.0f) * ym, 1.0f + (yl.z - 1.0f) * ym);
                }

                // 法线（§4.5）：ce 径向扰动 + 上倾
                float ce = 0.12f * std::sin(5.0f * s + 3.0f * n) + 0.10f * std::cos(13.0f * s + 5.0f * n + phase);
                float upLean = depth == 0 ? 0.065f + flare * 0.38f : 0.05f;
                Vec3 nrm = safeNormalize(radialDir * (1.0f + 0.35f * ce) + Vec3(0.0f, upLean, 0.0f), radialDir);

                Vertex v;
                v.pos = pos;
                v.normal = nrm;
                v.color = col;
                v.skin = ne;
                v.uv = Vec2(bu, bv);
                v.wind = Vec4(std::clamp(pos.y / std::max(1.0f, r.height), 0.0f, 1.0f), phaseNorm,
                              r.windFlex * (depth == 0 ? 0.45f : 1.0f), r.height);
                wood.pushVertex(v);
            }
        }
        for (int i = 0; i < m; ++i) {
            for (int j = 0; j < sides; ++j) {
                uint32_t a = baseVertex + static_cast<uint32_t>(i * (sides + 1) + j);
                uint32_t b = a + 1;
                uint32_t d = baseVertex + static_cast<uint32_t>((i + 1) * (sides + 1) + j);
                uint32_t c = d + 1;
                wood.quad(a, b, c, d);
            }
        }
        ++branchCount;
        skeleton.push_back(SkeletonNode{start, path.back(), baseRadius, depth});
        if (depth <= 1 && baseRadius > 0.03f) {
            colliders.push_back(Capsule{start, path.back(), baseRadius * 0.85f});
        }
        return path;
    }

    // 叶片卡片，对应 TreeGen.html ti()：kr×(Ar+1) 矩形网格 + 4 象限贴图图集
    // 叶形/叶脉/叶缘锯齿/斑点全部来自原版烘焙贴图；顶点只带亮度变化与形变
    void leafCard(const Vec3& base, const Vec3& dir, const Vec3& side, float length,
                  float widthFactor, LeafShape shape, float tint, const Vec4& hang = Vec4(0.0f)) {
        (void)shape;
        const int rows = detail >= 2.5f ? 3 : 2;
        const int cols = 2;
        Vec3 n = safeNormalize(glm::cross(side, dir));
        // 每叶随机下垂系数 l=(2rand-1)*.12+.085（原版 ti() 与 droop 无关）
        float l = 0.085f + 0.12f * b();
        float h = 0.945f + b() * 0.22f;
        // 原版 ti() 的四象限 UV：u=(o%2+.5+m*.495)*.5, v=(floor(o/2)+.005+p*.99)*.5
        const int quad = leafCount & 3;
        const float qu = static_cast<float>(quad & 1);
        const float qv = static_cast<float>(quad >> 1);
        uint32_t baseVertex = static_cast<uint32_t>(foliage.mesh.vertices.size());
        // 颜色选择器染色比例：相对预设基线色，叶基用 leaf，叶尖混入 tips（均可调且即时生效）
        Vec3 leafMul(1.0f), tipMul(1.0f);
        if (glm::length(r.leafBase) > 1e-4f)
            leafMul = glm::clamp(r.leaf / r.leafBase, Vec3(0.2f), Vec3(5.0f));
        if (glm::length(r.tipsBase) > 1e-4f)
            tipMul = glm::clamp(r.tips / r.tipsBase, Vec3(0.2f), Vec3(5.0f));
        // 秋季变色：把叶色比例按 autumn 进度混向 autumnColor/leafBase
        if (r.autumn > 0.001f && glm::length(r.leafBase) > 1e-4f) {
            Vec3 autumnMul = glm::clamp(r.autumnColor / r.leafBase, Vec3(0.2f), Vec3(5.0f));
            float a = clamp01(r.autumn);
            leafMul = glm::mix(leafMul, autumnMul, a);
            tipMul = glm::mix(tipMul, autumnMul, a);
        }
        for (int i = 0; i <= rows; ++i) {
            float p = static_cast<float>(i) / static_cast<float>(rows);
            Vec3 tintMul = glm::mix(leafMul, tipMul, p * 0.35f);
            for (int j = 0; j <= cols; ++j) {
                float mm = 2.0f * static_cast<float>(j) / static_cast<float>(cols) - 1.0f;
                Vec3 pos = base + dir * (length * p) + side * (length * 0.5f * mm);
                // ti() 形变：leafFold/leafCup/leafTwist/leafCurl 沿叶法向
                float deform = length * (widthFactor * (r.leafFold * std::fabs(mm) +
                                                        r.leafCup * mm * mm * (0.5f + p) +
                                                        r.leafTwist * mm * p) -
                                         r.leafCurl * p * p);
                pos += n * deform;
                // ti() 下垂：|m|*a*(.21+.1p) - p*l + sin(πp)*(.087+.22l)
                float sag = std::fabs(mm) * widthFactor * (0.21f + 0.10f * p) - p * l +
                            std::sin(kPi * p) * (0.087f + 0.22f * l);
                pos.y += length * sag;
                Vertex v;
                v.pos = pos;
                v.normal = safeNormalize(n + side * (mm * (0.41f + r.leafFold + r.leafCup * p) +
                                                     r.leafTwist * p) + dir * ((p - 0.5f) * 0.38f), n);
                v.color = Vec3(h * tintMul.x, h * tintMul.y, h * tintMul.z);
                v.uv = Vec2((qu + 0.5f + mm * 0.495f) * 0.5f,
                            (qv + 0.005f + p * 0.99f) * 0.5f);
                v.wind = Vec4(0.28f + 0.72f * p, fract(tint * 3.17f), r.windFlex, length);
                v.hang = hang;
                foliage.pushVertex(v);
            }
        }
        for (int i = 0; i < rows; ++i) {
            for (int j = 0; j < cols; ++j) {
                uint32_t a = baseVertex + static_cast<uint32_t>(i * (cols + 1) + j);
                uint32_t b = a + 1;
                uint32_t d = baseVertex + static_cast<uint32_t>((i + 1) * (cols + 1) + j);
                uint32_t c = d + 1;
                foliage.quad(a, b, c, d);
            }
        }
        ++leafCount;
    }

    // 沿末梢小枝喷布叶片，对应 TreeGen.html 的 ui()
    // strandPhase >= 0 时为垂枝悬挂模式：叶按到悬挂点的自由长度写 _HANG（垂枝摆动）
    void leafSpray(const std::vector<Vec3>& twig, int count, float leafScale, bool conifer,
                   float strandPhase = -1.0f) {
        if (count <= 0 || twig.size() < 2) return;
        Vec3 shootDir = twig.back() - twig.front();
        float shootLen = glm::length(shootDir);
        if (shootLen < 1e-4f) return;
        Vec3 li = shootDir / shootLen;
        float O = height / 10.0f;
        float wf = leafWidthFactor(r.leafShape);
        float lscale = leafLengthScale(r.leafShape);
        float startF = 0.045f;
        float baseSize = O * r.leafSize * (conifer ? 1.36f : 1.0f) * lscale;
        for (int i = 0; i < count; ++i) {
            float t = startF + (1.0f - startF) * (static_cast<float>(i) + rng.next()) / static_cast<float>(count);
            t = std::clamp(t, 0.0f, 1.0f);
            Vec3 pos = samplePath(twig, t);
            // 排列方位角（§6）：垂枝互生 r*π；默认黄金角 r*2.39996 + .072b()
            float ang = r.curtain ? static_cast<float>(i) * kPi
                                  : static_cast<float>(i) * kGoldenAngle + b() * 0.072f;
            Vec3 leafDir = safeNormalize(Vec3(std::sin(ang), b() * 0.74f + 0.39f - r.droop, std::cos(ang)) +
                                         li * (r.curtain ? 1.15f : 0.47f));
            Vec3 leafSide = Vec3(-std::sin(ang), 0.0f, std::cos(ang));
            // 绕叶轴随机旋转，对应 Qn.applyAxisAngle(Zn, b()*.97)
            float spin = b() * 0.97f;
            leafSide = safeNormalize(leafSide * std::cos(spin) +
                                     glm::cross(leafDir, leafSide) * std::sin(spin), Vec3(1.0f, 0.0f, 0.0f));
            float len = baseSize * (1.0f + b() * 0.31f);
            float tint = std::clamp(leafScale * 0.62f + (b() * 0.5f + 0.5f) * 0.38f, 0.0f, 1.0f);
            // 最低/最高叶片百分比（原版 leafLow/leafHigh 0..100）
            if (r.leafLow > 0.01f || r.leafHigh < 99.99f) {
                float yPct = (pos.y + len * 0.3f * leafDir.y) / std::max(0.01f, height) * 100.0f;
                if (yPct < r.leafLow || yPct > r.leafHigh) continue;
            }
            // _HANG：x = 自由长度/4（到枝顶悬挂点的沿枝距离 + 叶片半长质心），y = 每枝随机相位
            Vec4 hang(0.0f);
            if (strandPhase >= 0.0f) {
                float freeLen = t * shootLen + len * 0.5f;
                hang = Vec4(freeLen * 0.25f, strandPhase, 0.0f, 0.0f);
            }
            leafCard(pos, leafDir, leafSide, std::max(0.02f, len), wf, r.leafShape, tint, hang);
        }
    }
};

} // namespace

BarkStyle barkStyleFromKey(const std::string& key) {
    if (key == "reticulate") return BarkStyle::Reticulate;
    if (key == "furrowed" || key == "oak") return BarkStyle::Furrowed;
    if (key == "plate") return BarkStyle::Plate;
    if (key == "shaggy") return BarkStyle::Shaggy;
    if (key == "scaly") return BarkStyle::Scaly;
    if (key == "paper") return BarkStyle::Paper;
    if (key == "mottled") return BarkStyle::Mottled;
    if (key == "lace") return BarkStyle::Lace;
    if (key == "fibrous") return BarkStyle::Fibrous;
    if (key == "lenticel") return BarkStyle::Lenticel;
    if (key == "smooth") return BarkStyle::Smooth;
    if (key == "fine") return BarkStyle::Fine;
    if (key == "diamond") return BarkStyle::Diamond;
    if (key == "block") return BarkStyle::Block;
    if (key == "cork") return BarkStyle::Cork;
    return BarkStyle::Plain;
}

const char* barkStyleKey(BarkStyle style) {
    switch (style) {
        case BarkStyle::Reticulate: return "reticulate";
        case BarkStyle::Furrowed: return "furrowed";
        case BarkStyle::Plate: return "plate";
        case BarkStyle::Shaggy: return "shaggy";
        case BarkStyle::Scaly: return "scaly";
        case BarkStyle::Paper: return "paper";
        case BarkStyle::Mottled: return "mottled";
        case BarkStyle::Lace: return "lace";
        case BarkStyle::Fibrous: return "fibrous";
        case BarkStyle::Lenticel: return "lenticel";
        case BarkStyle::Smooth: return "smooth";
        case BarkStyle::Fine: return "fine";
        case BarkStyle::Diamond: return "diamond";
        case BarkStyle::Block: return "block";
        case BarkStyle::Cork: return "cork";
        default: return "plain";
    }
}


float Rng::next() noexcept {
    state_ += 0x6D2B79F5u;
    uint32_t t = state_;
    t = (t ^ (t >> 15u)) * (t | 1u);
    t ^= t + ((t ^ (t >> 7u)) * (t | 61u));
    return static_cast<float>((t ^ (t >> 14u)) & 0xFFFFFFFFu) / 4294967296.0f;
}

int Rng::rangeInt(int lo, int hi) noexcept {
    if (hi <= lo) return lo;
    return lo + static_cast<int>(next() * static_cast<float>(hi - lo + 1));
}

float valueNoise2D(float x, float y, int seed) noexcept { return smoothNoise(x, y, seed); }
float smoothstep(float a, float b, float x) noexcept {
    float t = std::clamp((x - a) / std::max(1e-6f, b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::vector<std::string> presetNames() {
    return {"White Oak", "Sitka Spruce", "Downy Birch", "Sycamore Maple",
            "Aleppo Pine", "Japanese Cedar", "Weeping Willow", "Common Hazel", "Giant Sequoia"};
}

Recipe preset(const std::string& name) {
    Recipe r;
    r.name = name;
    // #rrggbb → 显示空间 RGB（原版配方色为 sRGB 十六进制）
    auto hexColor = [](const char* hex) {
        auto nib = [](char c) -> float {
            if (c >= '0' && c <= '9') return static_cast<float>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<float>(c - 'a' + 10);
            if (c >= 'A' && c <= 'F') return static_cast<float>(c - 'A' + 10);
            return 0.0f;
        };
        float r = (nib(hex[1]) * 16.0f + nib(hex[2])) / 255.0f;
        float g = (nib(hex[3]) * 16.0f + nib(hex[4])) / 255.0f;
        float b = (nib(hex[5]) * 16.0f + nib(hex[6])) / 255.0f;
        return Vec3(r, g, b);
    };
    if (name == "European Oak") return preset("White Oak");
    if (name == "Silver Birch") return preset("Downy Birch");
    // 通用原版默认结构参数（对应 _3() 生效默认：heightMode natural、twigSmooth .39、groove 1.21/1.19 等）
    r.barkStyle = BarkStyle::Plate;
    r.weathering = 0.62f; r.barkRoughness = 0.88f; r.twigSmooth = 0.39f;
    r.grooveScale = 1.21f; r.grooveDepth = 1.19f; r.scars = 0.38f;
    r.leafFold = 0.07f; r.leafCurl = 0.06f; r.spots = 0.17f;
    r.youngBark = hexColor("#b9aa8c");
    r.underside = hexColor("#d8ebbc"); r.undersideMix = 0.15f; r.transmission = 1.26f;
    r.margin = LeafMargin::Native; r.toothDepth = 0.05f;
    if (name == "Sitka Spruce") { // 原版内置预设 _3(Ct["Sitka Spruce"]) 生效值
        r.seed = 81512u;
        r.species = "Picea sitchensis"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Needle;
        r.height = 29.0f; r.radius = 0.68f; r.start = 0.115f; r.spread = 0.226f; r.lift = 0.31f;
        r.branches = 52; r.forks = 7; r.bend = 0.082f; r.twist = 0.17f; r.droop = 0.19f;
        r.density = 1.12f; r.leafSize = 0.182f; r.lean = 0.0f; r.flare = 0.65f;
        r.bark = hexColor("#6b5549"); r.leaf = hexColor("#285342"); r.tips = hexColor("#7aa68a");
        r.ridges = 1.42f; r.barkScale = 0.94f; r.lichen = 0.25f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("plate");
        r.crown = CrownProfile{1.0f, {0.89f, 0.96f, 0.66f, 0.35f, 0.052f}, -0.21f, 1.14f, true, 0, 0.0f};
    } else if (name == "Downy Birch") {
        r.seed = 81576u;
        r.species = "Betula pubescens"; r.leafShape = LeafShape::Oval;
        r.height = 14.0f; r.radius = 0.245f; r.start = 0.23f; r.spread = 0.338f; r.lift = 0.73f;
        r.branches = 18; r.forks = 8; r.bend = 0.44f; r.twist = 0.49f; r.droop = 0.42f;
        r.density = 1.30f; r.leafSize = 0.148f; r.flare = 0.65f;
        r.bark = hexColor("#d4cec2"); r.leaf = hexColor("#52752e"); r.tips = hexColor("#b5c655");
        r.ridges = 0.75f; r.barkScale = 0.97f; r.lichen = 0.12f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("paper");
        r.crown = CrownProfile{0.86f, {0.88f, 0.99f, 0.78f, 0.57f, 0.21f}, 0.09f, 0.79f, false, 0, 0.0f};
    } else if (name == "Sycamore Maple") {
        r.seed = 81596u;
        r.species = "Acer pseudoplatanus"; r.leafShape = LeafShape::Maple;
        r.height = 19.0f; r.radius = 0.57f; r.start = 0.25f; r.spread = 0.495f; r.lift = 0.70f;
        r.branches = 19; r.forks = 8; r.bend = 0.31f; r.twist = 0.52f; r.droop = 0.26f;
        r.density = 1.32f; r.leafSize = 0.21f; r.flare = 0.65f;
        r.bark = hexColor("#847f7b"); r.leaf = hexColor("#456d34"); r.tips = hexColor("#b1c55c");
        r.ridges = 1.25f; r.barkScale = 0.82f; r.lichen = 0.46f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("mottled");
        r.crown = CrownProfile{0.72f, {0.81f, 1.0f, 0.91f, 0.68f, 0.32f}, 0.07f, 0.86f, false, 0, 0.0f};
    } else if (name == "Aleppo Pine") {
        r.seed = 81623u;
        r.species = "Pinus halepensis"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Needle;
        r.height = 15.0f; r.radius = 0.41f; r.start = 0.60f; r.spread = 0.42f; r.lift = 0.42f;
        r.branches = 17; r.forks = 8; r.bend = 0.42f; r.twist = 0.72f; r.droop = 0.20f;
        r.density = 1.10f; r.leafSize = 0.27f; r.lean = 0.13f; r.flare = 0.65f;
        r.bark = hexColor("#a08b73"); r.leaf = hexColor("#5b7a37"); r.tips = hexColor("#a9c063");
        r.ridges = 1.54f; r.barkScale = 1.29f; r.lichen = 0.14f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("plate");
        r.crown = CrownProfile{0.88f, {0.66f, 0.92f, 1.0f, 0.88f, 0.52f}, 0.04f, 0.78f, false, 6, 0.8f};
    } else if (name == "Japanese Cedar") {
        r.seed = 81631u;
        r.species = "Cryptomeria japonica"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Scale;
        r.height = 27.0f; r.radius = 0.56f; r.start = 0.13f; r.spread = 0.194f; r.lift = 0.43f;
        r.branches = 49; r.forks = 7; r.bend = 0.071f; r.twist = 0.13f; r.droop = 0.11f;
        r.density = 1.24f; r.leafSize = 0.213f; r.flare = 0.65f;
        r.bark = hexColor("#7b4c39"); r.leaf = hexColor("#244731"); r.tips = hexColor("#608449");
        r.ridges = 1.80f; r.barkScale = 1.18f; r.lichen = 0.20f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("furrowed");
        r.crown = CrownProfile{1.0f, {0.99f, 0.82f, 0.56f, 0.32f, 0.045f}, -0.08f, 1.35f, true, 0, 0.0f};
    } else if (name == "Weeping Willow") { // 原版物种默认表 l3["Weeping Willow"] + Vy
        r.seed = 137u;
        r.species = "Salix babylonica";
        r.barkSpecies = "Weeping Willow";
        r.leafShape = LeafShape::Lance;
        r.height = 11.0f; r.radius = 0.44f; r.start = 0.21f; r.spread = 0.58f; r.lift = 0.62f;
        r.branches = 19; r.forks = 8; r.bend = 0.46f; r.twist = 0.54f; r.droop = 0.92f;
        r.density = 1.12f; r.leafSize = 0.21f; r.lean = 0.0f; r.flare = 0.65f;
        r.bark = hexColor("#70604b"); r.leaf = hexColor("#658438"); r.tips = hexColor("#c7d46d");
        r.ridges = 1.0f; r.barkScale = 1.0f; r.lichen = 0.16f; r.variation = 0.6f;
        r.curtain = true; r.speciesBaseHeight = 11.0f;
        r.barkStyle = barkStyleFromKey("reticulate");
        r.grooveScale = 0.88f; r.grooveDepth = 1.32f; r.scars = 0.37f;
        r.weathering = 0.47f; r.barkRoughness = 0.89f;
        r.leafTwist = 0.29f; r.margin = LeafMargin::Serrate; r.toothDepth = 0.031f;
        r.spots = 0.082f; r.leafFold = 0.0f; r.leafCurl = 0.0f; r.transmission = 1.0f;
        r.underside = hexColor("#c3ce98"); r.undersideMix = 0.5f;
        r.crownLower = 1.08f; r.crownUpper = 1.05f; r.crownFork = 0.92f; r.crownTip = -0.1f;
    } else if (name == "Common Hazel") { // 原版物种默认表 l3["Common Hazel"]
        r.seed = 44097u;
        r.species = "Corylus avellana";
        r.barkSpecies = "Common Hazel";
        r.form = TreeForm::Shrub; r.leafShape = LeafShape::Round;
        r.height = 3.8f; r.radius = 0.0836f; r.start = 0.09f; r.spread = 0.62f; r.lift = 0.87f;
        r.branches = 13; r.forks = 6; r.bend = 0.46f; r.twist = 0.66f; r.droop = 0.12f;
        r.density = 1.15f; r.leafSize = 0.305f; r.lean = 0.0f; r.flare = 0.65f;
        r.bark = hexColor("#81604b"); r.leaf = hexColor("#517b2b"); r.tips = hexColor("#aac558");
        r.ridges = 0.68f; r.barkScale = 0.79f; r.lichen = 0.156f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("lenticel");
        r.grooveScale = 1.0f; r.grooveDepth = 1.0f; r.scars = 0.2f;
        r.weathering = 0.26f; r.barkRoughness = 0.63f;
        r.spots = 0.21f; r.leafFold = 0.0f; r.leafCurl = 0.0f; r.transmission = 1.0f;
        r.crown = CrownProfile{0.28f, {0.94f, 1.0f, 0.93f, 0.76f, 0.36f}, 0.13f, 0.61f, false, 0, 0.3f};
    } else if (name == "Giant Sequoia") { // 原版物种默认表 l3["Giant Sequoia"]
        r.seed = 9480u;
        r.species = "Sequoiadendron giganteum";
        r.barkSpecies = "Giant Sequoia";
        r.form = TreeForm::Conifer; r.leafShape = LeafShape::Needle;
        r.height = 30.0f; r.radius = 0.90f; r.start = 0.33f; r.spread = 0.219f; r.lift = 0.34f;
        r.branches = 42; r.forks = 8; r.bend = 0.06f; r.twist = 0.41f; r.droop = 0.19f;
        r.density = 1.53f; r.leafSize = 0.27f; r.lean = 0.0f; r.flare = 1.43f;
        r.bark = hexColor("#895640"); r.leaf = hexColor("#365c40"); r.tips = hexColor("#9db773");
        r.ridges = 1.83f; r.barkScale = 1.45f; r.lichen = 0.08f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("fibrous");
        r.grooveScale = 1.0f; r.grooveDepth = 1.47f; r.scars = 0.16f;
        r.weathering = 0.49f; r.barkRoughness = 0.91f;
        r.spots = 0.12f; r.leafFold = 0.0f; r.leafCurl = 0.0f; r.transmission = 0.51f;
        r.speciesBaseHeight = 30.0f;
        r.crown = CrownProfile{0.98f, {0.75f, 0.96f, 0.92f, 0.58f, 0.105f}, -0.07f, 0.90f, true, 10, 0.0f};
    } else { // White Oak —— 原版内置预设 _3(Ct["White Oak"]) 生效值
        r.name = "White Oak";
        r.seed = 81535u;
        r.species = "Quercus robur"; r.leafShape = LeafShape::Oak;
        r.height = 21.0f; r.radius = 0.72f; r.start = 0.25f; r.spread = 0.59f; r.lift = 0.64f;
        r.branches = 17; r.forks = 9; r.bend = 0.27f; r.twist = 0.68f; r.droop = 0.22f;
        r.density = 1.32f; r.leafSize = 0.201f; r.lean = 0.0f; r.flare = 0.65f;
        r.bark = hexColor("#8e887a"); r.leaf = hexColor("#4d6f2f"); r.tips = hexColor("#a4ba55");
        r.ridges = 1.31f; r.barkScale = 1.09f; r.lichen = 0.32f; r.variation = 0.6f;
        r.barkStyle = barkStyleFromKey("plate");
        r.crown = CrownProfile{0.69f, {0.94f, 1.0f, 0.93f, 0.76f, 0.36f}, 0.13f, 0.61f, false, 0, 0.0f};
    }
    // heightMode=natural：以预设高度为基准缩放冠幅/叶尺寸/叶密度
    if (r.speciesBaseHeight <= 1e-3f) r.speciesBaseHeight = r.height;
    r.leafBase = r.leaf;
    r.tipsBase = r.tips;
    return r;
}

Recipe applyHabit(const Recipe& base, TreeHabit habit) {
    Recipe t = base;
    t.habit = habit;
    switch (habit) {
        case TreeHabit::Sapling:
            t.height *= 0.63f; t.radius *= 0.38f; t.bend *= 0.48f; t.spread *= 0.68f;
            t.flare *= 0.4f; t.lift = std::min(1.0f, t.lift + 0.16f);
            t.branches = std::max(5, static_cast<int>(std::round(t.branches * 0.58f)));
            t.forks = std::max(3, t.forks - 2); t.leafSize *= 1.15f; break;
        case TreeHabit::Old:
            t.radius *= 1.43f; t.spread *= 1.14f; t.bend *= 1.36f; t.twist *= 1.22f;
            t.flare *= 1.35f; t.density *= 0.78f; t.irregularity = std::max(0.82f, t.irregularity); break;
        case TreeHabit::Windswept:
            t.lean += 0.23f; t.lift *= 0.68f; t.irregularity *= 1.3f; break;
        case TreeHabit::Pollarded:
            t.start = 0.58f; t.branches = std::max(5, static_cast<int>(std::round(t.branches * 0.48f))); break;
        case TreeHabit::Pruned:
            t.start = std::max(0.43f, t.start); t.spread *= 0.8f;
            t.irregularity *= 0.19f; t.twist *= 0.75f; t.density *= 1.21f; break;
        case TreeHabit::Storm:
            t.lean += 0.19f; t.droop += 0.21f; t.density *= 0.62f; break;
        case TreeHabit::Charred:
            t.density = 0.0f; t.forks = 3; t.radius *= 0.91f; break;
        case TreeHabit::Natural: break;
    }
    return t;
}

// 对应 TreeGen.html Q3()：按年模拟水分/光照/肥力竞争
GrowthResult simulateGrowth(const Recipe& recipe) {
    const GrowthParams& g = recipe.growth;
    GrowthResult out;
    if (!g.enabled) {
        out.height = recipe.height; out.radius = recipe.radius;
        out.mature = 1.0f; out.vigour = 1.0f; out.stage = "Mature";
        return out;
    }
    static constexpr std::array<std::array<float, 4>, 4> seasons{{
        {1.15f, 0.88f, 0.36f, 0.0f},
        {0.72f, 1.32f, 0.42f, 0.0f},
        {0.98f, 0.94f, 0.18f, 0.0f},
        {1.15f, 0.48f, 0.04f, 0.0f},
    }};
    float maturity = (17.0f + 1.35f * recipe.height);
    float demand = recipe.form == TreeForm::Conifer ? 13.0f : 20.0f;
    float shade = 0.8f;
    float soil = 0.5f;
    float growthYears = 0.0f;
    float stressAcc = 0.0f;
    float drought = 0.0f;
    float wind = std::clamp(g.wind / 100.0f, 0.0f, 1.0f);
    float light = std::clamp(g.sunlight / 100.0f, 0.0f, 1.0f);
    float nutrients = std::clamp(std::sqrt(g.fertility / 100.0f), 0.0f, 1.5f);
    float water = g.water / 100.0f;
    Rng rng(recipe.seed ^ 3755985u);
    auto heightAt = [&](float gy) { return recipe.height * (0.035f + 1.065f * (1.0f - std::exp(-2.7f * gy))); };
    for (int year = 1; year <= std::max(1, g.age); ++year) {
        float supply = water * (0.76f + rng.next() * 0.48f);
        float capacity = 0.34f + 0.66f * soil;
        float vigour = 0.42f;
        float wet = 0.0f;
        float dry = 0.0f;
        for (const auto& s : seasons) {
            float rain = supply * s[0] * 13.0f;
            float need = 13.0f * demand * s[1] * (0.58f + 0.5f * light + 0.18f * wind);
            float avail = soil * capacity + rain * (1.0f - 0.28f * 0.15f);
            float sat = std::clamp(1.0f - avail / std::max(1e-3f, need), 0.0f, 1.0f);
            soil = std::clamp((avail - need) / std::max(1e-3f, capacity), 0.0f, 1.0f) * (1.0f - 0.15f);
            wet += sat * s[2];
            dry += std::clamp((soil - 0.8f) / 0.2f, 0.0f, 1.0f) * s[2];
            float photosynth = s[2] * std::pow(light, shade) * (0.25f + 0.75f * nutrients)
                               * (1.0f - sat) * (1.0f - 0.85f * std::clamp((soil - 0.8f) / 0.2f, 0.0f, 1.0f))
                               * (1.0f - 0.18f * wind);
            vigour += (1.0f - vigour) * (0.035f + 0.33f * photosynth);
        }
        drought = drought * 0.64f + dry * 0.36f;
        stressAcc = stressAcc * 0.72f + (wet + dry + wind * wind * 0.48f) * 0.28f;
        float increment = (0.33f * vigour + 0.67f * (vigour * 0.8f + 0.2f)) * (1.0f - 0.45f * stressAcc);
        float rate = 1.02f * increment / maturity;
        growthYears += rate * (1.0f - 0.36f * wind) * (1.0f + 0.19f * (1.0f - light));
        out.vigour = increment;
    }
    float mature = 1.0f - std::exp(-2.3f * std::max(0.0f, growthYears));
    float old = std::clamp((static_cast<float>(g.age) / maturity - 1.6f) / 3.5f, 0.0f, 1.0f);
    float stress = std::clamp(0.44f * stressAcc + 0.48f * drought + 0.36f * (1.0f - nutrients), 0.0f, 1.0f);
    float angle = g.sunAngle * kPi / 180.0f;
    float leanAmp = (0.015f + 0.16f * (1.0f - light)) * (0.3f + 0.7f * mature);
    out.height = heightAt(growthYears);
    out.radius = recipe.radius * (0.024f + 1.12f * std::pow(mature, 1.18f));
    out.mature = mature; out.old = old; out.stress = stress;
    out.leanX = std::cos(angle) * leanAmp + wind * 0.14f;
    out.leanZ = std::sin(angle) * leanAmp;
    out.stage = out.vigour < 0.01f ? "Dormant" : mature < 0.28f ? "Sapling"
                : mature < 0.76f ? "Young" : old < 0.35f ? "Mature" : "Veteran";
    return out;
}

Recipe modulateByGrowth(const Recipe& base, const GrowthResult& g) {
    Recipe r = base;
    if (!base.growth.enabled) return r;
    float shade = 1.0f - base.growth.sunlight / 100.0f;
    r.height = g.height; r.radius = g.radius;
    r.lean += g.leanX; r.leanZ += g.leanZ;
    r.start = std::clamp(base.start * (0.67f + 0.33f * g.mature) + shade * 0.15f + g.old * 0.08f, 0.04f, 0.75f);
    r.spread = base.spread * (0.62f + 0.43f * g.mature) * (1.0f - 0.29f * shade - 0.23f * g.stress);
    r.lift = std::clamp(base.lift + 0.19f * (1.0f - g.mature) + 0.09f * shade - 0.12f * g.old, 0.0f, 1.4f);
    r.twist = base.twist * (0.63f + 0.37f * g.mature + 0.2f * g.leanX);
    r.bend = base.bend * (0.51f + 0.49f * g.mature + 0.21f * g.old);
    r.flare = base.flare * (0.4f + 0.6f * g.mature + 0.32f * g.leanX + 0.32f * g.old);
    r.density = base.density * (0.35f + 0.65f * std::sqrt(std::max(0.0f, g.vigour)))
                * (0.68f + 0.32f * g.mature) * (1.0f - 0.4f * g.old - 0.45f * g.stress);
    r.leafSize = base.leafSize * (1.34f - 0.34f * g.mature + 0.18f * shade);
    r.droop = std::clamp(base.droop + 0.24f * g.stress + 0.09f * g.old, 0.0f, 1.5f);
    r.ridges = base.ridges * (0.21f + 1.02f * std::clamp(0.72f * g.mature + 0.4f * g.old + 0.18f * g.stress, 0.0f, 1.0f));
    r.lichen = std::clamp(base.lichen * g.mature, 0.0f, 1.0f);
    return r;
}

TreeModel generateTree(const Recipe& input, float detail, bool bakeBark) {
    detail = std::clamp(detail, 0.2f, 1.5f);
    Recipe r = input;
    if (r.growth.enabled) r = modulateByGrowth(r, simulateGrowth(input));
    TreeModel model;
    model.recipe = r;
    model.bounds = Bounds{Vec3(1e9f), Vec3(-1e9f)};

    const int level = detail >= 1.25f ? 3 : 2;
    const float lod = std::clamp(detail, 0.2f, 1.15f);
    Rng rng(r.seed);
    Rng rng2(r.seed + 893u);
    int noiseSeed = static_cast<int>(r.seed % 10007u);
    BuildContext ctx{r, rng, rng2, detail, level, noiseSeed, r.height,
                     MeshBuilder{model.wood, model.bounds}, MeshBuilder{model.foliage, model.bounds},
                     model.colliders, model.skeleton, model.branchCount, model.leafCount};
    const bool conifer = r.form == TreeForm::Conifer || r.crown.spire;
    const float O = r.height / 10.0f;
    const float h = r.height;

    // 主干，对应 On = Me(Dn, En, radius, 36, 32, 0, 0, collar)
    float stem = r.crown.stem;
    if (r.form == TreeForm::Shrub) stem = std::min(stem, 0.42f);
    Vec3 trunkDir(h * r.lean, h * stem, h * r.leanZ);
    float trunkPhase = rng.signedNext() * kPi;
    int trunkSides = std::max(8, static_cast<int>(std::round(64.0f * lod * std::clamp(r.ringRes, 0.25f, 2.0f))));
    std::vector<Vec3> trunk = ctx.tube(Vec3(0.0f), trunkDir, r.radius, 36, trunkSides, 0, 0.0f,
                                       r.habit == TreeHabit::Pollarded ? 0.62f : 0.0f, trunkPhase);

    // 表面根系，对应 r1e 中 jn=9 根循环；surfaceRoots 增强地表根头数量与伸展
    int rootCount = std::max(3, static_cast<int>(std::round((9.0f + r.surfaceRoots * 7.0f) * std::sqrt(lod))));
    for (int e = 0; e < rootCount; ++e) {
        float ang = (static_cast<float>(e) + 0.16f * ctx.y()) * kTau / static_cast<float>(rootCount);
        float attach = 0.015f + 0.026f * rng.next();
        Vec3 start = samplePath(trunk, attach);
        float reach = r.radius * (1.72f + r.flare + r.surfaceRoots * 0.85f + ctx.y() * 0.48f);
        Vec3 dir = radial(ang) * reach + Vec3(0.0f, -r.radius * O * 0.63f * (1.0f + 0.25f * r.surfaceRoots), 0.0f);
        int rsides = std::max(4, static_cast<int>(std::round(10.0f * lod)));
        int rsegs = std::max(3, static_cast<int>(std::round(8.0f * lod)));
        ctx.tube(start, dir, r.radius * (0.24f + r.flare * 0.21f + r.surfaceRoots * 0.1f), rsegs, rsides, 1, -0.06f, 0.0f, ang);
    }

    // 主枝，对应 r1e 主循环 for(e=0; e<t.branches; e++)
    int branchCount = std::max(1, r.branches);
    float azOffset = rng.signedNext() * kPi;
    float tipR = std::clamp(r.tipRadius, 0.01f, 0.5f);
    int branchSides = std::max(4, static_cast<int>(std::round(16.0f * lod * (0.5f + 0.5f * std::clamp(r.ringRes, 0.25f, 2.0f)))));
    int branchSegs = std::max(4, static_cast<int>(std::round(12.0f * std::clamp(detail, 0.45f, 1.0f))));
    int forkSides = std::max(3, static_cast<int>(std::round(7.0f * lod)));
    int forkSegs = std::max(3, static_cast<int>(std::round(6.0f * std::clamp(detail, 0.5f, 1.0f))));
    int twigCount = conifer ? (r.form == TreeForm::Conifer ? 4 : 6) : (r.curtain ? 5 : 6);
    float leafLod = std::clamp(detail, 0.12f, 1.0f);
    float forkExtra = std::clamp(detail, 0.35f, 1.0f);
    const bool curtain = r.curtain;

    // 尺寸缩放 rge（§4）：natural 模式按 height/speciesBaseHeight 缩放冠幅/叶尺寸/叶密度
    // i=height/base；lateral=min(1.65, i^(.51-1))（灌木 .75）、blade=min(1/i,5)、
    // spacing=min(√c, 1.8, max(.18, i^.78))，c=clamp(3600/(branches*forks*gn),1,3.4)
    if (r.heightMode == 0 && r.speciesBaseHeight > 1e-3f) {
        float i = r.height / r.speciesBaseHeight;
        if (std::fabs(i - 1.0f) > 1e-4f) {
            bool bush = r.form == TreeForm::Shrub;
            float lateral = std::min(1.65f, std::pow(i, (bush ? 0.75f : 0.51f) - 1.0f));
            float blade = std::min(1.0f / i, 5.0f);
            float s = static_cast<float>(r.branches * r.forks * twigCount);
            float c = std::max(1.0f, std::min(3.4f, 3600.0f / s));
            float spacing = std::min(std::sqrt(c), std::min(1.8f, std::max(0.18f, std::pow(i, 0.78f))));
            r.spread *= lateral;
            r.leafSize *= blade;
            r.density *= spacing; // 原版叶量公式 density/leafSpacing*spacing（leafSpacing=1 等效）
        }
    }

    for (int e = 0; e < branchCount; ++e) {
        float i = (static_cast<float>(e) + 0.5f + 0.32f * ctx.y()) / static_cast<float>(branchCount);
        i = std::clamp(i, 0.0f, 0.999f);
        float a = static_cast<float>(e) * kGoldenAngle + azOffset + 0.44f * ctx.y();
        float f = i;
        if (r.crown.tiers > 0) {
            f = (std::floor(i * static_cast<float>(r.crown.tiers)) + 0.45f + 0.17f * ctx.y()) /
                static_cast<float>(r.crown.tiers);
            f = std::clamp(f, 0.0f, 0.985f);
        }
        float attachT = r.start + (0.986f - r.start) * f;
        Vec3 F = samplePath(trunk, std::clamp(attachT, 0.0f, 1.0f));

        // 树冠宽度（§5.1）：垂枝 qt 为线性收窄 I=1-.58i；默认 (1-i)^.47*(.84+.27sinπi)
        float I;
        if (curtain) {
            I = 1.0f - 0.58f * i;
        } else {
            I = std::pow(std::max(0.0f, 1.0f - i), conifer ? 0.82f : 0.47f) *
                (0.84f + 0.27f * std::sin(kPi * i));
            auto wAt = [&](float t) {
                float pos = std::clamp(t, 0.0f, 1.0f) * 4.0f;
                int wi = std::min(3, static_cast<int>(pos));
                return glm::mix(r.crown.widths[static_cast<size_t>(wi)],
                                r.crown.widths[static_cast<size_t>(wi + 1)], pos - static_cast<float>(wi));
            };
            float w = wAt(f);
            float wmax = 1e-4f;
            for (float wv : r.crown.widths) wmax = std::max(wmax, wv);
            float norm = std::clamp(w / wmax, 0.0f, 1.0f);
            I *= 0.72f + 0.34f * norm;
        }
        I *= r.crownLower + (r.crownUpper - r.crownLower) * i; // Dy 冠形修正（§10 Dy.lower/upper）
        float L = h * r.spread * I * (0.87f + (0.11f + 0.28f * r.irregularity) * ctx.y());
        float R = 0.0f;
        if (conifer && r.crown.spire) {
            R = h * (0.025f + (r.lift - 0.14f) * 0.16f + 0.022f * ctx.y());
        } else {
            R = (h - F.y) * (r.lift * (0.71f + 0.27f * i) + 0.15f * i + 0.115f * ctx.y());
        }
        Vec3 dir = radial(a) * (L * 0.77f) + Vec3(0.0f, R * 0.83f, 0.0f);
        float rb = r.radius * std::sqrt(1.0f) * (conifer && r.crown.spire ? (0.48f - 0.20f * i) * 0.44f
                                                                          : (0.48f - 0.405f * i));
        rb = std::max(rb, 0.004f);
        float arch = 0.0f;
        if (conifer && r.crown.spire) arch = -0.09f;
        else if (conifer) arch = -0.10f;
        else if (curtain) arch = 0.24f + 0.027f * ctx.y(); // 垂枝主枝下垂拱（§5.1 qt:+.24）
        else arch = r.crown.arch * (1.0f - 0.55f * i) + 0.027f * ctx.y();
        std::vector<Vec3> primary = ctx.tube(F, dir, rb, branchSegs, branchSides, 1, arch, 0.0f,
                                             a + ctx.y() * kPi);
        float B = std::hypot(L, R);

        // 分叉，对应 r1e 中 for(n=0; n<oe; n++)
        int forks = std::max(1, r.forks);
        float forkStart = curtain ? 0.5f : 0.17f; // 垂枝 qt 分叉从主枝中段开始（§5.2）
        for (int n = 0; n < forks; ++n) {
            float l = (static_cast<float>(n) + 0.6f + 0.31f * ctx.y()) / static_cast<float>(forks);
            l = std::clamp(l, 0.0f, 1.0f);
            float S = forkStart + (1.0f - forkStart) * l;
            Vec3 C = samplePath(primary, S);
            float D = a + (n % 2 == 0 ? -1.0f : 1.0f) * (0.32f + (1.0f - l) * 1.19f + 0.35f * ctx.y());
            // 分叉长度：原版为 max(0.782*detail, 主枝长度*亲和比例)
            float te = (level == 3 ? 33.0f : 17.0f) * 0.046f * forkExtra;
            float k = std::max(te, B * (0.21f + 0.17f * (1.0f - l))) * (0.98f + 0.28f * ctx.y());
            Vec3 Mvec;
            if (conifer && r.crown.spire) {
                Mvec = radial(D) * k + Vec3(0.0f, k * (0.10f + 0.18f * ctx.y()), 0.0f);
            } else {
                float dyFork = r.crownFork + (1.0f - r.crownFork) * i * l; // Dy.fork 修正
                float my = k * (0.47f + r.lift * 0.55f + 0.52f * ctx.y()) * dyFork * r.crown.forkLift;
                if (curtain) my = k * (0.33f + 0.54f * ctx.y()) * dyFork; // 垂枝分叉几乎水平（§5.2）
                Mvec = radial(D) * (k * 0.87f) + Vec3(0.0f, my, 0.0f);
            }
            float N = rb * (0.46f - 0.26f * l);
            float along = glm::mix(rb, tipR, S);
            float P = std::max(0.0015f, std::min(N, along));
            float fArch = (conifer && r.crown.spire) ? -0.055f : (curtain ? 0.23f : (-0.047f + 0.13f * ctx.y()));
            std::vector<Vec3> fork = ctx.tube(C, Mvec, P, forkSegs, forkSides, 2, fArch, 0.0f, D + ctx.y() * kPi);

            // 每个分叉上 gn 根末梢小枝，小枝上喷叶（对应 gn 循环与 ui()）
            float Lf = 0.68f + 0.39f * ctx.y() + 0.27f * i;
            for (int q = 0; q < twigCount; ++q) {
                float fr = (static_cast<float>(q) + 0.88f + 0.115f * ctx.y()) / static_cast<float>(twigCount);
                fr = std::clamp(fr, 0.0f, 1.0f);
                Vec3 Sp = samplePath(fork, fr);
                float Cangle = D + ((q % 2 == 0) ? -1.0f : 1.0f) * (1.2f + 0.95f * ctx.y());
                float A = (0.029f * h + 0.28f * k) * (1.0f + 0.42f * ctx.y());
                if (conifer && r.crown.spire) A *= 0.18f + 0.69f * (1.0f - i);
                float horiz = r.spread < 0.2f ? 0.56f : 1.0f;
                Vec3 jdir = radial(Cangle) * (A * horiz) +
                            Vec3(0.0f, A * (0.48f + 0.8f * ctx.y() - r.droop * 1.8f), 0.0f);
                jdir.y += A * r.crownTip * (0.38f + 0.62f * l) * (1.0f - 0.63f * i); // Dy.tip 修正
                if (curtain) {
                    // 垂枝核心公式（§5.3）：末梢强制向下 + 水平垂直化
                    jdir.x *= 0.48f;
                    jdir.z *= 0.48f;
                    jdir.y = -std::min(Sp.y * 0.91f, h * r.droop * (0.17f + 0.4f * ctx.y()) *
                                                                  (0.5f + 0.52f * fr));
                }
                float twigMax = std::max(0.0011f * O, rb * 0.061f);
                float twigR = std::max(0.0012f, std::min(twigMax, ctx.profileRadius(P, fr, 2)));
                size_t woodBase = ctx.wood.mesh.vertices.size();
                std::vector<Vec3> twig = ctx.tube(Sp, jdir, twigR,
                                                  curtain ? 8 : std::max(2, static_cast<int>(std::round(3.0f * std::clamp(detail, 0.5f, 1.0f)))),
                                                  3, 3,
                                                  (conifer && r.crown.spire) ? -0.055f : (curtain ? 0.024f : 0.16f),
                                                  0.0f, Cangle);
                // 垂枝 _HANG（原版 iv(mode='hang')）：木质顶点按环累计弧长写自由长度/4，每枝随机相位
                float strandPhase = -1.0f;
                if (curtain) {
                    strandPhase = ctx.y();
                    int rings = static_cast<int>(twig.size());
                    std::vector<float> twigArc(static_cast<size_t>(rings), 0.0f);
                    for (int s2 = 1; s2 < rings; ++s2) {
                        twigArc[static_cast<size_t>(s2)] = twigArc[static_cast<size_t>(s2 - 1)] +
                                                           glm::length(twig[static_cast<size_t>(s2)] -
                                                                       twig[static_cast<size_t>(s2 - 1)]);
                    }
                    constexpr int kTwigRingVerts = 4; // sides=3 → 4 顶点/环
                    size_t emitted = ctx.wood.mesh.vertices.size() - woodBase;
                    for (size_t vi = 0; vi < emitted; ++vi) {
                        int ring = static_cast<int>(vi / kTwigRingVerts);
                        ring = std::min(ring, rings - 1);
                        ctx.wood.mesh.vertices[woodBase + vi].hang =
                            Vec4(twigArc[static_cast<size_t>(ring)] * 0.25f, strandPhase, 0.0f, 0.0f);
                    }
                }

                float density = r.density; // leafSpacing 默认 1
                float baseCount = 17.0f;
                if (conifer) {
                    baseCount = (r.leafShape == LeafShape::Scale) ? 20.0f : 18.0f;
                }
                float sprayFactor = curtain ? 1.86f : 1.0f; // 垂柳叶喷系数（§6 a 参数）
                int leafCount = static_cast<int>(std::lround(density * baseCount * Lf * (1.0f + 0.25f * ctx.y()) *
                                                             leafLod * sprayFactor));
                ctx.leafSpray(twig, leafCount, Lf, conifer, strandPhase);
            }
        }
    }

    // 树顶冠叶，避免秃顶
    if (r.density > 0.0f) {
        Vec3 apex = samplePath(trunk, 0.965f);
        int topLeaves = std::max(4, static_cast<int>(std::round(r.density * (conifer ? 26.0f : 14.0f) *
                                                                      leafLod)));
        for (int i = 0; i < topLeaves; ++i) {
            float ang = static_cast<float>(i) * kGoldenAngle;
            float tilt = conifer ? (0.32f + 0.55f * rng.next()) : (0.55f + 0.55f * rng.next());
            Vec3 dir = safeNormalize(radial(ang) * tilt + Vec3(0.0f, conifer ? 1.0f : 0.7f, 0.0f));
            Vec3 side = safeNormalize(glm::cross(dir, Vec3(0.0f, 1.0f, 0.0f)), Vec3(1.0f, 0.0f, 0.0f));
            float len = O * r.leafSize * (conifer ? 1.2f : 1.5f) * leafLengthScale(r.leafShape);
            ctx.leafCard(apex + radial(ang) * (r.radius * 0.5f * rng.next()), dir, side,
                         std::clamp(len, 0.02f, 0.8f), leafWidthFactor(r.leafShape), r.leafShape, rng.next());
        }
    }

    if (!(model.bounds.min.x < model.bounds.max.x)) {
        model.bounds.min = Vec3(-r.radius, 0.0f, -r.radius);
        model.bounds.max = Vec3(r.radius, r.height, r.radius);
    }

    // 烘焙树皮贴图：albedo（sRGB 含基色/风化/地衣）+ aux（法线xy/粗糙度/AO），u/v 双向天然无缝
    if (bakeBark && r.barkStyle != BarkStyle::Plain) {
        const int T = std::clamp(r.barkRes, 128, 512);
        std::vector<unsigned char> albedo, aux, height;
        bakeBarkMaps(r, T, albedo, aux, height);
        model.barkTex = std::move(albedo);
        model.barkAuxTex = std::move(aux);
        model.barkHeightTex = std::move(height);
        model.barkTexW = T;
        model.barkTexH = T;
    }
    return model;
}

int LodChain::select(float distance, int current) const noexcept {
    if (levels.empty()) return 0;
    int level = std::clamp(current, 0, static_cast<int>(levels.size()) - 1);
    for (size_t i = 0; i + 1 < levels.size(); ++i) {
        float threshold = levels[i].distance;
        float back = threshold * (1.0f - hysteresis);
        if (distance >= threshold && static_cast<int>(i + 1) > level) level = static_cast<int>(i + 1);
        else if (distance < back && static_cast<int>(i + 1) <= level) level = static_cast<int>(i);
    }
    return level;
}

LodChain buildLodChain(const Recipe& recipe, int levelCount, float detail) {
    LodChain chain;
    chain.recipe = recipe;
    levelCount = std::clamp(levelCount, 1, 4);
    static constexpr std::array<float, 4> factors{1.0f, 0.55f, 0.30f, 0.16f};
    for (int i = 0; i < levelCount; ++i) {
        LodLevel lv;
        lv.factor = factors[static_cast<size_t>(i)];
        lv.model = generateTree(recipe, std::max(0.2f, detail * lv.factor), i == 0);
        lv.distance = recipe.height * (1.8f * std::pow(2.0f, static_cast<float>(i)));
        chain.levels.push_back(std::move(lv));
    }
    if (!chain.levels.empty()) chain.levels.back().distance = std::numeric_limits<float>::max();
    return chain;
}

Impostor bakeImpostor(const TreeModel& model, int size) {
    Impostor img;
    img.width = size; img.height = size;
    img.rgba.assign(static_cast<size_t>(size * size * 4), 0);
    float height = std::max(1.0f, model.recipe.height);
    float halfW = std::max(height * model.recipe.spread * 1.15f, model.recipe.radius * 4.0f);
    auto proj = [&](const Vec3& p, float& sx, float& sy) {
        sx = (p.x / (2.0f * halfW) + 0.5f) * static_cast<float>(size);
        sy = (1.0f - p.y / height) * static_cast<float>(size);
    };
    // 三角形光栅化烘焙：木不透明、叶半透明叠加，比顶点散点保真得多
    auto raster = [&](const Mesh& mesh, float opacity) {
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const Vertex& va = mesh.vertices[mesh.indices[t]];
            const Vertex& vb = mesh.vertices[mesh.indices[t + 1]];
            const Vertex& vc = mesh.vertices[mesh.indices[t + 2]];
            float ax, ay, bx, by, cx, cy;
            proj(va.pos, ax, ay); proj(vb.pos, bx, by); proj(vc.pos, cx, cy);
            float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
            if (std::abs(area) < 1e-6f) continue;
            int x0 = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}))));
            int x1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx}))));
            int y0 = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}))));
            int y1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({ay, by, cy}))));
            if (x0 > x1 || y0 > y1) continue;
            float inv = 1.0f / area;
            Vec3 col = (va.color + vb.color + vc.color) / 3.0f;
            Vec3 n = safeNormalize(va.normal + vb.normal + vc.normal, Vec3(0.0f, 1.0f, 0.0f));
            float light = 0.80f + 0.20f * std::max(0.0f, glm::dot(n, Vec3(0.35f, 0.86f, 0.36f)));
            col *= light;
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                    float w0 = ((bx - px) * (cy - py) - (cx - px) * (by - py)) * inv;
                    float w1 = ((cx - px) * (ay - py) - (ax - px) * (cy - py)) * inv;
                    float w2 = 1.0f - w0 - w1;
                    if (w0 < -0.002f || w1 < -0.002f || w2 < -0.002f) continue;
                    size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
                    float oldA = img.rgba[idx + 3] / 255.0f;
                    float a = opacity;
                    float outA = a + oldA * (1.0f - a);
                    if (outA < 1e-4f) continue;
                    for (int ch = 0; ch < 3; ++ch) {
                        float old = img.rgba[idx + static_cast<size_t>(ch)] / 255.0f;
                        float mixed = (col[ch] * a + old * oldA * (1.0f - a)) / outA;
                        img.rgba[idx + static_cast<size_t>(ch)] = static_cast<uint8_t>(std::clamp(mixed, 0.0f, 1.0f) * 255.0f);
                    }
                    img.rgba[idx + 3] = static_cast<uint8_t>(std::clamp(outA, 0.0f, 1.0f) * 255.0f);
                }
            }
        }
    };
    raster(model.wood, 1.0f);
    raster(model.foliage, 0.82f);
    std::vector<uint8_t> copy = img.rgba;
    for (int y = 1; y < size - 1; ++y) {
        for (int x = 1; x < size - 1; ++x) {
            size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
            if (copy[idx + 3] > 0) continue;
            int count = 0;
            Vec3 sum(0.0f);
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                size_t k = (static_cast<size_t>(y + dy) * static_cast<size_t>(size) + static_cast<size_t>(x + dx)) * 4;
                if (copy[k + 3] > 0) {
                    sum += Vec3(copy[k], copy[k + 1], copy[k + 2]) / 255.0f;
                    ++count;
                }
            }
            if (count >= 3) {
                Vec3 c = sum / static_cast<float>(count);
                for (int ch = 0; ch < 3; ++ch) img.rgba[idx + static_cast<size_t>(ch)] = static_cast<uint8_t>(c[ch] * 255.0f);
                img.rgba[idx + 3] = 160;
            }
        }
    }
    return img;
}

std::string recipeToJson(const Recipe& r) {
    json j;
    j["name"] = r.name;
    j["species"] = r.species;
    j["seed"] = r.seed;
    j["form"] = static_cast<int>(r.form);
    j["habit"] = static_cast<int>(r.habit);
    j["leafShape"] = static_cast<int>(r.leafShape);
    j["height"] = r.height; j["radius"] = r.radius; j["start"] = r.start;
    j["spread"] = r.spread; j["lift"] = r.lift; j["branches"] = r.branches;
    j["forks"] = r.forks; j["bend"] = r.bend; j["twist"] = r.twist;
    j["droop"] = r.droop; j["irregularity"] = r.irregularity;
    j["lean"] = r.lean; j["leanZ"] = r.leanZ; j["flare"] = r.flare;
    j["density"] = r.density; j["leafSize"] = r.leafSize;
    j["tipRadius"] = r.tipRadius; j["barkScale"] = r.barkScale;
    j["ridges"] = r.ridges; j["lichen"] = r.lichen; j["variation"] = r.variation;
    j["windFlex"] = r.windFlex;
    j["bark"] = vec3ToJson(r.bark); j["youngBark"] = vec3ToJson(r.youngBark);
    j["leaf"] = vec3ToJson(r.leaf); j["tips"] = vec3ToJson(r.tips);
    j["grooveScale"] = r.grooveScale; j["grooveDepth"] = r.grooveDepth; j["scars"] = r.scars;
    j["leafTwist"] = r.leafTwist; j["leafCup"] = r.leafCup;
    j["leafFold"] = r.leafFold; j["leafCurl"] = r.leafCurl;
    j["curtain"] = r.curtain;
    j["barkStyle"] = static_cast<int>(r.barkStyle);
    j["margin"] = static_cast<int>(r.margin);
    j["toothDepth"] = r.toothDepth;
    j["teeth"] = r.teeth;
    j["spots"] = r.spots;
    j["underside"] = vec3ToJson(r.underside);
    j["undersideMix"] = r.undersideMix;
    j["speciesBaseHeight"] = r.speciesBaseHeight;
    j["trunkNoise"] = r.trunkNoise; j["trunkNoiseScale"] = r.trunkNoiseScale;
    j["trunkSmooth"] = r.trunkSmooth; j["surfaceRoots"] = r.surfaceRoots;
    j["grainTilt"] = r.grainTilt; j["weathering"] = r.weathering;
    j["roughBase"] = r.roughBase; j["twigSmooth"] = r.twigSmooth;
    j["barkSpecies"] = r.barkSpecies;
    j["barkTransition"] = r.barkTransition;
    j["barkDevelopment"] = r.barkDevelopment;
    j["barkRoughness"] = r.barkRoughness;
    j["leafOpacity"] = r.leafOpacity; j["leafRoughness"] = r.leafRoughness;
    j["transmission"] = r.transmission; j["autumn"] = r.autumn;
    j["autumnColor"] = vec3ToJson(r.autumnColor); j["barkRes"] = r.barkRes;
    j["curveRes"] = r.curveRes; j["ringRes"] = r.ringRes;
    j["leafLow"] = r.leafLow; j["leafHigh"] = r.leafHigh;
    j["heightMode"] = r.heightMode;
    j["crownLower"] = r.crownLower; j["crownUpper"] = r.crownUpper;
    j["crownFork"] = r.crownFork; j["crownTip"] = r.crownTip;
    j["crown"]["stem"] = r.crown.stem;
    j["crown"]["widths"] = r.crown.widths;
    j["crown"]["arch"] = r.crown.arch;
    j["crown"]["forkLift"] = r.crown.forkLift;
    j["crown"]["spire"] = r.crown.spire;
    j["crown"]["tiers"] = r.crown.tiers;
    j["crown"]["dome"] = r.crown.dome;
    j["growth"]["enabled"] = r.growth.enabled;
    j["growth"]["age"] = r.growth.age;
    j["growth"]["sunlight"] = r.growth.sunlight;
    j["growth"]["water"] = r.growth.water;
    j["growth"]["fertility"] = r.growth.fertility;
    j["growth"]["wind"] = r.growth.wind;
    j["growth"]["sunAngle"] = r.growth.sunAngle;
    return j.dump(2);
}

bool recipeFromJson(const std::string& text, Recipe& out, std::string& error) {
    try {
        json j = json::parse(text);
        Recipe r;
        r.name = j.value("name", r.name);
        r.species = j.value("species", r.species);
        r.seed = j.value("seed", r.seed);
        r.form = static_cast<TreeForm>(j.value("form", static_cast<int>(r.form)));
        r.habit = static_cast<TreeHabit>(j.value("habit", static_cast<int>(r.habit)));
        r.leafShape = static_cast<LeafShape>(j.value("leafShape", static_cast<int>(r.leafShape)));
        auto num = [&](const char* key, float& dst) { if (j.contains(key)) dst = j[key].get<float>(); };
        num("height", r.height); num("radius", r.radius); num("start", r.start);
        num("spread", r.spread); num("lift", r.lift); num("droop", r.droop);
        num("bend", r.bend); num("twist", r.twist); num("irregularity", r.irregularity);
        num("lean", r.lean); num("leanZ", r.leanZ); num("flare", r.flare);
        num("density", r.density); num("leafSize", r.leafSize); num("tipRadius", r.tipRadius);
        num("barkScale", r.barkScale); num("ridges", r.ridges); num("lichen", r.lichen);
        num("variation", r.variation); num("windFlex", r.windFlex);
        if (j.contains("branches")) r.branches = j["branches"].get<int>();
        if (j.contains("forks")) r.forks = j["forks"].get<int>();
        if (j.contains("bark")) r.bark = jsonToVec3(j["bark"], r.bark);
        if (j.contains("youngBark")) r.youngBark = jsonToVec3(j["youngBark"], r.youngBark);
        if (j.contains("leaf")) r.leaf = jsonToVec3(j["leaf"], r.leaf);
        if (j.contains("tips")) r.tips = jsonToVec3(j["tips"], r.tips);
        num("grooveScale", r.grooveScale); num("grooveDepth", r.grooveDepth); num("scars", r.scars);
        num("leafTwist", r.leafTwist); num("leafCup", r.leafCup);
        num("leafFold", r.leafFold); num("leafCurl", r.leafCurl);
        num("crownLower", r.crownLower); num("crownUpper", r.crownUpper);
        num("crownFork", r.crownFork); num("crownTip", r.crownTip);
        if (j.contains("curtain")) r.curtain = j["curtain"].get<bool>();
        if (j.contains("barkStyle")) r.barkStyle = static_cast<BarkStyle>(j["barkStyle"].get<int>());
        if (j.contains("trunkNoise")) r.trunkNoise = j["trunkNoise"].get<float>();
        if (j.contains("trunkNoiseScale")) r.trunkNoiseScale = j["trunkNoiseScale"].get<float>();
        if (j.contains("trunkSmooth")) r.trunkSmooth = j["trunkSmooth"].get<float>();
        if (j.contains("surfaceRoots")) r.surfaceRoots = j["surfaceRoots"].get<float>();
        if (j.contains("grainTilt")) r.grainTilt = j["grainTilt"].get<float>();
        if (j.contains("weathering")) r.weathering = j["weathering"].get<float>();
        if (j.contains("roughBase")) r.roughBase = j["roughBase"].get<float>();
        if (j.contains("twigSmooth")) r.twigSmooth = j["twigSmooth"].get<float>();
        if (j.contains("barkSpecies")) r.barkSpecies = j["barkSpecies"].get<std::string>();
        if (j.contains("barkTransition")) r.barkTransition = j["barkTransition"].get<float>();
        if (j.contains("barkDevelopment")) r.barkDevelopment = j["barkDevelopment"].get<float>();
        if (j.contains("barkRoughness")) r.barkRoughness = j["barkRoughness"].get<float>();
        if (j.contains("leafOpacity")) r.leafOpacity = j["leafOpacity"].get<float>();
        if (j.contains("leafRoughness")) r.leafRoughness = j["leafRoughness"].get<float>();
        if (j.contains("transmission")) r.transmission = j["transmission"].get<float>();
        if (j.contains("autumn")) r.autumn = j["autumn"].get<float>();
        if (j.contains("autumnColor")) r.autumnColor = jsonToVec3(j["autumnColor"], r.autumnColor);
        if (j.contains("barkRes")) r.barkRes = j["barkRes"].get<int>();
        if (j.contains("curveRes")) r.curveRes = j["curveRes"].get<float>();
        if (j.contains("ringRes")) r.ringRes = j["ringRes"].get<float>();
        if (j.contains("leafLow")) r.leafLow = j["leafLow"].get<float>();
        if (j.contains("leafHigh")) r.leafHigh = j["leafHigh"].get<float>();
        if (j.contains("heightMode")) r.heightMode = j["heightMode"].get<int>();
        if (j.contains("margin")) r.margin = static_cast<LeafMargin>(j["margin"].get<int>());
        if (j.contains("toothDepth")) r.toothDepth = j["toothDepth"].get<float>();
        if (j.contains("teeth")) r.teeth = j["teeth"].get<int>();
        if (j.contains("spots")) r.spots = j["spots"].get<float>();
        if (j.contains("underside")) r.underside = jsonToVec3(j["underside"], r.underside);
        if (j.contains("undersideMix")) r.undersideMix = j["undersideMix"].get<float>();
        if (j.contains("speciesBaseHeight")) r.speciesBaseHeight = j["speciesBaseHeight"].get<float>();
        if (j.contains("crown")) {
            const auto& c = j["crown"];
            if (c.contains("stem")) r.crown.stem = c["stem"].get<float>();
            if (c.contains("widths")) {
                auto w = c["widths"].get<std::array<float, 5>>();
                r.crown.widths = w;
            }
            if (c.contains("arch")) r.crown.arch = c["arch"].get<float>();
            if (c.contains("forkLift")) r.crown.forkLift = c["forkLift"].get<float>();
            if (c.contains("spire")) r.crown.spire = c["spire"].get<bool>();
            if (c.contains("tiers")) r.crown.tiers = c["tiers"].get<int>();
            if (c.contains("dome")) r.crown.dome = c["dome"].get<float>();
        }
        if (j.contains("growth")) {
            const auto& g = j["growth"];
            if (g.contains("enabled")) r.growth.enabled = g["enabled"].get<bool>();
            if (g.contains("age")) r.growth.age = g["age"].get<int>();
            if (g.contains("sunlight")) r.growth.sunlight = g["sunlight"].get<float>();
            if (g.contains("water")) r.growth.water = g["water"].get<float>();
            if (g.contains("fertility")) r.growth.fertility = g["fertility"].get<float>();
            if (g.contains("wind")) r.growth.wind = g["wind"].get<float>();
            if (g.contains("sunAngle")) r.growth.sunAngle = g["sunAngle"].get<float>();
        }
        out = r;
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

} // namespace treegen
