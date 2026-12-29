#include "treegen/TreeGen.h"

#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace treegen {

namespace {

using json = nlohmann::json;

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
    int addView(size_t offset, size_t length, int target) {
        int id = static_cast<int>(bufferViews.size());
        json v = {{"buffer", 0}, {"byteOffset", offset}, {"byteLength", length}};
        if (target) v["target"] = target;
        bufferViews.push_back(v);
        return id;
    }
    int addAccessor(const std::vector<float>& values, int type, int components,
                    const std::array<float, 3>* min = nullptr,
                    const std::array<float, 3>* max = nullptr) {
        size_t offset = append(values.data(), values.size() * sizeof(float));
        int view = addView(offset, values.size() * sizeof(float), 34962);
        static constexpr const char* kType[] = {"SCALAR", "VEC2", "VEC3", "VEC4"};
        json a = {{"bufferView", view}, {"componentType", 5126}, {"count", values.size() / static_cast<size_t>(components)},
                  {"type", kType[type]}};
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
        int view = addView(offset, values.size() * sizeof(uint32_t), 34963);
        int id = static_cast<int>(accessors.size());
        accessors.push_back({{"bufferView", view}, {"componentType", 5125},
                             {"count", values.size()}, {"type", "SCALAR"}});
        return id;
    }
};

json buildPrimitive(GlbBuffer& buf, const Mesh& mesh) {
    std::vector<float> pos, nor, col, uv, wind;
    pos.reserve(mesh.vertices.size() * 3);
    nor.reserve(mesh.vertices.size() * 3);
    col.reserve(mesh.vertices.size() * 3);
    uv.reserve(mesh.vertices.size() * 2);
    wind.reserve(mesh.vertices.size() * 4);
    std::array<float, 3> lo{1e30f, 1e30f, 1e30f};
    std::array<float, 3> hi{-1e30f, -1e30f, -1e30f};
    for (const auto& v : mesh.vertices) {
        pos.insert(pos.end(), {v.pos.x, v.pos.y, v.pos.z});
        for (int c = 0; c < 3; ++c) {
            lo[static_cast<size_t>(c)] = std::min(lo[static_cast<size_t>(c)], v.pos[c]);
            hi[static_cast<size_t>(c)] = std::max(hi[static_cast<size_t>(c)], v.pos[c]);
        }
        nor.insert(nor.end(), {v.normal.x, v.normal.y, v.normal.z});
        col.insert(col.end(), {v.color.x, v.color.y, v.color.z});
        uv.insert(uv.end(), {v.uv.x, v.uv.y});
        wind.insert(wind.end(), {v.wind.x, v.wind.y, v.wind.z, v.wind.w});
    }
    if (pos.empty()) { lo = {0, 0, 0}; hi = {0, 0, 0}; }
    int aPos = buf.addAccessor(pos, 3, 3, &lo, &hi);
    int aNor = buf.addAccessor(nor, 3, 3);
    int aCol = buf.addAccessor(col, 3, 3);
    int aUv = buf.addAccessor(uv, 1, 2);
    int aWind = buf.addAccessor(wind, 3, 4);
    int aIdx = buf.addIndices(mesh.indices);
    return {{"attributes", {{"POSITION", aPos}, {"NORMAL", aNor}, {"COLOR_0", aCol},
                            {"TEXCOORD_0", aUv}, {"_WIND", aWind}}},
            {"indices", aIdx}, {"mode", 4}};
}

} // namespace

bool exportGLB(const TreeModel& model, const std::string& path, std::string& error) {
    try {
        GlbBuffer buf;
        json primitives = json::array();
        if (!model.wood.vertices.empty()) {
            json p = buildPrimitive(buf, model.wood);
            p["material"] = 0;
            primitives.push_back(p);
        }
        if (!model.foliage.vertices.empty()) {
            json p = buildPrimitive(buf, model.foliage);
            p["material"] = 1;
            primitives.push_back(p);
        }
        json extras = {{"generator", "treegen-cpp"}, {"recipe", json::parse(recipeToJson(model.recipe))}};
        json caps = json::array();
        for (const auto& c : model.colliders) {
            caps.push_back({{"a", {c.a.x, c.a.y, c.a.z}}, {"b", {c.b.x, c.b.y, c.b.z}},
                            {"radius", c.radius}});
        }
        extras["colliders"] = caps;

        json gltf = {
            {"asset", {{"version", "2.0"}, {"generator", "TreeGen C++ core"}}},
            {"scene", 0},
            {"scenes", json::array({{{"nodes", json::array({0})}}})},
            {"nodes", json::array({
                {{"name", model.recipe.name}, {"children", json::array({1, 2})}, {"extras", extras}},
                {{"name", "Wood"}, {"mesh", 0}},
                {{"name", "Foliage"}, {"mesh", 0}}
            })},
            {"meshes", json::array({{{"name", model.recipe.name}, {"primitives", primitives}}})},
            {"materials", json::array({
                {{"name", "Bark"}, {"pbrMetallicRoughness", {{"baseColorFactor", {1, 1, 1, 1}},
                  {"metallicFactor", 0.0f}, {"roughnessFactor", 0.92f}}}},
                {{"name", "Leaves"}, {"doubleSided", true},
                 {"pbrMetallicRoughness", {{"baseColorFactor", {1, 1, 1, 1}},
                  {"metallicFactor", 0.0f}, {"roughnessFactor", 0.72f}}}}
            })},
            {"buffers", json::array({{{"byteLength", buf.data.size()}}})},
            {"bufferViews", buf.bufferViews},
            {"accessors", buf.accessors}
        };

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

bool exportOBJ(const TreeModel& model, const std::string& path, std::string& error) {
    std::ofstream out(path);
    if (!out) { error = "无法打开输出文件: " + path; return false; }
    std::string mtlPath = path.substr(0, path.size() >= 4 && path.compare(path.size() - 4, 4, ".obj") == 0
                                           ? path.size() - 4 : path.size()) + ".mtl";
    std::string mtlName = mtlPath.find_last_of("/\\") != std::string::npos
                              ? mtlPath.substr(mtlPath.find_last_of("/\\") + 1) : mtlPath;
    out << "# TreeGen C++ export\nmtllib " << mtlName << "\n";
    uint32_t offset = 1;
    auto writeMesh = [&](const Mesh& mesh, const char* mat) {
        if (mesh.vertices.empty()) return;
        out << "o " << mat << "\nusemtl " << mat << "\n";
        for (const auto& v : mesh.vertices) {
            out << "v " << v.pos.x << ' ' << v.pos.y << ' ' << v.pos.z << ' '
                << v.color.x << ' ' << v.color.y << ' ' << v.color.z << '\n';
        }
        for (const auto& v : mesh.vertices) out << "vt " << v.uv.x << ' ' << v.uv.y << '\n';
        for (const auto& v : mesh.vertices) out << "vn " << v.normal.x << ' ' << v.normal.y << ' ' << v.normal.z << '\n';
        for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            uint32_t a = mesh.indices[i] + offset, b = mesh.indices[i + 1] + offset, c = mesh.indices[i + 2] + offset;
            out << "f " << a << '/' << a << '/' << a << ' ' << b << '/' << b << '/' << b
                << ' ' << c << '/' << c << '/' << c << '\n';
        }
        offset += static_cast<uint32_t>(mesh.vertices.size());
    };
    writeMesh(model.wood, "Bark");
    writeMesh(model.foliage, "Leaves");
    std::ofstream mtl(mtlPath);
    if (mtl) {
        mtl << "newmtl Bark\nKd 1 1 1\nNs 24\nd 1\nillum 2\n";
        mtl << "newmtl Leaves\nKd 1 1 1\nNs 32\nd 1\nillum 2\n";
    }
    return out.good();
}

} // namespace treegen
