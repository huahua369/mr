#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "animation.h"
#include "texture_transform.h"

namespace mr::asset {

enum class ImageFormat : std::uint8_t
{
    Rgba8,
    Bc7
};

// One level of a block-compressed image. RGBA8 images leave this empty and
// keep their level 0 in ImageData::rgba; the renderer filters the rest.
struct ImageMip
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> bytes;
};

struct ImageData
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
    ImageFormat format = ImageFormat::Rgba8;
    std::vector<ImageMip> mips;

    // Identity of the bytes behind this image, filled by the importer: an
    // external file (including a .ktx2 source) contributes its normalized
    // absolute path, an embedded chunk or data URI contributes
    // "<model path>#image/<index>". Two scenes that reference the same file
    // therefore produce the same key, which is what lets the registry share one
    // GPU texture between them.
    std::string sourceKey;

    // True when level 0 is present and every stored level has the size its
    // format and position imply. A decoded BC7 chain always reaches 1x1.
    bool valid() const;
    // Resident bytes of whatever this image carries (rgba or the BC7 chain).
    std::size_t byteSize() const;
};

// Loads a PNG/JPEG/BMP file into an RGBA8 ImageData (M13-00 sprite texture).
// The path is read with SDL_LoadFile and decoded with stb_image; the 8192-pixel
// limit is the importer's, and the reason text is the part after the caller's
// "Sprite texture '<path>':" prefix.
bool loadImageFile(const std::string& path, ImageData& image, std::string& error);

struct TextureRef
{
    int image = -1;
    int sampler = -1;
    int texCoord = 0;
    TextureTransform transform;
    bool hasTransform = false;

    explicit operator bool() const { return image >= 0; }
};

enum class AlphaMode : std::uint8_t
{
    Opaque,
    Mask,
    Blend
};

enum class LightType : std::uint8_t
{
    Directional,
    Point,
    Spot
};

// One KHR_lights_punctual node instance in world space. Direction follows the
// glTF convention: the node's world -Z axis, normalized. Cone cosines are stored
// instead of radians because both the selector and the shader consume them.
struct PunctualLight
{
    LightType type = LightType::Point;
    glm::vec3 color{ 1.0f };
    glm::vec3 position{ 0.0f };
    glm::vec3 direction{ 0.0f, 0.0f, -1.0f };
    float intensity = 1.0f;
    float range = 0.0f;
    float innerConeCos = 1.0f;
    float outerConeCos = 0.0f;
    int node = -1;
};

// One entry per glTF node. Only nodes in the selected scene are traversed and
// have a valid worldTransform; the rest keep inScene=false.
struct SceneNode
{
    std::string name;
    int parent = -1;
    bool inScene = false;
    bool hasMatrix = false;
    // Per-node visibility (M12-02 E2). The stored flag is the node's own switch;
    // what a frame draws is the conjunction with every ancestor's flag. The
    // importer leaves it true, so a scene nobody writes draws exactly as before.
    bool visible = true;
    glm::mat4 localMatrix{ 1.0f };
    glm::vec3 translation{ 0.0f };
    glm::quat rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
    glm::vec3 scale{ 1.0f };
    glm::mat4 worldTransform{ 1.0f };
};

struct Material
{
    // The glTF `materials[i].name`, empty when the asset declares none. Kept as
    // the importer read it; the fallback material for primitives that name no
    // material stays nameless.
    std::string name;
    glm::vec4 baseColorFactor{ 1.0f };
    glm::vec3 emissiveFactor{ 0.0f };
    float emissiveStrength = 1.0f;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float alphaCutoff = 0.5f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;

    bool unlit = false;
    bool hasIor = false;
    float ior = 1.5f;
    bool hasSpecular = false;
    float specularFactor = 1.0f;
    glm::vec3 specularColorFactor{ 1.0f };

    bool hasClearcoat = false;
    float clearcoatFactor = 0.0f;
    float clearcoatRoughnessFactor = 0.0f;
    float clearcoatNormalScale = 1.0f;
    bool hasSheen = false;
    glm::vec3 sheenColorFactor{ 0.0f };
    float sheenRoughnessFactor = 0.0f;
    bool hasAnisotropy = false;
    float anisotropyStrength = 0.0f;
    float anisotropyRotation = 0.0f;
    bool hasIridescence = false;
    float iridescenceFactor = 0.0f;
    float iridescenceIor = 1.3f;
    float iridescenceThicknessMinimum = 100.0f;
    float iridescenceThicknessMaximum = 400.0f;

    bool hasTransmission = false;
    float transmissionFactor = 0.0f;
    bool hasVolume = false;
    float thicknessFactor = 0.0f;
    // Infinity is the specification default: no volumetric attenuation.
    float attenuationDistance = std::numeric_limits<float>::infinity();
    glm::vec3 attenuationColor{ 1.0f };

    bool hasDiffuseTransmission = false;
    float diffuseTransmissionFactor = 0.0f;
    glm::vec3 diffuseTransmissionColorFactor{ 1.0f };
    bool hasDispersion = false;
    // Specification default is 0 (no dispersion); the schema has no upper bound.
    float dispersion = 0.0f;

    TextureRef baseColorTexture;
    TextureRef metallicRoughnessTexture;
    TextureRef normalTexture;
    TextureRef occlusionTexture;
    TextureRef emissiveTexture;
    TextureRef specularTexture;
    TextureRef specularColorTexture;
    // The five maps the renderer binds (slots 7..11). The three below them are
    // parsed and validated but not uploaded: their same-channel second
    // multiplier falls back to the extension factor, which is the texture-absent
    // semantics the specification defines.
    TextureRef clearcoatTexture;
    TextureRef clearcoatRoughnessTexture;
    TextureRef clearcoatNormalTexture;
    TextureRef sheenColorTexture;
    TextureRef sheenRoughnessTexture;
    TextureRef anisotropyTexture;
    TextureRef iridescenceTexture;
    TextureRef iridescenceThicknessTexture;
    TextureRef transmissionTexture;
    TextureRef thicknessTexture;
    TextureRef diffuseTransmissionTexture;
    TextureRef diffuseTransmissionColorTexture;
};

struct Vertex
{
    glm::vec3 position{ 0.0f };
    glm::vec3 normal{ 0.0f };
    glm::vec2 uv{ 0.0f };
    glm::vec4 tangent{ 0.0f };
    glm::vec4 color{ 1.0f };
    // Local joint indices into the primitive's skin, already pruned and
    // normalized at import. Unskinned vertices keep zero weights.
    glm::uvec4 joints{ 0u };
    glm::vec4 weights{ 0.0f };
};

// A glTF skin. Joint indices point at SceneNode entries; the inverse bind
// matrices are in the same order and always present (missing input becomes
// identity).
struct Skin
{
    std::vector<int> joints;
    std::vector<glm::mat4> inverseBindMatrices;
    bool valid = true;
};

// Which attributes a primitive's morph targets provide. The value is also the
// packed stride in float4 units minus one, so the shader never branches per
// target: absent attributes are stored as zero deltas.
enum class MorphLayout : std::uint8_t
{
    Position = 0,
    PositionNormal = 1,
    PositionNormalTangent = 2
};

// Morph deltas of one geometry range, shared by every node that draws it.
// Entry (localVertex * targetCount + target) * strideInFloat4() holds
// dPosition, then dNormal and dTangent when the layout carries them.
// `declaredTargetCount` is the glTF target count, which is what the weight
// vector is sized against; `targetCount` is how many survived the cap and is
// all the shader may index.
struct MorphGeometry
{
    std::uint32_t vertexBase = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t declaredTargetCount = 0;
    std::uint32_t targetCount = 0;
    MorphLayout layout = MorphLayout::Position;
    std::vector<glm::vec4> deltas;

    std::uint32_t strideInFloat4() const
    {
        return static_cast<std::uint32_t>(layout) + 1u;
    }

    // Float4s this block occupies in the concatenated delta buffer. appendMorph-
    // Geometry() sizes `deltas` from exactly these fields, and a registry
    // snapshot empties the array, so the derived state is laid out from here.
    std::size_t deltaCount() const
    {
        return static_cast<std::size_t>(vertexCount) * targetCount * strideInFloat4();
    }
};

// Slice of the flat morph weight vector that belongs to one node. Both
// Scene::morphWeightDefaults and AnimationPose::weights use this layout.
struct MorphWeightRange
{
    std::uint32_t offset = 0;
    std::uint32_t count = 0;

    bool valid() const { return count > 0; }
};

// LOD chains are capped at four levels: the vendor documentation guarantees
// three, the fourth is headroom for the default coverage ladder below.
inline constexpr std::size_t kLodMaxLevels = 4;
// Screen-coverage bounds used when a chain root carries no
// extras.MSFT_screencoverage. Entry i is the lower bound that keeps level i
// selected, so the last entry of a chain is the level below which nothing is
// drawn: {0.5, 0.2, 0.01, 0.0} means LOD0 above half the viewport height, LOD1
// down to 0.2, LOD2 down to 0.01 and no draw at all below that.
inline constexpr float kLodDefaultCoverage[kLodMaxLevels] = { 0.5f, 0.2f, 0.01f, 0.0f };

// One level of a resolved chain: the coverage bound it is chosen for and what
// drawing it costs.
struct LodLevel
{
    float coverage = 0.0f;
    std::uint32_t primitives = 0;
    std::uint32_t triangles = 0;
};

// A node-level MSFT_lod chain. Level 0 is the root that carries the extension,
// so `levels` is ordered by decreasing quality and always starts at the root.
struct LodChain
{
    int root = -1;
    std::vector<LodLevel> levels;

    std::uint32_t triangles(std::size_t level) const
    {
        return level < levels.size() ? levels[level].triangles : 0u;
    }
};

struct Primitive
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t material = 0;

    // Contiguous vertex range of the geometry block. The morph path maps the
    // global SV_VertexID back to a local index with `baseVertex`.
    std::uint32_t baseVertex = 0;
    std::uint32_t vertexCount = 0;

    int node = -1;
    // The node transform is kept for the unskinned fallback (--no-skinning);
    // the skinned GPU path ignores it per the glTF specification.
    glm::mat4 worldTransform{ 1.0f };
    glm::mat4 normalTransform{ 1.0f };
    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };
    glm::vec3 localBoundsMin{ 0.0f };
    glm::vec3 localBoundsMax{ 0.0f };

    // -1 for static primitives. Valid entries own per-joint local bounds of
    // the vertices each joint influences, used to rebuild a conservative
    // world AABB from the current palette.
    int skin = -1;
    std::vector<glm::vec3> jointBoundsMin;
    std::vector<glm::vec3> jointBoundsMax;

    // -1 when the geometry has no morph targets. `morphWeightBase` is this
    // primitive's offset inside the owning node's weight slice
    // (Scene::nodeMorphWeights + Scene::morphWeightDefaults) and
    // `morphWeightCount` the targets its mesh primitive declares.
    int morph = -1;
    std::uint32_t morphWeightBase = 0;
    std::uint32_t morphWeightCount = 0;

    bool mirrored = false;
    bool doubleSided = false;
    AlphaMode alphaMode = AlphaMode::Opaque;

    // Index into Scene::lodChains, -1 for geometry outside an MSFT_lod chain.
    // `lodLevel` is the position inside that chain, inherited down the member
    // subtree, so 0 marks the highest quality the author put in the scene.
    int lod = -1;
    std::uint8_t lodLevel = 0;

    // M17-01: cleared when a structural edit removes the primitive's subtree.
    // The slot stays in the table (indices never shift), but every draw, pick,
    // bounds and statistics path skips it.
    bool enabled = true;
};

struct SamplerDesc
{
    int minFilter = -1;
    int magFilter = -1;
    int wrapS = 10497;
    int wrapT = 10497;

    bool operator==(const SamplerDesc&) const = default;
};

// Import and merge limits. The merger re-checks the merged totals against the
// same numbers the importer applies per source, so one request can never hand
// the renderer a scene the single-source path would have refused.
inline constexpr std::size_t kMaxVertices = 8'000'000;
inline constexpr std::size_t kMaxIndices = 24'000'000;
inline constexpr std::size_t kMaxPrimitives = 65'536;
inline constexpr std::size_t kMaxImages = 128;
inline constexpr std::size_t kMaxMaterials = 4096;

// One source's slice of a merged node table. Single-source scenes leave
// Scene::sources empty, so their node indices and registry metadata stay
// exactly as imported; a merged scene records the range each source occupies so
// an entity id can be traced back to the source that contributed it.
struct SceneSource
{
    std::string path;
    std::uint32_t firstNode = 0;
    std::uint32_t nodeCount = 0;
    // The session-stable source id (M7-06). The merge cannot assign it because
    // only the renderer knows which request produced the table; a source added
    // at runtime keeps the id it was given even after other sources leave.
    std::uint32_t id = 0;
};

struct Scene
{
    std::string path;
    std::string name;

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Primitive> primitives;
    std::vector<Material> materials;
    std::vector<ImageData> images;
    std::vector<SamplerDesc> samplers;
    std::vector<PunctualLight> lights;
    std::vector<SceneNode> nodes;
    std::vector<int> nodeOrder;
    std::vector<Animation> animations;
    std::vector<Skin> skins;
    std::vector<MorphGeometry> morphs;
    // One range per node whose mesh declares morph targets; nodes without them
    // keep an empty entry. The flat defaults come from mesh.weights.
    std::vector<MorphWeightRange> nodeMorphWeights;
    std::vector<float> morphWeightDefaults;
    // Node-level MSFT_lod chains resolved from the selected scene. Members are
    // re-parented under their chain root, so their world matrices come from the
    // same per-frame pose pass as level 0.
    std::vector<LodChain> lodChains;
    // Primitives whose geometry was decoded from KHR_draco_mesh_compression.
    // Nodes sharing a compressed mesh add to the draw count, not this one.
    std::size_t dracoPrimitives = 0;
    // KHR_materials_variants names in file order and the selected index (-1
    // when no variant was requested). Primitive material indices already
    // reflect the selection; the material table itself is never rewritten.
    std::vector<std::string> variants;
    int selectedVariant = -1;
    // Non-empty only for a merged scene; see SceneSource.
    std::vector<SceneSource> sources;

    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };
};

struct LoadOptions
{
    // False transcodes every BasisU KTX2 to RGBA8 and rebuilds the mip chain,
    // which is the A/B and troubleshooting path (--no-ktx2).
    bool ktx2 = true;
    // False rejects assets that use KHR_draco_mesh_compression instead of
    // decoding them (--no-draco), which keeps the failure path observable.
    bool draco = true;
    // KHR_materials_variants selection by name or 0-based index (--variant).
    // Empty keeps every primitive on its core material.
    std::string variant;
};

bool loadGltf(
    const std::string& path,
    int requestedScene,
    Scene& scene,
    std::string& error,
    const LoadOptions& options = {});

}
