#pragma once

#include "asset/gltf.h"
#include "gpu/resources.h"
#include "render/punctual_light.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace mr::gpu {
class Device;
}

namespace mr {
class Renderer;
}

namespace mr::cluster {

// P1 layout of the Forward+ 2D clusters. These constants and the two structs
// below are the C++ half of the contract shaders/cluster_build.slang reads; the
// static_asserts pin the byte layout so a drifted field turns into a compile
// error instead of a tile list that names the wrong light.
inline constexpr std::uint32_t kTileSize = 16u;
inline constexpr std::uint32_t kMaxLights = 256u;
inline constexpr std::uint32_t kMaxIndicesPerTile = 64u;
inline constexpr std::uint32_t kOverflowBit = 0x80000000u;
inline constexpr std::uint32_t kCountMask = 0x7fffffffu;

// 16 B: copied into a read-only storage buffer, not a uniform buffer. The
// transmission fragment stage already owns b0..b3, so cluster params have to
// stay out of the uniform space (M6-01 freeze).
struct Params
{
    std::uint32_t lightCount = 0;
    std::uint32_t tilesX = 0;
    std::uint32_t tilesY = 0;
    std::uint32_t tileSize = kTileSize;
};

// 80 B: SceneLightPS (64 B) followed by the view-space center and range the
// compute stage projects. The first four fields keep the exact meaning they
// have in SceneLightsPS, so P2 can feed one field layout to both paths.
struct Light
{
    glm::vec4 positionRange;
    glm::vec4 directionType;
    glm::vec4 colorIntensity;
    glm::vec4 cone;
    glm::vec4 viewCenterRange;
};

// 80 B compute-only uniform: the forward projection and the viewport the
// tangent-cone projection needs. The freeze's compute binding row named only
// lights/params, so this is the one implementation-time addition of P1.
struct View
{
    glm::mat4 projection;
    // x: width, y: height, z: near plane, w: reserved.
    glm::vec4 viewport;
};

static_assert(sizeof(Params) == 16);
static_assert(offsetof(Params, tilesX) == 4);
static_assert(offsetof(Params, tilesY) == 8);
static_assert(offsetof(Params, tileSize) == 12);
static_assert(sizeof(Light) == 80);
static_assert(offsetof(Light, directionType) == 16);
static_assert(offsetof(Light, colorIntensity) == 32);
static_assert(offsetof(Light, cone) == 48);
static_assert(offsetof(Light, viewCenterRange) == 64);
static_assert(sizeof(View) == 80);
static_assert(offsetof(View, viewport) == 64);
static_assert(std::is_trivially_copyable_v<Params>);
static_assert(std::is_trivially_copyable_v<Light>);
static_assert(std::is_trivially_copyable_v<View>);

// The clustered pool is exactly the finite-range point/spot set; non-key
// directional lights and range = 0 point/spot lights belong to the global pool
// and are not candidates here.
bool isClusterable(const asset::PunctualLight& light);

// Frozen activation rules of M6-01: Auto turns Forward+ on once the scene has
// more non-key lights than the global slots and at least one finite-range
// point/spot candidate; --forward-plus forces it on, --no-forward-plus off.
// A forced-on scene whose clustered pool ends up empty falls back to the
// pre-M6-01 loop, which is what keeps the switch safe on every asset.
enum class ForwardPlusMode
{
    Auto,
    On,
    Off
};

struct Activation
{
    bool active = false;
    // Stable text for the `Forward+:` diagnostic line.
    const char* reason = "";
};

Activation decideForwardPlus(
    ForwardPlusMode mode,
    std::size_t nonKeyCandidates,
    std::size_t clusterableCandidates,
    std::size_t clusteredSelected);

struct ClusterSelection
{
    std::vector<asset::PunctualLight> lights;
    // Candidate index of each entry in lights, for mapping back to the scene.
    std::vector<std::size_t> indices;
    std::size_t total = 0;
    std::size_t clusterable = 0;
    std::size_t droppedByRange = 0;
    std::size_t droppedByLimit = 0;
};

// Stable importance ranking restricted to finite-range point/spot lights. The
// score is the same light::importance() the global selection uses, so a light
// cannot rank differently depending on which pool it lands in.
ClusterSelection selectClusteredLights(
    const std::vector<asset::PunctualLight>& candidates,
    const glm::vec3& boundsMin,
    const glm::vec3& boundsMax,
    std::size_t maxLights = kMaxLights);

// The two pools do not overlap: global keeps the directional and range = 0
// candidates under the eight-slot cap, clustered keeps the finite-range
// point/spot candidates under the 256 cap, and both use the same importance
// function and stable tie order.
struct PoolSelection
{
    light::Selection global;
    // candidates[] index of each global.lights entry.
    std::vector<std::size_t> globalIndices;
    ClusterSelection clustered;
};

PoolSelection selectLightPools(
    const std::vector<asset::PunctualLight>& candidates,
    const glm::vec3& boundsMin,
    const glm::vec3& boundsMax,
    std::size_t maxGlobal = light::kMaxPunctualLights,
    std::size_t maxClustered = kMaxLights);


std::uint32_t tileCount(std::uint32_t extent, std::uint32_t tileSize = kTileSize);

// Low 31 bits: stored index count. Bit 31: more than K lights hit this tile,
// and the fragment stage has to fall back to the whole clustered pool.
std::uint32_t packTileCount(std::uint32_t count);

struct PixelBounds
{
    double minX = 0.0;
    double minY = 0.0;
    double maxX = 0.0;
    double maxY = 0.0;
    bool fullScreen = false;
    bool empty = true;
};

// Tangent-cone screen AABB of one view-space sphere, in pixels with y down.
// The shader runs the float version of the same formula; the CPU reference
// stays in double and takes an explicit inflation so the probe can build a
// tight set and an upper-bound set around it.
PixelBounds projectedPixelBounds(
    const glm::vec3& viewCenter,
    float radius,
    const View& view,
    double inflationPixels = 0.0);

struct TileSets
{
    std::uint32_t tilesX = 0;
    std::uint32_t tilesY = 0;
    // One ascending light-index list per tile, row-major like the shader.
    std::vector<std::vector<std::uint32_t>> tiles;
};

// Tiles whose pixel rectangle intersects the projected AABB inflated by
// `inflationPixels`. Inflation 0 is the tight analytic set; kTileSize is the
// conservative upper bound the probe checks the GPU list against.
void buildTileSets(
    const View& view,
    const std::vector<Light>& lights,
    double inflationPixels,
    TileSets& result);

// CPU mirror of cluster_build.slang: one thread per tile, ascending light scan,
// first K indices stored, overflow marked in bit 31. Used by unit tests; the
// probe compares the GPU output with the exact/conservative sets instead so a
// float boundary difference is not reported as a correctness failure.
void buildTileLists(
    const View& view,
    const std::vector<Light>& lights,
    std::vector<std::uint32_t>& counts,
    std::vector<std::uint32_t>& indices);

// --cluster-probe: read counts/indices back and check that every tile holds
// every tight-set light and nothing outside the conservative bound. False means
// at least one tile disagreed, and the caller exits non-zero.
bool runClusterProbe(
    gpu::Device& device,
    Renderer& renderer,
    const std::string& shaderPath,
    std::string& error);

}
