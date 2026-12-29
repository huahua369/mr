#include "treegen/TreeGen.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <numeric>

namespace treegen {

namespace {

using json = nlohmann::json;
constexpr float kPi = 3.14159265358979323846f;
constexpr float kGoldenAngle = 2.39996322972865332f; // 137.508°，TreeGen.html 主枝/叶序角

json vec3ToJson(const Vec3& v) { return json::array({v.x, v.y, v.z}); }
Vec3 jsonToVec3(const json& j, const Vec3& fallback) {
    if (!j.is_array() || j.size() < 3) return fallback;
    return Vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
}

float fract(float x) noexcept { return x - std::floor(x); }

// 与 TreeGen.html h6/g6 一致的双线性值噪声
float hashNoise(float x, float y, int seed) noexcept {
    float v = std::sin(x * 127.1f + y * 311.7f + seed * 74.7f) * 43758.5453f;
    return fract(v);
}

float smoothNoise(float x, float y, int seed) noexcept {
    int xi = static_cast<int>(std::floor(x));
    int yi = static_cast<int>(std::floor(y));
    float fx = x - static_cast<float>(xi);
    float fy = y - static_cast<int>(std::floor(y));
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

std::vector<Vec3> catmullRomResample(const std::vector<Vec3>& src, int count) noexcept {
    if (src.size() < 2 || count <= 0) return src;
    std::vector<Vec3> out;
    out.reserve(static_cast<size_t>(count) + 1);
    int n = static_cast<int>(src.size()) - 1;
    for (int i = 0; i <= count; ++i) {
        float u = static_cast<float>(i) / static_cast<float>(count) * static_cast<float>(n);
        int seg = std::min(static_cast<int>(u), n - 1);
        float t = u - static_cast<float>(seg);
        Vec3 p0 = src[std::max(0, seg - 1)];
        Vec3 p1 = src[seg];
        Vec3 p2 = src[seg + 1];
        Vec3 p3 = src[std::min(n, seg + 2)];
        // 向心 Catmull-Rom 的均匀张力近似，与 TreeGen 的 Fc(V).getPoints(m) 等价用途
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

struct BuildContext {
    const Recipe& r;
    Rng& rng;
    Rng& rng2;
    float detail;
    int noiseSeed;
    MeshBuilder wood;
    MeshBuilder foliage;
    std::vector<Capsule>& colliders;
    std::vector<SkeletonNode>& skeleton;
    size_t& branchCount;
    size_t& leafCount;

    float y() noexcept { return rng.signedNext(); }
    float b() noexcept { return rng2.signedNext(); }

    // 主干/枝条/分叉的管状挤出，对应 TreeGen.html 的 Me()
    std::vector<Vec3> tube(const Vec3& start, const Vec3& dir, float baseRadius, int segments,
                           int sides, int depth, float arch, float collar, float phase) {
        segments = std::max(3, static_cast<int>(std::round(segments * detail)));
        sides = std::clamp(static_cast<int>(std::round(sides * detail)), 4, 48);
        float len = glm::length(dir);
        if (len < 1e-4f) return {start, start + Vec3(0.0f, 0.01f, 0.0f)};
        Vec3 unitDir = dir / len;
        Vec3 ref = std::abs(unitDir.y) > 0.95f ? Vec3(0.0f, 0.0f, 1.0f) : Vec3(0.0f, 1.0f, 0.0f);
        Vec3 sideVec = glm::normalize(glm::cross(unitDir, ref));
        float tw = r.twist * (depth == 0 ? 0.017f : 0.075f);
        float bend = r.bend;

        std::vector<Vec3> path;
        path.reserve(static_cast<size_t>(segments) + 1);
        path.push_back(start);
        for (int n = 1; n <= segments; ++n) {
            float t = static_cast<float>(n) / static_cast<float>(segments);
            Vec3 p = start + dir * t;
            p.y += len * arch * std::sin(kPi * t);
            p += sideVec * (len * tw * (std::sin(5.0f * t + phase) - std::sin(phase)) * 0.65f);
            if (depth == 0) {
                p += radial(phase + 6.0f * t) * (len * bend * 0.098f * t);
                p += radial(phase + 8.0f * t) * (len * bend * 0.022f *
                           (std::sin(8.0f * t + phase) - std::sin(phase)));
            }
            p += Vec3(y(), y() * 0.6f, y()) * (len * tw * 0.32f * (depth == 0 ? bend : 1.0f));
            path.push_back(p);
        }

        // 拉普拉斯平滑，对应 Me() 中的 0.48/0.26/0.26
        if (depth < 3) {
            std::vector<Vec3> copy = path;
            for (int t = 1; t < segments; ++t) {
                Vec3 sm = copy[t] * 0.48f + copy[t - 1] * 0.26f + copy[t + 1] * 0.26f;
                path[t] = sm;
            }
        }
        if (depth == 0) {
            int target = std::min(160, std::max(segments, static_cast<int>(segments * 2 * detail)));
            path = catmullRomResample(path, target);
        }
        segments = static_cast<int>(path.size()) - 1;

        std::vector<float> arc(static_cast<size_t>(segments) + 1, 0.0f);
        for (int i = 1; i <= segments; ++i) {
            arc[static_cast<size_t>(i)] = arc[static_cast<size_t>(i - 1)] +
                                          glm::length(path[static_cast<size_t>(i)] - path[static_cast<size_t>(i - 1)]);
        }

        float tip = std::clamp(r.tipRadius, 0.01f, 0.5f);
        float loops = std::clamp(2.0f * kPi * baseRadius / (0.9f * r.barkScale), 1.0f, 12.0f);
        float tileHeight = std::max(0.25f, baseRadius * 6.0f * r.barkScale);
        float phaseNorm = fract(phase / (2.0f * kPi));
        uint32_t baseVertex = static_cast<uint32_t>(wood.mesh.vertices.size());

        Vec3 prevU = glm::normalize(glm::cross(pathTangent(path, 0.0f),
                                               std::abs(pathTangent(path, 0.0f).y) > 0.95f
                                                   ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f)));
        for (int i = 0; i <= segments; ++i) {
            float n = static_cast<float>(i) / static_cast<float>(segments);
            Vec3 tangent = pathTangent(path, n);
            // 平行输运截面基，避免沿弯曲枝条发生扭转翻转
            Vec3 U = prevU - tangent * glm::dot(prevU, tangent);
            if (glm::length(U) < 1e-4f) {
                U = glm::cross(tangent, std::abs(tangent.y) > 0.95f
                                            ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f));
            }
            U = glm::normalize(U);
            Vec3 V = glm::normalize(glm::cross(tangent, U));
            prevU = U;

            float profile = tip + (1.0f - tip) * std::pow(std::max(0.0f, 1.0f - n), 0.76f);
            float collarFactor = collar > 0.0f ? 1.0f + 0.28f * std::exp(-15.0f * n) : 1.0f;
            float flareFactor = depth == 0 ? r.flare * std::exp(-20.0f * n) : 0.0f;

            for (int j = 0; j <= sides; ++j) {
                float s = static_cast<float>(j) / static_cast<float>(sides) * 2.0f * kPi;
                Vec3 radialDir = U * std::cos(s) + V * std::sin(s);
                float barkRidge = 0.029f * std::sin(13.0f * s + 5.0f * n + phase) +
                                  0.019f * std::sin(9.0f * s - 6.0f * n + phase) +
                                  r.ridges * 0.045f * (smoothNoise(s * 2.0f, n * 8.0f, noiseSeed) - 0.5f);
                float buttress = flareFactor * (0.65f + 0.35f * std::cos(5.0f * s + phase));
                float rad = baseRadius * profile * collarFactor * std::max(0.25f, 1.0f + barkRidge + buttress);
                Vec3 pos = path[static_cast<size_t>(i)] + radialDir * rad;
                pos.y = std::max(-0.08f * r.radius, pos.y);

                float youngMix = depth >= 2 ? smoothstep(0.2f, 0.95f, n) * 0.62f
                                            : smoothstep(0.35f, 1.0f, n) * 0.12f;
                Vec3 col = glm::mix(r.bark, r.youngBark, youngMix);
                float lichenNoise = smoothNoise(s * 1.7f + 3.0f, n * 14.0f, noiseSeed + 17);
                float lichen = depth == 0 ? r.lichen * std::exp(-3.2f * n) * smoothstep(0.35f, 0.75f, lichenNoise) : 0.0f;
                col = glm::mix(col, Vec3(0.49f, 0.54f, 0.42f), lichen * 0.65f);
                float shade = 0.88f + 0.18f * smoothNoise(s * 3.0f, n * 11.0f, noiseSeed + 5);
                col *= shade;

                Vertex v;
                v.pos = pos;
                v.normal = glm::normalize(radialDir + tangent * (0.02f * barkRidge));
                v.color = col;
                v.uv = Vec2(static_cast<float>(j) / static_cast<float>(sides) * loops,
                            arc[static_cast<size_t>(i)] / tileHeight + phaseNorm);
                v.wind = Vec4(std::clamp(pos.y / std::max(1.0f, r.height), 0.0f, 1.0f), phaseNorm,
                              r.windFlex * (depth == 0 ? 0.45f : 1.0f), r.height);
                wood.pushVertex(v);
            }
        }
        for (int i = 0; i < segments; ++i) {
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
        if (depth <= 1 && baseRadius > 0.035f) {
            colliders.push_back(Capsule{start, path.back(), baseRadius * 0.85f});
        }
        return path;
    }

    // 参数化叶片卡片，对应 TreeGen.html ei()/Nr() 的叶形曲面
    void leafCard(const Vec3& base, const Vec3& dir, const Vec3& side, float length,
                  float shapeWidth, float fingers, float phase, float tint) {
        int rows = std::clamp(static_cast<int>(std::round(4 * detail)), 2, 6);
        int cols = std::clamp(static_cast<int>(std::round(3 * detail)), 2, 5);
        Vec3 n = glm::normalize(glm::cross(side, dir));
        Vec3 tipCol = glm::mix(r.tips, r.leaf, 0.25f);
        Vec3 leafCol = glm::mix(r.leaf, tipCol, 0.25f + 0.35f * tint) * (0.86f + 0.26f * tint);
        uint32_t baseVertex = static_cast<uint32_t>(foliage.mesh.vertices.size());
        for (int i = 0; i <= rows; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(rows);
            float profile = std::sin(kPi * std::pow(u, 0.72f)) *
                            (1.0f + 0.13f * std::sin(fingers * kPi * u + phase));
            for (int j = 0; j <= cols; ++j) {
                float f = (static_cast<float>(j) / static_cast<float>(cols) - 0.5f) * 2.0f; // -1..1
                float lateral = f * shapeWidth * length * profile;
                float fold = 0.085f * length * std::sin(kPi * u) * (1.0f - std::abs(f));
                Vec3 pos = base + dir * (u * length) + side * lateral + n * fold;
                pos.y -= length * (u * u * (0.16f + r.droop * 0.28f) + 0.045f * std::abs(f) * u);
                Vertex v;
                v.pos = pos;
                v.normal = glm::normalize(n + side * (f * 0.24f));
                v.color = glm::mix(leafCol, tipCol, u * 0.42f + 0.12f * std::abs(f));
                v.uv = Vec2(0.5f + 0.5f * f, u);
                v.wind = Vec4(0.28f + 0.72f * u, fract(phase * 0.15915f + u * 0.15f),
                              r.windFlex, length);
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

    // 沿枝条喷布叶片，对应 TreeGen.html gi()/ui()/si()
    void leafSpray(const std::vector<Vec3>& branch, float startT, int count, float sizeScale,
                   bool coniferSpray, float phaseOffset) {
        count = std::max(0, static_cast<int>(std::round(count * detail)));
        float o = r.height / 10.0f;
        float width = coniferSpray ? 0.14f : 0.34f;
        float fingers = coniferSpray ? 3.0f : 9.0f;
        for (int i = 0; i < count; ++i) {
            float a = startT + (1.0f - startT) * (static_cast<float>(i) + rng.next()) / std::max(1, count);
            Vec3 pos = samplePath(branch, std::clamp(a, 0.0f, 1.0f));
            Vec3 tangent = pathTangent(branch, std::clamp(a, 0.0f, 1.0f));
            Vec3 ref = std::abs(tangent.y) > 0.95f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
            Vec3 side = glm::normalize(glm::cross(tangent, ref));
            float rot = static_cast<float>(i) * kGoldenAngle + 0.15f * b() + phaseOffset;
            Vec3 rotated = side * std::cos(rot) + glm::cross(tangent, side) * std::sin(rot);
            Vec3 normal = glm::cross(tangent, rotated);
            Vec3 leafDir = glm::normalize(tangent * 0.58f + rotated * 0.84f + normal * (0.12f * b()));
            Vec3 leafSide = glm::normalize(glm::cross(leafDir, normal));
            float c = static_cast<float>(i) / std::max(1, count - 1);
            float curve = coniferSpray ? (0.55f + 0.45f * std::sin(kPi * c))
                                       : (0.62f + 2.05f * std::pow(std::sin(kPi * c), 0.62f));
            float length = o * r.leafSize * curve * (1.0f + 0.13f * b()) * sizeScale;
            if (coniferSpray) {
                // 针叶/鳞叶更窄且更长，呈羽状喷簇
                length *= 1.65f;
                width = 0.11f;
                fingers = 1.0f;
            }
            leafCard(pos, leafDir, leafSide, length, width, fingers,
                     phaseOffset + static_cast<float>(i) * 0.77f, b() * 0.5f + 0.5f);
        }
    }
};

float leafShapeWidth(LeafShape shape) noexcept {
    switch (shape) {
        case LeafShape::Oval: return 0.35f;
        case LeafShape::Oak: return 0.38f;
        case LeafShape::Maple: return 0.52f;
        case LeafShape::Needle: return 0.11f;
        case LeafShape::Scale: return 0.18f;
        case LeafShape::Lance: return 0.14f;
        case LeafShape::Round: return 0.44f;
        case LeafShape::Compound: return 0.40f;
    }
    return 0.35f;
}

float leafShapeFingers(LeafShape shape) noexcept {
    switch (shape) {
        case LeafShape::Oval: return 5.0f;
        case LeafShape::Oak: return 9.0f;
        case LeafShape::Maple: return 7.0f;
        case LeafShape::Needle: return 1.0f;
        case LeafShape::Scale: return 2.0f;
        case LeafShape::Lance: return 3.0f;
        case LeafShape::Round: return 5.0f;
        case LeafShape::Compound: return 11.0f;
    }
    return 5.0f;
}

} // namespace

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
    return {"European Oak", "Sitka Spruce", "Silver Birch", "Sycamore Maple",
            "Aleppo Pine", "Japanese Cedar", "Weeping Willow", "Common Hazel", "Giant Sequoia"};
}

Recipe preset(const std::string& name) {
    Recipe r;
    r.name = name;
    if (name == "Sitka Spruce") { // TreeGen Ct["Sitka Spruce"] / xt
        r.species = "Picea sitchensis"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Needle;
        r.height = 29.0f; r.radius = 0.68f; r.start = 0.115f; r.spread = 0.226f; r.lift = 0.31f;
        r.branches = 52; r.forks = 7; r.bend = 0.082f; r.twist = 0.17f; r.droop = 0.19f;
        r.density = 1.12f; r.leafSize = 0.182f; r.lean = 0.02f; r.flare = 0.28f;
        r.bark = Vec3(0.36f, 0.27f, 0.22f); r.youngBark = Vec3(0.45f, 0.36f, 0.28f);
        r.leaf = Vec3(0.12f, 0.28f, 0.20f); r.tips = Vec3(0.36f, 0.55f, 0.40f);
        r.crown = CrownProfile{1.0f, {0.89f, 0.96f, 0.66f, 0.35f, 0.052f}, -0.21f, 1.14f, true, 8, 0.0f};
    } else if (name == "Silver Birch") {
        r.species = "Betula pendula"; r.leafShape = LeafShape::Oval;
        r.height = 14.0f; r.radius = 0.245f; r.start = 0.23f; r.spread = 0.338f; r.lift = 0.73f;
        r.branches = 18; r.forks = 8; r.bend = 0.44f; r.twist = 0.49f; r.droop = 0.42f;
        r.density = 1.30f; r.leafSize = 0.148f; r.flare = 0.22f; r.ridges = 0.75f; r.lichen = 0.12f;
        r.bark = Vec3(0.78f, 0.76f, 0.70f); r.youngBark = Vec3(0.86f, 0.85f, 0.78f);
        r.leaf = Vec3(0.24f, 0.44f, 0.14f); r.tips = Vec3(0.66f, 0.76f, 0.28f);
        r.crown = CrownProfile{0.86f, {0.88f, 0.99f, 0.78f, 0.57f, 0.21f}, 0.09f, 0.79f, false, 0, 0.0f};
    } else if (name == "Sycamore Maple") {
        r.species = "Acer pseudoplatanus"; r.leafShape = LeafShape::Maple;
        r.height = 19.0f; r.radius = 0.57f; r.start = 0.25f; r.spread = 0.495f; r.lift = 0.70f;
        r.branches = 19; r.forks = 8; r.bend = 0.31f; r.twist = 0.52f; r.droop = 0.26f;
        r.density = 1.32f; r.leafSize = 0.21f; r.flare = 0.36f;
        r.bark = Vec3(0.44f, 0.42f, 0.40f); r.youngBark = Vec3(0.58f, 0.56f, 0.50f);
        r.leaf = Vec3(0.20f, 0.39f, 0.16f); r.tips = Vec3(0.62f, 0.72f, 0.30f);
        r.crown = CrownProfile{0.72f, {0.81f, 1.0f, 0.91f, 0.68f, 0.32f}, 0.07f, 0.86f, false, 0, 0.0f};
    } else if (name == "Aleppo Pine") {
        r.species = "Pinus halepensis"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Needle;
        r.height = 15.0f; r.radius = 0.41f; r.start = 0.60f; r.spread = 0.42f; r.lift = 0.42f;
        r.branches = 17; r.forks = 8; r.bend = 0.42f; r.twist = 0.72f; r.droop = 0.20f;
        r.density = 1.10f; r.leafSize = 0.27f; r.flare = 0.32f;
        r.bark = Vec3(0.55f, 0.44f, 0.34f); r.youngBark = Vec3(0.64f, 0.52f, 0.40f);
        r.leaf = Vec3(0.26f, 0.43f, 0.18f); r.tips = Vec3(0.58f, 0.68f, 0.32f);
        r.crown = CrownProfile{0.88f, {0.66f, 0.92f, 1.0f, 0.88f, 0.52f}, 0.04f, 0.78f, false, 6, 0.8f};
    } else if (name == "Japanese Cedar") {
        r.species = "Cryptomeria japonica"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Scale;
        r.height = 27.0f; r.radius = 0.56f; r.start = 0.13f; r.spread = 0.194f; r.lift = 0.43f;
        r.branches = 49; r.forks = 7; r.bend = 0.071f; r.twist = 0.13f; r.droop = 0.11f;
        r.density = 1.24f; r.leafSize = 0.213f; r.flare = 0.30f;
        r.bark = Vec3(0.38f, 0.23f, 0.17f); r.youngBark = Vec3(0.48f, 0.33f, 0.24f);
        r.leaf = Vec3(0.10f, 0.26f, 0.16f); r.tips = Vec3(0.30f, 0.48f, 0.26f);
        r.crown = CrownProfile{1.0f, {0.99f, 0.82f, 0.56f, 0.32f, 0.045f}, -0.08f, 1.35f, true, 0, 0.0f};
    } else if (name == "Weeping Willow") {
        r.species = "Salix babylonica"; r.leafShape = LeafShape::Lance;
        r.height = 16.0f; r.radius = 0.58f; r.start = 0.18f; r.spread = 0.82f; r.lift = 0.35f;
        r.branches = 24; r.forks = 8; r.bend = 0.48f; r.twist = 0.44f; r.droop = 0.78f;
        r.density = 1.42f; r.leafSize = 0.13f; r.flare = 0.45f;
        r.bark = Vec3(0.35f, 0.28f, 0.22f); r.youngBark = Vec3(0.46f, 0.39f, 0.28f);
        r.leaf = Vec3(0.28f, 0.45f, 0.17f); r.tips = Vec3(0.55f, 0.66f, 0.29f);
        r.crown = CrownProfile{0.68f, {0.92f, 1.0f, 0.95f, 0.78f, 0.42f}, -0.28f, 0.55f, false, 0, 0.9f};
    } else if (name == "Common Hazel") {
        r.species = "Corylus avellana"; r.form = TreeForm::Shrub; r.leafShape = LeafShape::Round;
        r.height = 5.2f; r.radius = 0.14f; r.start = 0.08f; r.spread = 0.68f; r.lift = 0.62f;
        r.branches = 14; r.forks = 6; r.bend = 0.34f; r.twist = 0.52f; r.droop = 0.18f;
        r.density = 1.35f; r.leafSize = 0.11f; r.flare = 0.15f;
        r.bark = Vec3(0.42f, 0.34f, 0.26f); r.youngBark = Vec3(0.54f, 0.46f, 0.34f);
        r.leaf = Vec3(0.22f, 0.42f, 0.15f); r.tips = Vec3(0.55f, 0.68f, 0.28f);
        r.crown = CrownProfile{0.28f, {0.94f, 1.0f, 0.93f, 0.76f, 0.36f}, 0.13f, 0.61f, false, 0, 0.3f};
    } else if (name == "Giant Sequoia") {
        r.species = "Sequoiadendron giganteum"; r.form = TreeForm::Conifer; r.leafShape = LeafShape::Scale;
        r.height = 42.0f; r.radius = 1.35f; r.start = 0.22f; r.spread = 0.19f; r.lift = 0.20f;
        r.branches = 46; r.forks = 6; r.bend = 0.045f; r.twist = 0.09f; r.droop = 0.28f;
        r.density = 1.15f; r.leafSize = 0.14f; r.flare = 0.65f; r.ridges = 1.85f;
        r.bark = Vec3(0.40f, 0.20f, 0.13f); r.youngBark = Vec3(0.50f, 0.29f, 0.19f);
        r.leaf = Vec3(0.11f, 0.25f, 0.14f); r.tips = Vec3(0.28f, 0.42f, 0.22f);
        r.crown = CrownProfile{1.0f, {0.70f, 0.92f, 0.96f, 0.68f, 0.20f}, -0.12f, 0.72f, true, 10, 0.0f};
    } else { // European Oak —— 对应 TreeGen Ct["White Oak"]
        r.species = "Quercus robur"; r.leafShape = LeafShape::Oak;
        r.height = 21.0f; r.radius = 0.72f; r.start = 0.25f; r.spread = 0.59f; r.lift = 0.64f;
        r.branches = 17; r.forks = 9; r.bend = 0.27f; r.twist = 0.68f; r.droop = 0.22f;
        r.density = 1.32f; r.leafSize = 0.201f; r.flare = 0.42f; r.ridges = 1.31f;
        r.bark = Vec3(0.42f, 0.40f, 0.35f); r.youngBark = Vec3(0.52f, 0.50f, 0.42f);
        r.leaf = Vec3(0.24f, 0.40f, 0.14f); r.tips = Vec3(0.58f, 0.70f, 0.28f);
        r.crown = CrownProfile{0.69f, {0.94f, 1.0f, 0.93f, 0.76f, 0.36f}, 0.13f, 0.61f, false, 0, 0.0f};
    }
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
        float before = heightAt(growthYears);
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
        (void)before;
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

TreeModel generateTree(const Recipe& input, float detail) {
    detail = std::clamp(detail, 0.2f, 1.5f);
    Recipe r = input;
    if (r.growth.enabled) r = modulateByGrowth(r, simulateGrowth(input));
    TreeModel model;
    model.recipe = r;
    model.bounds = Bounds{Vec3(std::numeric_limits<float>::max()), Vec3(-std::numeric_limits<float>::max())};

    Rng rng(r.seed);
    Rng rng2(r.seed + 893u);
    int noiseSeed = static_cast<int>(r.seed % 10007u);
    BuildContext ctx{r, rng, rng2, detail, noiseSeed,
                     MeshBuilder{model.wood, model.bounds}, MeshBuilder{model.foliage, model.bounds},
                     model.colliders, model.skeleton, model.branchCount, model.leafCount};
    const bool conifer = r.form == TreeForm::Conifer || r.crown.spire;
    const float width = leafShapeWidth(r.leafShape);
    const float fingers = leafShapeFingers(r.leafShape);

    // 主干，对应 TreeGen.html On = Me(Dn, En, t.radius, 36, 32, 0, ...)
    float stem = r.crown.stem;
    if (r.form == TreeForm::Shrub) stem = std::min(stem, 0.42f);
    Vec3 trunkDir(r.height * r.lean, r.height * stem, r.height * r.leanZ);
    float trunkPhase = 2.0f * kPi * rng.next();
    std::vector<Vec3> trunk = ctx.tube(Vec3(0.0f), trunkDir, r.radius, 36, 24, 0, 0.0f, 0.28f, trunkPhase);

    // 表面根系，对应 r1e 中 jn=9 的根循环
    int rootCount = std::clamp(static_cast<int>(std::round(9 * detail)), 3, 12);
    for (int e = 0; e < rootCount; ++e) {
        float ang = 2.0f * kPi * static_cast<float>(e) / static_cast<float>(rootCount) + 0.16f * ctx.y();
        float attach = 0.015f + 0.026f * rng.next();
        Vec3 start = samplePath(trunk, attach);
        float reach = r.radius * (1.72f + r.flare + rng.next() * 0.48f);
        Vec3 dir = radial(ang) * reach + Vec3(0.0f, -r.radius * 0.63f, 0.0f);
        ctx.tube(start, dir, r.radius * (0.24f + r.flare * 0.21f), 8, 8, 1, -0.06f, 0.42f, ang);
    }

    // 主枝循环，对应 r1e 中 for(e=0; e<t.branches; e++)
    int branchCount = std::max(1, static_cast<int>(std::round(r.branches * std::sqrt(detail))));
    float azOffset = 2.0f * kPi * rng.next();
    for (int e = 0; e < branchCount; ++e) {
        float i = (static_cast<float>(e) + 0.5f + 0.32f * ctx.y()) / static_cast<float>(branchCount);
        float a = static_cast<float>(e) * kGoldenAngle + azOffset + 0.44f * ctx.y();
        float f = i;
        if (r.crown.tiers > 0) {
            f = (std::floor(i * static_cast<float>(r.crown.tiers)) + 0.45f + 0.17f * ctx.y())
                / static_cast<float>(r.crown.tiers);
        }
        float attachT = r.start + (0.986f - r.start) * f;
        Vec3 F = samplePath(trunk, std::clamp(attachT, 0.0f, 1.0f));

        // 树冠包络宽度（由 CrownProfile.widths 插值 + 幂律衰减）
        float wpos = std::clamp(f, 0.0f, 1.0f) * 4.0f;
        int wi = std::min(3, static_cast<int>(wpos));
        float crownWidth = glm::mix(r.crown.widths[static_cast<size_t>(wi)],
                                    r.crown.widths[static_cast<size_t>(wi + 1)], wpos - static_cast<float>(wi));
        float I = std::pow(std::max(0.0f, 1.0f - i), conifer ? 0.82f : 0.47f) *
                  (0.84f + 0.27f * std::sin(kPi * i)) * (0.6f + 0.4f * crownWidth);
        float L = r.height * r.spread * I * (0.87f + (0.11f + 0.28f * r.irregularity) * ctx.y());
        float R = (r.height - F.y) * std::max(0.06f,
                  r.lift * (0.71f + 0.27f * i) + 0.15f * i + 0.115f * ctx.y());
        float z = std::clamp(0.33f + 0.67f * (1.0f - std::clamp(i * 1.8f - 0.54f, 0.0f, 1.0f)), 0.3f, 1.0f);
        float rb = r.radius * std::sqrt(z) * std::max(0.16f, 0.48f - 0.405f * i) * (conifer ? 0.75f : 1.0f);
        float arch = r.crown.arch * (1.0f - 0.55f * i) + 0.027f * ctx.y() - r.droop * 0.18f * i;
        Vec3 dir = radial(a) * (L * 0.77f) + Vec3(0.0f, R * 0.83f, 0.0f);
        std::vector<Vec3> primary = ctx.tube(F, dir, rb, 12, 14, 1, arch, 0.1f, a + ctx.y());
        float B = std::hypot(L, R);

        // 分叉循环，对应 r1e 中 for(n=0; n<oe; n++)
        int forks = std::max(1, static_cast<int>(std::round(r.forks * std::sqrt(detail))));
        float forkStart = conifer ? 0.30f : 0.36f;
        for (int n = 0; n < forks; ++n) {
            float l = (static_cast<float>(n) + 0.6f + 0.31f * ctx.y()) / static_cast<float>(forks);
            float S = forkStart + (1.0f - forkStart) * l;
            Vec3 C = samplePath(primary, S);
            float D = a + (n % 2 == 0 ? -1.0f : 1.0f) * (0.52f + (1.0f - l) * 0.9f + 0.37f * ctx.y());
            float baseK = std::clamp(r.height * r.spread * 0.009f + 0.047f * (1.0f - i),
                                     0.02f * r.height, B * (0.21f + 0.17f * (1.0f - l)));
            float k = baseK * (0.98f + 0.28f * ctx.y()) * (conifer ? 0.72f : 1.0f);
            Vec3 M = radial(D) * (k * 0.87f) +
                     Vec3(0.0f, k * (0.47f + r.lift * 0.55f + 0.52f * ctx.y()) * r.crown.forkLift, 0.0f);
            float P = std::min(rb * (0.46f - 0.26f * l), rb * 0.92f);
            P = std::max(0.006f, P);
            std::vector<Vec3> fork = ctx.tube(C, M, P, 6, 7, 2,
                                              conifer ? -0.10f : (-0.047f + 0.13f * ctx.y()),
                                              0.0f, D + ctx.y());

            // 分叉上的叶喷簇，对应 r1e 末段 gn 循环
            int gn = std::max(1, static_cast<int>(std::round(r.density * (conifer ? 18.0f : 13.0f))));
            for (int q = 0; q < gn; ++q) {
                float s = (static_cast<float>(q) + 0.88f + 0.115f * ctx.y()) / static_cast<float>(gn);
                Vec3 pos = samplePath(fork, std::clamp(s, 0.0f, 1.0f));
                Vec3 tan = pathTangent(fork, std::clamp(s, 0.0f, 1.0f));
                Vec3 ref = std::abs(tan.y) > 0.95f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
                Vec3 side = glm::normalize(glm::cross(tan, ref));
                float angle = D + (q % 2 == 0 ? -1.0f : 1.0f) * (1.2f + 0.95f * ctx.y());
                Vec3 leafDir = glm::normalize(radial(angle) + Vec3(0.0f, 0.35f - r.droop * 0.5f, 0.0f));
                Vec3 leafSide = glm::normalize(glm::cross(leafDir, side));
                float A = (0.029f * r.height * r.spread + 0.28f * k) * (1.0f + 0.42f * ctx.y()) *
                          (0.18f + 0.69f * (1.0f - i));
                float leafLen = (r.height / 10.0f) * r.leafSize *
                                (conifer ? (0.85f + 0.4f * ctx.y()) : (1.35f + 0.45f * ctx.y())) *
                                (A / std::max(0.05f, 0.29f * r.height * r.spread + 0.28f * k));
                leafLen = std::clamp(leafLen, 0.05f, 0.9f);
                ctx.leafCard(pos, leafDir, leafSide, leafLen, width, fingers,
                             angle + 0.5f * q, ctx.b() * 0.5f + 0.5f);
            }
        }

        // 主枝中段与枝梢的辅助叶喷，对应 gi()/ui()
        int sprayCount = std::max(0, static_cast<int>(std::round(r.density *
                          (conifer ? (r.height / 10.0f) * 14.0f : 11.0f) * (1.0f - 0.4f * i))));
        ctx.leafSpray(primary, std::min(0.85f, r.start * 0.6f), sprayCount,
                      conifer ? 0.9f : 1.15f, conifer, a);
    }

    // 树顶冠叶，避免秃顶
    if (r.density > 0.0f) {
        Vec3 apex = samplePath(trunk, 0.96f);
        int topLeaves = std::max(6, static_cast<int>(std::round(r.density * (conifer ? 36.0f : 22.0f) * detail)));
        for (int i = 0; i < topLeaves; ++i) {
            float ang = static_cast<float>(i) * kGoldenAngle;
            float tilt = conifer ? (0.35f + 0.6f * rng.next()) : (0.6f + 0.6f * rng.next());
            Vec3 dir = glm::normalize(radial(ang) * tilt + Vec3(0.0f, conifer ? 1.0f : 0.7f, 0.0f));
            Vec3 side = glm::normalize(glm::cross(dir, Vec3(0.0f, 1.0f, 0.0f)));
            float len = (r.height / 10.0f) * r.leafSize * (conifer ? 1.5f : 1.9f);
            ctx.leafCard(apex + radial(ang) * (r.radius * 0.6f * rng.next()),
                         dir, side, std::clamp(len, 0.06f, 0.7f), width, fingers, ang, rng.next());
        }
    }

    if (!(model.bounds.min.x < model.bounds.max.x)) {
        model.bounds.min = Vec3(-r.radius, 0.0f, -r.radius);
        model.bounds.max = Vec3(r.radius, r.height, r.radius);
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
        lv.model = generateTree(recipe, std::max(0.2f, detail * lv.factor));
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
    auto splat = [&](const Vec3& p, const Vec3& col, float alpha) {
        int px = static_cast<int>((p.x / (2.0f * halfW) + 0.5f) * static_cast<float>(size));
        int py = static_cast<int>((1.0f - p.y / height) * static_cast<float>(size));
        if (px < 0 || px >= size || py < 0 || py >= size) return;
        size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(size) + static_cast<size_t>(px)) * 4;
        float a = img.rgba[idx + 3] / 255.0f;
        float na = std::clamp(a + alpha * (1.0f - a), 0.0f, 1.0f);
        if (na > 1e-4f) {
            for (int c = 0; c < 3; ++c) {
                float old = img.rgba[idx + static_cast<size_t>(c)] / 255.0f;
                img.rgba[idx + static_cast<size_t>(c)] = static_cast<uint8_t>(
                    std::clamp((col[c] * alpha * (1.0f - a) + old * a) / na, 0.0f, 1.0f) * 255.0f);
            }
            img.rgba[idx + 3] = static_cast<uint8_t>(na * 255.0f);
        }
    };
    for (const auto& v : model.wood.vertices) splat(v.pos, v.color, 0.9f);
    for (const auto& v : model.foliage.vertices) splat(v.pos, v.color, 0.45f);
    // 填补 3x3 邻域避免剪影出现针孔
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
