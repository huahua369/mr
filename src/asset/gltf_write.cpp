// glTF 2.0 writer (v1.4) — implementation. See the header for the surface
// contract and the v1 omissions.

#include "asset/gltf_write.h"

#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>

namespace mr::asset {
namespace {

using json = nlohmann::json;

constexpr std::uint32_t kModeTriangles = 4;

std::string stemOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of("/\\");
    const std::size_t dot = path.find_last_of('.');
    return dot != std::string::npos && (slash == std::string::npos || dot > slash)
        ? path.substr(slash + 1, dot - slash - 1)
        : path.substr(slash + 1);
}

// ---- .bin 累积器：chunk 顺序拼接，4 字节对齐，逐 chunk 记 bufferView ----

struct BufferBuilder
{
    std::vector<char> data;
    json views = json::array();

    std::uint32_t addView(const void* bytes, std::size_t size)
    {
        while (data.size() % 4 != 0)
            data.push_back('\0');
        const std::uint32_t offset = static_cast<std::uint32_t>(data.size());
        const char* src = static_cast<const char*>(bytes);
        data.insert(data.end(), src, src + size);
        views.push_back(json{{"buffer", 0}, {"byteOffset", offset},
            {"byteLength", size}});
        return static_cast<std::uint32_t>(views.size() - 1);
    }
};

// 访问器构造：从元素序列打包进 buffer，登记 accessor。
struct Accessors
{
    BufferBuilder& buffer;
    json accessors = json::array();

    explicit Accessors(BufferBuilder& b)
        : buffer(b)
    {
    }

    std::uint32_t addScalarInt(const std::uint32_t* values, std::size_t count)
    {
        const std::uint32_t view = buffer.addView(values, count * sizeof(std::uint32_t));
        accessors.push_back(json{{"bufferView", view}, {"componentType", 5125},
            {"count", count}, {"type", "SCALAR"}});
        return static_cast<std::uint32_t>(accessors.size() - 1);
    }

    std::uint32_t addVec(const float* values, std::size_t count, int components)
    {
        const std::size_t bytes = count * components * sizeof(float);
        const std::uint32_t view = buffer.addView(values, bytes);
        const char* type = components == 2 ? "VEC2"
            : components == 3 ? "VEC3"
            : components == 4 ? "VEC4"
            : "SCALAR";
        json accessor{{"bufferView", view}, {"componentType", 5126},
            {"count", count}, {"type", type}};
        // POSITION 与 COLOR_0 需要包围盒（glTF 2.0 规范要求）。
        if (components == 3)
        {
            float minX = values[0], minY = values[1], minZ = values[2];
            float maxX = minX, maxY = minY, maxZ = minZ;
            for (std::size_t i = 1; i < count; ++i)
            {
                minX = std::min(minX, values[i * 3]);
                maxX = std::max(maxX, values[i * 3]);
                minY = std::min(minY, values[i * 3 + 1]);
                maxY = std::max(maxY, values[i * 3 + 1]);
                minZ = std::min(minZ, values[i * 3 + 2]);
                maxZ = std::max(maxZ, values[i * 3 + 2]);
            }
            accessor["min"] = {minX, minY, minZ};
            accessor["max"] = {maxX, maxY, maxZ};
        }
        accessors.push_back(std::move(accessor));
        return static_cast<std::uint32_t>(accessors.size() - 1);
    }

    std::uint32_t addScalarFloat(const float* values, std::size_t count)
    {
        const std::uint32_t view = buffer.addView(values, count * sizeof(float));
        accessors.push_back(json{{"bufferView", view}, {"componentType", 5126},
            {"count", count}, {"type", "SCALAR"}});
        return static_cast<std::uint32_t>(accessors.size() - 1);
    }

    std::uint32_t addMat4(const float* values, std::size_t count)
    {
        const std::uint32_t view = buffer.addView(values, count * 16 * sizeof(float));
        accessors.push_back(json{{"bufferView", view}, {"componentType", 5126},
            {"count", count}, {"type", "MAT4"}});
        return static_cast<std::uint32_t>(accessors.size() - 1);
    }
};

bool isNonZero(const glm::vec4& v)
{
    return std::fabs(v.x) + std::fabs(v.y) + std::fabs(v.z) + std::fabs(v.w) > 1e-6f;
}

bool isNonWhite(const glm::vec4& v)
{
    return std::fabs(v.x - 1.0f) + std::fabs(v.y - 1.0f) + std::fabs(v.z - 1.0f)
        + std::fabs(v.w - 1.0f) > 1e-6f;
}

// 相对 URI：从 gltf 所在目录指回图像源文件（sourceKey 是归一化绝对路径）。
std::string relativeUri(const std::string& sourceKey, const std::string& gltfDir)
{
    std::error_code ec;
    const std::filesystem::path relative = std::filesystem::relative(
        std::filesystem::path(sourceKey), std::filesystem::path(gltfDir), ec);
    if (ec || relative.empty())
        return sourceKey;
    // Windows 反斜杠 → glTF 要求的正斜杠 URI。
    std::string uri = relative.generic_string();
    return uri;
}

std::string textureUri(const std::string& sourceKey)
{
    // .ktx2 源以 KHR_texture_basisu 引用原文件；其余按普通 URI。
    return sourceKey;
}

} // namespace

bool writeGltf(const Scene& scene, const std::string& gltfPath, std::string& error)
{
    if (scene.nodes.empty())
    {
        error = "the scene is empty.";
        return false;
    }

    const std::filesystem::path gltfFile(gltfPath);
    const std::string gltfDir = gltfFile.parent_path().generic_string();
    const std::string binName = stemOf(gltfPath) + ".bin";
    const std::string binPath = gltfDir.empty()
        ? binName
        : gltfDir + "/" + binName;

    BufferBuilder buffer;
    Accessors accessors(buffer);
    json images = json::array();
    json textures = json::array();
    json samplers = json::array();
    json meshes = json::array();
    json materials = json::array();
    json nodes = json::array();
    json scenesArray = json::array();
    std::set<std::string> extensionsUsed;

    // 节点索引 → 导出节点索引（墓碑/离场节点不导出，映射为 -1）。
    std::vector<int> nodeMap(scene.nodes.size(), -1);
    int nextExportNode = 0;
    for (std::size_t i = 0; i < scene.nodes.size(); ++i)
        if (scene.nodes[i].inScene)
            nodeMap[i] = nextExportNode++;

    // ---- 图像 / 采样器 / 纹理（外部源 → URI；内嵌源跳过）-----------------
    // imageIndex → 导出 image 索引；未导出 = -1。
    std::vector<int> imageMap(scene.images.size(), -1);
    for (std::size_t i = 0; i < scene.images.size(); ++i)
    {
        const ImageData& image = scene.images[i];
        const std::string& key = image.sourceKey;
        if (key.find('#') != std::string::npos)
            continue; // 内嵌 GLB 图像 / 数据 URI：v1 不导出
        const bool ktx2 = key.size() >= 5
            && key.compare(key.size() - 5, 5, ".ktx2") == 0;
        json entry;
        entry["uri"] = relativeUri(key, gltfDir);
        images.push_back(std::move(entry));
        imageMap[i] = static_cast<int>(images.size() - 1);
        if (ktx2)
            extensionsUsed.insert("KHR_texture_basisu");
    }
    for (std::size_t i = 0; i < scene.samplers.size(); ++i)
    {
        const SamplerDesc& sampler = scene.samplers[i];
        json entry;
        // -1 = 未指定 → 写规范默认值。
        entry["magFilter"] = sampler.magFilter >= 0 ? sampler.magFilter : 9729;
        entry["minFilter"] = sampler.minFilter >= 0 ? sampler.minFilter : 9987;
        entry["wrapS"] = sampler.wrapS;
        entry["wrapT"] = sampler.wrapT;
        samplers.push_back(std::move(entry));
    }

    // 材质纹理槽 → glTF 槽（1:1 映射表）。返回纹理索引或 -1。
    auto textureIndex = [&](const TextureRef& ref) -> int
    {
        if (ref.image < 0 || ref.image >= static_cast<int>(imageMap.size())
            || imageMap[std::size_t(ref.image)] < 0)
            return -1;
        const int imageIndex = imageMap[std::size_t(ref.image)];
        int samplerIndex = -1;
        if (ref.sampler >= 0 && ref.sampler < static_cast<int>(scene.samplers.size()))
            samplerIndex = ref.sampler;
        json texture;
        texture["source"] = imageIndex;
        if (samplerIndex >= 0)
            texture["sampler"] = samplerIndex;
        const bool transformIdentity = std::fabs(ref.transform.offset.x) < 1e-6f
            && std::fabs(ref.transform.offset.y) < 1e-6f
            && std::fabs(ref.transform.scale.x - 1.0f) < 1e-6f
            && std::fabs(ref.transform.scale.y - 1.0f) < 1e-6f
            && std::fabs(ref.transform.rotation) < 1e-6f;
        if (ref.hasTransform && !transformIdentity)
        {
            json transform{{"scale", {ref.transform.scale.x, ref.transform.scale.y}},
                {"rotation", ref.transform.rotation}};
            if (ref.transform.offset.x != 0.0f || ref.transform.offset.y != 0.0f)
                transform["offset"] = {ref.transform.offset.x, ref.transform.offset.y};
            texture["extensions"] = json{{"KHR_texture_transform", transform}};
            extensionsUsed.insert("KHR_texture_transform");
        }
        textures.push_back(std::move(texture));
        return static_cast<int>(textures.size() - 1);
    };

    // 未登记的采样器（场景用了但表为空的防御分支）按规范默认补一个。
    auto ensureSampler = [&](const SamplerDesc& desc) -> int
    {
        json entry;
        entry["magFilter"] = desc.magFilter >= 0 ? desc.magFilter : 9729;
        entry["minFilter"] = desc.minFilter >= 0 ? desc.minFilter : 9987;
        entry["wrapS"] = desc.wrapS;
        entry["wrapT"] = desc.wrapT;
        samplers.push_back(std::move(entry));
        return static_cast<int>(samplers.size() - 1);
    };

    // ---- 材质 -----------------------------------------------------------
    for (const Material& material : scene.materials)
    {
        json entry;
        if (!material.name.empty())
            entry["name"] = material.name;

        json pbr;
        pbr["baseColorFactor"] = {material.baseColorFactor.x, material.baseColorFactor.y,
            material.baseColorFactor.z, material.baseColorFactor.w};
        pbr["metallicFactor"] = material.metallicFactor;
        pbr["roughnessFactor"] = material.roughnessFactor;
        if (material.baseColorTexture.image >= 0)
        {
            const int texture = textureIndex(material.baseColorTexture);
            if (texture >= 0)
                pbr["baseColorTexture"] = json{{"index", texture}};
        }
        if (material.metallicRoughnessTexture.image >= 0)
        {
            const int texture = textureIndex(material.metallicRoughnessTexture);
            if (texture >= 0)
                pbr["metallicRoughnessTexture"] = json{{"index", texture}};
        }
        entry["pbrMetallicRoughness"] = std::move(pbr);

        if (material.normalTexture.image >= 0)
        {
            const int texture = textureIndex(material.normalTexture);
            if (texture >= 0)
            {
                json normal{{"index", texture}, {"scale", material.normalScale}};
                entry["normalTexture"] = std::move(normal);
            }
        }
        if (material.occlusionTexture.image >= 0)
        {
            const int texture = textureIndex(material.occlusionTexture);
            if (texture >= 0)
                entry["occlusionTexture"] = json{{"index", texture},
                    {"strength", material.occlusionStrength}};
        }
        entry["emissiveFactor"] = {material.emissiveFactor.x, material.emissiveFactor.y,
            material.emissiveFactor.z};
        if (material.emissiveTexture.image >= 0)
        {
            const int texture = textureIndex(material.emissiveTexture);
            if (texture >= 0)
                entry["emissiveTexture"] = json{{"index", texture}};
        }
        entry["doubleSided"] = material.doubleSided;
        entry["alphaMode"] = material.alphaMode == AlphaMode::Mask ? "MASK"
            : material.alphaMode == AlphaMode::Blend ? "BLEND"
            : "OPAQUE";
        if (material.alphaMode == AlphaMode::Mask)
            entry["alphaCutoff"] = material.alphaCutoff;

        json extensions = json::object();
        if (material.unlit)
        {
            extensions["KHR_materials_unlit"] = json::object();
            extensionsUsed.insert("KHR_materials_unlit");
        }
        if (material.hasIor)
        {
            extensions["KHR_materials_ior"] = json{{"ior", material.ior}};
            extensionsUsed.insert("KHR_materials_ior");
        }
        if (material.hasSpecular)
        {
            json specular{{"specularFactor", material.specularFactor}};
            specular["specularColorFactor"] = {material.specularColorFactor.x,
                material.specularColorFactor.y, material.specularColorFactor.z};
            extensions["KHR_materials_specular"] = std::move(specular);
            extensionsUsed.insert("KHR_materials_specular");
        }
        if (material.hasClearcoat)
        {
            json clearcoat{{"clearcoatFactor", material.clearcoatFactor},
                {"clearcoatRoughnessFactor", material.clearcoatRoughnessFactor}};
            extensions["KHR_materials_clearcoat"] = std::move(clearcoat);
            extensionsUsed.insert("KHR_materials_clearcoat");
        }
        if (material.hasSheen)
        {
            json sheen{{"sheenColorFactor", {material.sheenColorFactor.x,
                material.sheenColorFactor.y, material.sheenColorFactor.z}},
                {"sheenRoughnessFactor", material.sheenRoughnessFactor}};
            extensions["KHR_materials_sheen"] = std::move(sheen);
            extensionsUsed.insert("KHR_materials_sheen");
        }
        if (material.hasAnisotropy)
        {
            json anisotropy{{"anisotropyStrength", material.anisotropyStrength},
                {"anisotropyRotation", material.anisotropyRotation}};
            extensions["KHR_materials_anisotropy"] = std::move(anisotropy);
            extensionsUsed.insert("KHR_materials_anisotropy");
        }
        if (material.hasIridescence)
        {
            json iridescence{{"iridescenceFactor", material.iridescenceFactor},
                {"iridescenceIor", material.iridescenceIor},
                {"iridescenceThicknessMinimum", material.iridescenceThicknessMinimum},
                {"iridescenceThicknessMaximum", material.iridescenceThicknessMaximum}};
            extensions["KHR_materials_iridescence"] = std::move(iridescence);
            extensionsUsed.insert("KHR_materials_iridescence");
        }
        if (material.hasTransmission)
        {
            json transmission{{"transmissionFactor", material.transmissionFactor}};
            extensions["KHR_materials_transmission"] = std::move(transmission);
            extensionsUsed.insert("KHR_materials_transmission");
        }
        if (material.hasVolume)
        {
            json volume{{"thicknessFactor", material.thicknessFactor},
                {"attenuationColor", {material.attenuationColor.x,
                    material.attenuationColor.y, material.attenuationColor.z}}};
            if (std::isfinite(material.attenuationDistance))
                volume["attenuationDistance"] = material.attenuationDistance;
            extensions["KHR_materials_volume"] = std::move(volume);
            extensionsUsed.insert("KHR_materials_volume");
        }
        if (material.hasDispersion)
        {
            extensions["KHR_materials_dispersion"] = json{{"dispersion",
                material.dispersion}};
            extensionsUsed.insert("KHR_materials_dispersion");
        }
        if (material.hasDiffuseTransmission)
        {
            json diffuse{{"diffuseTransmissionFactor", material.diffuseTransmissionFactor}};
            diffuse["diffuseTransmissionColorFactor"] = {
                material.diffuseTransmissionColorFactor.x,
                material.diffuseTransmissionColorFactor.y,
                material.diffuseTransmissionColorFactor.z};
            extensions["KHR_materials_diffuse_transmission"] = std::move(diffuse);
            extensionsUsed.insert("KHR_materials_diffuse_transmission");
        }
        // emissiveStrength 是 KHR_materials_emissive_strength（M8-era 导入读它）。
        extensions["KHR_materials_emissive_strength"] = json{
            {"emissiveStrength", material.emissiveStrength}};
        extensionsUsed.insert("KHR_materials_emissive_strength");

        // 纹理槽（22 槽中 glTF 1:1 的部分）：有变换/引用才写。
        auto slotTexture = [&](const TextureRef& ref, const char* slotName,
            json& target)
        {
            if (ref.image < 0)
                return;
            const int texture = textureIndex(ref);
            if (texture < 0)
                return;
            target[slotName] = json{{"index", texture}};
        };
        slotTexture(material.specularTexture, "specularTexture", extensions["KHR_materials_specular"]);
        slotTexture(material.specularColorTexture, "specularColorTexture", extensions["KHR_materials_specular"]);
        slotTexture(material.clearcoatTexture, "clearcoatTexture", extensions["KHR_materials_clearcoat"]);
        slotTexture(material.clearcoatRoughnessTexture, "clearcoatRoughnessTexture", extensions["KHR_materials_clearcoat"]);
        slotTexture(material.clearcoatNormalTexture, "clearcoatNormalTexture", extensions["KHR_materials_clearcoat"]);
        slotTexture(material.sheenColorTexture, "sheenColorTexture", extensions["KHR_materials_sheen"]);
        slotTexture(material.sheenRoughnessTexture, "sheenRoughnessTexture", extensions["KHR_materials_sheen"]);
        slotTexture(material.anisotropyTexture, "anisotropyTexture", extensions["KHR_materials_anisotropy"]);
        slotTexture(material.iridescenceTexture, "iridescenceTexture", extensions["KHR_materials_iridescence"]);
        slotTexture(material.iridescenceThicknessTexture, "iridescenceThicknessTexture", extensions["KHR_materials_iridescence"]);
        slotTexture(material.transmissionTexture, "transmissionTexture", extensions["KHR_materials_transmission"]);
        slotTexture(material.thicknessTexture, "thicknessTexture", extensions["KHR_materials_volume"]);
        slotTexture(material.diffuseTransmissionTexture, "diffuseTransmissionTexture", extensions["KHR_materials_diffuse_transmission"]);
        slotTexture(material.diffuseTransmissionColorTexture, "diffuseTransmissionColorTexture", extensions["KHR_materials_diffuse_transmission"]);
        slotTexture(material.emissiveTexture, "emissiveTexture", entry);
        slotTexture(material.baseColorTexture, "baseColorTexture", entry["pbrMetallicRoughness"]);
        slotTexture(material.metallicRoughnessTexture, "metallicRoughnessTexture", entry["pbrMetallicRoughness"]);
        slotTexture(material.normalTexture, "normalTexture", entry);
        slotTexture(material.occlusionTexture, "occlusionTexture", entry);

        if (!extensions.empty())
            entry["extensions"] = std::move(extensions);
        materials.push_back(std::move(entry));
    }

    // ---- mesh：图元按 node 聚合 -----------------------------------------
    // 每 primitive 独立访问器（v1 不做去重/共享）。
    std::map<int, std::vector<std::size_t>> primitivesByNode;
    for (std::size_t i = 0; i < scene.primitives.size(); ++i)
    {
        const Primitive& primitive = scene.primitives[i];
        if (!primitive.enabled || primitive.node < 0
            || (primitive.lod >= 0 && primitive.lodLevel != 0))
            continue;
        primitivesByNode[primitive.node].push_back(i);
    }

    std::map<int, int> nodeMesh;
    std::vector<std::uint32_t> rebase;
    for (const auto& [nodeIndex, primitiveIndices] : primitivesByNode)
    {
        json primitives = json::array();
        for (std::size_t primitiveIndex : primitiveIndices)
        {
            const Primitive& primitive = scene.primitives[primitiveIndex];
            const std::size_t vertexBase = primitive.baseVertex;
            const std::size_t vertexCount = primitive.vertexCount;
            if (vertexCount == 0 || primitive.indexCount == 0)
                continue;

            std::vector<glm::vec3> positions(vertexCount);
            std::vector<glm::vec2> uvs(vertexCount);
            std::vector<glm::vec3> normals(vertexCount);
            std::vector<glm::vec4> tangents(vertexCount);
            std::vector<glm::vec4> colors(vertexCount);
            bool hasUv = false, hasNormal = false, hasTangent = false,
                hasColor = false;
            for (std::size_t v = 0; v < vertexCount; ++v)
            {
                const Vertex& vertex = scene.vertices[vertexBase + v];
                positions[v] = vertex.position;
                uvs[v] = vertex.uv;
                normals[v] = vertex.normal;
                tangents[v] = vertex.tangent;
                colors[v] = vertex.color;
                hasUv = hasUv || vertex.uv.x != 0.0f || vertex.uv.y != 0.0f;
                hasNormal = hasNormal || vertex.normal.x != 0.0f
                    || vertex.normal.y != 0.0f || vertex.normal.z != 0.0f;
                hasTangent = hasTangent || isNonZero(vertex.tangent);
                hasColor = hasColor || isNonWhite(vertex.color);
            }

            json attributes{{"POSITION",
                accessors.addVec(&positions[0].x, vertexCount, 3)}};
            if (hasNormal)
                attributes["NORMAL"] = accessors.addVec(&normals[0].x, vertexCount, 3);
            if (hasUv)
                attributes["TEXCOORD_0"] = accessors.addVec(&uvs[0].x, vertexCount, 2);
            if (hasTangent)
                attributes["TANGENT"] = accessors.addVec(&tangents[0].x, vertexCount, 4);
            if (hasColor)
                attributes["COLOR_0"] = accessors.addVec(&colors[0].x, vertexCount, 4);

            // scene.indices 是全局顶点空间（含 baseVertex 偏移）——导出切片
            // 按本图元的 baseVertex 重定基，重导入时 baseVertex=0 恰好还原。
            rebase.resize(primitive.indexCount);
            for (std::uint32_t i = 0; i < primitive.indexCount; ++i)
                rebase[i] = scene.indices[primitive.firstIndex + i]
                    - primitive.baseVertex;
            json primitiveJson{{"attributes", std::move(attributes)},
                {"indices", accessors.addScalarInt(rebase.data(), rebase.size())},
                {"mode", kModeTriangles}};
            if (primitive.material < scene.materials.size())
                primitiveJson["material"] = primitive.material;
            primitives.push_back(std::move(primitiveJson));
        }
        if (primitives.empty())
            continue;
        const int meshIndex = static_cast<int>(meshes.size());
        meshes.push_back(json{{"primitives", std::move(primitives)}});
        nodeMesh[nodeIndex] = meshIndex;
    }

    // ---- 节点（in-scene；TRS 或 matrix）---------------------------------
    for (std::size_t i = 0; i < scene.nodes.size(); ++i)
    {
        const int exportIndex = nodeMap[i];
        if (exportIndex < 0)
            continue;
        const SceneNode& node = scene.nodes[i];
        json entry;
        if (!node.name.empty())
            entry["name"] = node.name;
        if (node.hasMatrix)
        {
            json matrix = json::array();
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    matrix.push_back(node.localMatrix[c][r]);
            entry["matrix"] = std::move(matrix);
        }
        else
        {
            entry["translation"] = {node.translation.x, node.translation.y,
                node.translation.z};
            entry["rotation"] = {node.rotation.x, node.rotation.y, node.rotation.z,
                node.rotation.w};
            entry["scale"] = {node.scale.x, node.scale.y, node.scale.z};
        }
        if (const auto mesh = nodeMesh.find(int(i)); mesh != nodeMesh.end())
            entry["mesh"] = mesh->second;
        if (node.parent >= 0 && nodeMap[std::size_t(node.parent)] >= 0)
        {
            // children 在父节点上登记（导出索引 = 父导出索引）。
            const int parentExport = nodeMap[std::size_t(node.parent)];
            nodes[parentExport]["children"].push_back(exportIndex);
        }
        nodes.push_back(std::move(entry));
    }

    // ---- 场景根（parent 无效或父不在场景的 in-scene 节点）----------------
    json roots = json::array();
    for (std::size_t i = 0; i < scene.nodes.size(); ++i)
    {
        const SceneNode& node = scene.nodes[i];
        if (!node.inScene)
            continue;
        const bool root = node.parent < 0
            || nodeMap[std::size_t(node.parent)] < 0;
        if (root && nodeMap[i] >= 0)
            roots.push_back(nodeMap[i]);
    }
    scenesArray.push_back(json{{"nodes", std::move(roots)}});

    // ---- KHR_lights_punctual ---------------------------------------------
    json lightsJson = json::array();
    if (!scene.lights.empty())
    {
        for (const PunctualLight& light : scene.lights)
        {
            json entry{{"color", {light.color.x, light.color.y, light.color.z}},
                {"intensity", light.intensity}};
            if (light.range > 0.0f)
                entry["range"] = light.range;
            const char* type = light.type == LightType::Directional ? "directional"
                : light.type == LightType::Point ? "point"
                : "spot";
            entry["type"] = type;
            if (light.type == LightType::Spot)
            {
                // 锥角是余弦（写时 acos 还原），inner >= outer + 1e-4 钳制。
                const float outer = std::acos(std::clamp(light.outerConeCos, 0.0f, 1.0f));
                const float inner = std::max(
                    std::acos(std::clamp(light.innerConeCos, 0.0f, 1.0f)),
                    outer + 1.0e-4f);
                entry["spot"] = json{{"innerConeAngle", inner},
                    {"outerConeAngle", std::max(outer, 1.0e-4f)}};
            }
            if (light.node >= 0 && nodeMap[std::size_t(light.node)] >= 0)
                entry["node"] = nodeMap[std::size_t(light.node)];
            lightsJson.push_back(std::move(entry));
        }
    }

    // ---- 动画（M20-02：v1.4 缺口补齐）------------------------------------
    // channels 按 scene 节点序写出（nodeMap 映射，出场景的节点整条跳过）；
    // CUBICSPLINE 的 values 已按 (in-tangent, value, out-tangent) 三元组存
    // 放，与 glTF 输出 accessor 的 3×key 布局一致，直接倾倒。平移/缩放取
    // vec4 的 xyz 重打包，旋转四元数按 (x,y,z,w) 直出，weights 走 scalars。
    json animations = json::array();
    for (const Animation& animation : scene.animations)
    {
        json animSamplers = json::array();
        json animChannels = json::array();
        for (const AnimationChannel& channel : animation.channels)
        {
            if (channel.node < 0
                || std::size_t(channel.node) >= nodeMap.size()
                || nodeMap[std::size_t(channel.node)] < 0
                || channel.sampler.times.empty())
                continue;
            const AnimationSampler& sampler = channel.sampler;
            const std::uint32_t input = accessors.addScalarFloat(
                sampler.times.data(), sampler.times.size());
            std::uint32_t output = 0;
            const char* path = nullptr;
            if (channel.path == AnimationPath::Translation
                || channel.path == AnimationPath::Scale)
            {
                std::vector<float> xyz(sampler.values.size() * 3);
                for (std::size_t k = 0; k < sampler.values.size(); ++k)
                {
                    xyz[k * 3] = sampler.values[k].x;
                    xyz[k * 3 + 1] = sampler.values[k].y;
                    xyz[k * 3 + 2] = sampler.values[k].z;
                }
                output = accessors.addVec(xyz.data(), sampler.values.size(), 3);
                path = channel.path == AnimationPath::Translation
                    ? "translation" : "scale";
            }
            else if (channel.path == AnimationPath::Rotation)
            {
                output = accessors.addVec(&sampler.values[0].x,
                    sampler.values.size(), 4);
                path = "rotation";
            }
            else
            {
                output = accessors.addScalarFloat(sampler.scalars.data(),
                    sampler.scalars.size());
                path = "weights";
            }
            const char* interpolation =
                sampler.interpolation == AnimationInterpolation::Step ? "STEP"
                : sampler.interpolation == AnimationInterpolation::CubicSpline
                    ? "CUBICSPLINE" : "LINEAR";
            const std::uint32_t samplerIndex =
                static_cast<std::uint32_t>(animSamplers.size());
            animSamplers.push_back(json{{"input", input},
                {"interpolation", interpolation}, {"output", output}});
            animChannels.push_back(json{
                {"sampler", samplerIndex},
                {"target", json{{"node",
                    nodeMap[std::size_t(channel.node)]}, {"path", path}}}});
        }
        if (animChannels.empty())
            continue;
        animations.push_back(json{{"channels", std::move(animChannels)},
            {"name", animation.name}, {"samplers", std::move(animSamplers)}});
    }

    // ---- 组装 ------------------------------------------------------------
    json doc;
    doc["asset"] = json{{"version", "2.0"},
        {"generator", "mr scene editor glTF writer"}};
    if (!extensionsUsed.empty())
    {
        json used = json::array();
        for (const std::string& extension : extensionsUsed)
            used.push_back(extension);
        doc["extensionsUsed"] = std::move(used);
    }
    doc["scene"] = 0;
    doc["scenes"] = std::move(scenesArray);
    doc["nodes"] = std::move(nodes);
    if (!meshes.empty())
        doc["meshes"] = std::move(meshes);
    if (!materials.empty())
        doc["materials"] = std::move(materials);
    if (!accessors.accessors.empty())
    {
        doc["accessors"] = std::move(accessors.accessors);
        doc["bufferViews"] = std::move(buffer.views);
        doc["buffers"] = json::array({json{{"uri", binName},
            {"byteLength", buffer.data.size()}}});
    }
    if (!images.empty())
        doc["images"] = std::move(images);
    if (!samplers.empty())
        doc["samplers"] = std::move(samplers);
    if (!textures.empty())
        doc["textures"] = std::move(textures);
    if (!animations.empty())
        doc["animations"] = std::move(animations);
    if (!lightsJson.empty())
    {
        json punctual{{"lights", std::move(lightsJson)}};
        doc["extensions"] = json{{"KHR_lights_punctual", std::move(punctual)}};
        extensionsUsed.insert("KHR_lights_punctual");
        json used = json::array();
        for (const std::string& extension : extensionsUsed)
            used.push_back(extension);
        doc["extensionsUsed"] = std::move(used);
    }

    std::error_code fsError;
    std::filesystem::create_directories(gltfDir.empty() ? "." : gltfDir, fsError);
    std::ofstream bin(binPath, std::ios::binary);
    if (!bin)
    {
        error = "cannot open " + binPath;
        return false;
    }
    bin.write(buffer.data.data(), std::streamsize(buffer.data.size()));
    bin.close();
    if (!bin.good())
    {
        error = "write error on " + binPath;
        return false;
    }
    std::ofstream jsonFile(gltfPath, std::ios::binary);
    if (!jsonFile)
    {
        error = "cannot open " + gltfPath;
        return false;
    }
    jsonFile << doc.dump(2);
    jsonFile.close();
    if (!jsonFile.good())
    {
        error = "write error on " + gltfPath;
        return false;
    }
    return true;
}

}
