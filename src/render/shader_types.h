#pragma once

#include "render/punctual_light.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <glm/glm.hpp>

namespace mr::shader {

struct SceneFrameVS
{
    glm::mat4 viewProjection;
};

// TreeGenStudio vegetation channel uniform (mirrors shaders/vegetation.slang).
struct VegetationFrameVS
{
    glm::mat4 viewProjection;
    glm::vec4 windParams;     // x: time, y: force, z: height, w: isLeaf
    glm::vec4 breeze;         // xy: wind direction, z: leaf flutter scale, w: flutter offset (Hz)
    glm::vec4 sunDir;
    glm::vec4 sunColor;
    glm::vec4 skyColor;
    glm::vec4 groundColor;
    glm::vec4 fogColor;
    glm::vec4 fogParams;      // x: fog density, y: useBark, z: impostor radius, w: impostor
    glm::vec4 cameraPosition;
    glm::vec4 cameraDir;      // xyz: horizontal camera direction, w: vertical component (impostor)
    // Tree instance local->world columns (the impostor capture space). The
    // original computes localEye = inverse(rotation) * (camera - worldCenter)
    // with rotation = mat3(model) / |column0|, so yaw and non-uniform scale
    // are undone before choosing a capture view.
    glm::vec4 modelColumn0;
    glm::vec4 modelColumn1;
    glm::vec4 modelColumn2;
    glm::vec4 modelColumn3;
};
static_assert(sizeof(VegetationFrameVS) == 288, "VegetationFrameVS drifted from 288 B");

// Fragment-side companion uniform (space3, b0) for shaders/vegetation.slang.
// SDL_GPU push uniforms are stage-local, so the lighting terms read by PSMain
// must be pushed separately from VegetationFrameVS.
struct VegetationFramePS
{
    glm::vec4 sunDir;
    glm::vec4 sunColor;
    glm::vec4 skyColor;
    glm::vec4 groundColor;
    glm::vec4 fogColor;
    glm::vec4 fogParams;      // x: fog density, y: useBark, z: useLeaf, w: isLeaf
    glm::vec4 cameraPosition;
    glm::vec4 underColour;    // rgb: underside colour, w: undersideMix
    glm::vec4 materialParams; // x: leafOpacity, y: leafRoughness, z: transmission, w: barkRoughness
    glm::vec4 channelFlags;   // x: useCut (third atlas band: cut-end rings), y: impostor
    glm::mat4 viewProjection; // world -> clip, used to project the reconstructed impostor surface point
};
static_assert(sizeof(VegetationFramePS) == 224, "VegetationFramePS drifted from 224 B");

// Sprite batch vertex uniform (M13-01 E1). right and up are the camera basis
// of the view that records the frame, so a viewport's sprite batch faces that
// viewport. Declared here and in shaders/sprite.slang only: putting it in
// mr_shared.slang would re-preprocess every existing shader.
struct SpriteFrameVS
{
    glm::mat4 viewProjection;
    glm::vec4 right;
    glm::vec4 up;
};
static_assert(sizeof(SpriteFrameVS) == 96, "SpriteFrameVS drifted from 96 B");
static_assert(
    offsetof(SpriteFrameVS, right) == 64,
    "SpriteFrameVS.right drifted from offset 64");
static_assert(
    offsetof(SpriteFrameVS, up) == 80,
    "SpriteFrameVS.up drifted from offset 80");

// Per-instance payload for the M2-05 instancing path. It is uploaded as an
// instance-rate vertex buffer, not a constant buffer: the shaders read it as
// eight float4 attributes (model columns, then normal columns), so the byte
// layout is pinned by the pipeline vertex-attribute table in renderer.cpp and
// by the checks below rather than by a shared struct in mr_shared.slang.
// The trailing skinOffset is only read by the skinned pipelines, which index
// the palette storage buffer with it; static pipelines leave it unused.
// morphOffset indexes the morph state buffer in float4 units and is read by
// the morph pipelines as the .y of the same uint2 attribute that carries
// skinOffset; 0xffffffff means "draw the base geometry".
struct SceneDrawVS
{
    glm::mat4 model;
    glm::mat4 normalMatrix;
    std::uint32_t skinOffset = 0;
    std::uint32_t morphOffset = 0xffffffffu;
    // M25 per-instance linear RGBA tint; legacy draws keep (1,1,1,1) so the
    // shaded output is bit-identical to the pre-M25 vertex layout.
    float color[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
};

// M25 HZB conservative occlusion culling blocks. Mirrors the declarations in
// shaders/hzb_cull.slang field for field; the draw command is padded to 32 B
// so slot * 32 addresses SDL's 20 B indirect indexed-draw payload directly.
struct HzbBox
{
    glm::vec4 boundsMin{ 0.0f };
    glm::vec4 boundsMax{ 0.0f };
};

struct HzbDrawCommand
{
    std::uint32_t header[4]{}; // indexCount, instanceCount, firstIndex, baseVertex
    std::uint32_t tail[4]{};   // firstInstance, reserved
};

struct HzbBuildParams
{
    std::uint32_t sourceWidth = 0;
    std::uint32_t sourceHeight = 0;
    std::uint32_t levelWidth = 0;
    std::uint32_t levelHeight = 0;
};

struct HzbCullParams
{
    glm::mat4 viewProjection{ 1.0f };
    glm::uvec4 screen{ 0u }; // width, height, hzbWidth, hzbHeight
    glm::uvec4 counts{ 0u }; // boxCount, depthValid, depthBiasBits, pad
};

static_assert(sizeof(HzbBox) == 32);
static_assert(sizeof(HzbDrawCommand) == 32);
static_assert(sizeof(HzbBuildParams) == 16);
static_assert(sizeof(HzbCullParams) == 96);

// M23 fog and weather block shared by scene, OIT, transmission, terrain, sky
// and particle fragment stages. Mirrors FogWeatherBlock in shaders/include/
// fog.slang field for field and byte for byte. The defaults (all zero) make
// mrApplyFog return its input unchanged and mrApplyWeatherSurface do nothing.
struct FogWeatherBlock
{
    // x: mode (0 off, 1 exp, 2 exp2, 3 height), y: density,
    // z: height_falloff, w: base_height.
    glm::vec4 modeDensity{ 0.0f };
    // x: start_distance, y: max_opacity, z: sun_scatter, w: unused.
    glm::vec4 startOpacity{ 0.0f };
    // rgb: fog colour, a: unused.
    glm::vec4 color{ 0.0f };
    // xyz: direction the key light travels, w: 1 when the sun is active.
    glm::vec4 sunDirection{ 0.0f };
    // rgb: key light colour, a: unused.
    glm::vec4 sunColor{ 0.0f };
    // x: wind_x, y: wind_z, z: wetness, w: snow_cover.
    glm::vec4 windWetness{ 0.0f };
    // x: rain, y: snow, z/w: unused.
    glm::vec4 rainSnow{ 0.0f };
};
static_assert(sizeof(FogWeatherBlock) == 112, "FogWeatherBlock drifted from 112 B");

struct SceneFramePS
{
    glm::vec4 cameraPosition;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyAmbient;
    glm::vec4 groundAmbient;
    glm::mat4 lightViewProjection;
    glm::vec4 shadowParams;
    glm::vec4 shadowTexel;
    glm::vec4 iblParams;
    glm::vec4 oitParams;
    // x: 0 off, 1 normals, 2 material, 3 screen-space ao. Line debug views leave
    // it zero so the scene shader takes the untouched lighting path.
    glm::vec4 debugParams;
    // M21-01/02 cascaded directional shadows. Everything above keeps its frozen
    // offset; the cascade block is appended and is only read while
    // cascadeParams.x > 1, so the single-map path stays byte-identical.
    glm::mat4 cascadeLightViewProjection[4];
    glm::mat4 cascadeCameraView;
    // Per cascade: x depth bias (NDC z), y normal offset (world), z PCF radius
    // (texels), w 1 when the layer has casters this frame, 0 for an empty layer.
    glm::vec4 cascadeShadowParams[4];
    // Per cascade: x 1 / shadow map size, y world units per texel, z split far
    // (view-space depth), w split near.
    glm::vec4 cascadeTexel[4];
    // x active cascade count, y blend band ratio, z camera near, w camera far.
    glm::vec4 cascadeParams;
    // M23: fog and weather block appended after every frozen cascade field.
    FogWeatherBlock fogWeather;
};
static_assert(sizeof(SceneFramePS) == 800, "SceneFramePS drifted from 800 B");
static_assert(offsetof(SceneFramePS, fogWeather) == 688,
    "SceneFramePS.fogWeather drifted from offset 688");
static_assert(offsetof(SceneFramePS, cascadeLightViewProjection) == 224,
    "SceneFramePS.cascadeLightViewProjection drifted from offset 224");
static_assert(offsetof(SceneFramePS, cascadeCameraView) == 480,
    "SceneFramePS.cascadeCameraView drifted from offset 480");
static_assert(offsetof(SceneFramePS, cascadeShadowParams) == 544,
    "SceneFramePS.cascadeShadowParams drifted from offset 544");
static_assert(offsetof(SceneFramePS, cascadeTexel) == 608,
    "SceneFramePS.cascadeTexel drifted from offset 608");
static_assert(offsetof(SceneFramePS, cascadeParams) == 672,
    "SceneFramePS.cascadeParams drifted from offset 672");

// M22 terrain. Kept out of mr_shared.slang so the pre-M22 shader products
// preprocess byte for byte as before; terrain.slang repeats these definitions.
// center.xy is the camera-snapped world XZ shared by every clipmap level;
// heightInfo is (width, height, 1/width, 1/height); heightWorld is
// (originX, originZ, 1/spacing, spacing).
struct TerrainFrameVS
{
    glm::mat4 viewProjection;
    glm::vec4 center;
    glm::vec4 heightInfo;
    glm::vec4 heightWorld;
};

// Mirrors TerrainFramePS in shaders/terrain.slang. The first block is the
// SceneFramePS field order, extended with the terrain bindings the fragment
// stage needs: world extent, splat dimensions, per-layer tiling and the
// (roughness, hasNormal) pair per layer.
struct TerrainFramePS
{
    glm::vec4 cameraPosition;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyAmbient;
    glm::vec4 groundAmbient;
    glm::mat4 lightViewProjection;
    glm::vec4 shadowParams;
    glm::vec4 shadowTexel;
    glm::vec4 iblParams;
    glm::vec4 debugParams;
    glm::mat4 cascadeLightViewProjection[4];
    glm::mat4 cascadeCameraView;
    glm::vec4 cascadeShadowParams[4];
    glm::vec4 cascadeTexel[4];
    glm::vec4 cascadeParams;
    glm::vec4 terrainWorld;
    glm::vec4 splatParams;
    glm::vec4 layerTiling[4];
    glm::vec4 layerInfo[4];
    // (heightWidth, heightHeight, 1 / spacing, spacing)
    glm::vec4 heightGrid;
    // M23: fog and weather block appended after every frozen terrain field.
    FogWeatherBlock fogWeather;
};

struct TerrainPrepassPS
{
    glm::mat4 view;
};

// M27 water. Kept out of mr_shared.slang so every pre-M27 shader product
// preprocesses byte for byte as before; water.slang repeats these definitions.
// WaterFrameVS is pushed per body: center.xy is the snapped grid centre,
// center.z is the per-body grid scale and center.w is the wave LOD fade base.
struct WaterFrameVS
{
    glm::mat4 viewProjection;
    glm::vec4 center;
    glm::vec4 bounds;
    glm::vec4 waveA;       // level, waveHeight, waveLength, waveSpeed
    glm::vec4 advection;   // dir.x, dir.y, advect, time
};

// Mirrors WaterFramePS in shaders/water.slang. The CSM prefix matches
// TerrainFramePS so both stages can use the same cascade selection equations.
struct WaterFramePS
{
    glm::vec4 cameraPosition;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyAmbient;
    glm::vec4 groundAmbient;
    glm::mat4 lightViewProjection;
    glm::vec4 shadowParams;
    glm::vec4 shadowTexel;
    glm::vec4 iblParams;
    glm::vec4 debugParams;
    glm::mat4 cascadeLightViewProjection[4];
    glm::mat4 cascadeCameraView;
    glm::vec4 cascadeShadowParams[4];
    glm::vec4 cascadeTexel[4];
    glm::vec4 cascadeParams;
    glm::vec4 screenParams;    // 1/w, 1/h, near, far
    FogWeatherBlock fogWeather;
};

// Per-body tail pushed in its own fragment uniform slot so the frame block
// above is pushed once for the entire water pass.
struct WaterBodyPS
{
    glm::vec4 waterBounds;     // minX, minZ, maxX, maxZ
    glm::vec4 waterLevel;      // level, absorption, roughness, flags
    glm::vec4 waveParams;      // waveHeight, waveLength, waveSpeed, time
    glm::vec4 waveAdvection;   // dir.x, dir.y, advect, hasTerrain
    glm::vec4 shallowColor;
    glm::vec4 deepColor;
    glm::vec4 waterExtra;      // refraction, foamWidth, foamIntensity, bedHeight
    glm::vec4 heightGrid;      // width, height, 1 / spacing, spacing
    glm::vec4 heightWorld;     // originX, originZ, 1 / width, 1 / height
};

inline constexpr std::uint32_t kWaterFragmentSamplers = 7u;
inline constexpr std::uint32_t kWaterSlotColorCopy = 0u;
inline constexpr std::uint32_t kWaterSlotDepthCopy = 1u;
inline constexpr std::uint32_t kWaterSlotShadow = 2u;
inline constexpr std::uint32_t kWaterSlotHeight = 3u;
inline constexpr std::uint32_t kWaterSlotIblFirst = 4u;
inline constexpr std::uint32_t kWaterClusterStorageFirstSlot =
    kWaterFragmentSamplers;
static_assert(sizeof(TerrainFrameVS) == 112, "TerrainFrameVS drifted from 112 B");
static_assert(sizeof(TerrainFramePS) == 960, "TerrainFramePS drifted from 960 B");
static_assert(offsetof(TerrainFramePS, fogWeather) == 848,
    "TerrainFramePS.fogWeather drifted from offset 848");
static_assert(offsetof(TerrainFramePS, terrainWorld) == 672);
static_assert(offsetof(TerrainFramePS, splatParams) == 688);
static_assert(offsetof(TerrainFramePS, layerTiling) == 704);
static_assert(offsetof(TerrainFramePS, layerInfo) == 768);
static_assert(offsetof(TerrainFramePS, heightGrid) == 832);
static_assert(sizeof(TerrainPrepassPS) == 64);
static_assert(sizeof(WaterFrameVS) == 128);
static_assert(offsetof(WaterFrameVS, center) == 64);
static_assert(sizeof(WaterFramePS) == 800);
static_assert(offsetof(WaterFramePS, cascadeLightViewProjection) == 208);
static_assert(offsetof(WaterFramePS, cascadeParams) == 656);
static_assert(offsetof(WaterFramePS, screenParams) == 672);
static_assert(offsetof(WaterFramePS, fogWeather) == 688);
static_assert(sizeof(WaterBodyPS) == 144);
static_assert(kWaterFragmentSamplers == 7u);
static_assert(kWaterClusterStorageFirstSlot == 7u);
static_assert(std::is_trivially_copyable_v<WaterFrameVS>);
static_assert(std::is_trivially_copyable_v<WaterFramePS>);
static_assert(std::is_trivially_copyable_v<WaterBodyPS>);
static_assert(std::is_trivially_copyable_v<TerrainFrameVS>);
static_assert(std::is_trivially_copyable_v<TerrainFramePS>);
static_assert(std::is_trivially_copyable_v<TerrainPrepassPS>);

// M23 particle renderer. The instance stream mirrors particle::RenderInstance
// and the five float4 attributes of shaders/particle.slang.
struct ParticleInstance
{
    glm::vec4 positionSize;
    glm::vec4 color;
    glm::vec4 misc;
    glm::vec4 uvRect;
    glm::vec4 velocity;
};
static_assert(sizeof(ParticleInstance) == 80, "ParticleInstance drifted from 80 B");
static_assert(offsetof(ParticleInstance, uvRect) == 48,
    "ParticleInstance.uvRect drifted from offset 48");

// Vertex uniform (per particle draw): the camera basis, the simulation clock
// and the weather selector. timing is (time, weatherMode, unused, unused).
struct ParticleFrameVS
{
    glm::mat4 viewProjection;
    glm::vec4 cameraPosition;
    glm::vec4 cameraRight;
    glm::vec4 cameraUp;
    glm::vec4 timing;
    glm::vec4 wind;
};
static_assert(sizeof(ParticleFrameVS) == 144, "ParticleFrameVS drifted from 144 B");

// Fragment uniform: the shared fog block plus (weatherMode, near, far,
// softRange), the reciprocal target size in screen.xy and the camera position
// (.w = 1 for a perspective camera, 0 for orthographic).
struct ParticleFramePS
{
    FogWeatherBlock fogWeather;
    glm::vec4 params;
    glm::vec4 screen;
    glm::vec4 cameraPosition;
};
static_assert(sizeof(ParticleFramePS) == 160, "ParticleFramePS drifted from 160 B");
static_assert(offsetof(ParticleFramePS, params) == 112,
    "ParticleFramePS.params drifted from offset 112");
static_assert(offsetof(ParticleFramePS, cameraPosition) == 144,
    "ParticleFramePS.cameraPosition drifted from offset 144");
static_assert(std::is_trivially_copyable_v<ParticleFrameVS>);
static_assert(std::is_trivially_copyable_v<ParticleFramePS>);

// The particle pipeline declares five instance-rate float4 attributes; the
// weather draws reuse the same shader with a dummy instance buffer bound.
inline constexpr std::uint32_t kParticleInstanceAttributes = 5;

// Texture slots follow the bind order in scene_shade.slang: baseColor,
// metallicRoughness, normal, occlusion, emissive, specular, specularColor,
// clearcoat, clearcoatNormal, sheenColor, anisotropy, iridescenceThickness.
// uvTransformA holds (m00, m01, m10, m11) and uvTransformB holds
// (offset.x, offset.y). Identity transforms are written explicitly so the
// shader never branches on presence.
//
// The stage has sixteen sampler slots and the shadow map plus the three IBL
// views own the last four, which is why only five of the eight layered-material
// maps fit: the other three fall back to their extension factors.
//
// M6-04 compiles the scene fragment entry once per material-prefix length. The
// tier says how many maps the stage declares and the shadow map plus the three
// IBL views are packed right behind that prefix, so a tier that declares fewer
// maps owns fewer samplers. Full is index 0: every pre-M6-04 constant keeps its
// position, and the narrow tiers are purely appended to the tables.
enum class MaterialTier : std::uint8_t
{
    Full = 0,      // twelve maps, the shipped scene.frag and oit.frag
    BaseColor = 1, // baseColor only, scene_mat1.frag
    None = 2       // no material map at all, scene_mat0.frag
};

inline constexpr std::size_t kMaterialTierCount = 3;
inline constexpr std::size_t kMaterialTextureSlots = 12;
// Declared material slots per tier; slot n of a tier is the n-th map.
inline constexpr std::array<std::size_t, kMaterialTierCount> kMaterialTierSlots{
    kMaterialTextureSlots, 1, 0};
// The shadow map and the irradiance, prefiltered and BRDF-LUT views, always
// dense behind the material prefix.
inline constexpr std::uint32_t kEnvironmentSamplers = 4;
inline constexpr std::uint32_t kSceneFragmentSamplersFull = 16;
// Samplers each tier's fragment stage is created with.
inline constexpr std::array<std::uint32_t, kMaterialTierCount> kSceneFragmentSamplers{
    kSceneFragmentSamplersFull, 5, 4};
inline constexpr std::uint32_t kMaterialSlotClearcoat = 7;
inline constexpr std::uint32_t kMaterialSlotClearcoatNormal = 8;
inline constexpr std::uint32_t kMaterialSlotSheenColor = 9;
inline constexpr std::uint32_t kMaterialSlotAnisotropy = 10;
inline constexpr std::uint32_t kMaterialSlotIridescenceThickness = 11;
// The full tier's environment slots; a narrow tier moves them to
// kMaterialTierSlots[tier] and kMaterialTierSlots[tier] + 1.
inline constexpr std::uint32_t kShadowTextureSlot = 12;
inline constexpr std::uint32_t kIblFirstTextureSlot = 13;

// SDL numbers fragment storage buffers from slot 0 in its own namespace, so
// the Forward+ cluster buffers declared at t16..t19, space2 bind at slots
// 0..3: lights, counts, indices, params (M6-01 P2).
inline constexpr std::uint32_t kClusterStorageFirstSlot = 0;
inline constexpr std::uint32_t kClusterStorageBufferCount = 4;

// --- M6-03 screen-space ambient occlusion --------------------------------
// The AO factor reaches the pixel stage as a read-only storage buffer because
// every sampler slot is spent. Its D3D12 register is the buffer's own slot plus
// the sampler count of the stage, which is why the same slot number 0 lands on
// t16 for a twelve-map stage and t20 once the four cluster buffers are there:
// SDL charges pixel storage buffers right behind numSamplers + numStorageTextures.
// A fragment storage slot therefore has to be read together with the family.
inline constexpr std::uint32_t kAoStorageSlotLegacy = 0;
inline constexpr std::uint32_t kAoStorageSlotForwardPlus =
    kClusterStorageFirstSlot + kClusterStorageBufferCount;
inline constexpr std::uint32_t kAoFragmentStorageCount = 1;
// Float elements before the texels: width, height, reserved, reserved. The
// header is how a fragment stage indexes the buffer without a screen-size
// uniform; the scene stages have no free uniform slot to carry one.
inline constexpr std::uint32_t kAoHeaderElements = 4;

// The depth-normal prepass. Its fragment stage is one sampler (the base colour
// map for the MASK cutout) and two uniform buffers, and it reuses the shipped
// scene vertex shaders, so it has no vertex product of its own.
struct PrepassPS
{
    glm::mat4 view;
};

inline constexpr std::uint32_t kPrepassFragmentSamplers = 1;
inline constexpr std::uint32_t kPrepassFragmentUniformBuffers = 2;

// ssao.slang and ao_blur.slang both run one thread per 8x8 texel tile.
struct AoComputeParams
{
    glm::mat4 projection;
    // x: width, y: height, zw: 1 / width, 1 / height.
    glm::vec4 viewport;
    // x: radius in view units, yz: unused, w: 1 when the prepass ran this frame.
    glm::vec4 aoParams;
};

struct AoBlurComputeParams
{
    // x: width, y: height, z: intensity, w: unused.
    glm::vec4 blurParams;
};

inline constexpr std::uint32_t kAoComputeTile = 8;

// The transmission pass has its own fragment shader: the scene/OIT sixteen
// slots are full, so it keeps the five core maps plus specular/specularColor
// and spends the remaining nine on transmission, thickness, the two diffuse
// transmission maps, the pre-transmission color copy, the shadow map and the
// three IBL views. M5-04 fills the stage to the 16-sampler limit, so no further
// material map can be added without changing the architecture.
inline constexpr std::uint32_t kTransmissionFragmentSamplers = 16;
inline constexpr std::uint32_t kTransmissionSlotTransmission = 7;
inline constexpr std::uint32_t kTransmissionSlotThickness = 8;
inline constexpr std::uint32_t kTransmissionSlotDiffuseTransmission = 9;
inline constexpr std::uint32_t kTransmissionSlotDiffuseTransmissionColor = 10;
inline constexpr std::uint32_t kTransmissionSlotSceneColor = 11;
inline constexpr std::uint32_t kTransmissionSlotShadow = 12;
inline constexpr std::uint32_t kTransmissionSlotIblFirst = 13;
// The CPU-side binding array carries every material texture any pass can bind:
// 0..11 for scene/OIT, 12..15 for the transmission pass.
inline constexpr std::size_t kMaterialBindingSlots = kMaterialTextureSlots + 4;
inline constexpr std::uint32_t kMaterialBindingTransmission = 12;
inline constexpr std::uint32_t kMaterialBindingThickness = 13;
inline constexpr std::uint32_t kMaterialBindingDiffuseTransmission = 14;
inline constexpr std::uint32_t kMaterialBindingDiffuseTransmissionColor = 15;

// extensionParams.z bit set. The shader reads it once and keeps the original
// lighting path for materials that do not opt into an extension.
inline constexpr std::uint32_t kMaterialFlagUnlit = 1u << 0;
inline constexpr std::uint32_t kMaterialFlagIor = 1u << 1;
inline constexpr std::uint32_t kMaterialFlagSpecular = 1u << 2;
inline constexpr std::uint32_t kMaterialFlagClearcoat = 1u << 3;
inline constexpr std::uint32_t kMaterialFlagSheen = 1u << 4;
inline constexpr std::uint32_t kMaterialFlagAnisotropy = 1u << 5;
inline constexpr std::uint32_t kMaterialFlagIridescence = 1u << 6;

struct SceneMaterialPS
{
    glm::vec4 baseColorFactor;
    glm::vec4 emissiveFactor;
    glm::vec4 factors;
    glm::vec4 textureParams;
    // rgb: KHR_materials_specular color factor, a unused.
    glm::vec4 specularColorFactor;
    // x: KHR_materials_ior, y: KHR_materials_specular factor, z: kMaterialFlag* bits.
    glm::vec4 extensionParams;
    // x: clearcoat factor, y: clearcoat roughness, z: coat normal scale,
    // w: 1 when the coat-normal UV transform is non-identity.
    glm::vec4 clearcoatParams;
    // rgb: sheen color factor, a: sheen roughness.
    glm::vec4 sheenParams;
    // x: anisotropy strength, y: rotation (radians), z: 1 when a direction map
    // is bound, w: 1 when its UV transform is non-identity.
    glm::vec4 anisotropyParams;
    // x: iridescence factor, y: film IOR, z/w: thickness min/max in nanometres.
    glm::vec4 iridescenceParams;
    glm::vec4 uvTransformA[kMaterialTextureSlots];
    glm::vec4 uvTransformB[kMaterialTextureSlots];
};

// The transmission pass owns its UV transforms so SceneMaterialPS can stay at
// 544 B and every pre-M5-03 shader product keep its bytes. transmissionParams
// holds (factor, thickness, attenuationDistance, ior); attenuationColor.w is 1
// when KHR_materials_volume is active. diffuseParams holds (factor, dispersion,
// 1 when the draw uses the diffuse-transmission mode, 1 when dispersion is on);
// diffuseColor.rgb is the diffuse transmission color factor.
struct TransmissionPS
{
    glm::mat4 viewProjection;
    glm::vec4 screenParams;
    glm::vec4 transmissionParams;
    glm::vec4 attenuationColor;
    glm::vec4 transmissionUvA;
    glm::vec4 transmissionUvB;
    glm::vec4 thicknessUvA;
    glm::vec4 thicknessUvB;
    glm::vec4 diffuseParams;
    glm::vec4 diffuseColor;
    glm::vec4 diffuseUvA;
    glm::vec4 diffuseUvB;
    glm::vec4 diffuseColorUvA;
    glm::vec4 diffuseColorUvB;
};

// Mirrors SceneLightPS/SceneLightsPS in mr_shared.slang. type: 0 directional,
// 1 point, 2 spot; cone is (inner cosine, outer cosine) for spots.
struct SceneLightPS
{
    glm::vec4 positionRange;
    glm::vec4 directionType;
    glm::vec4 colorIntensity;
    glm::vec4 cone;
};

struct SceneLightsPS
{
    glm::vec4 counts;
    SceneLightPS lights[light::kMaxPunctualLights];
};

struct SkyPSUniforms
{
    glm::mat4 inverseViewProjection;
    // M23: sky fog evaluation needs the camera position and the same block the
    // surface stages carry, plus the debug selector for the fog coverage view.
    glm::vec4 cameraPosition{ 0.0f };
    FogWeatherBlock fogWeather;
    glm::vec4 debugParams{ 0.0f };
};

struct TonemapPSUniforms
{
    float exposure;
    std::uint32_t outputSrgb;
    std::uint32_t oitEnabled;
    std::uint32_t bloomEnabled;
    float bloomIntensity;
    std::uint32_t debugView;
    // M23: 1 when the premultiplied particle layer is composited after the OIT
    // resolve. Keeps the historical 32 B layout by using the old padding word.
    std::uint32_t particleEnabled;
    float padding;
};

// Shared by the three bloom passes; z of thresholdKnee carries the exposure so
// the prefilter thresholds display-referred values.
struct BloomPSUniforms
{
    glm::vec4 thresholdKnee;
    glm::vec4 texelSize;
};

struct FxaaPSUniforms
{
    glm::vec2 rcpFrame;
    float targetSrgb;
    float padding;
};

// M16-01 / M24 TAA resolve. inverseViewProjection is the jittered VP of the
// current frame (so current depth reprojects into world space);
// previousViewProjection is the unjittered VP of the previous frame shared
// with the motion pass. params: x/y = 1 / target size, z = history weight,
// w = 1 when the slot holds a usable history. knobs: x = sharpening,
// y = motion vectors enabled, zw = previous minus current jitter in UV.
struct TaaPSUniforms
{
    glm::mat4 inverseViewProjection;
    glm::mat4 previousViewProjection;
    glm::vec4 params;
    glm::vec4 knobs;
};
static_assert(sizeof(TaaPSUniforms) == 160, "TaaPSUniforms drifted from 160 B");

// M24 motion pass. The current and previous view-projection matrices exclude
// camera jitter; the TAA resolve accounts for its own jitter separately.
struct MotionFrameVS
{
    glm::mat4 viewProjection;
    glm::mat4 previousViewProjection;
};
static_assert(sizeof(MotionFrameVS) == 128, "MotionFrameVS drifted from 128 B");

// Instance-rate layout: current model columns, previous model columns, then
// packed offsets (x skin, y prevSkin, z morph, w prevMorph) = 9 float4 = 144 B.
struct MotionDrawVS
{
    glm::mat4 model;
    glm::mat4 previousModel;
    std::uint32_t skinOffset = 0;
    std::uint32_t previousSkinOffset = 0;
    std::uint32_t morphOffset = 0xffffffffu;
    std::uint32_t previousMorphOffset = 0xffffffffu;
};
static_assert(sizeof(MotionDrawVS) == 144, "MotionDrawVS drifted from 144 B");
inline constexpr std::uint32_t kMotionFragmentSamplers = 2u;

struct ShadowDebugPSUniforms
{
    glm::vec4 params;
};

struct SkyCubePSUniforms
{
    glm::vec4 face;
    glm::vec4 lightDirectionIntensity;
    glm::vec4 lightColor;
    glm::vec4 skyZenith;
    glm::vec4 skyHorizon;
    glm::vec4 groundColor;
};

struct IblFilterPSUniforms
{
    glm::vec4 faceParams;
    glm::vec4 sourceParams;
};

// Layout checks live here, next to the structs, so every translation unit that
// includes this header validates them at compile time. A runtime copy in the
// test binary can be skipped (stale build) and silently drift.
static_assert(std::is_trivially_copyable_v<SceneFrameVS>);
static_assert(std::is_trivially_copyable_v<SceneDrawVS>);
static_assert(std::is_trivially_copyable_v<SceneFramePS>);
static_assert(std::is_trivially_copyable_v<SceneMaterialPS>);
static_assert(std::is_trivially_copyable_v<TransmissionPS>);
static_assert(std::is_trivially_copyable_v<SceneLightsPS>);
static_assert(std::is_trivially_copyable_v<SkyPSUniforms>);
static_assert(std::is_trivially_copyable_v<TonemapPSUniforms>);
static_assert(std::is_trivially_copyable_v<BloomPSUniforms>);
static_assert(std::is_trivially_copyable_v<FxaaPSUniforms>);
static_assert(std::is_trivially_copyable_v<TaaPSUniforms>);
static_assert(std::is_trivially_copyable_v<ShadowDebugPSUniforms>);
static_assert(std::is_trivially_copyable_v<SkyCubePSUniforms>);
static_assert(std::is_trivially_copyable_v<IblFilterPSUniforms>);

static_assert(sizeof(SceneFrameVS) == 64);
static_assert(sizeof(SceneDrawVS) == 152);
static_assert(offsetof(SceneDrawVS, model) == 0);
static_assert(offsetof(SceneDrawVS, normalMatrix) == 64);
static_assert(offsetof(SceneDrawVS, skinOffset) == 128);
static_assert(offsetof(SceneDrawVS, morphOffset) == 132);
static_assert(offsetof(SceneDrawVS, color) == 136);
static_assert(sizeof(SceneFramePS) == 800);
static_assert(offsetof(SceneFramePS, lightViewProjection) == 80);
static_assert(offsetof(SceneFramePS, shadowParams) == 144);
static_assert(offsetof(SceneFramePS, shadowTexel) == 160);
static_assert(offsetof(SceneFramePS, iblParams) == 176);
static_assert(offsetof(SceneFramePS, oitParams) == 192);
static_assert(offsetof(SceneFramePS, debugParams) == 208);
static_assert(sizeof(SceneMaterialPS) == 544);
static_assert(kSceneFragmentSamplersFull == kMaterialTextureSlots + kEnvironmentSamplers);
static_assert(kMaterialTierSlots[0] == kMaterialTextureSlots);
static_assert(kSceneFragmentSamplers[0] == kSceneFragmentSamplersFull);
// Every tier's sampler count is its own material prefix plus the environment,
// which is what keeps a narrow stage under SDL's per-stage limit.
static_assert(kSceneFragmentSamplers[1] ==
    kMaterialTierSlots[1] + kEnvironmentSamplers);
static_assert(kSceneFragmentSamplers[2] ==
    kMaterialTierSlots[2] + kEnvironmentSamplers);
static_assert(kTransmissionFragmentSamplers == kTransmissionSlotIblFirst + 3);
static_assert(kMaterialBindingSlots == 16);
static_assert(offsetof(SceneMaterialPS, specularColorFactor) == 64);
static_assert(offsetof(SceneMaterialPS, extensionParams) == 80);
static_assert(offsetof(SceneMaterialPS, clearcoatParams) == 96);
static_assert(offsetof(SceneMaterialPS, sheenParams) == 112);
static_assert(offsetof(SceneMaterialPS, anisotropyParams) == 128);
static_assert(offsetof(SceneMaterialPS, iridescenceParams) == 144);
static_assert(offsetof(SceneMaterialPS, uvTransformA) == 160);
static_assert(offsetof(SceneMaterialPS, uvTransformB) == 352);
static_assert(sizeof(TransmissionPS) == 272);
static_assert(offsetof(TransmissionPS, screenParams) == 64);
static_assert(offsetof(TransmissionPS, transmissionParams) == 80);
static_assert(offsetof(TransmissionPS, attenuationColor) == 96);
static_assert(offsetof(TransmissionPS, transmissionUvA) == 112);
static_assert(offsetof(TransmissionPS, transmissionUvB) == 128);
static_assert(offsetof(TransmissionPS, thicknessUvA) == 144);
static_assert(offsetof(TransmissionPS, thicknessUvB) == 160);
static_assert(offsetof(TransmissionPS, diffuseParams) == 176);
static_assert(offsetof(TransmissionPS, diffuseColor) == 192);
static_assert(offsetof(TransmissionPS, diffuseUvA) == 208);
static_assert(offsetof(TransmissionPS, diffuseUvB) == 224);
static_assert(offsetof(TransmissionPS, diffuseColorUvA) == 240);
static_assert(offsetof(TransmissionPS, diffuseColorUvB) == 256);
static_assert(sizeof(SceneLightPS) == 64);
static_assert(sizeof(SceneLightsPS) == 16 + 64 * light::kMaxPunctualLights);
static_assert(offsetof(SceneLightsPS, lights) == 16);
static_assert(sizeof(SkyPSUniforms) == 208);
static_assert(offsetof(SkyPSUniforms, cameraPosition) == 64);
static_assert(offsetof(SkyPSUniforms, fogWeather) == 80);
static_assert(offsetof(SkyPSUniforms, debugParams) == 192);
static_assert(sizeof(TonemapPSUniforms) == 32);
static_assert(offsetof(TonemapPSUniforms, bloomEnabled) == 12);
static_assert(offsetof(TonemapPSUniforms, bloomIntensity) == 16);
static_assert(offsetof(TonemapPSUniforms, debugView) == 20);
static_assert(offsetof(TonemapPSUniforms, particleEnabled) == 24);
static_assert(sizeof(BloomPSUniforms) == 32);
static_assert(sizeof(FxaaPSUniforms) == 16);
static_assert(sizeof(ShadowDebugPSUniforms) == 16);
static_assert(sizeof(SkyCubePSUniforms) == 96);
static_assert(sizeof(IblFilterPSUniforms) == 32);
static_assert(std::is_trivially_copyable_v<PrepassPS>);
static_assert(std::is_trivially_copyable_v<AoComputeParams>);
static_assert(std::is_trivially_copyable_v<AoBlurComputeParams>);
static_assert(sizeof(PrepassPS) == 64);
static_assert(sizeof(AoComputeParams) == 96);
static_assert(offsetof(AoComputeParams, viewport) == 64);
static_assert(offsetof(AoComputeParams, aoParams) == 80);
static_assert(sizeof(AoBlurComputeParams) == 16);
// The AO slot is a storage-buffer index, not a register, so the two families
// differ only by the cluster block in front of them.
static_assert(kAoStorageSlotLegacy == 0u);
static_assert(kAoStorageSlotForwardPlus ==
    kClusterStorageFirstSlot + kClusterStorageBufferCount);
static_assert(kAoFragmentStorageCount == 1u);
static_assert(kAoComputeTile == 8u);

}
