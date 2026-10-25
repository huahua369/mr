#include "asset/gltf.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

bool load(const std::string& path, mr::asset::Scene& scene, std::string& error)
{
    if (!mr::asset::loadGltf(path, -1, scene, error)) {
        std::fprintf(stderr, "load failed for %s: %s\n", path.c_str(), error.c_str());
        return false;
    }
    return true;
}

bool unitLength(const glm::vec3& value)
{
    return std::abs(glm::length(value) - 1.0f) < 1.0e-3f;
}

void testMinimalCube()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_ASSET_DIR) + "/models/minimal_cube.glb", scene, error), "minimal cube loads");
    check(scene.primitives.size() == 1, "minimal cube has one primitive");
    check(scene.materials.size() == 1, "minimal cube has one material");
    check(scene.images.empty(), "minimal cube has no images");
    check(scene.vertices.size() == 24, "minimal cube has 24 vertices");
    check(scene.indices.size() == 36, "minimal cube has 36 indices");
    check(scene.boundsMin.x < scene.boundsMax.x, "minimal cube bounds are valid");
    if (!scene.primitives.empty()) {
        check(scene.primitives[0].indexCount == 36, "minimal cube primitive covers all indices");
    }
}

void testShowcase()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_ASSET_DIR) + "/models/pbr_showcase.glb", scene, error), "showcase loads");
    check(scene.primitives.size() == 10, "showcase has ten primitives");
    check(scene.materials.size() == 10, "showcase has ten materials");
    check(scene.images.size() == 6, "showcase has six images");

    bool hasMask = false;
    bool hasBlend = false;
    bool hasDoubleSided = false;
    bool hasMirrored = false;
    std::uint32_t previousMaxIndex = 0;
    for (std::size_t primitiveIndex = 0; primitiveIndex < scene.primitives.size(); ++primitiveIndex) {
        const mr::asset::Primitive& primitive = scene.primitives[primitiveIndex];
        hasMask = hasMask || primitive.alphaMode == mr::asset::AlphaMode::Mask;
        hasBlend = hasBlend || primitive.alphaMode == mr::asset::AlphaMode::Blend;
        hasDoubleSided = hasDoubleSided || primitive.doubleSided;
        hasMirrored = hasMirrored || primitive.mirrored;
        check(primitive.material < scene.materials.size(), "showcase primitive material index is valid");
        check(primitive.indexCount % 3 == 0, "showcase primitive index count is a triangle multiple");
        check(primitive.boundsMin.x <= primitive.boundsMax.x, "showcase primitive bounds are valid");

        std::uint32_t minIndex = UINT32_MAX;
        std::uint32_t maxIndex = 0;
        for (std::uint32_t i = 0; i < primitive.indexCount; ++i) {
            const std::uint32_t index = scene.indices[primitive.firstIndex + i];
            minIndex = std::min(minIndex, index);
            maxIndex = std::max(maxIndex, index);
        }
        check(maxIndex < scene.vertices.size(), "showcase primitive indices are in range");
        if (primitiveIndex > 0) {
            check(minIndex > previousMaxIndex, "showcase primitives reference their own vertex range");
        }
        previousMaxIndex = maxIndex;
    }
    check(hasMask, "showcase includes an alpha mask material");
    check(hasBlend, "showcase includes an alpha blend material");
    check(hasDoubleSided, "showcase includes a double-sided material");
    check(hasMirrored, "showcase includes a mirrored node");

    for (const mr::asset::Material& material : scene.materials) {
        const mr::asset::TextureRef refs[] = {
            material.baseColorTexture,
            material.metallicRoughnessTexture,
            material.normalTexture,
            material.occlusionTexture,
            material.emissiveTexture,
        };
        for (const mr::asset::TextureRef& ref : refs) {
            check(!ref || ref.image < static_cast<int>(scene.images.size()),
                "showcase texture image index is valid");
        }
    }

    for (const mr::asset::ImageData& image : scene.images) {
        check(image.width > 0 && image.height > 0, "showcase image has a size");
        check(image.rgba.size() == static_cast<size_t>(image.width) * image.height * 4,
            "showcase image pixels are RGBA8");
    }

    for (const mr::asset::Vertex& vertex : scene.vertices) {
        check(unitLength(vertex.normal), "showcase normals are unit length");
        if (vertex.tangent.w != 0.0f) {
            check(unitLength(glm::vec3(vertex.tangent)), "showcase tangents are unit length");
            check(vertex.tangent.w == 1.0f || vertex.tangent.w == -1.0f, "showcase tangent handedness is valid");
        }
    }
}

void testExternalScene()
{
    mr::asset::Scene scene;
    std::string error;
    const std::string path = std::string(MR_ASSET_DIR) + "/models/外部 资产/外部场景.gltf";
    check(load(path, scene, error), "external scene loads from a path with spaces and non-ASCII characters");
    check(scene.primitives.size() == 1, "external scene has one primitive");
    check(scene.images.size() == 1, "external scene has one image");
    if (!scene.images.empty()) {
        check(scene.images[0].width > 0, "external image decodes");
    }
}

void testSparseAccessor()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/sparse.gltf", scene, error), "sparse accessor loads");
    check(scene.vertices.size() == 3, "sparse accessor has three vertices");

    bool hasLeft = false;
    bool hasRight = false;
    bool hasTop = false;
    for (const mr::asset::Vertex& vertex : scene.vertices) {
        hasLeft = hasLeft || (vertex.position.x == -1.0f && vertex.position.y == 0.0f);
        hasRight = hasRight || (vertex.position.x == 1.0f && vertex.position.y == 0.0f);
        hasTop = hasTop || (vertex.position.x == 0.0f && vertex.position.y == 1.0f);
    }
    check(hasLeft && hasRight && hasTop, "sparse accessor overrides every position");
}

void testMissingNormals()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/missing_normals.gltf", scene, error), "geometry without normals loads");
    check(!scene.vertices.empty(), "generated normal geometry has vertices");
    for (const mr::asset::Vertex& vertex : scene.vertices) {
        check(unitLength(vertex.normal), "missing normals are generated unit length");
    }
}

void testInterleavedNormalizedAttributes()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/interleaved_normalized.gltf", scene, error),
        "interleaved normalized attributes load");
    check(scene.vertices.size() == 3, "interleaved fixture has three vertices");
    check(scene.indices.size() == 3, "interleaved fixture has three indices");
    if (scene.vertices.size() != 3 || scene.indices.size() != 3) {
        return;
    }

    check(scene.indices[0] == 0 && scene.indices[1] == 1 && scene.indices[2] == 2,
        "uint8 indices decode in order");

    const mr::asset::Vertex& left = scene.vertices[0];
    const mr::asset::Vertex& right = scene.vertices[1];
    const mr::asset::Vertex& top = scene.vertices[2];

    check(left.position.x == -1.0f && left.position.y == 0.0f, "strided positions decode from offset 0");
    check(right.position.x == 1.0f && right.position.y == 0.0f, "strided positions honor byteStride");
    check(top.position.x == 0.0f && top.position.y == 1.0f, "strided third position is correct");
    check(unitLength(right.normal) && right.normal.z > 0.99f, "strided normals decode correctly");

    check(std::abs(right.uv.x - 1.0f) < 1.0e-6f && right.uv.y == 0.0f,
        "normalized uint16 UV decodes to 1.0");
    check(top.uv.x == 0.0f && std::abs(top.uv.y - 1.0f) < 1.0e-6f,
        "normalized uint16 UV decodes the V axis");

    check(std::abs(right.color.r - 1.0f) < 1.0e-6f, "uint8 color red normalizes to 1.0");
    check(std::abs(right.color.g - 128.0f / 255.0f) < 1.0e-6f, "uint8 color green normalizes to 128/255");
    check(right.color.b == 0.0f && right.color.a == 1.0f, "uint8 color blue and alpha are correct");
    check(std::abs(top.color.a - 128.0f / 255.0f) < 1.0e-6f, "uint8 color alpha normalizes");
}

void testPunctualLights()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/lights_punctual.gltf", scene, error),
        "KHR_lights_punctual fixture loads");
    check(scene.lights.size() == 3, "every light node becomes one instance");
    if (scene.lights.size() != 3) {
        return;
    }

    // Traversal order: the point light is a child of a rotated parent, then the
    // directional and spot nodes follow as siblings.
    const mr::asset::PunctualLight& point = scene.lights[0];
    check(point.type == mr::asset::LightType::Point, "first instance is the point light");
    check(std::abs(point.position.x - 1.0f) < 1.0e-4f &&
            std::abs(point.position.y - 2.0f) < 1.0e-4f &&
            std::abs(point.position.z) < 1.0e-4f,
        "point light position comes from the parent transform");
    check(std::abs(point.intensity - 25.0f) < 1.0e-4f, "point light intensity is imported");
    check(std::abs(point.range - 12.0f) < 1.0e-4f, "point light range is imported");
    check(std::abs(point.color.r - 0.8f) < 1.0e-4f &&
            std::abs(point.color.g - 0.9f) < 1.0e-4f &&
            std::abs(point.color.b - 1.0f) < 1.0e-4f,
        "point light colour is imported");

    const mr::asset::PunctualLight& directional = scene.lights[1];
    check(directional.type == mr::asset::LightType::Directional, "second instance is directional");
    check(std::abs(directional.direction.x + 1.0f) < 1.0e-4f &&
            std::abs(directional.direction.y) < 1.0e-4f &&
            std::abs(directional.direction.z) < 1.0e-4f,
        "directional light aims along the rotated world -Z axis");
    check(std::abs(directional.intensity - 3.0f) < 1.0e-4f, "directional intensity is imported");

    const mr::asset::PunctualLight& spot = scene.lights[2];
    check(spot.type == mr::asset::LightType::Spot, "third instance is spot");
    check(std::abs(spot.innerConeCos - std::cos(0.3f)) < 1.0e-4f, "spot inner cone converts to cosine");
    check(std::abs(spot.outerConeCos - std::cos(0.5f)) < 1.0e-4f, "spot outer cone converts to cosine");
    check(std::abs(spot.direction.z + 1.0f) < 1.0e-4f, "unrotated spot aims at world -Z");
    check(std::abs(spot.color.r - 1.0f) < 1.0e-4f && std::abs(spot.intensity - 40.0f) < 1.0e-4f,
        "spot defaults and intensity are imported");

    mr::asset::Scene unlit;
    check(load(std::string(MR_ASSET_DIR) + "/models/pbr_showcase.glb", unlit, error),
        "asset without punctual lights loads");
    check(unlit.lights.empty(), "assets without KHR_lights_punctual have no lights");
}

void testMaterialExtensions()
{
    mr::asset::Scene scene;
    std::string error;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_extensions.glb", scene, error),
        "material extension fixture loads");
    check(scene.materials.size() == 3, "material extension fixture has three materials");
    if (scene.materials.size() != 3) {
        return;
    }

    const mr::asset::Material& plain = scene.materials[0];
    check(!plain.baseColorTexture.hasTransform, "material without the extension has no transform");
    check(mr::asset::isIdentity(plain.baseColorTexture.transform), "absent transform is identity");
    check(plain.emissiveStrength == 1.0f, "emissiveStrength defaults to one");
    check(plain.emissiveFactor == glm::vec3(0.0f), "emissive factor defaults to zero");

    const mr::asset::Material& extended = scene.materials[1];
    const mr::asset::TextureRef& baseColor = extended.baseColorTexture;
    check(baseColor.hasTransform, "baseColorTexture records KHR_texture_transform");
    check(std::abs(baseColor.transform.offset.x - 0.25f) < 1.0e-6f &&
            std::abs(baseColor.transform.offset.y + 0.5f) < 1.0e-6f,
        "baseColor offset is imported");
    check(std::abs(baseColor.transform.rotation - 0.5f) < 1.0e-6f,
        "baseColor rotation is imported");
    check(std::abs(baseColor.transform.scale.x - 2.0f) < 1.0e-6f &&
            std::abs(baseColor.transform.scale.y - 3.0f) < 1.0e-6f,
        "baseColor scale is imported");

    const mr::asset::TextureRef& metallicRoughness = extended.metallicRoughnessTexture;
    check(metallicRoughness.hasTransform &&
            std::abs(metallicRoughness.transform.offset.x + 0.125f) < 1.0e-6f &&
            std::abs(metallicRoughness.transform.offset.y - 0.75f) < 1.0e-6f &&
            metallicRoughness.transform.rotation == 0.0f &&
            std::abs(metallicRoughness.transform.scale.x - 0.5f) < 1.0e-6f &&
            std::abs(metallicRoughness.transform.scale.y - 1.5f) < 1.0e-6f,
        "metallicRoughness transform imports offset and scale only");

    check(extended.normalTexture.hasTransform &&
            extended.normalTexture.transform.offset == glm::vec2(0.0f) &&
            std::abs(extended.normalTexture.transform.rotation + 0.25f) < 1.0e-6f &&
            std::abs(extended.normalTexture.transform.scale.y - 2.0f) < 1.0e-6f,
        "normalTexture transform imports rotation and scale");

    check(extended.occlusionTexture.hasTransform &&
            std::abs(extended.occlusionTexture.transform.offset.x - 0.5f) < 1.0e-6f &&
            std::abs(extended.occlusionTexture.transform.offset.y - 0.5f) < 1.0e-6f &&
            std::abs(extended.occlusionTexture.transform.scale.x - 2.0f) < 1.0e-6f,
        "occlusionTexture transform imports");

    check(extended.emissiveTexture.hasTransform &&
            std::abs(extended.emissiveTexture.transform.rotation - 1.0f) < 1.0e-6f &&
            std::abs(extended.emissiveTexture.transform.offset.x + 0.25f) < 1.0e-6f &&
            std::abs(extended.emissiveTexture.transform.scale.y - 0.75f) < 1.0e-6f,
        "emissiveTexture transform imports");

    check(std::abs(extended.emissiveStrength - 4.0f) < 1.0e-6f,
        "emissiveStrength is imported");
    check(std::abs(extended.emissiveFactor.r - 1.0f) < 1.0e-6f &&
            std::abs(extended.emissiveFactor.g - 2.0f) < 1.0e-6f &&
            std::abs(extended.emissiveFactor.b - 3.0f) < 1.0e-6f,
        "emissiveStrength multiplies the emissive factor on import");

    // uv = 0 must map to the offset: KHR_texture_transform applies it last.
    const glm::vec2 origin = mr::asset::applyTextureTransform(baseColor.transform, glm::vec2(0.0f));
    check(std::abs(origin.x - 0.25f) < 1.0e-5f && std::abs(origin.y + 0.5f) < 1.0e-5f,
        "transform maps the UV origin to the offset");
    const glm::vec2 unitU = mr::asset::applyTextureTransform(baseColor.transform, glm::vec2(1.0f, 0.0f)) - origin;
    const float cosine = std::cos(0.5f);
    const float sine = std::sin(0.5f);
    check(std::abs(unitU.x - cosine * 2.0f) < 1.0e-5f &&
            std::abs(unitU.y - sine * 2.0f) < 1.0e-5f,
        "transform applies scale then rotation on the U axis");
    const glm::vec2 unitV = mr::asset::applyTextureTransform(baseColor.transform, glm::vec2(0.0f, 1.0f)) - origin;
    check(std::abs(unitV.x + sine * 3.0f) < 1.0e-5f &&
            std::abs(unitV.y - cosine * 3.0f) < 1.0e-5f,
        "transform applies scale then rotation on the V axis");

    const mr::asset::Material& defaultStrength = scene.materials[2];
    check(defaultStrength.emissiveStrength == 1.0f,
        "an empty KHR_materials_emissive_strength keeps the default strength");
    check(defaultStrength.emissiveFactor == glm::vec3(0.5f, 0.25f, 0.125f),
        "an empty emissive strength extension leaves the factor unchanged");

    mr::asset::Scene overrideScene;
    check(load(std::string(MR_FIXTURE_DIR) + "/material_texcoord_override.glb", overrideScene, error),
        "texture transform with a texCoord override loads");
    check(overrideScene.materials.size() == 1, "texCoord override fixture has one material");
    if (overrideScene.materials.size() == 1) {
        const mr::asset::TextureRef& ref = overrideScene.materials[0].baseColorTexture;
        check(ref.hasTransform, "texCoord override keeps the transform");
        check(ref.texCoord == 0, "a non-zero texCoord override falls back to UV0");
        check(std::abs(ref.transform.offset.x - 0.1f) < 1.0e-6f &&
                std::abs(ref.transform.offset.y - 0.2f) < 1.0e-6f,
            "texCoord override leaves the UV transform intact");
    }
}

void expectFailure(const char* file, const char* message)
{
    mr::asset::Scene scene;
    std::string error;
    const std::string path = std::string(MR_FIXTURE_DIR) + "/" + file;
    check(!mr::asset::loadGltf(path, -1, scene, error), message);
    check(!error.empty(), "failure reports an error message");
}

void testFailures()
{
    expectFailure("triangles_strip.gltf", "triangle strips are rejected");
    expectFailure("missing_image.gltf", "missing external image is rejected");
    expectFailure("bad_accessor.gltf", "out-of-range accessor is rejected");
    expectFailure("required_extension.gltf", "unsupported required extension is rejected");
    expectFailure("light_bad_index.gltf", "out-of-range light reference is rejected");
    expectFailure("light_bad_cone.gltf", "spot cone angles are validated");
    expectFailure("light_bad_type.gltf", "unknown light types are rejected");
    expectFailure("material_bad_transform_offset.glb", "malformed texture transform offset is rejected");
    expectFailure("material_bad_transform_scale.glb", "malformed texture transform scale is rejected");
    expectFailure("material_bad_transform_rotation.glb", "malformed texture transform rotation is rejected");
    expectFailure("material_bad_transform_texcoord.glb", "malformed texture transform texCoord is rejected");
    expectFailure("material_bad_emissive_strength.glb", "negative emissive strength is rejected");
    expectFailure("does_not_exist.glb", "missing file is rejected");
}

}

int main()
{
    testMinimalCube();
    testShowcase();
    testExternalScene();
    testSparseAccessor();
    testMissingNormals();
    testInterleavedNormalizedAttributes();
    testPunctualLights();
    testMaterialExtensions();
    testFailures();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all glTF checks passed\n");
    return 0;
}
