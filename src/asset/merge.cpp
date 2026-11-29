#include "asset/merge.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <utility>

namespace mr::asset {
namespace {

template<class Inputs, class PathOf>
std::string joinPaths(const Inputs& inputs, PathOf pathOf)
{
    std::string joined;
    for (const auto& input : inputs) {
        if (!joined.empty()) {
            joined += " + ";
        }
        joined += pathOf(input);
    }
    return joined;
}

}

std::string joinSourcePaths(const std::vector<std::string>& paths)
{
    return joinPaths(paths, [](const std::string& path) -> const std::string& { return path; });
}

std::string joinSourcePaths(const std::vector<SceneInput>& inputs)
{
    return joinPaths(inputs, [](const SceneInput& input) -> const std::string& { return input.path; });
}

namespace {

bool fitsUint32(std::size_t value)
{
    return value <= std::numeric_limits<std::uint32_t>::max();
}

bool fitsInt(std::size_t value)
{
    return value <= static_cast<std::size_t>(std::numeric_limits<int>::max());
}

// Exact comparison is the frozen rule for material identity: no epsilon.
bool sameValue(const glm::vec2& a, const glm::vec2& b)
{
    return a.x == b.x && a.y == b.y;
}

bool sameValue(const glm::vec3& a, const glm::vec3& b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

bool sameValue(const glm::vec4& a, const glm::vec4& b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

bool sameValue(float a, float b)
{
    return a == b;
}

bool sameValue(bool a, bool b)
{
    return a == b;
}

bool sameValue(AlphaMode a, AlphaMode b)
{
    return a == b;
}

constexpr TextureRef Material::*kMaterialTextures[] = {
    &Material::baseColorTexture,
    &Material::metallicRoughnessTexture,
    &Material::normalTexture,
    &Material::occlusionTexture,
    &Material::emissiveTexture,
    &Material::specularTexture,
    &Material::specularColorTexture,
    &Material::clearcoatTexture,
    &Material::clearcoatRoughnessTexture,
    &Material::clearcoatNormalTexture,
    &Material::sheenColorTexture,
    &Material::sheenRoughnessTexture,
    &Material::anisotropyTexture,
    &Material::iridescenceTexture,
    &Material::iridescenceThicknessTexture,
    &Material::transmissionTexture,
    &Material::thicknessTexture,
    &Material::diffuseTransmissionTexture,
    &Material::diffuseTransmissionColorTexture,
};

bool sameTexture(const TextureRef& a, const TextureRef& b)
{
    return a.image == b.image && a.sampler == b.sampler &&
        a.texCoord == b.texCoord && a.hasTransform == b.hasTransform &&
        sameValue(a.transform.offset, b.transform.offset) &&
        sameValue(a.transform.scale, b.transform.scale) &&
        a.transform.rotation == b.transform.rotation;
}

bool sameMaterial(const Material& a, const Material& b)
{
    if (a.name != b.name ||
        !sameValue(a.baseColorFactor, b.baseColorFactor) ||
        !sameValue(a.emissiveFactor, b.emissiveFactor) ||
        !sameValue(a.emissiveStrength, b.emissiveStrength) ||
        !sameValue(a.metallicFactor, b.metallicFactor) ||
        !sameValue(a.roughnessFactor, b.roughnessFactor) ||
        !sameValue(a.alphaCutoff, b.alphaCutoff) ||
        !sameValue(a.normalScale, b.normalScale) ||
        !sameValue(a.occlusionStrength, b.occlusionStrength) ||
        !sameValue(a.alphaMode, b.alphaMode) ||
        !sameValue(a.doubleSided, b.doubleSided) ||
        !sameValue(a.unlit, b.unlit) ||
        !sameValue(a.hasIor, b.hasIor) ||
        !sameValue(a.ior, b.ior) ||
        !sameValue(a.hasSpecular, b.hasSpecular) ||
        !sameValue(a.specularFactor, b.specularFactor) ||
        !sameValue(a.specularColorFactor, b.specularColorFactor) ||
        !sameValue(a.hasClearcoat, b.hasClearcoat) ||
        !sameValue(a.clearcoatFactor, b.clearcoatFactor) ||
        !sameValue(a.clearcoatRoughnessFactor, b.clearcoatRoughnessFactor) ||
        !sameValue(a.clearcoatNormalScale, b.clearcoatNormalScale) ||
        !sameValue(a.hasSheen, b.hasSheen) ||
        !sameValue(a.sheenColorFactor, b.sheenColorFactor) ||
        !sameValue(a.sheenRoughnessFactor, b.sheenRoughnessFactor) ||
        !sameValue(a.hasAnisotropy, b.hasAnisotropy) ||
        !sameValue(a.anisotropyStrength, b.anisotropyStrength) ||
        !sameValue(a.anisotropyRotation, b.anisotropyRotation) ||
        !sameValue(a.hasIridescence, b.hasIridescence) ||
        !sameValue(a.iridescenceFactor, b.iridescenceFactor) ||
        !sameValue(a.iridescenceIor, b.iridescenceIor) ||
        !sameValue(a.iridescenceThicknessMinimum, b.iridescenceThicknessMinimum) ||
        !sameValue(a.iridescenceThicknessMaximum, b.iridescenceThicknessMaximum) ||
        !sameValue(a.hasTransmission, b.hasTransmission) ||
        !sameValue(a.transmissionFactor, b.transmissionFactor) ||
        !sameValue(a.hasVolume, b.hasVolume) ||
        !sameValue(a.thicknessFactor, b.thicknessFactor) ||
        !sameValue(a.attenuationDistance, b.attenuationDistance) ||
        !sameValue(a.attenuationColor, b.attenuationColor) ||
        !sameValue(a.hasDiffuseTransmission, b.hasDiffuseTransmission) ||
        !sameValue(a.diffuseTransmissionFactor, b.diffuseTransmissionFactor) ||
        !sameValue(a.diffuseTransmissionColorFactor, b.diffuseTransmissionColorFactor) ||
        !sameValue(a.hasDispersion, b.hasDispersion) ||
        !sameValue(a.dispersion, b.dispersion)) {
        return false;
    }
    for (TextureRef Material::*const field : kMaterialTextures) {
        if (!sameTexture(a.*field, b.*field)) {
            return false;
        }
    }
    return true;
}

void remapTexture(TextureRef& texture, const std::vector<int>& imageMap, const std::vector<int>& samplerMap)
{
    if (texture.image >= 0) {
        texture.image = imageMap[static_cast<std::size_t>(texture.image)];
    }
    if (texture.sampler >= 0) {
        texture.sampler = samplerMap[static_cast<std::size_t>(texture.sampler)];
    }
}

bool exceeds(std::size_t value, std::size_t limit, const char* what, std::string& error)
{
    if (value <= limit) {
        return false;
    }
    error = "the merged scene exceeds " + std::to_string(limit) + " " + what + ".";
    return true;
}

// Appends one source onto `result`; the whole merge is all-or-nothing, so a
// false return leaves `result` uninstalled and the caller reports this source.
bool appendSource(
    Scene& result,
    Scene& source,
    std::unordered_map<std::string, int>& imageIndex,
    MergeStats& stats,
    std::string& error)
{
    const std::size_t vertexBase = result.vertices.size();
    const std::size_t indexBase = result.indices.size();
    const std::size_t nodeBase = result.nodes.size();
    const std::size_t skinBase = result.skins.size();
    const std::size_t morphBase = result.morphs.size();
    const std::size_t chainBase = result.lodChains.size();
    const std::size_t weightBase = result.morphWeightDefaults.size();
    const std::size_t nodeCount = source.nodes.size();

    if (!fitsUint32(vertexBase + source.vertices.size())) {
        error = "the merged vertex index exceeds the uint32 range.";
        return false;
    }
    if (!fitsUint32(indexBase + source.indices.size())) {
        error = "the merged index table exceeds the uint32 range.";
        return false;
    }
    if (!fitsUint32(weightBase + source.morphWeightDefaults.size())) {
        error = "the merged morph weight table exceeds the uint32 range.";
        return false;
    }
    if (!fitsInt(nodeBase + nodeCount)) {
        error = "the merged node table exceeds the int range.";
        return false;
    }
    if (!fitsInt(skinBase + source.skins.size())) {
        error = "the merged skin table exceeds the int range.";
        return false;
    }
    if (!fitsInt(morphBase + source.morphs.size())) {
        error = "the merged morph table exceeds the int range.";
        return false;
    }
    if (!fitsInt(chainBase + source.lodChains.size())) {
        error = "the merged LOD chain table exceeds the int range.";
        return false;
    }

    std::vector<int> imageMap(source.images.size(), 0);
    for (std::size_t i = 0; i < source.images.size(); ++i) {
        ImageData& image = source.images[i];
        if (!image.sourceKey.empty()) {
            const auto found = imageIndex.find(image.sourceKey);
            if (found != imageIndex.end()) {
                imageMap[i] = found->second;
                ++stats.sharedImages;
                continue;
            }
            imageIndex.emplace(image.sourceKey, static_cast<int>(result.images.size()));
        }
        imageMap[i] = static_cast<int>(result.images.size());
        result.images.push_back(std::move(image));
    }

    std::vector<int> samplerMap(source.samplers.size(), 0);
    for (std::size_t i = 0; i < source.samplers.size(); ++i) {
        const auto found = std::find(result.samplers.begin(), result.samplers.end(), source.samplers[i]);
        if (found != result.samplers.end()) {
            samplerMap[i] = static_cast<int>(found - result.samplers.begin());
            ++stats.sharedSamplers;
            continue;
        }
        samplerMap[i] = static_cast<int>(result.samplers.size());
        result.samplers.push_back(source.samplers[i]);
    }

    std::vector<int> materialMap(source.materials.size(), 0);
    for (std::size_t i = 0; i < source.materials.size(); ++i) {
        Material& material = source.materials[i];
        for (TextureRef Material::*const field : kMaterialTextures) {
            remapTexture(material.*field, imageMap, samplerMap);
        }
        std::size_t found = result.materials.size();
        for (std::size_t existing = 0; existing < result.materials.size(); ++existing) {
            if (sameMaterial(result.materials[existing], material)) {
                found = existing;
                break;
            }
        }
        if (found < result.materials.size()) {
            materialMap[i] = static_cast<int>(found);
            ++stats.sharedMaterials;
            continue;
        }
        materialMap[i] = static_cast<int>(result.materials.size());
        result.materials.push_back(std::move(material));
    }

    const std::uint32_t vertexBase32 = static_cast<std::uint32_t>(vertexBase);
    const std::uint32_t indexBase32 = static_cast<std::uint32_t>(indexBase);
    const std::uint32_t weightBase32 = static_cast<std::uint32_t>(weightBase);
    const int nodeBase32 = static_cast<int>(nodeBase);
    const int skinBase32 = static_cast<int>(skinBase);
    const int morphBase32 = static_cast<int>(morphBase);
    const int chainBase32 = static_cast<int>(chainBase);

    result.vertices.insert(
        result.vertices.end(),
        std::make_move_iterator(source.vertices.begin()),
        std::make_move_iterator(source.vertices.end()));
    result.indices.insert(
        result.indices.end(),
        std::make_move_iterator(source.indices.begin()),
        std::make_move_iterator(source.indices.end()));

    for (Primitive& primitive : source.primitives) {
        primitive.firstIndex += indexBase32;
        primitive.baseVertex += vertexBase32;
        primitive.material = static_cast<std::uint32_t>(materialMap[primitive.material]);
        primitive.morphWeightBase += weightBase32;
        if (primitive.node >= 0) {
            primitive.node += nodeBase32;
        }
        if (primitive.skin >= 0) {
            primitive.skin += skinBase32;
        }
        if (primitive.morph >= 0) {
            primitive.morph += morphBase32;
        }
        if (primitive.lod >= 0) {
            primitive.lod += chainBase32;
        }
    }
    result.primitives.insert(
        result.primitives.end(),
        std::make_move_iterator(source.primitives.begin()),
        std::make_move_iterator(source.primitives.end()));

    for (SceneNode& node : source.nodes) {
        if (node.parent >= 0) {
            node.parent += nodeBase32;
        }
    }
    result.nodes.insert(
        result.nodes.end(),
        std::make_move_iterator(source.nodes.begin()),
        std::make_move_iterator(source.nodes.end()));

    for (int& node : source.nodeOrder) {
        node += nodeBase32;
    }
    result.nodeOrder.insert(result.nodeOrder.end(), source.nodeOrder.begin(), source.nodeOrder.end());

    for (PunctualLight& light : source.lights) {
        if (light.node >= 0) {
            light.node += nodeBase32;
        }
    }
    result.lights.insert(
        result.lights.end(),
        std::make_move_iterator(source.lights.begin()),
        std::make_move_iterator(source.lights.end()));

    for (Skin& skin : source.skins) {
        for (int& joint : skin.joints) {
            joint += nodeBase32;
        }
    }
    result.skins.insert(
        result.skins.end(),
        std::make_move_iterator(source.skins.begin()),
        std::make_move_iterator(source.skins.end()));

    for (Animation& animation : source.animations) {
        for (AnimationChannel& channel : animation.channels) {
            if (channel.node >= 0) {
                channel.node += nodeBase32;
            }
        }
    }
    result.animations.insert(
        result.animations.end(),
        std::make_move_iterator(source.animations.begin()),
        std::make_move_iterator(source.animations.end()));

    for (MorphGeometry& morph : source.morphs) {
        morph.vertexBase += vertexBase32;
    }
    result.morphs.insert(
        result.morphs.end(),
        std::make_move_iterator(source.morphs.begin()),
        std::make_move_iterator(source.morphs.end()));

    for (MorphWeightRange& range : source.nodeMorphWeights) {
        if (range.valid()) {
            range.offset += weightBase32;
        }
    }
    result.nodeMorphWeights.insert(
        result.nodeMorphWeights.end(),
        std::make_move_iterator(source.nodeMorphWeights.begin()),
        std::make_move_iterator(source.nodeMorphWeights.end()));
    result.morphWeightDefaults.insert(
        result.morphWeightDefaults.end(),
        source.morphWeightDefaults.begin(),
        source.morphWeightDefaults.end());

    for (LodChain& chain : source.lodChains) {
        if (chain.root >= 0) {
            chain.root += nodeBase32;
        }
    }
    result.lodChains.insert(
        result.lodChains.end(),
        std::make_move_iterator(source.lodChains.begin()),
        std::make_move_iterator(source.lodChains.end()));

    result.dracoPrimitives += source.dracoPrimitives;

    for (const std::string& variant : source.variants) {
        if (std::find(result.variants.begin(), result.variants.end(), variant) == result.variants.end()) {
            result.variants.push_back(variant);
        }
    }

    SceneSource record;
    record.path = source.path;
    record.firstNode = static_cast<std::uint32_t>(nodeBase);
    record.nodeCount = static_cast<std::uint32_t>(nodeCount);
    result.sources.push_back(std::move(record));

    if (exceeds(result.vertices.size(), kMaxVertices, "vertices", error) ||
        exceeds(result.indices.size(), kMaxIndices, "indices", error) ||
        exceeds(result.primitives.size(), kMaxPrimitives, "primitives", error) ||
        exceeds(result.images.size(), kMaxImages, "images", error) ||
        exceeds(result.materials.size(), kMaxMaterials, "materials", error)) {
        return false;
    }
    return true;
}

}

bool mergeScenes(
    std::vector<Scene>&& sources,
    Scene& merged,
    MergeStats& stats,
    std::size_t& failedSource,
    std::string& error)
{
    stats = {};
    failedSource = 0;
    if (sources.empty()) {
        error = "a merged request needs at least one source.";
        return false;
    }
    if (sources.size() > kMaxMergedSources) {
        failedSource = kMaxMergedSources;
        error = "a merged request carries more than " +
            std::to_string(kMaxMergedSources) + " sources.";
        return false;
    }

    Scene result;
    std::unordered_map<std::string, int> imageIndex;
    bool hasBounds = false;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        Scene& source = sources[i];
        if (i == 0) {
            result.path = source.path;
            result.name = source.name;
        }
        if (!source.primitives.empty()) {
            if (!hasBounds) {
                result.boundsMin = source.boundsMin;
                result.boundsMax = source.boundsMax;
                hasBounds = true;
            } else {
                result.boundsMin = glm::min(result.boundsMin, source.boundsMin);
                result.boundsMax = glm::max(result.boundsMax, source.boundsMax);
            }
        }
        if (!appendSource(result, source, imageIndex, stats, error)) {
            failedSource = i;
            return false;
        }
    }

    // The import-time selection lives on the primitives' material indices;
    // after merging the field is informational only.
    result.selectedVariant = -1;
    merged = std::move(result);
    return true;
}

}
