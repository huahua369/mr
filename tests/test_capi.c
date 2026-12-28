/* M7-00 S2 ABI unit test.
 *
 * This translation unit is C11, and <mr/mr.h>, <mr/mr_interop.h> plus the import
 * library are the only parts of the project it can see -- that is the build-time
 * half of the "C clean" criterion: the public headers need no C++, no SDL include
 * path and no src/ header. Everything asserted here is device-free, because the
 * CI arms that run ctest have no GPU: not one call below opens a window.
 *
 * The header is pure ASCII on purpose (mr_build_options' /utf-8 does not reach
 * a target that links libmr PRIVATE), so this file keeps to ASCII too.
 */
#include <mr/mr.h>
#include <mr/mr_interop.h>

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(int condition, const char* expression, int line)
{
    if (!condition) {
        (void)printf("FAIL line %d: %s\n", line, expression);
        ++failures;
    }
}

#define CHECK(expression) check((expression), #expression, __LINE__)

/* The size-first POD rule, checked at compile time. _Static_assert is the C11
 * spelling MSVC's C mode accepts; the bare static_assert macro from
 * <assert.h> does not take offsetof there (measured: error C2057). */
_Static_assert(offsetof(MrDesc, size) == 0, "MrDesc.size must be the first field");
_Static_assert(sizeof(MrDesc) >= 4, "MrDesc must carry its own size");
_Static_assert(offsetof(MrDesc, model_path) >= 4, "the descriptor keeps size first");

/* S4 exercised the size-first rule for real: shader_dir was appended, so the v0
 * span stayed 52 bytes and the library reads the tail only above it. E6 and E4
 * each appended a generation the same way, so the rule now has four published
 * spans and every earlier one has to keep its own number. Pinned as numbers
 * because a host written in another language re-declares this layout and cannot
 * see the C library's reasoning. */
_Static_assert(MR_DESC_V0_SIZE == 52u, "the v0 layout span is frozen at 52 bytes");
_Static_assert(MR_DESC_SHADER_DIR_SIZE == 64u, "the S4 layout span ends at 64 bytes");
_Static_assert(MR_DESC_INTEROP_SIZE == 72u, "the E6 layout span ends at 72 bytes");
_Static_assert(MR_DESC_LATEST_SIZE == 76u, "the E4 tail ends the layout at 76 bytes");
_Static_assert(offsetof(MrDesc, shader_dir) == 56u, "shader_dir keeps its S4 offset");
_Static_assert(offsetof(MrDesc, interop) == 64u, "interop keeps its E6 offset");
_Static_assert(offsetof(MrDesc, retain_geometry) == 72u, "retain_geometry is the E4 tail");
_Static_assert(MR_DESC_V0_SIZE < MR_DESC_SHADER_DIR_SIZE, "S4 grew the layout");
_Static_assert(MR_DESC_SHADER_DIR_SIZE < MR_DESC_INTEROP_SIZE, "E6 grew the layout again");
_Static_assert(MR_DESC_INTEROP_SIZE < MR_DESC_LATEST_SIZE, "E4 grew the layout once more");
/* E4 is the first generation whose span is shorter than the struct: a 4-byte
 * field after two 8-byte pointers leaves the padding the C alignment owns. The
 * library reads through byte 76 and no further unless the host says otherwise,
 * which is exactly what the four spans above are for. */
_Static_assert(sizeof(MrDesc) == 80u, "the E4 field leaves four bytes of tail padding");
_Static_assert(
    MR_DESC_LATEST_SIZE < (uint32_t)sizeof(MrDesc), "the published span stops at the field");

/* The interop descriptor is size-first for the same reason and in the same way:
 * two pointers behind a uint32, with the padding the C layout of MrDesc already
 * uses. Nothing here names an SDL type, which is what lets this test compile
 * without the SDL include path the library itself needs. */
_Static_assert(offsetof(MrInteropDesc, size) == 0, "MrInteropDesc.size must be first");
_Static_assert(offsetof(MrInteropDesc, sdl_window) == 8u, "the window slot follows the padding");
_Static_assert(offsetof(MrInteropDesc, sdl_gpu_device) == 16u, "device is the last field");
_Static_assert(MR_INTEROP_V0_SIZE == 24u, "the interop v0 span is the whole struct");
_Static_assert(
    MR_INTEROP_V0_SIZE == (uint32_t)sizeof(MrInteropDesc),
    "the first interop generation is complete");

/* The event POD of M8-01 batch E7. Flat and 40 bytes, no SDL type and no union:
 * a host re-declares this layout in its own language, so every offset is pinned
 * as a number. The span ends at the last field, which is what a host writes into
 * MrEvent.size; the whole struct equals that span, so no byte is invisible. */
_Static_assert(offsetof(MrEvent, size) == 0u, "MrEvent.size must be first");
_Static_assert(offsetof(MrEvent, type) == 4u, "the event kind follows the size");
_Static_assert(offsetof(MrEvent, key) == 8u, "key is the third word");
_Static_assert(offsetof(MrEvent, button) == 12u, "button is the fourth word");
_Static_assert(offsetof(MrEvent, x) == 16u, "the pointer pair starts at 16");
_Static_assert(offsetof(MrEvent, y) == 20u, "y follows x");
_Static_assert(offsetof(MrEvent, xrel) == 24u, "relative motion starts at 24");
_Static_assert(offsetof(MrEvent, yrel) == 28u, "yrel follows xrel");
_Static_assert(offsetof(MrEvent, wheel_x) == 32u, "the wheel pair starts at 32");
_Static_assert(offsetof(MrEvent, wheel_y) == 36u, "wheel_y is the last field");
_Static_assert(MR_EVENT_V0_SIZE == 40u, "the event v0 span is frozen at 40 bytes");
_Static_assert(
    MR_EVENT_V0_SIZE == (uint32_t)sizeof(MrEvent),
    "the first event generation is complete");

/* The runtime entity POD of M7-03. One compound assertion rather than seven:
 * the whole layout is one frozen record, and a host that re-declares it in
 * another language pins the same numbers -- 48 bytes, translation at 8,
 * rotation in glTF's x, y, z, w order at 20, scale last at 36. */
_Static_assert(
    sizeof(MrEntityTransform) == 48u &&
        offsetof(MrEntityTransform, size) == 0u &&
        offsetof(MrEntityTransform, has_matrix) == 4u &&
        offsetof(MrEntityTransform, translation) == 8u &&
        offsetof(MrEntityTransform, rotation) == 20u &&
        offsetof(MrEntityTransform, scale) == 36u &&
        MR_ENTITY_TRANSFORM_V0_SIZE == 48u,
    "MrEntityTransform is the frozen 48-byte v0 layout");

/* The editor-backend layouts of M11-01 batch E1. Three size-first records, all
 * four-byte aligned, so each span is exactly its sizeof; a host re-declares them
 * in its own language and pins the same numbers. The two inputs are what a host
 * writes (the descriptor and the view), the third is what the library borrows. */
_Static_assert(
    sizeof(MrViewportDesc) == 12u &&
        offsetof(MrViewportDesc, size) == 0u &&
        offsetof(MrViewportDesc, width) == 4u &&
        offsetof(MrViewportDesc, height) == 8u &&
        MR_VIEWPORT_DESC_V0_SIZE == 12u,
    "MrViewportDesc is the frozen 12-byte v0 layout");
_Static_assert(
    sizeof(MrViewParams) == 60u &&
        offsetof(MrViewParams, size) == 0u &&
        offsetof(MrViewParams, projection) == 4u &&
        offsetof(MrViewParams, fov_y_radians) == 8u &&
        offsetof(MrViewParams, near_plane) == 12u &&
        offsetof(MrViewParams, far_plane) == 16u &&
        offsetof(MrViewParams, ortho_height) == 20u &&
        offsetof(MrViewParams, position) == 24u &&
        offsetof(MrViewParams, target) == 36u &&
        offsetof(MrViewParams, up) == 48u &&
        MR_VIEW_PARAMS_V0_SIZE == 60u,
    "MrViewParams is the frozen 60-byte v0 layout");
_Static_assert(
    sizeof(MrViewportTexture) == 24u &&
        offsetof(MrViewportTexture, size) == 0u &&
        offsetof(MrViewportTexture, format) == 4u &&
        offsetof(MrViewportTexture, width) == 8u &&
        offsetof(MrViewportTexture, height) == 12u &&
        offsetof(MrViewportTexture, texture) == 16u &&
        MR_VIEWPORT_TEXTURE_V0_SIZE == 24u,
    "MrViewportTexture is the frozen 24-byte v0 layout");

/* M7-04 publishes one new bit on MrPrimitiveInfo.flags: the runtime material
 * override. It must sit above the two import-time bits and below no other
 * field, because the struct layout is unchanged. */
_Static_assert(MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE == 4u,
    "the material-override flag is the third MrPrimitiveInfo flag bit");

/* The writable factor record of M11-03 batch E3. MrMaterialInfo's factor
 * fields with the four header words removed: 4 + 42 floats = 172 bytes, all
 * four-byte aligned, so the span is the whole struct. */
_Static_assert(
    sizeof(MrMaterialParams) == 172u &&
        offsetof(MrMaterialParams, size) == 0u &&
        offsetof(MrMaterialParams, base_color_factor) == 4u &&
        offsetof(MrMaterialParams, emissive_factor) == 20u &&
        offsetof(MrMaterialParams, specular_color_factor) == 64u &&
        offsetof(MrMaterialParams, attenuation_color) == 140u &&
        offsetof(MrMaterialParams, dispersion) == 168u &&
        MR_MATERIAL_PARAMS_V0_SIZE == 172u,
    "MrMaterialParams is the frozen 172-byte v0 layout");

/* The picking records of M11-04 batch E4. MrRay and MrBox are what a host writes,
 * MrRayHit is the answer and MrEntityList is the host-owned array a box query
 * writes through. The first three are 4-byte aligned, so each span is exactly its
 * sizeof; the fourth holds a pointer, so the padding between count and entities
 * is inside the span the offset pair already counts. */
_Static_assert(
    sizeof(MrRay) == 28u &&
        offsetof(MrRay, size) == 0u &&
        offsetof(MrRay, origin) == 4u &&
        offsetof(MrRay, direction) == 16u &&
        MR_RAY_V0_SIZE == 28u,
    "MrRay is the frozen 28-byte v0 layout");
_Static_assert(
    sizeof(MrRayHit) == 72u &&
        offsetof(MrRayHit, size) == 0u &&
        offsetof(MrRayHit, hit) == 4u &&
        offsetof(MrRayHit, entity_id) == 8u &&
        offsetof(MrRayHit, entity_index) == 16u &&
        offsetof(MrRayHit, primitive) == 20u &&
        offsetof(MrRayHit, triangle) == 24u &&
        offsetof(MrRayHit, t) == 28u &&
        offsetof(MrRayHit, barycentric) == 32u &&
        offsetof(MrRayHit, position) == 40u &&
        offsetof(MrRayHit, normal) == 52u &&
        offsetof(MrRayHit, uv) == 64u &&
        MR_RAY_HIT_V0_SIZE == 72u,
    "MrRayHit is the frozen 72-byte v0 layout");
_Static_assert(
    sizeof(MrBox) == 28u &&
        offsetof(MrBox, size) == 0u &&
        offsetof(MrBox, center) == 4u &&
        offsetof(MrBox, half_extent) == 16u &&
        MR_BOX_V0_SIZE == 28u,
    "MrBox is the frozen 28-byte v0 layout");
_Static_assert(
    sizeof(MrEntityList) == 24u &&
        offsetof(MrEntityList, size) == 0u &&
        offsetof(MrEntityList, capacity) == 4u &&
        offsetof(MrEntityList, count) == 8u &&
        offsetof(MrEntityList, entities) == 16u &&
        MR_ENTITY_LIST_V0_SIZE == 24u,
    "MrEntityList is the frozen 24-byte v0 layout");

/* The host line vertex of M11-05 batch E5 carries no size field: it is a pair of
 * float4s the library hands to the GPU as its own vertex stream, so the stride
 * is the layout and the whole array is measured in vertices against the one
 * published ceiling. */
_Static_assert(
    sizeof(MrLineVertex) == 32u &&
        offsetof(MrLineVertex, position) == 0u &&
        offsetof(MrLineVertex, color) == 16u,
    "MrLineVertex is the frozen 32-byte line layout");
_Static_assert(
    MR_OVERLAY_MAX_VERTICES == 1048576u,
    "MR_OVERLAY_MAX_VERTICES is 1 Mi vertices, 32 MiB at 32 bytes");

/* M12-01 E1: the pose record is 40 bytes with size first and the three vectors
 * in position / target / up order -- the offsets a second language re-derives. */
_Static_assert(
    sizeof(MrCameraView) == 40u &&
        offsetof(MrCameraView, size) == 0u &&
        offsetof(MrCameraView, position) == 4u &&
        offsetof(MrCameraView, target) == 16u &&
        offsetof(MrCameraView, up) == 28u,
    "MrCameraView is the frozen 40-byte pose layout");
_Static_assert(
    MR_CAMERA_VIEW_V0_SIZE == 40u,
    "the camera pose v0 span is the whole struct");

/* M12-03 E3: the light record is 40 bytes with size first, the identity pair
 * next and the five writable values behind them. */
_Static_assert(
    sizeof(MrLightParams) == 40u &&
        offsetof(MrLightParams, size) == 0u &&
        offsetof(MrLightParams, type) == 4u &&
        offsetof(MrLightParams, node_index) == 8u &&
        offsetof(MrLightParams, color) == 12u &&
        offsetof(MrLightParams, intensity) == 24u &&
        offsetof(MrLightParams, range) == 28u &&
        offsetof(MrLightParams, inner_cone_cos) == 32u &&
        offsetof(MrLightParams, outer_cone_cos) == 36u,
    "MrLightParams is the frozen 40-byte light layout");
_Static_assert(
    MR_LIGHT_PARAMS_V0_SIZE == 40u,
    "the light v0 span is the whole struct");

/* M7-06: the source record is 16 bytes, size first, then the stable id and the
 * two node-range fields. The path is not part of the record on purpose. */
_Static_assert(
    sizeof(MrWorldSourceInfo) == 16u &&
        offsetof(MrWorldSourceInfo, size) == 0u &&
        offsetof(MrWorldSourceInfo, id) == 4u &&
        offsetof(MrWorldSourceInfo, first_node) == 8u &&
        offsetof(MrWorldSourceInfo, node_count) == 12u,
    "MrWorldSourceInfo is the frozen 16-byte source record");
_Static_assert(
    MR_WORLD_SOURCE_INFO_V0_SIZE == 16u,
    "the source record v0 span is the whole struct");

/* M9-01: the tick parameter record is 24 bytes with size first, the two
 * acceptance-checked values, the reserved word and the 64-bit seed. The span is
 * the whole struct, so a host built against this header declares all of it. */
_Static_assert(
    sizeof(MrTickParams) == 24u &&
        offsetof(MrTickParams, size) == 0u &&
        offsetof(MrTickParams, fixed_dt_seconds) == 4u &&
        offsetof(MrTickParams, max_ticks_per_frame) == 8u &&
        offsetof(MrTickParams, reserved) == 12u &&
        offsetof(MrTickParams, seed) == 16u,
    "MrTickParams is the frozen 24-byte tick layout");
_Static_assert(
    MR_TICK_PARAMS_V0_SIZE == 24u,
    "the tick parameter v0 span is the whole struct");

/* The system record is 24 bytes: size, four bytes of alignment padding, the
 * step pointer at 8 and the user pointer at 16. */
_Static_assert(
    sizeof(MrSystemDesc) == 24u &&
        offsetof(MrSystemDesc, size) == 0u &&
        offsetof(MrSystemDesc, step) == 8u &&
        offsetof(MrSystemDesc, user) == 16u,
    "MrSystemDesc is the frozen 24-byte system layout");
_Static_assert(
    MR_SYSTEM_DESC_V0_SIZE == 24u,
    "the system record v0 span is the whole struct");

/* The context is 32 bytes: size, the truncated generation, the 0-based tick
 * index, the seed and the step length, then four bytes of tail padding. The v0
 * span stops at the last field, which is what a host may read. */
_Static_assert(
    sizeof(MrTickContext) == 32u &&
        offsetof(MrTickContext, size) == 0u &&
        offsetof(MrTickContext, world_generation) == 4u &&
        offsetof(MrTickContext, tick_index) == 8u &&
        offsetof(MrTickContext, seed) == 16u &&
        offsetof(MrTickContext, fixed_dt_seconds) == 24u,
    "MrTickContext is the frozen 32-byte tick context");
_Static_assert(
    MR_TICK_CONTEXT_V0_SIZE == 28u,
    "the tick context v0 span ends at fixed_dt_seconds");

/* The three published enum orders. A host writes these numbers into its own
 * structures and switches on the ones the library writes back, so the order
 * inside each enum is part of the ABI and not an implementation detail. */
_Static_assert(
    MR_PRESENT_LIBRARY == 0 && MR_PRESENT_HOST == 1,
    "MrPresentMode keeps MR_PRESENT_LIBRARY as the default at 0");
_Static_assert(
    MR_PROJECTION_PERSPECTIVE == 0 && MR_PROJECTION_ORTHOGRAPHIC == 1,
    "MrProjection keeps perspective at 0");
_Static_assert(
    MR_VIEWPORT_FORMAT_RGBA8_UNORM == 0 && MR_VIEWPORT_FORMAT_D32_FLOAT == 1,
    "MrViewportFormat names the two lent targets in a frozen order");
_Static_assert(
    MR_ENTITY_INDEX_NONE == UINT32_MAX,
    "the structural-edit parent sentinel is the absent index");
_Static_assert(
    MR_ENTITY_CLIP_INFO_V0_SIZE == 12,
    "MrEntityClipInfo v0 spans size, clip_index and duration");

/* M21-00 appended the three cascade tunables to the shadow group and the
 * cascade count to the scene resource group. Both V0 spans stay where they
 * were published, so an older host leaves the tail fields untouched. */
_Static_assert(
    sizeof(MrShadowParams) == 40u &&
        offsetof(MrShadowParams, cascade_lambda) == 28u &&
        offsetof(MrShadowParams, cascade_max_distance) == 32u &&
        offsetof(MrShadowParams, cascade_blend) == 36u,
    "MrShadowParams is the 40-byte layout with the cascade tail");
_Static_assert(
    MR_SHADOW_PARAMS_V0_SIZE == 28u && MR_SHADOW_PARAMS_CASCADE_SIZE == 40u &&
        MR_SHADOW_MAX_CASCADES == 4u,
    "the shadow v0 span ends at pcf_radius and the cascade span at blend");
_Static_assert(
    sizeof(MrSceneResourceParams) == 24u &&
        offsetof(MrSceneResourceParams, shadow_cascades) == 20u,
    "MrSceneResourceParams is the 24-byte layout with the cascade count");
_Static_assert(
    MR_SCENE_RESOURCE_PARAMS_V0_SIZE == 20u &&
        MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE == 24u,
    "the scene resource v0 span ends at shadow_map_size");

/* Version numbers are derived from project(mr VERSION ...) at configure time;
 * a bump of the major to 1 is the deliberate edit that changes MR_ABI_VERSION. */
/* M22 terrain. MrTerrainDesc is 152 bytes through layer_roughness, with four
 * pointers behind the scalar head and three float arrays after them; the M22-04
 * package-source fields through pack_entry append 16 bytes for a 168-byte
 * descriptor. The params record is the 16-byte
 * size/visible/cast_shadows/lod_bias layout. */
_Static_assert(
    sizeof(MrTerrainDesc) == 168u &&
        offsetof(MrTerrainDesc, size) == 0u &&
        offsetof(MrTerrainDesc, height_width) == 4u &&
        offsetof(MrTerrainDesc, height_height) == 8u &&
        offsetof(MrTerrainDesc, splat_width) == 12u &&
        offsetof(MrTerrainDesc, splat_height) == 16u &&
        offsetof(MrTerrainDesc, layer_count) == 20u &&
        offsetof(MrTerrainDesc, reserved) == 24u &&
        offsetof(MrTerrainDesc, spacing) == 28u &&
        offsetof(MrTerrainDesc, origin_x) == 32u &&
        offsetof(MrTerrainDesc, origin_z) == 36u &&
        offsetof(MrTerrainDesc, heights) == 40u &&
        offsetof(MrTerrainDesc, splat_rgba) == 48u &&
        offsetof(MrTerrainDesc, layer_albedo) == 56u &&
        offsetof(MrTerrainDesc, layer_normal) == 88u &&
        offsetof(MrTerrainDesc, layer_tiling) == 120u &&
        offsetof(MrTerrainDesc, layer_roughness) == 136u &&
        offsetof(MrTerrainDesc, pack_id) == 152u &&
        offsetof(MrTerrainDesc, pack_reserved) == 156u &&
        offsetof(MrTerrainDesc, pack_entry) == 160u &&
        MR_TERRAIN_DESC_V0_SIZE == 152u &&
        MR_TERRAIN_DESC_PACK_SIZE == 168u,
    "MrTerrainDesc keeps the 152-byte v0 layout and appends the package source through pack_entry");
_Static_assert(
    sizeof(MrTerrainParams) == 16u &&
        offsetof(MrTerrainParams, size) == 0u &&
        offsetof(MrTerrainParams, visible) == 4u &&
        offsetof(MrTerrainParams, cast_shadows) == 8u &&
        offsetof(MrTerrainParams, lod_bias) == 12u &&
        MR_TERRAIN_PARAMS_V0_SIZE == 16u,
    "MrTerrainParams is the 16-byte v0 layout");

_Static_assert(
    sizeof(MrFogParams) == 44u &&
        offsetof(MrFogParams, mode) == 4u &&
        offsetof(MrFogParams, density) == 8u &&
        offsetof(MrFogParams, height_falloff) == 12u &&
        offsetof(MrFogParams, base_height) == 16u &&
        offsetof(MrFogParams, start_distance) == 20u &&
        offsetof(MrFogParams, max_opacity) == 24u &&
        offsetof(MrFogParams, color) == 28u &&
        offsetof(MrFogParams, sun_scatter) == 40u &&
        MR_FOG_PARAMS_V0_SIZE == 44u,
    "MrFogParams is the frozen 44-byte v0 layout");
_Static_assert(
    sizeof(MrWeatherParams) == 28u &&
        offsetof(MrWeatherParams, wind_x) == 4u &&
        offsetof(MrWeatherParams, wind_z) == 8u &&
        offsetof(MrWeatherParams, wetness) == 12u &&
        offsetof(MrWeatherParams, snow_cover) == 16u &&
        offsetof(MrWeatherParams, rain) == 20u &&
        offsetof(MrWeatherParams, snow) == 24u &&
        MR_WEATHER_PARAMS_V0_SIZE == 28u,
    "MrWeatherParams is the frozen 28-byte v0 layout");
_Static_assert(
    sizeof(MrParticleEmitterDesc) == 144u &&
        offsetof(MrParticleEmitterDesc, flags) == 4u &&
        offsetof(MrParticleEmitterDesc, max_particles) == 8u &&
        offsetof(MrParticleEmitterDesc, atlas_columns) == 12u &&
        offsetof(MrParticleEmitterDesc, atlas_rows) == 16u &&
        offsetof(MrParticleEmitterDesc, position) == 20u &&
        offsetof(MrParticleEmitterDesc, direction) == 32u &&
        offsetof(MrParticleEmitterDesc, spread) == 44u &&
        offsetof(MrParticleEmitterDesc, rate) == 48u &&
        offsetof(MrParticleEmitterDesc, lifetime_min) == 52u &&
        offsetof(MrParticleEmitterDesc, lifetime_max) == 56u &&
        offsetof(MrParticleEmitterDesc, size_start) == 60u &&
        offsetof(MrParticleEmitterDesc, size_end) == 64u &&
        offsetof(MrParticleEmitterDesc, velocity_min) == 68u &&
        offsetof(MrParticleEmitterDesc, velocity_max) == 72u &&
        offsetof(MrParticleEmitterDesc, gravity) == 76u &&
        offsetof(MrParticleEmitterDesc, drag) == 88u &&
        offsetof(MrParticleEmitterDesc, rotation_min) == 92u &&
        offsetof(MrParticleEmitterDesc, rotation_max) == 96u &&
        offsetof(MrParticleEmitterDesc, color_start) == 100u &&
        offsetof(MrParticleEmitterDesc, color_end) == 116u &&
        offsetof(MrParticleEmitterDesc, reserved) == 132u &&
        offsetof(MrParticleEmitterDesc, texture_path) == 136u &&
        MR_PARTICLE_EMITTER_DESC_V0_SIZE == 144u,
    "MrParticleEmitterDesc is the frozen 144-byte v0 layout");
_Static_assert(
    sizeof(MrParticleStats) == 24u &&
        offsetof(MrParticleStats, emitters) == 4u &&
        offsetof(MrParticleStats, active_particles) == 8u &&
        offsetof(MrParticleStats, max_particles) == 12u &&
        offsetof(MrParticleStats, dropped_spawns) == 16u &&
        MR_PARTICLE_STATS_V0_SIZE == 24u,
    "MrParticleStats is the frozen 24-byte v0 layout");
_Static_assert(
    sizeof(MrSkyParams) == 68u &&
        offsetof(MrSkyParams, mode) == 4u &&
        offsetof(MrSkyParams, sun_direction) == 8u &&
        offsetof(MrSkyParams, sun_color) == 20u &&
        offsetof(MrSkyParams, zenith_color) == 32u &&
        offsetof(MrSkyParams, horizon_color) == 44u &&
        offsetof(MrSkyParams, ground_color) == 56u &&
        MR_SKY_PARAMS_V0_SIZE == 68u,
    "MrSkyParams is the frozen 68-byte v0 layout");
_Static_assert(
    sizeof(MrSkyStatus) == 20u &&
        offsetof(MrSkyStatus, pending) == 4u &&
        offsetof(MrSkyStatus, generation) == 8u &&
        offsetof(MrSkyStatus, baked_generation) == 12u &&
        offsetof(MrSkyStatus, last_bake_ms) == 16u &&
        MR_SKY_STATUS_V0_SIZE == 20u,
    "MrSkyStatus is the frozen 20-byte v0 layout");
_Static_assert(
    MR_SKY_MODE_LEGACY == 0u && MR_SKY_MODE_RUNTIME == 1u &&
        MR_SKY_BAKE_QUICK == 0u && MR_SKY_BAKE_FULL == 1u,
    "MrSky mode constants drifted");
_Static_assert(
    sizeof(MrWaterDesc) == 100u &&
        offsetof(MrWaterDesc, flags) == 4u &&
        offsetof(MrWaterDesc, min_x) == 8u &&
        offsetof(MrWaterDesc, min_z) == 12u &&
        offsetof(MrWaterDesc, max_x) == 16u &&
        offsetof(MrWaterDesc, max_z) == 20u &&
        offsetof(MrWaterDesc, level) == 24u &&
        offsetof(MrWaterDesc, bed_height) == 28u &&
        offsetof(MrWaterDesc, flow_x) == 32u &&
        offsetof(MrWaterDesc, flow_z) == 36u &&
        offsetof(MrWaterDesc, wave_height) == 40u &&
        offsetof(MrWaterDesc, wave_length) == 44u &&
        offsetof(MrWaterDesc, wave_speed) == 48u &&
        offsetof(MrWaterDesc, shallow_color) == 52u &&
        offsetof(MrWaterDesc, deep_color) == 64u &&
        offsetof(MrWaterDesc, absorption) == 76u &&
        offsetof(MrWaterDesc, roughness) == 80u &&
        offsetof(MrWaterDesc, refraction) == 84u &&
        offsetof(MrWaterDesc, foam_width) == 88u &&
        offsetof(MrWaterDesc, foam_intensity) == 92u &&
        offsetof(MrWaterDesc, reserved) == 96u &&
        MR_WATER_DESC_V0_SIZE == 100u,
    "MrWaterDesc is the frozen 100-byte v0 layout");
_Static_assert(
    sizeof(MrWaterParams) == 36u &&
        offsetof(MrWaterParams, visible) == 4u &&
        offsetof(MrWaterParams, level) == 8u &&
        offsetof(MrWaterParams, flow_x) == 12u &&
        offsetof(MrWaterParams, flow_z) == 16u &&
        offsetof(MrWaterParams, wave_height) == 20u &&
        offsetof(MrWaterParams, wave_speed) == 24u &&
        offsetof(MrWaterParams, foam_intensity) == 28u &&
        offsetof(MrWaterParams, roughness) == 32u &&
        MR_WATER_PARAMS_V0_SIZE == 36u,
    "MrWaterParams is the frozen 36-byte v0 layout");
_Static_assert(
    sizeof(MrWaterSample) == 28u &&
        offsetof(MrWaterSample, inside) == 4u &&
        offsetof(MrWaterSample, surface_y) == 8u &&
        offsetof(MrWaterSample, depth) == 12u &&
        offsetof(MrWaterSample, normal) == 16u &&
        MR_WATER_SAMPLE_V0_SIZE == 28u,
    "MrWaterSample is the frozen 28-byte v0 layout");
_Static_assert(
    MR_WATER_MAX_BODIES == 8u &&
        MR_WATER_MAX_WAVE_HEIGHT == 4.0f &&
        MR_WATER_MAX_FLOW == 50.0f &&
        MR_WATER_MAX_ABSORPTION == 20.0f &&
        MR_WATER_FLAG_WAVES == 1u &&
        MR_WATER_FLAG_FLOW == (1u << 1) &&
        MR_WATER_FLAG_FOAM == (1u << 2) &&
        MR_WATER_FLAG_REFRACTION == (1u << 3) &&
        MR_WATER_FLAG_REFLECTION == (1u << 4) &&
        MR_WATER_FLAG_RECEIVE_SHADOWS == (1u << 5),
    "MrWater constants drifted");
_Static_assert(
    offsetof(MrPassToggleParams, occlusion_culling) == 24u &&
        offsetof(MrPassToggleParams, occlusion_culling_cpu) == 28u &&
        sizeof(MrPassToggleParams) == 32u &&
        MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE == 28u &&
        MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE == 32u,
    "MrPassToggleParams occlusion tail drifted");
_Static_assert(
    sizeof(MrTaaParams) == 12u &&
        offsetof(MrTaaParams, size) == 0u &&
        offsetof(MrTaaParams, history_weight) == 4u &&
        offsetof(MrTaaParams, sharpening) == 8u &&
        MR_TAA_PARAMS_V0_SIZE == 12u,
    "MrTaaParams is the frozen 12-byte v0 layout");
_Static_assert(
    sizeof(MrEntityClipLayerParams) == 28u &&
        offsetof(MrEntityClipLayerParams, size) == 0u &&
        offsetof(MrEntityClipLayerParams, layer) == 4u &&
        offsetof(MrEntityClipLayerParams, clip_index) == 8u &&
        offsetof(MrEntityClipLayerParams, flags) == 12u &&
        offsetof(MrEntityClipLayerParams, time) == 16u &&
        offsetof(MrEntityClipLayerParams, speed) == 20u &&
        offsetof(MrEntityClipLayerParams, weight) == 24u &&
        MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE == 28u,
    "MrEntityClipLayerParams is the frozen 28-byte v0 layout");
_Static_assert(
    sizeof(MrClipEventDesc) == 16u &&
        offsetof(MrClipEventDesc, size) == 0u &&
        offsetof(MrClipEventDesc, clip_index) == 4u &&
        offsetof(MrClipEventDesc, event_id) == 8u &&
        offsetof(MrClipEventDesc, time_seconds) == 12u &&
        MR_CLIP_EVENT_DESC_V0_SIZE == 16u,
    "MrClipEventDesc is the frozen 16-byte v0 layout");
_Static_assert(
    sizeof(MrClipEventTrigger) == 20u &&
        offsetof(MrClipEventTrigger, size) == 0u &&
        offsetof(MrClipEventTrigger, clip_index) == 4u &&
        offsetof(MrClipEventTrigger, event_id) == 8u &&
        offsetof(MrClipEventTrigger, layer) == 12u &&
        offsetof(MrClipEventTrigger, clip_time) == 16u &&
        MR_CLIP_EVENT_TRIGGER_V0_SIZE == 20u,
    "MrClipEventTrigger is the frozen 20-byte v0 layout");
_Static_assert(
    sizeof(MrInstanceGroupDesc) == 16u &&
        offsetof(MrInstanceGroupDesc, size) == 0u &&
        offsetof(MrInstanceGroupDesc, prototype_entity) == 4u &&
        offsetof(MrInstanceGroupDesc, max_instances) == 8u &&
        offsetof(MrInstanceGroupDesc, flags) == 12u &&
        MR_INSTANCE_GROUP_DESC_V0_SIZE == 16u,
    "MrInstanceGroupDesc is the frozen 16-byte v0 layout");
_Static_assert(
    sizeof(MrInstanceTransform) == 56u &&
        offsetof(MrInstanceTransform, translation) == 0u &&
        offsetof(MrInstanceTransform, rotation) == 12u &&
        offsetof(MrInstanceTransform, scale) == 28u &&
        offsetof(MrInstanceTransform, color) == 40u &&
        MR_INSTANCE_TRANSFORM_STRIDE == 56u,
    "MrInstanceTransform is the frozen 56-byte array element");
_Static_assert(
    MR_ENTITY_CLIP_MAX_LAYERS == 4u &&
        MR_CLIP_EVENT_MAX_PER_CLIP == 64u &&
        MR_CLIP_EVENT_MAX_TOTAL == 1024u &&
        MR_ENTITY_CLIP_EVENT_QUEUE == 64u &&
        MR_ENTITY_CLIP_LAYER_ALL == 0xffffffffu &&
        MR_ENTITY_CLIP_LAYER_FLAG_LOOP == (1u << 0) &&
        MR_ENTITY_CLIP_LAYER_FLAG_PAUSED == (1u << 1) &&
        MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE == (1u << 2) &&
        MR_INSTANCE_GROUP_MAX_INSTANCES == 65536u &&
        MR_INSTANCE_GROUP_MAX_GROUPS == 64u &&
        MR_INSTANCE_GROUP_TOTAL_MAX == 262144u,
    "M24/M25 constants drifted");

static void testVersionIsDerived(void)
{
    CHECK(MR_ABI_VERSION == 0);
    CHECK(MR_VERSION_MAJOR == 0);
    /* An unexpanded template would still hold the '@' of the placeholder. */
    CHECK(MR_VERSION_STRING[0] == '0');
    CHECK(strchr(MR_VERSION_STRING, '@') == 0);
}

/* The error model is a stable numeric contract, so the enumerators are pinned
 * by value: a host written in another language re-declares these numbers. */
static void testResultValues(void)
{
    CHECK(MR_OK == 0);
    CHECK(MR_ERR_INVALID_ARGUMENT == 1);
    CHECK(MR_ERR_OUT_OF_MEMORY == 2);
    CHECK(MR_ERR_DEVICE_LOST == 3);
    CHECK(MR_ERR_ASSET == 4);
    CHECK(MR_ERR_INTERNAL == 5);
    /* M11-01 E1 appended the state refusal: "this path does not exist in this
     * state or build", which is not an argument error. */
    CHECK(MR_ERR_UNAVAILABLE == 6);
}

static void testDescriptorInitialiser(void)
{
    MrDesc desc = MR_DESC_INIT;
    CHECK(desc.size == (uint32_t)sizeof(MrDesc));
    CHECK(desc.model_path == 0);
    CHECK(desc.asset_root == 0);
    CHECK(desc.driver == 0);
    CHECK(desc.width == 0u);
    CHECK(desc.height == 0u);
    CHECK(desc.msaa == 0u);
    CHECK(desc.scene_index == -1);
    CHECK(desc.hidden == 0u);
    CHECK(desc.shader_dir == 0);
    CHECK(desc.interop == 0);
    CHECK(desc.retain_geometry == 0u);
    /* The initialiser declares the struct, padding and all, which since E4 is
     * four bytes more than the newest published span. mr_create reads the tail
     * field because the declared size reaches it. */
    CHECK(desc.size == MR_DESC_LATEST_SIZE + 4u);
}

/* M16-05 appended taa to the pass-toggle group. The v0 span stays where it was
 * published, so a host built against the earlier header keeps the four-pass
 * behaviour; the initialiser declares the whole struct and zeroes the tail. */
static void testPassToggleInitialiser(void)
{
    MrPassToggleParams toggles = MR_PASS_TOGGLE_PARAMS_INIT;
    CHECK(MR_PASS_TOGGLE_PARAMS_V0_SIZE == 20u);
    CHECK(MR_PASS_TOGGLE_PARAMS_TAA_SIZE == 24u);
    CHECK(MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE == 28u);
    CHECK(MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE == 32u);
    CHECK(toggles.size == (uint32_t)sizeof(MrPassToggleParams));
    CHECK(toggles.size == MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE);
    CHECK(toggles.bloom == 0u);
    CHECK(toggles.fxaa == 0u);
    CHECK(toggles.oit == 0u);
    CHECK(toggles.transmission == 0u);
    CHECK(toggles.taa == 0u);
    CHECK(toggles.occlusion_culling == 0u);
    CHECK(toggles.occlusion_culling_cpu == 0u);
}

/* M21-00: the shadow and scene-resource initialisers declare the enlarged
 * structs and zero the appended tail; the V0 spans stay at the older sizes. */
static void testShadowCascadeInitialisers(void)
{
    MrShadowParams shadow = MR_SHADOW_PARAMS_INIT;
    MrSceneResourceParams resources = MR_SCENE_RESOURCE_PARAMS_INIT;
    CHECK(shadow.size == (uint32_t)sizeof(MrShadowParams));
    CHECK(shadow.size == MR_SHADOW_PARAMS_CASCADE_SIZE);
    CHECK(shadow.cascade_lambda == 0.0f);
    CHECK(shadow.cascade_max_distance == 0.0f);
    CHECK(shadow.cascade_blend == 0.0f);
    CHECK(resources.size == (uint32_t)sizeof(MrSceneResourceParams));
    CHECK(resources.size == MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE);
    CHECK(resources.shadow_cascades == 0u);
}

/* The event enumerators are what a host writes into MrEvent, so they are pinned
 * by value for the same reason the MrResult ones are. Unknown values are the
 * documented no-op, which is why the enums stop where the library stops. */
static void testEventEnumValues(void)
{
    CHECK(MR_EVENT_NONE == 0);
    CHECK(MR_EVENT_KEY_DOWN == 1);
    CHECK(MR_EVENT_KEY_UP == 2);
    CHECK(MR_EVENT_MOUSE_DOWN == 3);
    CHECK(MR_EVENT_MOUSE_UP == 4);
    CHECK(MR_EVENT_MOUSE_MOVE == 5);
    CHECK(MR_EVENT_MOUSE_WHEEL == 6);

    CHECK(MR_KEY_UNKNOWN == 0);
    CHECK(MR_KEY_W == 1);
    CHECK(MR_KEY_A == 2);
    CHECK(MR_KEY_S == 3);
    CHECK(MR_KEY_D == 4);
    CHECK(MR_KEY_Q == 5);
    CHECK(MR_KEY_E == 6);
    CHECK(MR_KEY_LEFT_SHIFT == 7);
    CHECK(MR_KEY_RIGHT_SHIFT == 8);
    CHECK(MR_KEY_LEFT_CONTROL == 9);
    CHECK(MR_KEY_RIGHT_CONTROL == 10);

    CHECK(MR_MOUSE_UNKNOWN == 0);
    CHECK(MR_MOUSE_LEFT == 1);
    CHECK(MR_MOUSE_MIDDLE == 2);
    CHECK(MR_MOUSE_RIGHT == 3);
}

static void testTerrainInitialisers(void)
{
    MrTerrainDesc desc = MR_TERRAIN_DESC_INIT;
    MrTerrainParams params = MR_TERRAIN_PARAMS_INIT;
    CHECK(desc.size == (uint32_t)sizeof(MrTerrainDesc));
    CHECK(desc.size == MR_TERRAIN_DESC_PACK_SIZE);
    CHECK(MR_TERRAIN_DESC_V0_SIZE == 152u);
    CHECK(MR_TERRAIN_DESC_PACK_SIZE == 168u);
    CHECK(desc.height_width == 0u);
    CHECK(desc.height_height == 0u);
    CHECK(desc.splat_width == 0u);
    CHECK(desc.splat_height == 0u);
    CHECK(desc.layer_count == 0u);
    CHECK(desc.reserved == 0u);
    CHECK(desc.spacing == 0.0f);
    CHECK(desc.origin_x == 0.0f);
    CHECK(desc.origin_z == 0.0f);
    CHECK(desc.heights == 0);
    CHECK(desc.splat_rgba == 0);
    CHECK(desc.layer_albedo[0] == 0 && desc.layer_albedo[3] == 0);
    CHECK(desc.layer_normal[0] == 0 && desc.layer_normal[3] == 0);
    CHECK(desc.layer_tiling[0] == 0.0f && desc.layer_tiling[3] == 0.0f);
    CHECK(desc.layer_roughness[0] == 0.0f && desc.layer_roughness[3] == 0.0f);
    CHECK(desc.pack_id == 0u);
    CHECK(desc.pack_reserved == 0u);
    CHECK(desc.pack_entry == 0);
    CHECK(params.size == (uint32_t)sizeof(MrTerrainParams));
    CHECK(params.size == MR_TERRAIN_PARAMS_V0_SIZE);
    CHECK(params.visible == 0u);
    CHECK(params.cast_shadows == 0u);
    CHECK(params.lod_bias == 0.0f);
    CHECK(MR_TERRAIN_MAX_HEIGHT == 2048u);
    CHECK(MR_TERRAIN_MAX_SPLAT == 1024u);
    CHECK(MR_TERRAIN_MAX_LAYERS == 4u);
    CHECK(MR_TERRAIN_MAX_COUNT == 1u);
}

static void testTerrainGuards(void)
{
    MrTerrainDesc desc = MR_TERRAIN_DESC_INIT;
    MrTerrainParams params = MR_TERRAIN_PARAMS_INIT;
    MrRay ray = MR_RAY_INIT;
    MrRayHit hit = MR_RAY_HIT_INIT;
    uint32_t terrain = 7u;
    float height = 3.0f;
    CHECK(mr_terrain_create(0, &desc, &terrain) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_terrain_create(0, 0, &terrain) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_terrain_destroy(0, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_terrain_set_params(0, 1u, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_terrain_get_params(0, 1u, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_terrain_sample_height(0, 1u, 0.0f, 0.0f, &height) == MR_ERR_INVALID_ARGUMENT);
    CHECK(height == 3.0f);
    CHECK(mr_terrain_raycast(0, 1u, &ray, &hit) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_terrain_raycast(0, 1u, 0, &hit) == MR_ERR_INVALID_ARGUMENT);
    CHECK(terrain == 7u);
}

/* MR_ENTITY_TRANSFORM_INIT is the identity transform, not the zero-filled
 * placeholder the parameter groups publish: a zero quaternion is refused, so an
 * all-zero initialiser would be the one _INIT macro a host could not pass back. */
static void testEntityTransformInitialiser(void)
{
    MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;

    CHECK(transform.size == (uint32_t)sizeof(MrEntityTransform));
    CHECK(transform.has_matrix == 0u);
    CHECK(transform.translation[0] == 0.0f);
    CHECK(transform.translation[1] == 0.0f);
    CHECK(transform.translation[2] == 0.0f);
    CHECK(transform.rotation[0] == 0.0f);
    CHECK(transform.rotation[1] == 0.0f);
    CHECK(transform.rotation[2] == 0.0f);
    CHECK(transform.rotation[3] == 1.0f);
    CHECK(transform.scale[0] == 1.0f);
    CHECK(transform.scale[1] == 1.0f);
    CHECK(transform.scale[2] == 1.0f);
}

/* The two interop refusals are verdicts about the descriptor, so they answer
 * before the video subsystem is touched: a machine with no GPU can still check
 * them. The handles themselves are never dereferenced on these paths -- the
 * library only tests them against NULL -- which is why dummy storage is enough
 * here and why the real handles are the interop host's job. */
static void testInteropGuards(void)
{
    char text[128];
    MrDesc desc = MR_DESC_INIT;
    MrInteropDesc interop = MR_INTEROP_INIT;

    /* A device with no window to present to: refused, and named for what is
     * missing rather than for a generic bad argument. */
    interop.size = MR_INTEROP_V0_SIZE;
    interop.sdl_window = 0;
    interop.sdl_gpu_device = (void*)&interop;
    desc.interop = &interop;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: an adopted GPU device needs the window it presents to.") == 0);

    /* The tail declares less than the first interop layout: refused before the
     * two handles are read, so a stale struct cannot be half-parsed. */
    interop.sdl_window = 0;
    interop.size = MR_INTEROP_V0_SIZE - 1u;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: MrInteropDesc.size is below the v0 layout size.") == 0);

    /* Both faults at once: the span is judged first, because reading a handle out
     * of a struct that has not declared enough bytes for it is the worse bug.
     * What a shorter MrDesc span means for the tail is the interop host's --span
     * arm, which is the one allowed to open a window. */
    interop.sdl_gpu_device = (void*)&interop;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: MrInteropDesc.size is below the v0 layout size.") == 0);
}

/* Runs before any failing call, so the error slot is still empty. */
static void testEmptyErrorIsAValidCopy(void)
{
    char text[64];
    text[0] = '#';
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(text[0] == '\0');
}

static void testCreateGuards(void)
{
    char text[128];
    MrDesc desc = MR_DESC_INIT;

    CHECK(mr_create(0) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: desc is null.") == 0);

    desc.size = 1u;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: MrDesc.size is below the v0 layout size.") == 0);

    /* The last byte that is still refused. The matching acceptance arm -- a v0
     * span descriptor that gets past this gate -- cannot run here, because past
     * the gate means as far as SDL_Init; tools/abi_ctypes.py runs that half from
     * a host that is allowed to open a window. */
    desc.size = MR_DESC_V0_SIZE - 1u;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: MrDesc.size is below the v0 layout size.") == 0);
}

/* mr_capture answers before it touches the renderer, so both argument errors are
 * reachable without a device -- and a null path must not reach the readback. */
static void testCaptureGuards(void)
{
    char text[128];
    CHECK(mr_capture(0, "out/capi-never-written.bmp") == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_capture: renderer is null.") == 0);
}

/* M17-01: the four structural-edit entries answer the null-handle guard before
 * any scene state, so the no-device arm covers them like the other handles. */
static void testEntityStructureGuards(void)
{
    char text[128];

    CHECK(mr_entity_add(0, MR_ENTITY_INDEX_NONE, 0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_add: renderer is null.") == 0);

    CHECK(mr_entity_duplicate(0, 0, 0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_duplicate: renderer is null.") == 0);

    CHECK(mr_entity_remove(0, 0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_remove: renderer is null.") == 0);

    CHECK(mr_entity_reparent(0, 0, MR_ENTITY_INDEX_NONE) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_reparent: renderer is null.") == 0);

    CHECK(mr_entity_clip_info(0, 0, 0, 0, 0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_clip_info: renderer is null.") == 0);

    CHECK(mr_entity_clip_bind(0, 0, 0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_entity_clip_set_playback(0, 0, 0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_entity_clip_unbind(0, 0) == MR_ERR_INVALID_ARGUMENT);
}

static void testNullHandleIsRejected(void)
{
    char text[128];
    CHECK(mr_begin_frame(0, 0.016f) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_begin_frame: renderer is null.") == 0);
    /* Documented as allowed: destroying nothing is not an error. */
    mr_destroy(0);
}

/* The six entries of M8-01 batch E7 answer a null handle before reading any
 * argument, so every one of them is reachable on this device-free machine. The
 * wording is the whole ABI's `<entry>: renderer is null.` shape; the gates that
 * cover the attached/convenience split need a real renderer and live in the
 * interop host and the ctypes arm. */
static void testNativeEntryNullHandles(void)
{
    char text[128];
    MrEvent event = { 0 };
    void* out = 0;

    event.size = MR_EVENT_V0_SIZE;

    CHECK(mr_push_event(0, &event) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_push_event: renderer is null.") == 0);

    CHECK(mr_notify_resize(0, 1280u, 720u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_notify_resize: renderer is null.") == 0);

    CHECK(mr_notify_focus(0, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_notify_focus: renderer is null.") == 0);

    CHECK(mr_notify_minimize(0, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_notify_minimize: renderer is null.") == 0);

    CHECK(mr_get_native_window(0, &out) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_get_native_window: renderer is null.") == 0);

    CHECK(mr_get_native_device(0, &out) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_get_native_device: renderer is null.") == 0);
    CHECK(out == 0);
}

/* The three runtime entity entries (M7-03) also answer a null handle before
 * reading any argument, so all three are reachable here. Their null output and
 * null transform arms, the short spans and the four addressing and numeric
 * gates need a live renderer and live in the API host and the ctypes arm. */
static void testEntityEntryNullHandles(void)
{
    char text[128];
    MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
    uint32_t count = 7u;

    CHECK(mr_entity_count(0, &count) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_count: renderer is null.") == 0);
    CHECK(count == 7u);

    CHECK(mr_entity_get_transform(0, 0u, &transform) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_get_transform: renderer is null.") == 0);

    CHECK(mr_entity_set_transform(0, 0u, &transform) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_set_transform: renderer is null.") == 0);
}

/* The ten entries of M11-01 batch E1 answer a null handle before any argument,
 * so the whole batch is reachable here. Their null desc, span, output and
 * viewport arms, the present-mode ordering gates and the byte-identity arm need
 * a live renderer and live in the interop host and the ctypes arm. */
static void testViewportEntryNullHandles(void)
{
    char text[128];
    MrViewportDesc desc = MR_VIEWPORT_DESC_INIT;
    MrViewParams view = MR_VIEW_PARAMS_INIT;
    MrViewportTexture texture = MR_VIEWPORT_TEXTURE_INIT;
    MrPresentMode mode = (MrPresentMode)7;
    MrViewport* viewport = 0;

    CHECK(mr_set_present_mode(0, MR_PRESENT_HOST) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_set_present_mode: renderer is null.") == 0);

    CHECK(mr_get_present_mode(0, &mode) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_get_present_mode: renderer is null.") == 0);
    CHECK((uint32_t)mode == 7u);

    CHECK(mr_viewport_create(0, &desc, &viewport) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_create: renderer is null.") == 0);
    CHECK(viewport == 0);

    CHECK(mr_viewport_destroy(0, viewport) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_destroy: renderer is null.") == 0);

    CHECK(mr_viewport_resize(0, viewport, 640u, 360u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_resize: renderer is null.") == 0);

    CHECK(mr_viewport_set_view(0, viewport, &view) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_set_view: renderer is null.") == 0);

    CHECK(mr_viewport_render(0, viewport) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_render: renderer is null.") == 0);

    CHECK(mr_viewport_get_color_texture(0, viewport, &texture) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_get_color_texture: renderer is null.") == 0);
    CHECK(texture.texture == 0);

    CHECK(mr_viewport_get_depth_texture(0, viewport, &texture) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_get_depth_texture: renderer is null.") == 0);
    CHECK(texture.texture == 0);

    CHECK(mr_viewport_wait(0, viewport) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_viewport_wait: renderer is null.") == 0);
}

/* The two picking entries of M11-04 batch E4 answer a null handle before either
 * of their structs is read, so both refusals are reachable here. Their short
 * spans, the non-finite and zero-length rays, the retain_geometry verdict and the
 * capacity arms need a live renderer and live in the API host and the ctypes arm.
 * The four _INIT macros are checked because a host that declared one generation
 * short would be refused by the very guards the entries open with. */
static void testQueryEntryGuards(void)
{
    char text[128];
    MrRay ray = MR_RAY_INIT;
    MrRayHit hit = MR_RAY_HIT_INIT;
    MrBox box = MR_BOX_INIT;
    MrEntityList list = MR_ENTITY_LIST_INIT;

    CHECK(ray.size == MR_RAY_V0_SIZE);
    CHECK(hit.size == MR_RAY_HIT_V0_SIZE);
    CHECK(box.size == MR_BOX_V0_SIZE);
    CHECK(list.size == MR_ENTITY_LIST_V0_SIZE);
    CHECK(list.capacity == 0u && list.count == 0u && list.entities == 0);
    CHECK(hit.hit == 0u && hit.t == 0.0f);
    /* The initialiser states "no entity" the way a miss does, so a host that
     * ignores the return code cannot read node 0 out of an unanswered record. */
    CHECK(hit.entity_id == MR_ENTITY_ID_NONE && hit.entity_index == UINT32_MAX);

    CHECK(mr_query_ray(0, &ray, &hit) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_query_ray: renderer is null.") == 0);

    CHECK(mr_query_box(0, &box, &list) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_query_box: renderer is null.") == 0);
}

/* The two line-list entries of M11-05 batch E5 read no struct span, so their
 * only guard is the handle one and it answers first: a null renderer with an
 * over-ceiling count still reports "renderer is null". The ceiling, the null
 * array and what actually reaches the frame need a live renderer, so they live
 * in the API host and the ctypes arm. */
static void testOverlayLineGuards(void)
{
    char text[128];
    MrLineVertex vertex;

    vertex.position[0] = 1.0f;
    vertex.position[1] = 2.0f;
    vertex.position[2] = 3.0f;
    vertex.position[3] = 1.0f;
    vertex.color[0] = 1.0f;
    vertex.color[1] = 0.0f;
    vertex.color[2] = 0.0f;
    vertex.color[3] = 1.0f;

    CHECK(mr_overlay_set_lines(0, &vertex, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_overlay_set_lines: renderer is null.") == 0);

    CHECK(mr_overlay_set_lines(0, 0, 0u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_overlay_set_lines: renderer is null.") == 0);

    CHECK(mr_overlay_clear(0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_overlay_clear: renderer is null.") == 0);
}

/* M12-01 E1: the pose record and its three entries. The layout is what a host
 * in another language re-derives, and the _INIT macro is the one pose the
 * library accepts -- a zero-filled up would be refused as a zero-length up. */
static void testCameraViewInitialiser(void)
{
    MrCameraView view = MR_CAMERA_VIEW_INIT;

    CHECK(view.size == (uint32_t)sizeof(MrCameraView));
    CHECK(view.position[0] == 0.0f);
    CHECK(view.position[1] == 0.0f);
    CHECK(view.position[2] == 0.0f);
    CHECK(view.target[0] == 0.0f);
    CHECK(view.target[1] == 0.0f);
    CHECK(view.target[2] == -1.0f);
    CHECK(view.up[0] == 0.0f);
    CHECK(view.up[1] == 1.0f);
    CHECK(view.up[2] == 0.0f);
}

static void testCameraViewNullHandles(void)
{
    char text[128];
    MrCameraView view = MR_CAMERA_VIEW_INIT;

    CHECK(mr_set_camera_view(0, &view) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_set_camera_view: renderer is null.") == 0);

    CHECK(mr_get_camera_view(0, &view) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_get_camera_view: renderer is null.") == 0);

    CHECK(mr_reset_camera_view(0) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_reset_camera_view: renderer is null.") == 0);
}

/* M12-02 E2: the visibility pair. The write takes the handle and two scalars, the
 * read an out pointer, so the null-handle texts differ between them. */
static void testVisibilityEntryGuards(void)
{
    char text[128];
    uint32_t visible = 7u;

    CHECK(mr_entity_set_visible(0, 0u, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_set_visible: renderer is null.") == 0);

    CHECK(mr_entity_get_visible(0, 0u, &visible) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_entity_get_visible: renderer is null.") == 0);
    CHECK(visible == 7u);
}

/* M12-03 E3: the light trio. The count takes a query out pointer, the pair takes
 * a record; all three gate the renderer before anything else. */
static void testLightEntryGuards(void)
{
    char text[128];
    uint32_t count = 7u;
    MrLightParams params = MR_LIGHT_PARAMS_INIT;

    CHECK(mr_light_count(0, &count) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_light_count: renderer is null.") == 0);

    CHECK(mr_light_get_params(0, 0u, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_light_get_params: renderer is null.") == 0);

    CHECK(mr_light_set_params(0, 0u, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_light_set_params: renderer is null.") == 0);

    CHECK(count == 7u);
    CHECK(params.size == (uint32_t)sizeof(MrLightParams));
    CHECK(params.type == 0u);
    CHECK(params.node_index == 0);
}

/* The buffer contract, measured against a 33 byte message this arm plants
 * itself. Every arm refills the storage and plants a canary one byte past the
 * capacity the library is told about, so an over-write is visible instead of
 * looking like untouched padding. */
static MrResult copyError(char* storage, size_t capacity, size_t storageSize)
{
    size_t index;
    for (index = 0; index < storageSize; ++index) {
        storage[index] = '#';
    }
    if (capacity < storageSize) {
        storage[capacity] = '@';
    }
    return mr_get_last_error(storage, (uint32_t)capacity);
}

static void testErrorBufferContract(void)
{
    char storage[64];
    const char* message = "mr_begin_frame: renderer is null.";
    const size_t length = strlen(message);

    CHECK(length == 33u);
    /* Plant the message here rather than borrowing whatever the previous test
     * left in the slot, so a new guard arm cannot silently re-target this
     * contract -- the exact fit and one-byte-short arms read these bytes. */
    CHECK(mr_begin_frame(0, 0.016f) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(storage, 0u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(0, 16u) == MR_ERR_INVALID_ARGUMENT);

    /* Four bytes of a 33 byte message: capacity - 1 characters, then a NUL. */
    CHECK(copyError(storage, 4u, sizeof(storage)) == MR_ERR_OUT_OF_MEMORY);
    CHECK(strcmp(storage, "mr_") == 0);
    CHECK(storage[4] == '@');

    /* Exact fit, NUL included, is MR_OK. */
    CHECK(copyError(storage, length + 1u, sizeof(storage)) == MR_OK);
    CHECK(strcmp(storage, message) == 0);
    CHECK(storage[length + 1u] == '@');

    /* One byte short: the copy loses its last character and says so. */
    CHECK(copyError(storage, length, sizeof(storage)) == MR_ERR_OUT_OF_MEMORY);
    CHECK(storage[length - 1u] == '\0');
    CHECK(storage[length] == '@');
}

static void testFogWeatherParticleInitialisers(void)
{
    MrFogParams fog = MR_FOG_PARAMS_INIT;
    MrWeatherParams weather = MR_WEATHER_PARAMS_INIT;
    MrParticleEmitterDesc desc = MR_PARTICLE_EMITTER_DESC_INIT;
    MrParticleStats stats = MR_PARTICLE_STATS_INIT;
    char text[128];
    uint32_t id = 0;

    CHECK(fog.size == sizeof(MrFogParams) && fog.mode == 0u);
    CHECK(fog.color[0] == 0.0f && fog.color[1] == 0.0f && fog.color[2] == 0.0f);
    CHECK(weather.size == sizeof(MrWeatherParams) && weather.rain == 0.0f);
    CHECK(weather.snow == 0.0f && weather.wetness == 0.0f);
    CHECK(desc.size == sizeof(MrParticleEmitterDesc));
    CHECK(desc.atlas_columns == 1u && desc.atlas_rows == 1u);
    CHECK(desc.reserved == 0u && desc.texture_path == 0);
    CHECK(desc.color_start[0] == 1.0f && desc.color_end[3] == 1.0f);
    CHECK(stats.size == sizeof(MrParticleStats) && stats.dropped_spawns == 0ull);
    CHECK(MR_PARTICLE_MAX_PER_EMITTER == 16384u);
    CHECK(MR_PARTICLE_MAX_TOTAL == 65536u);
    CHECK(MR_PARTICLE_MAX_EMITTERS == 64u);

    CHECK(mr_set_fog_params(0, &fog) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_set_fog_params: renderer is null.") == 0);
    CHECK(mr_get_fog_params(0, &fog) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_set_weather_params(0, &weather) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_weather_params(0, &weather) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_particle_emitter_create(0, &desc, &id) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_particle_emitter_set_params(0, 1u, &desc) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_particle_emitter_destroy(0, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_particle_emit(0, 1u, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_particle_stats(0, &stats) == MR_ERR_INVALID_ARGUMENT);
}

static void testSkyInitialisers(void)
{
    MrSkyParams params = MR_SKY_PARAMS_INIT;
    MrSkyStatus status = MR_SKY_STATUS_INIT;
    char text[128];

    CHECK(params.size == sizeof(MrSkyParams) && params.mode == MR_SKY_MODE_LEGACY);
    CHECK(params.sun_direction[0] == 0.0f && params.sun_direction[1] == 1.0f);
    CHECK(params.sun_color[0] == 1.0f && params.zenith_color[2] == 0.35f);
    CHECK(params.horizon_color[0] == 0.55f && params.ground_color[0] == 0.10f);
    CHECK(status.size == sizeof(MrSkyStatus) && status.pending == 0u);
    CHECK(status.generation == 0u && status.baked_generation == 0u);
    CHECK(status.last_bake_ms == 0.0f);

    CHECK(mr_set_sky_params(0, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_set_sky_params: renderer is null.") == 0);
    CHECK(mr_get_sky_params(0, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_sky_bake(0, MR_SKY_BAKE_FULL) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_sky_status(0, &status) == MR_ERR_INVALID_ARGUMENT);
}

static void testWaterInitialisers(void)
{
    MrWaterDesc desc = MR_WATER_DESC_INIT;
    MrWaterParams params = MR_WATER_PARAMS_INIT;
    MrWaterSample sample = MR_WATER_SAMPLE_INIT;
    uint32_t id = 0;
    char text[128];

    CHECK(desc.size == sizeof(MrWaterDesc) &&
          desc.flags == (MR_WATER_FLAG_WAVES | MR_WATER_FLAG_FLOW |
                         MR_WATER_FLAG_FOAM | MR_WATER_FLAG_REFRACTION |
                         MR_WATER_FLAG_REFLECTION | MR_WATER_FLAG_RECEIVE_SHADOWS));
    CHECK(desc.wave_length == 8.0f && desc.absorption == 0.35f && desc.reserved == 0u);
    CHECK(params.size == sizeof(MrWaterParams) && params.visible == 1u);
    CHECK(params.wave_height == 0.25f && params.roughness == 0.12f);
    CHECK(sample.size == sizeof(MrWaterSample) && sample.inside == 0u);
    CHECK(mr_water_create(0, &desc, &id) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_water_create: renderer is null.") == 0);
    CHECK(mr_water_destroy(0, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_water_set_params(0, 1u, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_water_get_params(0, 1u, &params) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_water_sample(0, 1u, 0.0f, 0.0f, &sample) == MR_ERR_INVALID_ARGUMENT);
}

static void testM24M25Initialisers(void)
{
    MrTaaParams taa = MR_TAA_PARAMS_INIT;
    MrEntityClipLayerParams layer = MR_ENTITY_CLIP_LAYER_PARAMS_INIT;
    MrClipEventDesc event = MR_CLIP_EVENT_DESC_INIT;
    MrClipEventTrigger trigger = MR_CLIP_EVENT_TRIGGER_INIT;
    MrInstanceGroupDesc group = MR_INSTANCE_GROUP_DESC_INIT;
    MrInstanceTransform transform;
    uint32_t out_event = 0u;
    uint32_t out_group = 0u;
    uint32_t count = 0u;
    char text[128];

    memset(&transform, 0, sizeof(transform));
    CHECK(taa.size == sizeof(MrTaaParams) && taa.history_weight == 0.9f &&
          taa.sharpening == 0.0f);
    CHECK(layer.size == sizeof(MrEntityClipLayerParams) &&
          layer.flags == MR_ENTITY_CLIP_LAYER_FLAG_LOOP &&
          layer.speed == 1.0f && layer.weight == 1.0f);
    CHECK(event.size == sizeof(MrClipEventDesc) && event.clip_index == 0u);
    CHECK(trigger.size == sizeof(MrClipEventTrigger) && trigger.layer == 0u);
    CHECK(group.size == sizeof(MrInstanceGroupDesc) &&
          group.prototype_entity == 0u && group.max_instances == 0u);
    CHECK(sizeof(transform) == MR_INSTANCE_TRANSFORM_STRIDE);
    CHECK(mr_set_taa_params(0, &taa) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_taa_params(0, &taa) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_entity_clip_layer_set(0, 0u, &layer) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_entity_clip_layer_clear(0, 0u, 0u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_entity_clip_crossfade(0, 0u, 0u, 0, 0.0f) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_clip_event_add(0, &event, &out_event) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_entity_clip_poll_events(0, 0u, &trigger, 1u, &count) ==
          MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_instance_group_create(0, &group, &out_group) ==
          MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_instance_group_destroy(0, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_instance_group_set_transforms(0, 1u, &transform, 1u) ==
          MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_instance_group_update_transforms(0, 1u, 0u, &transform, 1u) ==
          MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_instance_group_set_visible(0, 1u, 1u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
}

int main(void)
{
    testVersionIsDerived();
    testResultValues();
    testDescriptorInitialiser();
    testPassToggleInitialiser();
    testShadowCascadeInitialisers();
    testTerrainInitialisers();
    testEventEnumValues();
    testEntityTransformInitialiser();
    testEmptyErrorIsAValidCopy();
    testTerrainGuards();
    testCreateGuards();
    testInteropGuards();
    testNullHandleIsRejected();
    testEntityStructureGuards();
    testNativeEntryNullHandles();
    testEntityEntryNullHandles();
    testViewportEntryNullHandles();
    testQueryEntryGuards();
    testOverlayLineGuards();
    testCameraViewInitialiser();
    testCameraViewNullHandles();
    testVisibilityEntryGuards();
    testLightEntryGuards();
    testCaptureGuards();
    testErrorBufferContract();
    testFogWeatherParticleInitialisers();
    testSkyInitialisers();
    testWaterInitialisers();
    testM24M25Initialisers();

    if (failures != 0) {
        (void)printf("%d check(s) failed\n", failures);
        return 1;
    }

    (void)printf("mr_capi: ABI %d, libmr %s, MrDesc %u bytes (v0 span %u)\n",
                 MR_ABI_VERSION, MR_VERSION_STRING,
                 (unsigned)sizeof(MrDesc), (unsigned)MR_DESC_V0_SIZE);
    (void)printf("all capi checks passed\n");
    return 0;
}
