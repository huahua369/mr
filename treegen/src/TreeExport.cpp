#include "treegen/TreeGen.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <sstream>

// Self-contained PNG encoding (the header ships its own deflate); STB_IMAGE_WRITE_STATIC
// keeps the symbols internal so linking vgui (which already embeds stb_image_write)
// cannot collide with this translation unit.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4267 4456 4457 4505 4702 4706 4996)
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace treegen {

namespace {

using json = nlohmann::json;

constexpr int kTargetArrayBuffer = 34962;
constexpr int kTargetElementArrayBuffer = 34963;
constexpr int kFilterLinear = 9729;
constexpr int kFilterLinearMipmapLinear = 9987;
constexpr int kWrapRepeat = 10497;
constexpr int kWrapClampToEdge = 33071;

float clamp01(float v) noexcept {
    if (!std::isfinite(v)) return 0.0f;
    return std::clamp(v, 0.0f, 1.0f);
}

bool encodePng(const unsigned char* rgba, int w, int h, std::vector<unsigned char>& out) {
    out.clear();
    if (!rgba || w <= 0 || h <= 0) return false;
    auto write = [](void* ctx, void* data, int size) {
        auto* dst = static_cast<std::vector<unsigned char>*>(ctx);
        const auto* src = static_cast<const unsigned char*>(data);
        dst->insert(dst->end(), src, src + size);
    };
    if (!stbi_write_png_to_func(write, &out, w, h, 4, rgba, w * 4)) return false;
    return !out.empty();
}

struct GlbBuffer {
    std::vector<uint8_t> data;
    json bufferViews = json::array();
    json accessors = json::array();

    size_t append(const void* src, size_t bytes, size_t stride = 4) {
        while (data.size() % stride != 0) data.push_back(0);
        size_t offset = data.size();
        const auto* p = static_cast<const uint8_t*>(src);
        data.insert(data.end(), p, p + bytes);
        return offset;
    }
    int addView(size_t offset, size_t length, int target = 0) {
        int id = static_cast<int>(bufferViews.size());
        json v = {{"buffer", 0}, {"byteOffset", offset}, {"byteLength", length}};
        if (target) v["target"] = target;
        bufferViews.push_back(v);
        return id;
    }
    // `components` is the number of floats per element; glTF's accessor `type` is
    // derived from it so a POSITION/NORMAL/COLOR_0 VEC3 is never declared VEC4.
    int addAccessor(const std::vector<float>& values, int components,
                    const std::array<float, 3>* min = nullptr,
                    const std::array<float, 3>* max = nullptr) {
        if (components < 1 || components > 4) throw std::runtime_error("bad accessor components");
        static constexpr const char* kType[] = {"SCALAR", "VEC2", "VEC3", "VEC4"};
        size_t offset = append(values.data(), values.size() * sizeof(float));
        int view = addView(offset, values.size() * sizeof(float), kTargetArrayBuffer);
        json a = {{"bufferView", view},
                  {"componentType", 5126},
                  {"count", values.size() / static_cast<size_t>(components)},
                  {"type", kType[components - 1]}};
        if (min && max) { a["min"] = *min; a["max"] = *max; }
        int id = static_cast<int>(accessors.size());
        accessors.push_back(a);
        return id;
    }
    int addIndices(const std::vector<uint32_t>& values) {
        while (data.size() % 4 != 0) data.push_back(0);
        size_t offset = data.size();
        const auto* p = reinterpret_cast<const uint8_t*>(values.data());
        data.insert(data.end(), p, p + values.size() * sizeof(uint32_t));
        int view = addView(offset, values.size() * sizeof(uint32_t), kTargetElementArrayBuffer);
        int id = static_cast<int>(accessors.size());
        accessors.push_back({{"bufferView", view}, {"componentType", 5125},
                             {"count", values.size()}, {"type", "SCALAR"}});
        return id;
    }
};

// glTF consumers expect unit NORMAL values; some native parts (sawn/broken
// ends) carry zero-length normals that strict loaders reject.
void unitNormal(const Vec3& n, float out[3]) noexcept {
    const float len2 = n.x * n.x + n.y * n.y + n.z * n.z;
    if (!std::isfinite(len2) || len2 < 1e-12f) {
        out[0] = 0.0f; out[1] = 1.0f; out[2] = 0.0f;
        return;
    }
    const float inv = 1.0f / std::sqrt(len2);
    out[0] = n.x * inv; out[1] = n.y * inv; out[2] = n.z * inv;
}

json buildPrimitive(GlbBuffer& buf, const Mesh& mesh, int material, bool withUv) {
    std::vector<float> pos, nor, col, uv, wind;
    pos.reserve(mesh.vertices.size() * 3);
    nor.reserve(mesh.vertices.size() * 3);
    col.reserve(mesh.vertices.size() * 3);
    if (withUv) uv.reserve(mesh.vertices.size() * 2);
    wind.reserve(mesh.vertices.size() * 4);
    std::array<float, 3> lo{1e30f, 1e30f, 1e30f};
    std::array<float, 3> hi{-1e30f, -1e30f, -1e30f};
    for (const auto& v : mesh.vertices) {
        float nrm[3];
        unitNormal(v.normal, nrm);
        pos.insert(pos.end(), {v.pos.x, v.pos.y, v.pos.z});
        for (int c = 0; c < 3; ++c) {
            lo[static_cast<size_t>(c)] = std::min(lo[static_cast<size_t>(c)], v.pos[c]);
            hi[static_cast<size_t>(c)] = std::max(hi[static_cast<size_t>(c)], v.pos[c]);
        }
        nor.insert(nor.end(), {nrm[0], nrm[1], nrm[2]});
        // glTF 2.0 requires COLOR_0 floats in [0, 1]; the forest shader's vertex
        // colours are lighting multipliers that can exceed 1 on bright bark/leaves.
        col.insert(col.end(), {clamp01(v.color.x), clamp01(v.color.y), clamp01(v.color.z)});
        if (withUv) uv.insert(uv.end(), {v.uv.x, v.uv.y});
        wind.insert(wind.end(), {v.wind.x, v.wind.y, v.wind.z, v.wind.w});
    }
    if (pos.empty()) { lo = {0, 0, 0}; hi = {0, 0, 0}; }
    int aPos = buf.addAccessor(pos, 3, &lo, &hi);
    int aNor = buf.addAccessor(nor, 3);
    int aCol = buf.addAccessor(col, 3);
    int aWind = buf.addAccessor(wind, 4);
    int aIdx = buf.addIndices(mesh.indices);
    json attributes = {{"POSITION", aPos}, {"NORMAL", aNor}, {"COLOR_0", aCol}, {"_WIND", aWind}};
    if (withUv) attributes["TEXCOORD_0"] = buf.addAccessor(uv, 2);
    return {{"attributes", attributes},
            {"indices", aIdx}, {"material", material}, {"mode", 4}};
}

} // namespace

bool exportGLB(const TreeModel& model, const std::string& path, std::string& error) {
    try {
        GlbBuffer buf;

        // One mesh per part: Wood, Foliage (leaves / plant atlas) and CutWood
        // (sawn / broken limb ends with their own ring picture) are separate
        // nodes so the tree is not drawn twice through a shared mesh. Materials
        // are only emitted for the parts that actually exist (no dangling
        // Leaves material on a flower).
        const bool hasWood = !model.wood.vertices.empty();
        const bool hasLeaf = !model.foliage.vertices.empty();
        const bool hasCut = !model.cutWood.vertices.empty();

        // Embedded textures: bark albedo tiles (REPEAT), the leaf / plant atlas
        // (CLAMP_TO_EDGE, alpha coverage drives the cutout) and the cut-end ring
        // atlas. Herbaceous plants have no bark: their stems sample the plant
        // atlas, so the atlas is embedded whenever the wood mesh needs it too.
        json images = json::array();
        json textures = json::array();
        json samplers = json::array();
        auto ensureSampler = [&](int wrap) {
            for (size_t i = 0; i < samplers.size(); ++i)
                if (samplers[i]["wrapS"].get<int>() == wrap) return static_cast<int>(i);
            samplers.push_back({{"magFilter", kFilterLinear},
                                {"minFilter", kFilterLinearMipmapLinear},
                                {"wrapS", wrap}, {"wrapT", wrap}});
            return static_cast<int>(samplers.size()) - 1;
        };
        auto embedTexture = [&](const std::vector<unsigned char>& rgba, int w, int h,
                                const char* name, int wrap) -> int {
            if (w <= 0 || h <= 0) return -1;
            const size_t need = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
            if (rgba.size() < need) return -1;
            std::vector<unsigned char> png;
            if (!encodePng(rgba.data(), w, h, png)) return -1;
            size_t offset = buf.append(png.data(), png.size());
            int view = buf.addView(offset, png.size());
            int image = static_cast<int>(images.size());
            images.push_back({{"name", name}, {"mimeType", "image/png"}, {"bufferView", view}});
            int texture = static_cast<int>(textures.size());
            textures.push_back({{"sampler", ensureSampler(wrap)}, {"source", image}});
            return texture;
        };
        const bool wantLeafTex = hasLeaf || (hasWood && model.woodUsesLeafTex);
        const bool wantBarkTex = hasWood && !model.woodUsesLeafTex;
        const int barkTexture = wantBarkTex ? embedTexture(model.barkTex, model.barkTexW, model.barkTexH,
                                                           "BarkAlbedo", kWrapRepeat) : -1;
        const int leafTexture = wantLeafTex ? embedTexture(model.leafTex, model.leafTexW, model.leafTexH,
                                                           "LeafAtlas", kWrapClampToEdge) : -1;
        const int cutTexture = hasCut ? embedTexture(model.cutTex, model.cutTexW, model.cutTexH,
                                                     "CutWoodAlbedo", kWrapClampToEdge) : -1;

        json woodMaterial = {
            {"name", model.woodUsesLeafTex ? "Stems" : "Bark"},
            {"doubleSided", true},
            {"pbrMetallicRoughness", {{"baseColorFactor", {1.0f, 1.0f, 1.0f, 1.0f}},
                                      {"metallicFactor", 0.0f},
                                      {"roughnessFactor", model.woodUsesLeafTex ? 0.86f : 0.92f}}}
        };
        const int woodTexture = model.woodUsesLeafTex ? leafTexture : barkTexture;
        if (woodTexture >= 0)
            woodMaterial["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", woodTexture}};
        json leafMaterial = {
            {"name", "Leaves"},
            {"doubleSided", true},
            {"pbrMetallicRoughness", {{"baseColorFactor", {1.0f, 1.0f, 1.0f, 1.0f}},
                                      {"metallicFactor", 0.0f}, {"roughnessFactor", 0.72f}}}
        };
        if (leafTexture >= 0) {
            leafMaterial["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", leafTexture}};
            leafMaterial["alphaMode"] = "MASK";
            leafMaterial["alphaCutoff"] = 0.5f;
        }
        json cutMaterial = {
            {"name", "CutWood"},
            {"doubleSided", true},
            {"pbrMetallicRoughness", {{"baseColorFactor", {1.0f, 1.0f, 1.0f, 1.0f}},
                                      {"metallicFactor", 0.0f}, {"roughnessFactor", 0.9f}}}
        };
        if (cutTexture >= 0)
            cutMaterial["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", cutTexture}};
        json materials = json::array();
        int woodMaterialIndex = -1, leafMaterialIndex = -1, cutMaterialIndex = -1;
        if (hasWood) {
            woodMaterialIndex = static_cast<int>(materials.size());
            materials.push_back(woodMaterial);
        }
        if (hasLeaf) {
            leafMaterialIndex = static_cast<int>(materials.size());
            materials.push_back(leafMaterial);
        }
        if (hasCut) {
            cutMaterialIndex = static_cast<int>(materials.size());
            materials.push_back(cutMaterial);
        }

        json meshes = json::array();
        int woodMesh = -1, leafMesh = -1, cutMesh = -1;
        if (hasWood) {
            woodMesh = static_cast<int>(meshes.size());
            meshes.push_back({{"name", "Wood"},
                              {"primitives", json::array({buildPrimitive(buf, model.wood, woodMaterialIndex,
                                                                         woodTexture >= 0)})}});
        }
        if (hasLeaf) {
            leafMesh = static_cast<int>(meshes.size());
            meshes.push_back({{"name", "Foliage"},
                              {"primitives", json::array({buildPrimitive(buf, model.foliage, leafMaterialIndex,
                                                                         leafTexture >= 0)})}});
        }
        if (hasCut) {
            cutMesh = static_cast<int>(meshes.size());
            meshes.push_back({{"name", "CutWood"},
                              {"primitives", json::array({buildPrimitive(buf, model.cutWood, cutMaterialIndex,
                                                                         cutTexture >= 0)})}});
        }

        json extras = {{"generator", "treegen-cpp"}, {"recipe", json::parse(recipeToJson(model.recipe))}};
        json caps = json::array();
        for (const auto& c : model.colliders) {
            caps.push_back({{"a", {c.a.x, c.a.y, c.a.z}}, {"b", {c.b.x, c.b.y, c.b.z}},
                            {"radius", c.radius}});
        }
        extras["colliders"] = caps;

        json nodes = json::array();
        json children = json::array();
        nodes.push_back({{"name", model.recipe.name}, {"extras", extras}});
        if (woodMesh >= 0) {
            children.push_back(static_cast<int>(nodes.size()));
            nodes.push_back({{"name", "Wood"}, {"mesh", woodMesh}});
        }
        if (leafMesh >= 0) {
            children.push_back(static_cast<int>(nodes.size()));
            nodes.push_back({{"name", "Foliage"}, {"mesh", leafMesh}});
        }
        if (cutMesh >= 0) {
            children.push_back(static_cast<int>(nodes.size()));
            nodes.push_back({{"name", "CutWood"}, {"mesh", cutMesh}});
        }
        if (!children.empty()) nodes[0]["children"] = children;

        json gltf = {
            {"asset", {{"version", "2.0"}, {"generator", "TreeGen C++ core"}}},
            {"scene", 0},
            {"scenes", json::array({{{"nodes", json::array({0})}}})},
            {"nodes", nodes},
            {"meshes", meshes},
            {"materials", materials},
            {"buffers", json::array({{{"byteLength", buf.data.size()}}})},
            {"bufferViews", buf.bufferViews},
            {"accessors", buf.accessors}
        };
        if (!images.empty()) gltf["images"] = images;
        if (!textures.empty()) {
            gltf["textures"] = textures;
            gltf["samplers"] = samplers;
        }

        std::vector<uint8_t> jsonBytes;
        {
            std::string s = gltf.dump();
            jsonBytes.assign(s.begin(), s.end());
            while (jsonBytes.size() % 4 != 0) jsonBytes.push_back(' ');
        }
        while (buf.data.size() % 4 != 0) buf.data.push_back(0);
        uint32_t total = 12 + 8 + static_cast<uint32_t>(jsonBytes.size()) +
                         8 + static_cast<uint32_t>(buf.data.size());
        std::ofstream out(path, std::ios::binary);
        if (!out) { error = "无法打开输出文件: " + path; return false; }
        auto write32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        write32(0x46546C67u); // 'glTF'
        write32(2);
        write32(total);
        write32(static_cast<uint32_t>(jsonBytes.size()));
        write32(0x4E4F534Au); // 'JSON'
        out.write(reinterpret_cast<const char*>(jsonBytes.data()), static_cast<std::streamsize>(jsonBytes.size()));
        write32(static_cast<uint32_t>(buf.data.size()));
        write32(0x004E4942u); // 'BIN\0'
        out.write(reinterpret_cast<const char*>(buf.data.data()), static_cast<std::streamsize>(buf.data.size()));
        return out.good();
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

} // namespace treegen
