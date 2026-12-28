/* libmr public C ABI (M7-00 spike). C11: no SDL types, no C++ types, no
 * C++ exceptions cross this boundary.
 *
 * Frozen contract rules (docs/implementation-checklist.md, M7-00 table 2):
 *   - Types are Mr*, functions mr_*, macros and enumerators MR_*.
 *   - Every struct the host passes begins with uint32_t size; the library
 *     rejects a size smaller than the layout it was built to accept and reads no
 *     field past that declared size. MR_DESC_V0_SIZE is where the rule was
 *     first exercised: a descriptor of the v0 span still reaches mr_create, and
 *     the fields added after it stay untouched. Each generation after that one
 *     gets its own named span (MR_DESC_SHADER_DIR_SIZE, MR_DESC_INTEROP_SIZE,
 *     MR_DESC_RETAIN_GEOMETRY_SIZE), and MR_DESC_LATEST_SIZE is only an alias
 *     for the newest of them: reading a tail field through LATEST rather than
 *     through its own span would make the first host that appends a field lose
 *     the one before it.
 *   - Handles are opaque. Never take the address of an internal object and
 *     never free a handle yourself: mr_destroy is the only release.
 *   - Whoever allocates frees. Desc structs live on the host stack, handles
 *     are allocated by the library, and error text is copied into host storage.
 *   - All mr_* calls run on one thread. The asset loader's worker never touches
 *     the GPU, and the library never calls back into the host.
 *   - Pipeline variants are created synchronously by the driver, so the set of
 *     drawable variants changes only while loading, never inside a frame. One
 *     exception (M7-05): a runtime light add or remove may switch the Forward+
 *     family once, between frames, before the next command buffer is acquired.
 *     It never happens inside a recorded frame.
 *
 * The tier A parameter groups below carry the knobs the frame path reads every
 * frame: a write lands on the next mr_begin_frame and needs no rebuild. Each
 * group is one struct with a size-first preamble, so a host built against an
 * older header keeps working when fields are appended to the tail. The rule for
 * appending is the one MrDesc already follows: new fields go at the tail, the
 * accepted minimum span keeps its old value, and the library reads a tail field
 * only when the declared size reaches it. Callers that want the current values
 * read first (the _INIT macros zero everything but size, which is not the same
 * as the library default). Knobs that need a rebuild or that decide the drawable
 * variant set are not in this batch and are not accepted here.
 */
#ifndef MR_MR_H
#define MR_MR_H

#include <stddef.h>
#include <stdint.h>

#include <mr/mr_version.h>

#if defined(_WIN32)
/* Exporting is the only decoration the library needs: a host that links the
 * static form gets plain names, and a host that links mr.lib resolves them
 * through the import library's call thunk. */
#if defined(MR_BUILD_SHARED)
#define MR_API __declspec(dllexport)
#else
#define MR_API
#endif
#elif defined(MR_BUILD_SHARED)
#define MR_API __attribute__((visibility("default")))
#else
#define MR_API
#endif

#if defined(__cplusplus)
extern "C"
{
#endif

    typedef enum MrResult
    {
        MR_OK = 0,
        MR_ERR_INVALID_ARGUMENT = 1,
        /* mr_get_last_error: the buffer was too small, the text was truncated. */
        MR_ERR_OUT_OF_MEMORY = 2,
        MR_ERR_DEVICE_LOST = 3,
        MR_ERR_ASSET = 4,
        MR_ERR_INTERNAL = 5,
        /* The entry exists but the current state or build has no such path:
         * a viewport outside HOST present mode, for instance. Not a malformed
         * argument. Added with batch M11-01 E1. */
        MR_ERR_UNAVAILABLE = 6
    } MrResult;

    /* Mirrors mr::CameraMode (src/render/camera.h). The numbers are the ABI and
     * stay; the C++ enumerator names stay inside the library. Stored as
     * uint32_t in MrCameraParams so the field width does not depend on how a
     * given compiler sizes an enum. */
    typedef enum MrCameraMode
    {
        MR_CAMERA_ORBIT = 0,
        MR_CAMERA_FLY = 1
    } MrCameraMode;

    /* Mirrors mr::DebugView (src/render/debug_view.h). The numbers are the ABI
     * and stay. aabb and frustum draw overlay lines over the lit frame; normals,
     * material and ao replace the lighting itself, and the three that replace it
     * also bypass bloom, FXAA and OIT and take the transmission channel out of
     * the frame, because they publish values that must not be post-processed.
     * MR_DEBUG_VIEW_AO is only meaningful when the scene was created with screen
     * space AO on: the switch that decides which fragment stages exist is a
     * create-face knob, so asking for this view without it draws the lit frame.
     * (M8-01 E4 note: that switch is group 15's screen_ao and is writable in a
     * load window from this batch on, so a host no longer has to recreate the
     * renderer to reach this view. What stays true is the dependency: the AO
     * fragment stages are what the view draws, they are created at a load tail,
     * and a view asked for without them still draws the lit frame.) */
    typedef enum MrDebugView
    {
        MR_DEBUG_VIEW_NONE = 0,
        MR_DEBUG_VIEW_AABB = 1,
        MR_DEBUG_VIEW_FRUSTUM = 2,
        MR_DEBUG_VIEW_NORMALS = 3,
        MR_DEBUG_VIEW_MATERIAL = 4,
        MR_DEBUG_VIEW_AO = 5
    } MrDebugView;

    /* Mirrors mr::cluster::ForwardPlusMode (src/render/cluster.h). The numbers
     * are the ABI and stay. AUTO follows the activation rule M6-01 froze: the
     * clustered family once the scene has more non-key lights than the global
     * slots and at least one finite-range point or spot candidate. ON forces
     * that family, OFF keeps the pre-M6-01 loop, and a forced-on scene whose
     * clustered pool ends up empty falls back to the loop by itself. Which
     * family is live decides which fragment stages and pipelines exist at all,
     * so this is a tier C knob: it is written through MrPipelineParams, lands at
     * a load tail and is refused while the load window is closed. Stored as
     * uint32_t there so the field width does not depend on how a given compiler
     * sizes an enum. */
    typedef enum MrForwardPlusMode
    {
        MR_FORWARD_PLUS_AUTO = 0,
        MR_FORWARD_PLUS_ON = 1,
        MR_FORWARD_PLUS_OFF = 2
    } MrForwardPlusMode;

    /* Opaque renderer instance. Created by mr_create, released by mr_destroy. */
    typedef struct MrRenderer MrRenderer;

    typedef struct MrDesc
    {
        uint32_t size;
        /* glTF model to load, or NULL for assets/models/pbr_showcase.glb under
         * asset_root. The library copies it during the call. */
        const char* model_path;
        /* Directory containing assets/, or NULL for the executable directory. */
        const char* asset_root;
        /* SDL_GPU driver name, e.g. "direct3d12" or "vulkan"; NULL keeps the
         * platform default order. */
        const char* driver;
        uint32_t width;
        uint32_t height;
        /* Sample count 1, 2, 4 or 8; 0 keeps the library default. */
        uint32_t msaa;
        /* glTF scene index; negative picks the default scene. */
        int32_t scene_index;
        /* Non-zero creates the convenience window hidden. */
        uint32_t hidden;
        /* Directory holding the shader bytecode, or NULL for "shaders" under the
         * executable directory. A host that is not an .exe of its own -- an FFI
         * binding inside a scripting host, for instance -- must pass it, because
         * the executable directory then belongs to that host. Added in S4 as a
         * tail field; size is what tells the library whether it is there. */
        const char* shader_dir;
        /* Host-owned SDL handles, or NULL to keep the library's own convenience
         * window and device. Points at a MrInteropDesc declared in
         * include/mr/mr_interop.h -- void* here so this header keeps naming no
         * SDL type at all, and so it stays includable in either order. The
         * library adopts what it is handed and frees nothing it did not create;
         * mr_interop.h states when a host is able to share its handles at all. */
        const void* interop;
        /* Non-zero keeps the CPU copies of the loaded geometry -- vertex, index,
         * image and morph delta arrays -- that the load otherwise releases once
         * the upload to the GPU is done, and builds a per-primitive bounding
         * volume hierarchy over them. mr_query_ray and mr_query_box read that
         * data and report MR_ERR_UNAVAILABLE without it. Zero is the default,
         * which is the memory behaviour every host has until now asks for; the
         * hierarchy is built once per load and costs the source's own geometry
         * size in RAM. Added in E4 as a tail field. */
        uint32_t retain_geometry;
    } MrDesc;

    /* The byte span a v0 descriptor covers: every field up to and including
     * hidden. mr_create accepts a descriptor that declares at least this much
     * and reads what comes after it only when the declared size reaches it, so
     * a v0 host never has its memory read past what it handed over. */
#define MR_DESC_V0_SIZE ((uint32_t)(offsetof(MrDesc, hidden) + sizeof(((MrDesc*)0)->hidden)))

    /* One named span per generation, each frozen at the value it was published
     * with: S4 appended shader_dir, E6 appended interop, E4 appended
     * retain_geometry. A tail field is read only when the declared size reaches
     * its own span, which is what lets a host built against any earlier header
     * keep the behaviour it was written for -- reading a tail field through
     * LATEST instead would make the first batch that appends a field cost the
     * host the field before it. */
#define MR_DESC_SHADER_DIR_SIZE \
    ((uint32_t)(offsetof(MrDesc, shader_dir) + sizeof(((MrDesc*)0)->shader_dir)))

#define MR_DESC_INTEROP_SIZE \
    ((uint32_t)(offsetof(MrDesc, interop) + sizeof(((MrDesc*)0)->interop)))

#define MR_DESC_RETAIN_GEOMETRY_SIZE \
    ((uint32_t)(offsetof(MrDesc, retain_geometry) + \
                sizeof(((MrDesc*)0)->retain_geometry)))

    /* The byte span this header's layout covers, tail field included. A host
     * that declares less than this gets the behaviour of the generation it does
     * reach, and all four macros are published because they are the readable
     * boundary, not an implementation detail of the library. */
#define MR_DESC_LATEST_SIZE MR_DESC_RETAIN_GEOMETRY_SIZE

#define MR_DESC_INIT                     \
    {                                    \
        (uint32_t)sizeof(MrDesc), 0, 0,  \
        0, 0, 0, 0, -1, 0, 0, 0, 0       \
    }

    /* ---------------------------------------------------------------------
     * Tier A parameter groups (M8-01 batch E1).
     *
     * These carry the knobs the frame path reads every frame, so a write lands
     * on the next mr_begin_frame and creates no GPU object. Two differences
     * from MrDesc matter to a host:
     *   - The fields are live values, not creation requests. A set applies every
     *     field inside the declared span literally, zero included, so a struct
     *     that was initialised by its _INIT macro and not read first would drive
     *     those knobs to zero. Read first with the matching mr_get_* to change
     *     one knob; fill the whole struct to change several at once.
     *   - Non-zero is on for every boolean, and the value is the state, not a
     *     toggle request. Writing the value a knob already has is a no-op.
     * A group is one struct so appending a knob is a tail field, never a new
     * entry point. *_V0_SIZE is the span this batch publishes and the minimum a
     * host may declare: it is anchored to the last field of the current layout,
     * so appending a field later cannot raise it. Booleans precede the floats in
     * every group, which keeps all nine layouts padding-free and therefore
     * identical to what an FFI binding reads.
     * ------------------------------------------------------------------- */

    /* The byte span up to and including one field. Every _V0_SIZE below anchors
     * it to that layout's last field, which is how MrDesc already publishes
     * MR_DESC_V0_SIZE, and it is what lets a later batch append a field without
     * raising the minimum a host may declare. */
#define MR_FIELD_SPAN(type, field) \
    ((uint32_t)(offsetof(type, field) + sizeof(((type*)0)->field)))

    /* Colour grading and bloom strength. Clamped like the CLI: thresholds and
     * intensities below zero are stored as zero. */
    typedef struct MrPostParams
    {
        uint32_t size;
        float exposure;
        float bloom_threshold;
        float bloom_intensity;
    } MrPostParams;

/* Span of the layout first published: every field through bloom_intensity. */
#define MR_POST_PARAMS_V0_SIZE MR_FIELD_SPAN(MrPostParams, bloom_intensity)

#define MR_POST_PARAMS_INIT \
    { (uint32_t)sizeof(MrPostParams), 0.0f, 0.0f, 0.0f }

    /* The shadow pass and its filter. shadow_map_debug also forces the shadow
     * pass on, and, exactly as the startup path does, takes screen-space
     * transmission out of the frame while it is on.
     *
     * M21-00 appended the three cascade tunables after the V0 span. lambda and
     * blend are fractions, max_distance is world units; a host that declares
     * only MR_SHADOW_PARAMS_V0_SIZE leaves them untouched, and a host that
     * declares MR_SHADOW_PARAMS_CASCADE_SIZE applies the trio as one group. */
    typedef struct MrShadowParams
    {
        uint32_t size;
        uint32_t shadows;
        uint32_t shadow_debug;
        uint32_t shadow_map_debug;
        float bias;
        float normal_offset_texels;
        float pcf_radius;
        float cascade_lambda;
        float cascade_max_distance;
        float cascade_blend;
    } MrShadowParams;

/* Span of the layout first published: every field through pcf_radius. */
#define MR_SHADOW_PARAMS_V0_SIZE MR_FIELD_SPAN(MrShadowParams, pcf_radius)

/* Span of the M21-00 tail: the three cascade tunables through cascade_blend. */
#define MR_SHADOW_PARAMS_CASCADE_SIZE \
    MR_FIELD_SPAN(MrShadowParams, cascade_blend)

/* Highest cascade count the renderer accepts; 1 keeps the single shadow map. */
#define MR_SHADOW_MAX_CASCADES 4u

#define MR_SHADOW_PARAMS_INIT \
    { (uint32_t)sizeof(MrShadowParams), 0, 0, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }

    /* Screen-space ambient occlusion strength and reach. Both are inert unless
     * the scene was created with AO on, because that switch decides which
     * fragment stages get compiled. */
    typedef struct MrAoParams
    {
        uint32_t size;
        float intensity;
        float radius;
    } MrAoParams;

/* Span of the layout first published: every field through radius. */
#define MR_AO_PARAMS_V0_SIZE MR_FIELD_SPAN(MrAoParams, radius)

#define MR_AO_PARAMS_INIT \
    { (uint32_t)sizeof(MrAoParams), 0.0f, 0.0f }

    /* Automatic level of detail. max_level clamps to the chain's own depth, and
     * disabling LOD pins every chain to level 0 rather than dropping them. */
    typedef struct MrLodParams
    {
        uint32_t size;
        uint32_t enabled;
        int32_t max_level;
    } MrLodParams;

/* Span of the layout first published: every field through max_level. */
#define MR_LOD_PARAMS_V0_SIZE MR_FIELD_SPAN(MrLodParams, max_level)

#define MR_LOD_PARAMS_INIT \
    { (uint32_t)sizeof(MrLodParams), 0, 0 }

    /* Clip playback. time is wrapped into the clip by the same rule the running
     * frame uses, so out-of-range values seek rather than fail. Speed clamps to
     * 0..10 and 0 holds the clip at the current position. */
    typedef struct MrPlaybackParams
    {
        uint32_t size;
        uint32_t paused;
        uint32_t loop;
        float time;
        float speed;
    } MrPlaybackParams;

/* Span of the layout first published: every field through speed. */
#define MR_PLAYBACK_PARAMS_V0_SIZE MR_FIELD_SPAN(MrPlaybackParams, speed)

#define MR_PLAYBACK_PARAMS_INIT \
    { (uint32_t)sizeof(MrPlaybackParams), 0, 0, 0.0f, 0.0f }

    /* Camera navigation mode. Orbit re-frames on the next scene load, Fly does
     * not; the field is what the re-framing reads, so a host that switched modes
     * keeps the mode it chose. */
    typedef struct MrCameraParams
    {
        uint32_t size;
        uint32_t mode;
    } MrCameraParams;

/* Span of the layout first published: every field through mode. */
#define MR_CAMERA_PARAMS_V0_SIZE MR_FIELD_SPAN(MrCameraParams, mode)

#define MR_CAMERA_PARAMS_INIT \
    { (uint32_t)sizeof(MrCameraParams), 0 }

    /* Per-pass CPU timing samples. Turning it on changes only log output; the
     * summary prints when the renderer is destroyed. */
    typedef struct MrDiagnosticsParams
    {
        uint32_t size;
        uint32_t pass_timings;
    } MrDiagnosticsParams;

/* Span of the layout first published: every field through pass_timings. */
#define MR_DIAGNOSTICS_PARAMS_V0_SIZE MR_FIELD_SPAN(MrDiagnosticsParams, pass_timings)

#define MR_DIAGNOSTICS_PARAMS_INIT \
    { (uint32_t)sizeof(MrDiagnosticsParams), 0 }

    /* Instance batching. Affects how visible primitives are grouped, not which
     * pipelines exist, so the instance buffer is already allocated either way. */
    typedef struct MrBatchingParams
    {
        uint32_t size;
        uint32_t instancing;
    } MrBatchingParams;

/* Span of the layout first published: every field through instancing. */
#define MR_BATCHING_PARAMS_V0_SIZE MR_FIELD_SPAN(MrBatchingParams, instancing)

#define MR_BATCHING_PARAMS_INIT \
    { (uint32_t)sizeof(MrBatchingParams), 0 }

    /* Background upload budget. Both take effect on the next upload slice of a
     * load still in progress and are clamped at that point: 64..262144 KiB and
     * 1..500 ms. */
    typedef struct MrLoadTuningParams
    {
        uint32_t size;
        uint32_t budget_kib;
        uint32_t time_slice_ms;
    } MrLoadTuningParams;

/* Span of the layout first published: every field through time_slice_ms. */
#define MR_LOAD_TUNING_PARAMS_V0_SIZE MR_FIELD_SPAN(MrLoadTuningParams, time_slice_ms)

#define MR_LOAD_TUNING_PARAMS_INIT \
    { (uint32_t)sizeof(MrLoadTuningParams), 0, 0 }

    /* ---------------------------------------------------------------------
     * Read-only scene statistics (M8-01 batch E2).
     *
     * One struct rather than ten entry points, because a host polls the whole
     * set at once, and size-first for the same reason the parameter groups are,
     * so a later batch can append a counter at the tail without breaking a host
     * built against this header. It is the only published struct a host may not
     * fill in: mr_scene_stats writes it and nothing reads it.
     *
     * Every number describes the last frame the renderer submitted, and the
     * frame it describes is not necessarily the one that was presented -- a
     * skipped frame leaves all ten at the values of the last frame that drew,
     * which is why frame_skipped is part of the layout. Reading right after a
     * successful mr_begin_frame is therefore always meaningful; reading zero
     * everywhere means no frame has drawn yet.
     * ------------------------------------------------------------------- */
    typedef struct MrSceneStats
    {
        uint32_t size;
        /* Draw commands of the last drawn frame, post-process and debug views
         * included. The shadow pass is counted separately below, so this never
         * double-counts it. */
        uint32_t draw_calls;
        uint32_t shadow_draw_calls;
        /* Instances those commands drew: the sum over the batches, so a frame
         * rendered with batching off reports one instance per primitive. */
        uint32_t instances;
        uint32_t shadow_instances;
        /* Batch lists the last drawn frame built, across the opaque,
         * transparent and transmission passes. */
        uint32_t batches;
        /* Primitives the cull pass rejected and accepted. Visible plus culled
         * is the number it considered. */
        uint32_t culled_primitives;
        uint32_t visible_primitives;
        /* Shadow casters the cull pass accepted, before batching, which is why
         * it can exceed shadow_draw_calls while the shadow pass is off. */
        uint32_t shadow_casters;
        /* Non-zero when the last mr_begin_frame drew nothing: the scene was
         * still arriving or the window had no drawable size. */
        uint32_t frame_skipped;
        /* Targets queued for deferred release but not yet destroyed. Steady
         * rendering queues none, so growth means the host is resizing faster
         * than the renderer drains. The library's own count is wider than this
         * field and is saturated here rather than wrapped. */
        uint32_t retired_target_groups;
    } MrSceneStats;

/* Span of the layout first published: every field through retired_target_groups. */
#define MR_SCENE_STATS_V0_SIZE MR_FIELD_SPAN(MrSceneStats, retired_target_groups)

#define MR_SCENE_STATS_INIT \
    { (uint32_t)sizeof(MrSceneStats), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }

    /* ---------------------------------------------------------------------
     * Tier B parameter groups (M8-01 batch E3).
     *
     * These carry the knobs whose consumers create or recreate device objects, so
     * a set is a request and not a state change: a get of this batch reports what
     * the host asked for, which is allowed to differ from what the current frame
     * draws. Two channels deliver the request, and every field below says which
     * one it takes:
     *   - the target gate. It runs at the start of every frame and rebuilds the
     *     offscreen targets inside that frame when a toggle changed which targets
     *     exist. The five pass toggles take it, so their picture changes on the
     *     next mr_begin_frame and no scene load is needed.
     *   - the load tail. It runs when a scene is adopted, which a host asks for
     *     with mr_load_model -- the same model path is enough, and a resident
     *     scene is adopted without a new decode. Every other field in this batch
     *     takes it and is inert until it runs.
     * The split is not cosmetic: a host that turns skinning off and keeps drawing
     * sees the same frame, while a host that turns OIT off sees the transparent
     * primitives resolved differently one frame later. The log line each entry
     * prints names the channel it took, so a host can tell which one it is on.
     * Non-zero is on for every boolean, _INIT zeroes all but size, and a set
     * applies every field inside the declared span literally -- read first with
     * the matching get unless the whole struct is meant as written.
     * ------------------------------------------------------------------- */

    /* Group 10: the five post-processing and blending passes. Disabling one
     * retires its targets, enabling one allocates them again, and both happen
     * inside the frame that first sees the change. oit additionally decides
     * whether the weight and accumulation textures exist, which is also what the
     * MSAA support probe looked at when the device was set up; a host that turns
     * it on at a sample count the probe had rejected gets no new probe. taa is
     * the tail field of M16-05: its resolve reprojects through a single-sample
     * depth buffer, so a create-time msaa other than 1 makes the set refuse the
     * whole group instead of leaving the pass half-configured. */
    typedef struct MrPassToggleParams
    {
        uint32_t size;
        uint32_t bloom;
        uint32_t fxaa;
        uint32_t oit;
        uint32_t transmission;
        /* Temporal anti-aliasing (M16-05). Enabling allocates the resolve pair,
         * the depth sampler and the resolve pipeline on the next frame, and
         * disabling retires the pair; requires MrDesc.msaa == 1. */
        uint32_t taa;
        /* M25 HZB occlusion culling. Non-zero builds the depth pyramid and
         * conservatively culls instance groups. Backends without a usable
         * indirect path refuse non-zero with MR_ERR_UNAVAILABLE. */
        uint32_t occlusion_culling;
        /* M25 CPU coarse occlusion fallback. Non-zero explicitly selects the
         * path that does not use indirect draw: the CPU periodically reads
         * back a low-resolution HZB snapshot and culls whole instance groups
         * conservatively while the view, scene state and pose clock are
         * unchanged. Default 0; requires MrDesc.msaa == 1; missed culls are
         * reported in the library log. This is not a hidden substitute for
         * occlusion_culling: when 0, behaviour is unchanged. */
        uint32_t occlusion_culling_cpu;
    } MrPassToggleParams;

/* Span of the layout first published: every field through transmission. */
#define MR_PASS_TOGGLE_PARAMS_V0_SIZE MR_FIELD_SPAN(MrPassToggleParams, transmission)

/* Span the M16-05 tail field was published with. A host that declares only the
 * v0 span keeps the four-pass behaviour it was written for. */
#define MR_PASS_TOGGLE_PARAMS_TAA_SIZE MR_FIELD_SPAN(MrPassToggleParams, taa)

/* Span after the M25 occlusion-culling tail field. */
#define MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE \
    MR_FIELD_SPAN(MrPassToggleParams, occlusion_culling)

/* Span after the M25 CPU coarse occlusion fallback field. */
#define MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE \
    MR_FIELD_SPAN(MrPassToggleParams, occlusion_culling_cpu)

#define MR_PASS_TOGGLE_PARAMS_INIT \
    { (uint32_t)sizeof(MrPassToggleParams), 0, 0, 0, 0, 0, 0, 0 }

    /* Group 11: the two skinned-animation channels and the two device objects
     * sized by a request. skinning and morph are read by the load of the next
     * scene, which is where their buffers are allocated or skipped. ibl switches
     * between the filtered cubemaps and the placeholder textures the hemispheric
     * ambient uses, and shadow_map_size recreates the depth texture and its
     * sampler; those two are the only fields in this ABI whose rebuild is not a
     * side effect of a pass gate, and both happen at the load tail. A size under
     * 256 or over 4096 is stored as given and used at that bound. */
    typedef struct MrSceneResourceParams
    {
        uint32_t size;
        uint32_t skinning;
        uint32_t morph;
        uint32_t ibl;
        int32_t shadow_map_size;
        /* Shadow cascade count requested for the next scene load (M21-00):
         * stored as written, clamped to 1..4 when the shadow resources are
         * sized, and 1 keeps the single-map path. */
        uint32_t shadow_cascades;
    } MrSceneResourceParams;

/* Span of the layout first published: every field through shadow_map_size. */
#define MR_SCENE_RESOURCE_PARAMS_V0_SIZE \
    MR_FIELD_SPAN(MrSceneResourceParams, shadow_map_size)

/* Span of the M21-00 tail: the cascade count through shadow_cascades. */
#define MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE \
    MR_FIELD_SPAN(MrSceneResourceParams, shadow_cascades)

#define MR_SCENE_RESOURCE_PARAMS_INIT \
    { (uint32_t)sizeof(MrSceneResourceParams), 0, 0, 0, 0, 0 }

    /* Group 12, struct half: whether the scene's clips advance at all. The clip
     * a load picks is the other half of the group, and it is a string, which no
     * size-first POD of this ABI carries -- see mr_select_animation. */
    typedef struct MrAnimationParams
    {
        uint32_t size;
        uint32_t enabled;
    } MrAnimationParams;

/* Span of the layout first published: every field through enabled. */
#define MR_ANIMATION_PARAMS_V0_SIZE MR_FIELD_SPAN(MrAnimationParams, enabled)

#define MR_ANIMATION_PARAMS_INIT \
    { (uint32_t)sizeof(MrAnimationParams), 0 }

    /* Group 13: the three overlays. debug_view is an MrDebugView value and the
     * field is uint32_t so its width does not depend on how a compiler sizes an
     * enum; an out-of-range value is refused rather than clamped, because the
     * six names are the whole set and a typo is not a request. lod_debug and
     * shadow_frustum_debug fill their line buffers at the load tail; a view that
     * replaces the lighting takes effect with the frame, since it needs no
     * buffer to draw into. */
    typedef struct MrOverlayParams
    {
        uint32_t size;
        uint32_t lod_debug;
        uint32_t debug_view;
        uint32_t shadow_frustum_debug;
    } MrOverlayParams;

/* Span of the layout first published: every field through shadow_frustum_debug. */
#define MR_OVERLAY_PARAMS_V0_SIZE MR_FIELD_SPAN(MrOverlayParams, shadow_frustum_debug)

#define MR_OVERLAY_PARAMS_INIT \
    { (uint32_t)sizeof(MrOverlayParams), 0, 0, 0 }

    /* Group 14: the one knob over the imported light list. It scales every
     * light's intensity, including the key light the shadow pass and the sky
     * filter are built from, and the bake happens at the load tail. Negative
     * values are stored as given and used as zero, the way the CLI clamps it. */
    typedef struct MrLightTuningParams
    {
        uint32_t size;
        float scale;
    } MrLightTuningParams;

/* Span of the layout first published: every field through scale. */
#define MR_LIGHT_TUNING_PARAMS_V0_SIZE MR_FIELD_SPAN(MrLightTuningParams, scale)

#define MR_LIGHT_TUNING_PARAMS_INIT \
    { (uint32_t)sizeof(MrLightTuningParams), 0.0f }

    /* ---------------------------------------------------------------------
     * Tier C parameter groups (M8-01 batch E4).
     *
     * These carry the knobs that decide which fragment stages and pipelines
     * exist, so they are the ones the header's variant-set promise is about:
     * a write is accepted only while a load window is open, and it lands at the
     * tail of that load. Two differences from the groups above matter:
     *   - The window. After mr_create and before the first mr_begin_frame, or
     *     after mr_load_model and before the frame that adopts it, is the only
     *     time a write is stored. Outside it the call is refused whole -- there
     *     is no such thing as a partially applied group.
     *   - msaa is the one field reported rather than requested. The sample
     *     count is baked into pipelines the library builds before the first
     *     frame and releases only at mr_destroy, so a request that differs from
     *     the live count would pair MSAA targets with single-sample pipelines.
     *     The set therefore refuses a changed msaa and the get writes what is
     *     built, while the other four fields of this struct keep the
     *     request-then-land meaning. MR_PIPELINE_PARAMS_INIT is a placeholder
     *     for a host that reads first: its msaa of 0 matches no live count, so
     *     passing it unwritten is refused rather than silently accepted.
     * Non-zero is on for every boolean, as in the groups above.
     * ------------------------------------------------------------------- */

    /* Group 15: the four knobs over the stage and pipeline set, plus the live
     * sample count. screen_ao adds the AO twins of the scene, OIT and
     * transmission stages, the two AO compute stages and the depth-normal
     * prepass; material_tier adds the two narrow-material stages of the legacy
     * family; forward_plus picks the shading family; gltf_lights takes the
     * imported lights out of the bake, which is what decides the family under
     * MR_FORWARD_PLUS_AUTO. */
    typedef struct MrPipelineParams
    {
        uint32_t size;
        uint32_t msaa;
        uint32_t screen_ao;
        uint32_t material_tier;
        uint32_t forward_plus;
        uint32_t gltf_lights;
    } MrPipelineParams;

/* Span of the layout first published: every field through gltf_lights. */
#define MR_PIPELINE_PARAMS_V0_SIZE MR_FIELD_SPAN(MrPipelineParams, gltf_lights)

#define MR_PIPELINE_PARAMS_INIT \
    { (uint32_t)sizeof(MrPipelineParams), 0, 0, 0, 0, 0 }

    /* Creates a renderer and loads the scene. Without MrDesc.interop it builds
     * its own convenience window -- the path the samples and the regression arms
     * use. With it, the host owns the window and the event loop and hands the
     * handles in as void*, which is what include/mr/mr_interop.h is for; that
     * header also states the one runtime precondition that makes a host handle
     * usable here. Returns NULL on failure, with the reason available from
     * mr_get_last_error and already on the log. */
    MR_API MrRenderer* mr_create(const MrDesc* desc);

    /* Advances exactly one frame: time step, draw and present. dt_seconds is
     * clamped to 0.1 by the library. MR_OK also covers a frame skipped because
     * the scene is still arriving or the window has no drawable size. */
    MR_API MrResult mr_begin_frame(MrRenderer* renderer, float dt_seconds);

    /* Releases the renderer and everything it owns. NULL is allowed. */
    MR_API void mr_destroy(MrRenderer* renderer);

    /* Copies the last error of this thread's most recent failed call, always
     * NUL-terminating. MR_OK means the whole message fit; a message shorter
     * than the buffer is padded, an empty error string is a valid MR_OK copy. */
    MR_API MrResult mr_get_last_error(char* out, uint32_t capacity);

    /* Writes a BMP of the current renderer state to a host-owned path: the
     * library re-renders into its own readback target, so the file shows the
     * scene as the camera and materials stand right now, not some frame already
     * presented. Waiting for the scene to be ready is the host's job -- count
     * frames in its own loop, the way --capture-at counts them in the CLI. */
    MR_API MrResult mr_capture(MrRenderer* renderer, const char* path);

    /* ---------------------------------------------------------------------
     * Tier A entry points (M8-01 batch E1).
     *
     * A set applies every field inside the declared span and takes effect on the
     * next mr_begin_frame; a get fills the fields the declared span reaches with
     * the live values and writes nothing past it. A null handle, a null struct
     * and a size below the group's _V0_SIZE all return MR_ERR_INVALID_ARGUMENT
     * with the reason on mr_get_last_error: the library will not guess which
     * knobs a shorter struct meant. Knobs that need a rebuild, and the ones that
     * decide the drawable variant set, are not in this batch, so passing them is
     * not possible here rather than refused at runtime.
     * ------------------------------------------------------------------- */

    /* Group 1: tone mapping exposure and the two bloom strengths. */
    MR_API MrResult mr_set_post_params(MrRenderer* renderer, const MrPostParams* params);
    MR_API MrResult mr_get_post_params(MrRenderer* renderer, MrPostParams* params);

    /* Group 2: the shadow pass, its two debug views and the three filter
     * weights. Bias, normal offset and PCF radius below zero are stored zero. */
    MR_API MrResult mr_set_shadow_params(MrRenderer* renderer, const MrShadowParams* params);
    MR_API MrResult mr_get_shadow_params(MrRenderer* renderer, MrShadowParams* params);

    /* Group 3: ambient occlusion strength and reach. */
    MR_API MrResult mr_set_ao_params(MrRenderer* renderer, const MrAoParams* params);
    MR_API MrResult mr_get_ao_params(MrRenderer* renderer, MrAoParams* params);

    /* Group 4: automatic level of detail and the level it may choose. */
    MR_API MrResult mr_set_lod_params(MrRenderer* renderer, const MrLodParams* params);
    MR_API MrResult mr_get_lod_params(MrRenderer* renderer, MrLodParams* params);

    /* Group 5: clip playback. Seek wraps into the clip, so a time past the end
     * lands where a looping clip would have gone rather than failing. Speed
     * clamps to 0..10. Both functions are inert while the scene has no animation
     * clip, which the get reports as a time of zero. */
    MR_API MrResult mr_set_playback_params(MrRenderer* renderer, const MrPlaybackParams* params);
    MR_API MrResult mr_get_playback_params(MrRenderer* renderer, MrPlaybackParams* params);

    /* Seeks the clip back to its start and leaves the pause state as it is, the
     * same thing the CLI's Home key does. */
    MR_API MrResult mr_reset_animation(MrRenderer* renderer);

    /* Group 6: camera navigation mode. */
    MR_API MrResult mr_set_camera_params(MrRenderer* renderer, const MrCameraParams* params);
    MR_API MrResult mr_get_camera_params(MrRenderer* renderer, MrCameraParams* params);

    /* Claims the viewpoint, so the next scene load keeps the pose the host moved
     * to instead of re-framing the model. The library sets it from its own mouse
     * and keyboard handling; a host that drives the camera itself through the
     * accessors, or that positions it from a script, has to call this once or a
     * reload silently restores the automatic framing. */
    MR_API MrResult mr_mark_camera_user_adjusted(MrRenderer* renderer);

    /* Group 7: per-pass CPU timing samples. The summary prints when the renderer
     * is destroyed, so a host that never turns it on sees no timing lines. */
    MR_API MrResult mr_set_diagnostics_params(
        MrRenderer* renderer,
        const MrDiagnosticsParams* params);
    MR_API MrResult mr_get_diagnostics_params(MrRenderer* renderer, MrDiagnosticsParams* params);

    /* Group 8: instance batching. */
    MR_API MrResult mr_set_batching_params(MrRenderer* renderer, const MrBatchingParams* params);
    MR_API MrResult mr_get_batching_params(MrRenderer* renderer, MrBatchingParams* params);

    /* Group 9: the background upload budget. Both are read when the next slice
     * of an in-progress load runs and are clamped there, so a value out of range
     * is stored as given and used at the bound. */
    MR_API MrResult mr_set_load_tuning_params(
        MrRenderer* renderer,
        const MrLoadTuningParams* params);
    MR_API MrResult mr_get_load_tuning_params(
        MrRenderer* renderer,
        MrLoadTuningParams* params);

    /* ---------------------------------------------------------------------
     * The model swap and the read-only surface (M8-01 batch E2).
     *
     * These add no knobs: the four queries report what the renderer already
     * knows, and mr_load_model is the same request the CLI's model switch
     * makes. The guards are the ones every entry above uses -- a null handle, a
     * null output and a struct declaring less than MR_SCENE_STATS_V0_SIZE all
     * return MR_ERR_INVALID_ARGUMENT with the reason on mr_get_last_error.
     * The three boolean queries write 0 or 1 into a uint32_t rather than a C
     * bool, because that is the width every other flag in this ABI has.
     * ------------------------------------------------------------------- */

    /* Queues a background decode of another model for a later mr_begin_frame
     * to adopt. The path is copied during this call; a negative scene_index
     * uses the model's default scene. Another call replaces an in-flight load;
     * a resident model needs no new decode. NULL and empty paths are refused.
     * mr_is_pending_load reports whether work remains, not whether it succeeded.
     * With no other world changes, compare mr_world_generation before and
     * after the request to confirm that the new model was installed. */
    MR_API MrResult mr_load_model(MrRenderer* renderer, const char* path, int32_t scene_index);

    /* Non-zero once the first scene has been adopted. Frames before that draw
     * the sky only, so a host that captures on the first MR_OK can get a
     * picture with no model in it. */
    MR_API MrResult mr_is_scene_ready(MrRenderer* renderer, uint32_t* out);

    /* Non-zero while a decode, a chunked upload or a queued resident hit is
     * pending. Zero does not distinguish successful installation from failure. */
    MR_API MrResult mr_is_pending_load(MrRenderer* renderer, uint32_t* out);

    /* Non-zero when a load or a swap left the renderer with nothing drawable.
     * The library does not tear itself down for that: the host reads this and
     * decides, the same way the CLI treats it as fatal. */
    MR_API MrResult mr_load_failed(MrRenderer* renderer, uint32_t* out);

    /* Fills the counters of the last drawn frame. In host present mode every
     * mr_viewport_render is such a frame, so these are the counters of the last
     * viewport rendered -- not an aggregate over the host frame, and not the
     * last mr_begin_frame. Writes every field the declared span reaches and
     * nothing past it; never writes size. */
    MR_API MrResult mr_scene_stats(MrRenderer* renderer, MrSceneStats* stats);

    /* ---------------------------------------------------------------------
     * Tier B entry points (M8-01 batch E3).
     *
     * The guards and the error channel are the ones every entry above uses: a
     * null handle, a null struct, an output pointer or path, a size below the
     * group's _V0_SIZE and an out-of-range enum value each return
     * MR_ERR_INVALID_ARGUMENT with the reason on mr_get_last_error. A set that
     * returns MR_OK has stored a request; whether the frame already shows it is
     * the channel question each group's comment answers, and each entry prints
     * one log line naming it.
     * ------------------------------------------------------------------- */

    /* Group 10: the four passes, landing with the next frame's target gate. */
    MR_API MrResult mr_set_pass_toggle_params(
        MrRenderer* renderer,
        const MrPassToggleParams* params);
    MR_API MrResult mr_get_pass_toggle_params(
        MrRenderer* renderer,
        MrPassToggleParams* params);

    /* Group 11: skinning, morph, image-based lighting and the shadow map size,
     * landing at the next load tail. */
    MR_API MrResult mr_set_scene_resource_params(
        MrRenderer* renderer,
        const MrSceneResourceParams* params);
    MR_API MrResult mr_get_scene_resource_params(
        MrRenderer* renderer,
        MrSceneResourceParams* params);

    /* Group 12, struct half: whether the clips advance, landing at the next load
     * tail. Playback itself is tier A and lives in MrPlaybackParams. */
    MR_API MrResult mr_set_animation_params(MrRenderer* renderer, const MrAnimationParams* params);
    MR_API MrResult mr_get_animation_params(MrRenderer* renderer, MrAnimationParams* params);

    /* Which clip the next load picks, by name or as a 0-based index written in
     * decimal; an empty string keeps the default, which is the first clip. The
     * request is stored as written and resolved at the load tail, so a name the
     * scene does not have is a load that fails -- mr_load_failed then reports it
     * and mr_get_last_error names the clips the scene does have. NULL is refused
     * rather than read as an empty string. */
    MR_API MrResult mr_select_animation(MrRenderer* renderer, const char* selection);

    /* Copies the clip request above, always NUL-terminating and truncating with
     * MR_ERR_OUT_OF_MEMORY when the buffer was too small, the way
     * mr_get_last_error does. It reports the request, not the clip that is
     * playing: a scene that never resolved the request still answers with what
     * the host wrote here. */
    MR_API MrResult mr_get_animation_selection(MrRenderer* renderer, char* out, uint32_t capacity);

    /* Group 13: the three overlays, with the debug view as an MrDebugView value. */
    MR_API MrResult mr_set_overlay_params(MrRenderer* renderer, const MrOverlayParams* params);
    MR_API MrResult mr_get_overlay_params(MrRenderer* renderer, MrOverlayParams* params);

    /* Group 14: the light list scale, landing at the next load tail. */
    MR_API MrResult mr_set_light_tuning_params(
        MrRenderer* renderer,
        const MrLightTuningParams* params);
    MR_API MrResult mr_get_light_tuning_params(
        MrRenderer* renderer,
        MrLightTuningParams* params);

    /* ---------------------------------------------------------------------
     * Tier C entry points (M8-01 batch E4).
     *
     * The guards of every entry above apply here too: a null handle, a null
     * struct, a size below MR_PIPELINE_PARAMS_V0_SIZE and a forward_plus that is
     * not one of the three published modes each return
     * MR_ERR_INVALID_ARGUMENT with the reason on mr_get_last_error. This batch
     * adds two gates of its own, and both refuse the whole struct:
     *   - the load window. The set is accepted after mr_create and before the
     *     first mr_begin_frame, or after mr_load_model and before the frame that
     *     adopts it -- the only time the load tail can build what the request
     *     asks for before anything draws with it. Closed window: refused.
     *   - the sample count. A msaa that differs from the live count is refused
     *     even in an open window, because the pipelines it is baked into outlive
     *     every load. Writing the count that is already live is a no-op.
     * A refusal stores nothing, so a host never has a request waiting for the
     * next tail behind a failed call. The get is not gated: what the pipelines
     * were built for is worth asking at any time, and it reports the four
     * requests alongside the live msaa.
     * ------------------------------------------------------------------- */

    /* Group 15: the stage and pipeline set, landing at the next load tail. */
    MR_API MrResult mr_set_pipeline_params(
        MrRenderer* renderer,
        const MrPipelineParams* params);
    MR_API MrResult mr_get_pipeline_params(MrRenderer* renderer, MrPipelineParams* params);

    /* ---------------------------------------------------------------------
     * Host window surface (M8-01 batch E7).
     *
     * The attached form makes the host the owner of the window, the event loop
     * and the input device: mr_create takes the handles through MrDesc.interop
     * (include/mr/mr_interop.h), the host feeds input and window geometry here,
     * and the two getters hand the borrowed handles back. None of this applies
     * to the convenience form -- a renderer created without MrDesc.interop owns
     * its window and pumps its own events, so the five input and notification
     * entries refuse there rather than mixing two event sources. The getters
     * work in both forms.
     *
     * An event is pushed synchronously: the key state or the camera change is
     * live when the call returns, and no queue is kept. Unknown event types and
     * unknown key values are a successful no-op, so a host may forward its
     * whole stream. Repeated key-down events are not de-duplicated; the library
     * stores a state bit, and two downs equal one.
     * ------------------------------------------------------------------- */

    typedef enum MrEventType
    {
        MR_EVENT_NONE = 0,
        MR_EVENT_KEY_DOWN = 1,
        MR_EVENT_KEY_UP = 2,
        MR_EVENT_MOUSE_DOWN = 3,
        MR_EVENT_MOUSE_UP = 4,
        MR_EVENT_MOUSE_MOVE = 5,
        MR_EVENT_MOUSE_WHEEL = 6
    } MrEventType;

    /* The keys the camera reads, and nothing else: Escape, function keys and
     * every UI shortcut belong to the host, which already sees them in its own
     * event loop. Values are frozen; a later batch appends to the end. */
    typedef enum MrKey
    {
        MR_KEY_UNKNOWN = 0,
        MR_KEY_W = 1,
        MR_KEY_A = 2,
        MR_KEY_S = 3,
        MR_KEY_D = 4,
        MR_KEY_Q = 5,
        MR_KEY_E = 6,
        MR_KEY_LEFT_SHIFT = 7,
        MR_KEY_RIGHT_SHIFT = 8,
        MR_KEY_LEFT_CONTROL = 9,
        MR_KEY_RIGHT_CONTROL = 10
    } MrKey;

    typedef enum MrMouseButton
    {
        MR_MOUSE_UNKNOWN = 0,
        MR_MOUSE_LEFT = 1,
        MR_MOUSE_MIDDLE = 2,
        MR_MOUSE_RIGHT = 3
    } MrMouseButton;

    /* A flat event, no pointers: a foreign host re-declares this layout, and a
     * pointer would drag an allocator across the boundary. x and y are absolute
     * pixels; xrel and yrel are the relative motion a fly-mode camera uses;
     * wheel_x and wheel_y are SDL's notch counts (positive is right and away
     * from the user). Fields a type does not use are ignored. */
    typedef struct MrEvent
    {
        uint32_t size;
        uint32_t type;
        uint32_t key;
        uint32_t button;
        float x;
        float y;
        float xrel;
        float yrel;
        float wheel_x;
        float wheel_y;
    } MrEvent;

/* Span of the layout first published: every field through wheel_y. */
#define MR_EVENT_V0_SIZE MR_FIELD_SPAN(MrEvent, wheel_y)

    /* Feeds one host event into the renderer. Attached form only; refused in
     * the convenience form, whose window and event loop belong to the library. */
    MR_API MrResult mr_push_event(MrRenderer* renderer, const MrEvent* event);

    /* Reports the host window's drawable size in pixels, the number
     * SDL_GetWindowSizeInPixels would return. Attached form only: the library
     * reads the convenience window itself. Width or height zero behaves like a
     * minimized window -- frames are skipped until both are positive again. */
    MR_API MrResult mr_notify_resize(MrRenderer* renderer, uint32_t width, uint32_t height);

    /* Non-zero when the host window gained focus, zero when it lost it. A lost
     * focus releases the camera's mouse capture, the same thing the sample app
     * does on its own FOCUS_LOST event. Attached form only. */
    MR_API MrResult mr_notify_focus(MrRenderer* renderer, uint32_t focused);

    /* Non-zero while the host window is minimized: frames advance the
     * background load but draw nothing until it is zero again. Attached form
     * only. */
    MR_API MrResult mr_notify_minimize(MrRenderer* renderer, uint32_t minimized);

    /* Hands back the SDL_Window* the renderer presents to, as void*: the host's
     * own handle in the attached form, the library's in the convenience form.
     * Borrowed, never owned by the host; valid until mr_destroy. The header
     * stays free of SDL types on purpose -- include/mr/mr_interop.h states the
     * one-runtime rule that makes a handle meaningful on both sides. */
    MR_API MrResult mr_get_native_window(MrRenderer* renderer, void** out_window);

    /* The SDL_GPUDevice* half of the pair above, with the same ownership and
     * lifetime rules. */
    MR_API MrResult mr_get_native_device(MrRenderer* renderer, void** out_device);

    /* ---------------------------------------------------------------------
     * Runtime entity transforms (M7-03).
     *
     * An entity is the index of a glTF node in the loaded scene's node table,
     * zero based; mr_entity_count reports that table's size. The table is an
     * upper bound rather than an enumeration: a node the selected glTF scene
     * does not reach keeps its slot but is not addressable, and both the read
     * and the write refuse it.
     *
     * A transform is a local translation, rotation and scale -- the parent
     * chain is recomposed, so children follow. The rotation is a quaternion in
     * x, y, z, w order and is normalized by the write. A node imported in
     * matrix form reports has_matrix 1 with the TRS the importer left: a
     * successful write stores the TRS and clears the flag, after which the TRS
     * is the only authority for that node.
     *
     * The write changes the baseline an animation clip is layered on, not the
     * pose a draw uses: properties the active clip drives keep following the
     * clip, everything else follows the write. The next frame that draws folds
     * the write into the scene pose at most once, including the scene bounds
     * and the shadow fit; a minimized or skipped frame leaves it pending, and a
     * model swap drops it together with the scene it was aimed at.
     *
     * mr_entity_get_transform reports the stored baseline -- what a write would
     * write -- not the animated pose.
     * ------------------------------------------------------------------- */

    typedef struct MrEntityTransform
    {
        uint32_t size;
        /* Non-zero when the node was authored as a matrix. Cleared by a
         * successful write; ignored on input. */
        uint32_t has_matrix;
        float translation[3];
        float rotation[4];
        float scale[3];
    } MrEntityTransform;

/* Span of the layout first published: every field through scale. */
#define MR_ENTITY_TRANSFORM_V0_SIZE MR_FIELD_SPAN(MrEntityTransform, scale)

/* The identity transform. Unlike the other _INIT macros this one is a valid
 * argument rather than a placeholder: a zero quaternion is refused, so an
 * all-zero initializer could not be written back. */
#define MR_ENTITY_TRANSFORM_INIT \
    { (uint32_t)sizeof(MrEntityTransform), 0, { 0.0f, 0.0f, 0.0f }, \
      { 0.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f } }

    /* Reports the size of the loaded scene's node table. Zero is a valid
     * answer: it means no scene is displayed. The count is the entity upper
     * bound, not an enumeration -- see the block comment above. */
    MR_API MrResult mr_entity_count(MrRenderer* renderer, uint32_t* out_count);

    /* Reads one entity's stored local transform. Refuses an index at or past
     * the count and a node the selected scene does not reach. */
    MR_API MrResult mr_entity_get_transform(
        MrRenderer* renderer,
        uint32_t entity,
        MrEntityTransform* out_transform);

    /* Stores one entity's local transform. Refuses a non-finite component and
     * a rotation whose length is zero. The change is folded into the next
     * frame that draws; see the block comment above. */
    MR_API MrResult mr_entity_set_transform(
        MrRenderer* renderer,
        uint32_t entity,
        const MrEntityTransform* transform);

    /* ---------------------------------------------------------------------
     * Scene-editor backend, batch E1 (M11-01): present mode, offscreen
     * viewports and orthographic views.
     *
     * A host that adopted its own SDL_GPUDevice (MrDesc.interop, M8-01 batch
     * E7) can ask the library to stop presenting to the window and draw into
     * viewport textures instead. The switch is made once, before the first
     * successful mr_begin_frame: from then on that entry advances animation
     * and background loading only, and every picture comes from
     * mr_viewport_render. The default, MR_PRESENT_LIBRARY, is the behaviour
     * every earlier header described and stays byte-for-byte unchanged.
     *
     * A viewport owns one single-sample RGBA8 colour target and one D32
     * depth target: MrDesc.msaa still decides the sample count the internal
     * passes run at, and the colour target is what the tonemap chain resolves
     * into. A viewport without mr_viewport_set_view follows the library
     * camera, which is what lets its output match mr_capture.
     * ------------------------------------------------------------------- */

    typedef enum MrPresentMode
    {
        MR_PRESENT_LIBRARY = 0,
        MR_PRESENT_HOST = 1
    } MrPresentMode;

    typedef enum MrProjection
    {
        MR_PROJECTION_PERSPECTIVE = 0,
        MR_PROJECTION_ORTHOGRAPHIC = 1
    } MrProjection;

    typedef enum MrViewportFormat
    {
        MR_VIEWPORT_FORMAT_RGBA8_UNORM = 0,
        MR_VIEWPORT_FORMAT_D32_FLOAT = 1
    } MrViewportFormat;

    /* Opaque viewport handle. Created by mr_viewport_create, reclaimed by
     * mr_viewport_destroy or mr_destroy. */
    typedef struct MrViewport MrViewport;

    typedef struct MrViewportDesc
    {
        uint32_t size;
        /* Pixel size of the two targets. Zero in either dimension picks the
         * renderer's window pixel size at create time. */
        uint32_t width;
        uint32_t height;
    } MrViewportDesc;

/* Span of the layout first published: every field through height. */
#define MR_VIEWPORT_DESC_V0_SIZE MR_FIELD_SPAN(MrViewportDesc, height)

#define MR_VIEWPORT_DESC_INIT \
    { (uint32_t)sizeof(MrViewportDesc), 0, 0 }

    /* The view a viewport renders with. projection is a MrProjection value.
     * Perspective frames fov_y_radians; orthographic frames ortho_height world
     * units of height and ignores fov_y_radians. A degenerate view -- zero
     * planes, a non-positive fov or ortho_height, up parallel to the view
     * direction, or a non-finite component -- is refused. */
    typedef struct MrViewParams
    {
        uint32_t size;
        uint32_t projection;
        float fov_y_radians;
        float near_plane;
        float far_plane;
        float ortho_height;
        float position[3];
        float target[3];
        float up[3];
    } MrViewParams;

/* Span of the layout first published: every field through up. */
#define MR_VIEW_PARAMS_V0_SIZE MR_FIELD_SPAN(MrViewParams, up)

#define MR_VIEW_PARAMS_INIT \
    { (uint32_t)sizeof(MrViewParams), 0, 0.0f, 0.0f, 0.0f, 0.0f, \
      { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } }

    /* Borrowed handle to a viewport target. texture is the SDL_GPUTexture* the
     * library created; the host must not release it. The pointer stays valid
     * until mr_viewport_resize, mr_viewport_destroy or mr_destroy. */
    typedef struct MrViewportTexture
    {
        uint32_t size;
        uint32_t format;
        uint32_t width;
        uint32_t height;
        void* texture;
    } MrViewportTexture;

/* Span of the layout first published: every field through texture. */
#define MR_VIEWPORT_TEXTURE_V0_SIZE MR_FIELD_SPAN(MrViewportTexture, texture)

#define MR_VIEWPORT_TEXTURE_INIT \
    { (uint32_t)sizeof(MrViewportTexture), 0, 0, 0, 0 }

    /* Chooses who presents. MR_PRESENT_HOST requires the attached form and
     * must be set before the first successful mr_begin_frame; a later switch,
     * and the convenience form asking for MR_PRESENT_HOST, return
     * MR_ERR_UNAVAILABLE. */
    MR_API MrResult mr_set_present_mode(MrRenderer* renderer, MrPresentMode mode);

    /* Reports the active mode; MR_PRESENT_LIBRARY until a host sets one. */
    MR_API MrResult mr_get_present_mode(MrRenderer* renderer, MrPresentMode* out_mode);

    /* Creates an offscreen viewport. HOST mode only; at most four exist at
     * once, and the fifth create returns MR_ERR_UNAVAILABLE. The handle is
     * owned by the renderer and reclaimed by mr_viewport_destroy or
     * mr_destroy. */
    MR_API MrResult mr_viewport_create(
        MrRenderer* renderer,
        const MrViewportDesc* desc,
        MrViewport** out_viewport);

    /* Releases the viewport and its two targets. Repeating it, or using the
     * handle afterwards, is undefined behaviour and the host's responsibility. */
    MR_API MrResult mr_viewport_destroy(MrRenderer* renderer, MrViewport* viewport);

    /* Resizes the targets; zero in either dimension is refused. Both targets
     * are recreated before the next mr_viewport_render. */
    MR_API MrResult mr_viewport_resize(
        MrRenderer* renderer,
        MrViewport* viewport,
        uint32_t width,
        uint32_t height);

    /* Sets the view the viewport renders with. Until this succeeds the
     * viewport follows the library camera. */
    MR_API MrResult mr_viewport_set_view(
        MrRenderer* renderer,
        MrViewport* viewport,
        const MrViewParams* params);

    /* Draws one frame of the loaded scene into the viewport. HOST mode only;
     * never acquires or presents the swapchain. Each viewport may be rendered
     * once per host frame, and several viewports may share a frame: every call
     * runs the whole chain again for its own viewport, shadow map included, so a
     * change lands on the next draw of the viewport it names and the price of a
     * frame is the number of viewports rendered in it. */
    MR_API MrResult mr_viewport_render(MrRenderer* renderer, MrViewport* viewport);

    /* Borrows the viewport colour target: MR_VIEWPORT_FORMAT_RGBA8_UNORM. */
    MR_API MrResult mr_viewport_get_color_texture(
        MrRenderer* renderer,
        MrViewport* viewport,
        MrViewportTexture* out_texture);

    /* Borrows the viewport depth target: MR_VIEWPORT_FORMAT_D32_FLOAT. The
     * texture is not guaranteed to carry the SAMPLER usage. */
    MR_API MrResult mr_viewport_get_depth_texture(
        MrRenderer* renderer,
        MrViewport* viewport,
        MrViewportTexture* out_texture);

    /* Waits until the last render submitted by this renderer completed on the
     * GPU, which is the precondition for reading either target back. One host
     * frame carries one submit fence rather than one per viewport, so waiting
     * for a viewport that was not rendered last also waits out the one that
     * was: the wait is never shorter than the render it names, and may be
     * longer. */
    MR_API MrResult mr_viewport_wait(MrRenderer* renderer, MrViewport* viewport);

    /* ---------------------------------------------------------------------
     * Scene-editor backend, batch E2 (M11-02): scene introspection, names and
     * material names.
     *
     * Read-only views of the loaded scene. Every count is the size of the
     * renderer's internal table and an upper bound rather than an enumeration,
     * the same rule mr_entity_count states: a node the selected glTF scene
     * does not reach keeps its slot and reports in_scene = 0.
     *
     * Identity is a 64-bit MrEntityId. v1 packs the source code into the high
     * 32 bits and the node index into the low 32 (a single source keeps the
     * high half zero). An id does not survive a load: mr_world_generation
     * increments on every successful load, and a host compares generations
     * before trusting an id it kept. MR_ENTITY_ID_NONE is the id of nothing --
     * the absent parent, the primitive that names no node.
     * ------------------------------------------------------------------- */

    typedef uint64_t MrEntityId;

/* The absent parent / absent node. */
#define MR_ENTITY_ID_NONE UINT64_MAX

    /* One entry per glTF node. translation / rotation / scale and world_matrix
     * are the pose the current frame draws: a clip drives the channels it has,
     * everything else follows the stored baseline mr_entity_get_transform
     * reports, so a static scene reads the same numbers from both entries.
     * rotation is x, y, z, w and world_matrix is column-major.
     *
     * flags: bit0 in_scene, bit1 has_matrix; every other bit is zero.
     *
     * The world AABB unions this node's primitives and every descendant's, the
     * box a scene tree would frame when the node is selected. A node whose
     * subtree carries no geometry reports a zero-size box at the node origin
     * (world_matrix[3]). */
    typedef struct MrNodeInfo
    {
        uint32_t size;
        uint32_t flags;
        MrEntityId id;
        MrEntityId parent;
        float translation[3];
        float rotation[4];
        float scale[3];
        float world_matrix[16];
        float world_aabb_min[3];
        float world_aabb_max[3];
    } MrNodeInfo;

/* Span of the layout first published: every field through world_aabb_max. */
#define MR_NODE_INFO_V0_SIZE MR_FIELD_SPAN(MrNodeInfo, world_aabb_max)

#define MR_NODE_INFO_INIT                                                        \
    { (uint32_t)sizeof(MrNodeInfo), 0, MR_ENTITY_ID_NONE, MR_ENTITY_ID_NONE,     \
      { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f },    \
      { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,  \
        0.0f, 0.0f, 0.0f, 0.0f },                                                \
      { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } }

    /* One entry per drawable primitive. material is the effective material
     * index after KHR_materials_variants was resolved at load and after any
     * runtime override (M7-04); node_index is the
     * owning SceneNode slot and UINT32_MAX when the primitive names none;
     * node_id carries the same statement in id form (MR_ENTITY_ID_NONE).
     *
     * flags: bit0 skinned, bit1 morphed, bit2 material overridden, bit3
     * disabled (M17-01: the owning node was tombstoned by mr_entity_remove);
     * every other bit is zero.
     *
     * world_aabb is the box the last pose pass produced, which for a skinned
     * primitive is rebuilt from the joint palette. */
    typedef struct MrPrimitiveInfo
    {
        uint32_t size;
        uint32_t flags;
        MrEntityId node_id;
        uint32_t node_index;
        uint32_t material;
        uint32_t first_index;
        uint32_t index_count;
        uint32_t vertex_count;
        float world_aabb_min[3];
        float world_aabb_max[3];
    } MrPrimitiveInfo;

/* Span of the layout first published: every field through world_aabb_max. */
#define MR_PRIMITIVE_INFO_V0_SIZE MR_FIELD_SPAN(MrPrimitiveInfo, world_aabb_max)

#define MR_PRIMITIVE_INFO_INIT                                                   \
    { (uint32_t)sizeof(MrPrimitiveInfo), 0, MR_ENTITY_ID_NONE, UINT32_MAX, 0,    \
      0, 0, 0, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } }

/* mr_scene_primitive_info flags bit: a runtime material override is active
 * (M7-04). */
#define MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE (1u << 2)

/* mr_scene_primitive_info flags bit: the owning node was tombstoned by
 * mr_entity_remove (M17-01), so the primitive is not drawn or picked. */
#define MR_PRIMITIVE_INFO_DISABLED (1u << 3)

    /* One entry per material. alpha_mode publishes the internal AlphaMode
     * numbers: 0 opaque, 1 mask, 2 blend.
     *
     * flags: bit0 double_sided, bit1 unlit, bit2 has_ior, bit3 has_specular,
     * bit4 has_clearcoat, bit5 has_sheen, bit6 has_anisotropy, bit7
     * has_iridescence, bit8 has_transmission, bit9 has_volume, bit10
     * has_diffuse_transmission, bit11 has_dispersion; every other bit is zero.
     *
     * texture_mask reports what the importer parsed, one bit per TextureRef in
     * Material declaration order: 0 baseColor, 1 metallicRoughness, 2 normal,
     * 3 occlusion, 4 emissive, 5 specular, 6 specularColor, 7 clearcoat, 8
     * clearcoatRoughness, 9 clearcoatNormal, 10 sheenColor, 11 sheenRoughness,
     * 12 anisotropy, 13 iridescence, 14 iridescenceThickness, 15 transmission,
     * 16 thickness, 17 diffuseTransmission, 18 diffuseTransmissionColor. It is
     * not the bound-slot set: four of these maps have no sampler slot and three
     * fall back to their extension factor (M6-04).
     *
     * emissive_factor is the effective product the shader consumes, glTF
     * emissiveFactor times emissive_strength, exactly as the importer stores
     * it. attenuation_distance is +infinity when the volume specification
     * default applies. */
    typedef struct MrMaterialInfo
    {
        uint32_t size;
        uint32_t alpha_mode;
        uint32_t flags;
        uint32_t texture_mask;
        float base_color_factor[4];
        float emissive_factor[3];
        float emissive_strength;
        float metallic_factor;
        float roughness_factor;
        float alpha_cutoff;
        float normal_scale;
        float occlusion_strength;
        float ior;
        float specular_factor;
        float specular_color_factor[3];
        float clearcoat_factor;
        float clearcoat_roughness_factor;
        float clearcoat_normal_scale;
        float sheen_color_factor[3];
        float sheen_roughness_factor;
        float anisotropy_strength;
        float anisotropy_rotation;
        float iridescence_factor;
        float iridescence_ior;
        float iridescence_thickness_minimum;
        float iridescence_thickness_maximum;
        float transmission_factor;
        float thickness_factor;
        float attenuation_distance;
        float attenuation_color[3];
        float diffuse_transmission_factor;
        float diffuse_transmission_color_factor[3];
        float dispersion;
    } MrMaterialInfo;

/* Span of the layout first published: every field through dispersion. */
#define MR_MATERIAL_INFO_V0_SIZE MR_FIELD_SPAN(MrMaterialInfo, dispersion)

#define MR_MATERIAL_INFO_INIT { (uint32_t)sizeof(MrMaterialInfo) }

    /* The writable half of one material: the factors mr_material_info reports,
     * in the same order. alpha_mode, flags and the texture references are
     * absent because changing them would change the pipeline key, the shader
     * variant or the sampler set, which the load owns; only factors move at
     * runtime. emissive_factor is the effective product the shader consumes,
     * and attenuation_distance is +infinity when the volume specification
     * default applies, exactly as MrMaterialInfo states them;
     * emissive_strength is carried for symmetry only, because the product in
     * emissive_factor is what the shader reads. */
    typedef struct MrMaterialParams
    {
        uint32_t size;
        float base_color_factor[4];
        float emissive_factor[3];
        float emissive_strength;
        float metallic_factor;
        float roughness_factor;
        float alpha_cutoff;
        float normal_scale;
        float occlusion_strength;
        float ior;
        float specular_factor;
        float specular_color_factor[3];
        float clearcoat_factor;
        float clearcoat_roughness_factor;
        float clearcoat_normal_scale;
        float sheen_color_factor[3];
        float sheen_roughness_factor;
        float anisotropy_strength;
        float anisotropy_rotation;
        float iridescence_factor;
        float iridescence_ior;
        float iridescence_thickness_minimum;
        float iridescence_thickness_maximum;
        float transmission_factor;
        float thickness_factor;
        float attenuation_distance;
        float attenuation_color[3];
        float diffuse_transmission_factor;
        float diffuse_transmission_color_factor[3];
        float dispersion;
    } MrMaterialParams;

/* Span of the layout first published: every field through dispersion. */
#define MR_MATERIAL_PARAMS_V0_SIZE MR_FIELD_SPAN(MrMaterialParams, dispersion)

#define MR_MATERIAL_PARAMS_INIT { (uint32_t)sizeof(MrMaterialParams) }

    /* Reports the load generation. Zero means no scene has been installed
     * yet; every successful load, including a swap to another model,
     * increments it by one. */
    MR_API MrResult mr_world_generation(MrRenderer* renderer, uint64_t* out_generation);

    /* Reports the node table size, including nodes the selected scene does not
     * reach. */
    MR_API MrResult mr_scene_node_count(MrRenderer* renderer, uint32_t* out_count);

    /* Reads one node's pose, world matrix and world AABB. Any index inside the
     * table is readable; in_scene in flags tells whether the node belongs to
     * the selected scene. */
    MR_API MrResult mr_scene_node_info(
        MrRenderer* renderer,
        uint32_t node,
        MrNodeInfo* out_info);

    /* Copies one node's name. The text is NUL-terminated; a buffer too small
     * for the whole name receives the truncated text and MR_ERR_OUT_OF_MEMORY,
     * the way mr_get_last_error reports truncation. An unnamed node writes an
     * empty string. */
    MR_API MrResult mr_scene_node_name(
        MrRenderer* renderer,
        uint32_t node,
        char* out,
        uint32_t capacity);

    /* Reports the primitive table size. */
    MR_API MrResult mr_scene_primitive_count(MrRenderer* renderer, uint32_t* out_count);

    /* Reads one primitive's owner, material range and world AABB. */
    MR_API MrResult mr_scene_primitive_info(
        MrRenderer* renderer,
        uint32_t primitive,
        MrPrimitiveInfo* out_info);

    /* Reports the material table size. */
    MR_API MrResult mr_material_count(MrRenderer* renderer, uint32_t* out_count);

    /* Reads one material's factors, flags and parsed texture mask. */
    MR_API MrResult mr_material_info(
        MrRenderer* renderer,
        uint32_t material,
        MrMaterialInfo* out_info);

    /* Copies one material's name with the same truncation contract
     * mr_scene_node_name states. A material the file did not name writes an
     * empty string. */
    MR_API MrResult mr_material_name(
        MrRenderer* renderer,
        uint32_t material,
        char* out,
        uint32_t capacity);

    /* Reads one material's writable factors. The values are the factor fields
     * mr_material_info reports; the flags, alpha mode and texture mask stay
     * with that entry. */
    MR_API MrResult mr_material_get_params(
        MrRenderer* renderer,
        uint32_t material,
        MrMaterialParams* out_params);

    /* Replaces one material's factors. Every factor is written, so changing
     * one is a read-modify-write of the record mr_material_get_params
     * returns. Values are stored as written -- no clamping, no range
     * rejection -- and the next draw reads them; a write does not survive a
     * reload. A write also cannot create the transmission pass, which the
     * load decides: a material the load did not route there keeps drawing
     * opaque until the next load even when the written transmission factor
     * is positive. */
    MR_API MrResult mr_material_set_params(
        MrRenderer* renderer,
        uint32_t material,
        const MrMaterialParams* params);

    /* ---------------------------------------------------------------------
     * Scene-editor backend, batch E4 (M11-04): geometry queries.
     *
     * mr_query_ray reads the CPU copy of the loaded geometry, which the load
     * releases once the upload to the GPU is done unless the descriptor's
     * retain_geometry asked for it. Without that copy the entry reports
     * MR_ERR_UNAVAILABLE: the path does not exist in this session, which is a
     * different answer from "your arguments are wrong".
     *
     * The hierarchy is per primitive, built over the bind-pose vertices once
     * per load. A query maps the ray through the primitive's current world
     * transform, so moving a node with mr_entity_set_transform moves what the
     * ray hits; a skinned or morphed primitive is answered where its bind-pose
     * surface is, because re-baking a hierarchy inside a frame is not in this
     * batch. That is the same limitation mr_scene_primitive_info states for the
     * joint-palette box.
     * ------------------------------------------------------------------- */

    /* A world-space ray. direction is any non-zero vector: the library
     * normalizes it, so t is measured in world units from origin. A zero-length
     * direction is refused rather than normalized into an invented answer. */
    typedef struct MrRay
    {
        uint32_t size;
        float origin[3];
        float direction[3];
    } MrRay;

/* Span of the layout first published: every field through direction. */
#define MR_RAY_V0_SIZE MR_FIELD_SPAN(MrRay, direction)

#define MR_RAY_INIT                             \
    { (uint32_t)sizeof(MrRay), { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } }

    /* The nearest triangle the ray crosses. hit is 0 or 1, and on a miss every
     * field after it is cleared, so a host never reads a stale record: the two
     * identity fields take the same pair of sentinels MrPrimitiveInfo uses when
     * a primitive names no node -- UINT32_MAX for the slot, MR_ENTITY_ID_NONE
     * for the id -- because zero is a real node slot, while everything else the
     * answer carries goes to zero.
     * entity_index is the node slot mr_entity_* addresses and entity_id the
     * same answer in identity form; primitive is the index
     * mr_scene_primitive_info takes, and triangle counts inside that primitive's
     * index range. position and normal are in world space, uv is interpolated
     * from the vertex attribute (0,0 when the asset carries no texture
     * coordinates), and barycentric carries the x and y weights -- the third is
     * 1 - x - y. */
    typedef struct MrRayHit
    {
        uint32_t size;
        uint32_t hit;
        MrEntityId entity_id;
        uint32_t entity_index;
        uint32_t primitive;
        uint32_t triangle;
        float t;
        float barycentric[2];
        float position[3];
        float normal[3];
        float uv[2];
    } MrRayHit;

/* Span of the layout first published: every field through uv. */
#define MR_RAY_HIT_V0_SIZE MR_FIELD_SPAN(MrRayHit, uv)

#define MR_RAY_HIT_INIT                                                       \
    { (uint32_t)sizeof(MrRayHit), 0, MR_ENTITY_ID_NONE, UINT32_MAX, 0, 0,    \
      0.0f, { 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f },       \
      { 0.0f, 0.0f } }

    /* An axis-aligned box in world space: its center plus half of each side. The
     * half extent is used as a magnitude, so a box built from two corners gives
     * the same answer whichever corner came first. */
    typedef struct MrBox
    {
        uint32_t size;
        float center[3];
        float half_extent[3];
    } MrBox;

/* Span of the layout first published: every field through half_extent. */
#define MR_BOX_V0_SIZE MR_FIELD_SPAN(MrBox, half_extent)

#define MR_BOX_INIT                             \
    { (uint32_t)sizeof(MrBox), { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } }

    /* The host-owned array a box query writes. entities points at capacity
     * MrEntityId slots and count reports how many the query matched. When
     * count exceeds capacity the first capacity ids are still written and the
     * call reports MR_ERR_OUT_OF_MEMORY, so the caller learns the size it needs
     * from the same call instead of running the query twice. A capacity of zero
     * asks only for the count, and then entities may be null. */
    typedef struct MrEntityList
    {
        uint32_t size;
        uint32_t capacity;
        uint32_t count;
        MrEntityId* entities;
    } MrEntityList;

/* Span of the layout first published: every field through entities. */
#define MR_ENTITY_LIST_V0_SIZE MR_FIELD_SPAN(MrEntityList, entities)

#define MR_ENTITY_LIST_INIT \
    { (uint32_t)sizeof(MrEntityList), 0, 0, 0 }

    MR_API MrResult mr_query_ray(
        MrRenderer* renderer,
        const MrRay* ray,
        MrRayHit* out_hit);

    /* Nodes whose world AABB overlaps the box, in node-index order. The test is
     * the box, not the geometry: a node is reported when its subtree bounds
     * touch, which is what a selection pass or a culling pass asks for, and it
     * is not a promise that a triangle of that node is inside. Node boxes are
     * refreshed by the pose pass, so this entry follows what
     * mr_entity_set_transform writes. */
    MR_API MrResult mr_query_box(
        MrRenderer* renderer,
        const MrBox* box,
        MrEntityList* io_entities);

    /* ---------------------------------------------------------------------
     * Scene-editor backend, batch E5 (M11-05): host line lists.
     *
     * A gizmo, a selection box or a highlight shape is geometry the library
     * never sees, so the line list is host data: mr_overlay_set_lines copies
     * the array and the host may reuse or free it as soon as the call returns.
     * The copy is uploaded ahead of the next draw rather than inside the call,
     * which keeps every GPU write on the frame thread in the frame path.
     *
     * The lines go through the pipeline the shadow-frustum and --debug-view
     * overlays already use, at the same place in the frame: after the scene,
     * before tone mapping, with depth test and depth write off. "On top of the
     * scene" is therefore the existing overlay semantics rather than a second
     * blend mode, and it holds for the library presentation and for every
     * viewport, because both draw the same content pass. Host lines and the
     * library's own overlays are independent: each is drawn on its own, so
     * clearing one leaves the other exactly as it was.
     * ------------------------------------------------------------------- */

    /* One line endpoint. position is world space and reaches the clip volume
     * through this frame's view-projection, so w = 1 is an ordinary point;
     * color is linear RGBA written into the HDR target ahead of tone mapping,
     * and alpha blends the line over what is already there -- the values the
     * library's own overlays write are allowed past 1.0 for that reason.
     * Two vertices make one line, so the array is read in pairs and a lone
     * trailing vertex draws nothing. */
    typedef struct MrLineVertex
    {
        float position[4];
        float color[4];
    } MrLineVertex;

/* The ceiling mr_overlay_set_lines refuses above, in vertices rather than
 * lines: 1 Mi vertices at 32 B is 32 MiB of library-owned storage. */
#define MR_OVERLAY_MAX_VERTICES 1048576u

    /* Replaces the host line list with a copy of the array. A count of zero
     * empties it, which is what mr_overlay_clear does. null with a non-zero
     * count is a parameter error; null with zero is a clear. */
    MR_API MrResult mr_overlay_set_lines(
        MrRenderer* renderer,
        const MrLineVertex* vertices,
        uint32_t count);

    /* Empties the host line list. The next draw shows no host lines; the
     * library's own overlays are untouched. */
    MR_API MrResult mr_overlay_clear(MrRenderer* renderer);

    /* ---------------------------------------------------------------------
     * Game-runtime backend, batch M12-01 (E1): the main camera's pose.
     *
     * The override is pose-only: the projection stays the viewer's frozen
     * perspective (60 degree vertical field of view, near 0.05, far 1000,
     * aspect from the render size), because the LOD coverage metric reads the
     * same field of view. The override wins over orbit / fly input and over
     * automatic framing, and it survives a model load; mr_reset_camera_view
     * clears it and returns to the convenience camera's automatic framing.
     * Without an override, mr_get_camera_view reports the convenience camera's
     * eye, eye + forward and world-up.
     * ------------------------------------------------------------------- */

    /* A world-space pose: position, the point looked at, and up. up is
     * normalized; a zero up or one parallel to the view direction is refused,
     * as are non-finite components and a target that coincides with the
     * position. */
    typedef struct MrCameraView
    {
        uint32_t size;
        float position[3];
        float target[3];
        float up[3];
    } MrCameraView;

/* Span of the layout first published: every field through up. */
#define MR_CAMERA_VIEW_V0_SIZE MR_FIELD_SPAN(MrCameraView, up)

/* A valid default pose: the origin looking down -Z with world-up. */
#define MR_CAMERA_VIEW_INIT                                                  \
    { (uint32_t)sizeof(MrCameraView), { 0.0f, 0.0f, 0.0f },                  \
      { 0.0f, 0.0f, -1.0f }, { 0.0f, 1.0f, 0.0f } }

    /* Stores the override. Succeeds before any scene is loaded and across a
     * later load. */
    MR_API MrResult mr_set_camera_view(
        MrRenderer* renderer,
        const MrCameraView* view);

    /* Reports the pose the next frame draws with: the override when one is
     * set, the convenience camera's eye / eye + forward / world-up otherwise. */
    MR_API MrResult mr_get_camera_view(
        MrRenderer* renderer,
        MrCameraView* out_view);

    /* Clears the override and re-frames the convenience camera from the
     * loaded scene's bounds. A renderer with no scene simply clears the
     * override. */
    MR_API MrResult mr_reset_camera_view(MrRenderer* renderer);

    /* ---------------------------------------------------------------------
     * Game-runtime backend, batch M12-02 (E2): per-node visibility.
     *
     * The write stores the node's own switch; the read reports the effective
     * answer, which is that switch and every ancestor's. A hidden primitive
     * leaves the opaque, transparent, transmission and shadow lists before the
     * cull test, so visible_primitives + culled_primitives can be smaller than
     * the primitive count -- visibility is not culling. Lights, scene bounds
     * and the debug overlays are unaffected. A write does not survive a load.
     * ------------------------------------------------------------------- */

    /* 0 hides the node and its descendants, non-zero shows it (subject to its
     * ancestors). */
    MR_API MrResult mr_entity_set_visible(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t visible);

    /* Reports the effective visibility: 1 only when this node and every
     * ancestor is visible. */
    MR_API MrResult mr_entity_get_visible(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t* out_visible);

    /* ---------------------------------------------------------------------
     * Game-runtime backend, batch M12-03 (E3): imported light parameters.
     *
     * The table is the imported KHR_lights_punctual set, in import order. get /
     * set answer source values (scene_.lights), so light_scale never leaks into
     * a read. The write changes only color, intensity, range and the two cone
     * cosines; type and node_index are identity fields and must equal the
     * imported light. A write lands on the next drawn frame: the key light's
     * color and intensity apply immediately, a range change re-selects the two
     * Forward+ pools, but the activation itself stays as the load decided it
     * (a page that draws a different shading family would need a new pipeline).
     * Writing does not add or remove lights, refilter the sky / IBL, or change
     * the shadow switch; with --no-gltf-lights the values are stored and read
     * back but the frame does not consume them. Writes do not survive a load.
     * ------------------------------------------------------------------- */

    /* One imported light. `type` is 0 directional, 1 point, 2 spot; node_index
     * is the glTF node the light hangs from (-1 when none). */
    typedef struct MrLightParams
    {
        uint32_t size;
        uint32_t type;
        int32_t node_index;
        float color[3];
        float intensity;
        float range;
        float inner_cone_cos;
        float outer_cone_cos;
    } MrLightParams;

/* Span of the layout first published: every field through outer_cone_cos. */
#define MR_LIGHT_PARAMS_V0_SIZE MR_FIELD_SPAN(MrLightParams, outer_cone_cos)

/* A size-only placeholder: the values are meaningless until a get fills them. */
#define MR_LIGHT_PARAMS_INIT                                                  \
    { (uint32_t)sizeof(MrLightParams), 0u, 0, { 0.0f, 0.0f, 0.0f },           \
      0.0f, 0.0f, 0.0f, 0.0f }

    /* Reports the imported light count; 0 with no scene. */
    MR_API MrResult mr_light_count(
        MrRenderer* renderer,
        uint32_t* out_count);

    /* Reports one imported light: identity plus the writable values. */
    MR_API MrResult mr_light_get_params(
        MrRenderer* renderer,
        uint32_t light,
        MrLightParams* out_params);

    /* Stores the five writable values when type / node_index match. Values must
     * be finite; color components and intensity / range non-negative; the cone
     * cosines within [0, 1] with outer <= inner. */
    MR_API MrResult mr_light_set_params(
        MrRenderer* renderer,
        uint32_t light,
        const MrLightParams* params);

    /* ---------------------------------------------------------------------
     * Game-runtime backend, batch M13-01 (E1): sprite batches.
     *
     * A sprite batch is one host-owned array of view-plane quads that share one
     * texture. The batch is independent of the loaded scene: it survives a
     * model load, is drawn on top of the opaque and transmission content but
     * before bloom / tone mapping, and keeps its own pipeline and sampler.
     * mr_sprite_set_texture copies the path and decodes it on the first drawn
     * frame, so every GPU write stays on the frame thread; a failed decode
     * logs a warning and keeps the previous texture. No texture has been set
     * when the batch first draws: the library's 1x1 white fallback is used,
     * which makes colour-only quads usable without an image.
     * ------------------------------------------------------------------- */

    /* One sprite instance. position is world space, size is the width and
     * height in world units on the camera's right / up plane, rotation is the
     * counter-clockwise angle around the view axis in radians, color is linear
     * RGBA, and uv_rect is (u0, v0, u1, v1) with (0, 0) at the texture's
     * top-left. There is no size preamble: this struct is an array element, the
     * way MrLineVertex is, and its 56 B stride is published below. */
    typedef struct MrSpriteInstance
    {
        float position[3];
        float size[2];
        float rotation;
        float color[4];
        float uv_rect[4];
    } MrSpriteInstance;

#define MR_SPRITE_INSTANCE_STRIDE 56u

/* The ceiling mr_sprite_set_instances refuses above: 65,536 instances at 56 B
 * is 3.5 MiB in each of the two in-flight slots. */
#define MR_SPRITE_MAX_INSTANCES 65536u

    /* Stores the texture path; the decode and upload happen on the next drawn
     * frame. NULL and an empty path are refused. The call succeeds even when
     * the file turns out to be unreadable: the failure is the warning
     * "Sprite texture '<path>': ..." and the previous texture stays bound. */
    MR_API MrResult mr_sprite_set_texture(
        MrRenderer* renderer,
        const char* path);

    /* Replaces the batch with a copy of the array. Every float must be finite;
     * a rejected call leaves the previous batch untouched. count 0 is the same
     * as mr_sprite_clear, and null with zero is legal. */
    MR_API MrResult mr_sprite_set_instances(
        MrRenderer* renderer,
        const MrSpriteInstance* instances,
        uint32_t count);

    /* Empties the batch and keeps the texture. */
    MR_API MrResult mr_sprite_clear(MrRenderer* renderer);

    /* Replaces one primitive's material reference with another index in the
     * same loaded material table (M7-04). The load-time index is stored the
     * first time, so mr_scene_primitive_reset_material restores it; the
     * primitive's alpha mode and sidedness follow the target. Passing the
     * load-time index is the same as reset. A target that needs a transmission
     * pass this load did not create is refused with MR_ERR_UNAVAILABLE before
     * anything is written. A write does not survive a reload. */
    MR_API MrResult mr_scene_primitive_set_material(
        MrRenderer* renderer,
        uint32_t primitive,
        uint32_t material);

    /* Restores one primitive's load-time material reference (M7-04). */
    MR_API MrResult mr_scene_primitive_reset_material(
        MrRenderer* renderer,
        uint32_t primitive);

    /* Adds one runtime light attached to a loaded scene node (M7-05). The node
     * owns position and direction, so the new light follows that node's pose;
     * node_index must name a node that is part of the scene. The five writable
     * values are validated like mr_light_set_params and type is 0, 1 or 2. The
     * new index is written to out_light. The table is capped at 1024 entries.
     * Lights imported by the load occupy the prefix [0, imported count) and can
     * never be removed, so the key light, the shadow map and the environment
     * keep their owner. A runtime light does not survive a reload; a session
     * that loaded with glTF punctual lights disabled refuses the call. */
    MR_API MrResult mr_light_add(
        MrRenderer* renderer,
        const MrLightParams* params,
        uint32_t* out_light);

    /* Removes one runtime light (M7-05). Only indices at or past the imported
     * count are removable; removing one compacts the runtime suffix, so every
     * later runtime index shifts down one and the host must re-read the table.
     * An index is not a handle. */
    MR_API MrResult mr_light_remove(
        MrRenderer* renderer,
        uint32_t light);

    /* One source of the current world (M7-06). id is the stable source id the
     * session assigned; it is not a table index and is never reused. A
     * single-source load keeps id 0 and leaves Scene::sources empty, so entity
     * ids from that load are unchanged. first_node / node_count locate the
     * source's slice of the current merged node table. */
    typedef struct MrWorldSourceInfo
    {
        uint32_t size;
        uint32_t id;
        uint32_t first_node;
        uint32_t node_count;
    } MrWorldSourceInfo;

#define MR_WORLD_SOURCE_INFO_V0_SIZE \
    MR_FIELD_SPAN(MrWorldSourceInfo, node_count)

#define MR_WORLD_SOURCE_INFO_INIT \
    { (uint32_t)sizeof(MrWorldSourceInfo), 0, 0, 0 }

    /* Appends one source to the current world (M7-06). The request merges the
     * whole source list and installs like a load: writes do not survive it,
     * mr_world_generation increments, and entity ids must be re-read. The
     * new source uses MrDesc.scene_index; existing sources keep their own
     * selections. The stable id is written to out_source_id immediately.
     * Refused with MR_ERR_UNAVAILABLE while the scene is not ready, a load is
     * pending, or the session runs the synchronous load path; refused with
     * MR_ERR_INVALID_ARGUMENT for an empty path or when the world already
     * holds the 64-source cap. */
    MR_API MrResult mr_world_load_add(
        MrRenderer* renderer,
        const char* path,
        uint32_t* out_source_id);

    /* Removes one source by its stable id (M7-06). The remaining sources are
     * re-merged; the last source cannot be removed. */
    MR_API MrResult mr_world_load_remove(
        MrRenderer* renderer,
        uint32_t source_id);

    /* Writes the number of sources in the current world (M7-06). */
    MR_API MrResult mr_world_source_count(
        MrRenderer* renderer,
        uint32_t* out_count);

    /* Fills one source record (M7-06). size must be at least
     * MR_WORLD_SOURCE_INFO_V0_SIZE. */
    MR_API MrResult mr_world_source_info(
        MrRenderer* renderer,
        uint32_t source_id,
        MrWorldSourceInfo* out_info);

    /* Fixed-step tick parameters (M9-01). fixed_dt_seconds 0 keeps the
     * per-frame path every earlier batch had. A value in [0.001, 0.1] turns the
     * library's own accumulator on: each mr_begin_frame divides its clamped
     * delta into steps of that length, runs at most max_ticks_per_frame of them
     * (1..64, default 8) and drops whatever is left instead of catching up.
     * seed is passed to every system unchanged; the library keeps no generator
     * of its own. A rejected write leaves the stored parameters untouched. */
    typedef struct MrTickParams
    {
        uint32_t size;
        float fixed_dt_seconds;
        uint32_t max_ticks_per_frame;
        uint32_t reserved;
        uint64_t seed;
    } MrTickParams;

#define MR_TICK_PARAMS_V0_SIZE MR_FIELD_SPAN(MrTickParams, seed)

#define MR_TICK_PARAMS_INIT \
    { (uint32_t)sizeof(MrTickParams), 0.0f, 8u, 0u, 0u }

    /* What one fixed step reports to a system (M9-01). size is sizeof this
     * struct, world_generation is the low 32 bits of the load generation
     * mr_world_generation reports, tick_index is 0-based and counts every
     * executed tick of the session, seed is the value the tick parameters held
     * for that step, and fixed_dt_seconds is the step length. A system must not
     * write through this pointer; every system of one tick sees the same
     * values. */
    typedef struct MrTickContext
    {
        uint32_t size;
        uint32_t world_generation;
        uint64_t tick_index;
        uint64_t seed;
        float fixed_dt_seconds;
    } MrTickContext;

#define MR_TICK_CONTEXT_V0_SIZE MR_FIELD_SPAN(MrTickContext, fixed_dt_seconds)

    /* One fixed-step system (M9-01). step and user are stored as given; the
     * library calls step(user, &context) once per tick in registration order
     * and never keeps the descriptor. The table holds at most 64 systems.
     * Registering or unregistering from inside a step is deferred to the end
     * of the frame: the table a tick loop started with does not change while
     * it runs. step must not throw or unwind. */
    typedef struct MrSystemDesc
    {
        uint32_t size;
        void (*step)(void* user, const MrTickContext* context);
        void* user;
    } MrSystemDesc;

#define MR_SYSTEM_DESC_V0_SIZE MR_FIELD_SPAN(MrSystemDesc, user)

#define MR_SYSTEM_DESC_INIT { (uint32_t)sizeof(MrSystemDesc), NULL, NULL }

    /* Stores the tick parameters (M9-01). fixed_dt_seconds must be 0 or within
     * [0.001, 0.1], max_ticks_per_frame within 1..64, and size at least
     * MR_TICK_PARAMS_V0_SIZE; anything else is refused and the stored values
     * stay. A change of fixed_dt_seconds starts from an empty accumulator. */
    MR_API MrResult mr_set_tick_params(
        MrRenderer* renderer,
        const MrTickParams* params);

    /* Reports the stored tick parameters (M9-01). */
    MR_API MrResult mr_get_tick_params(
        MrRenderer* renderer,
        MrTickParams* params);

    /* Appends one fixed-step system (M9-01). step must not be null; the table
     * holds at most 64 entries. The id is written immediately and is unique for
     * the session: ids are monotonic from 1 and never reused. Called from
     * inside a step, the registration lands at the end of the frame, so the
     * system first runs on the next frame's tick loop. */
    MR_API MrResult mr_system_register(
        MrRenderer* renderer,
        const MrSystemDesc* desc,
        uint32_t* out_id);

    /* Removes one fixed-step system (M9-01). An id the session never handed out
     * is refused. Called from inside a step, the removal lands at the end of
     * the frame: the running tick loop still visits that system. */
    MR_API MrResult mr_system_unregister(
        MrRenderer* renderer,
        uint32_t system);

    /* Reports the number of fixed steps executed since create (M9-01). It is 0
     * while fixed_dt_seconds is 0 and is neither cleared by a load nor by
     * writing the tick parameters. */
    MR_API MrResult mr_tick_count(
        MrRenderer* renderer,
        uint64_t* out_count);

    /* ---------------------------------------------------------------------
     * Runtime scene-structure edits (M17-01).
     *
     * Append-only: the node table never shifts. add appends an empty grouping
     * node, duplicate deep-copies an existing subtree and its static
     * primitives (the copies share the source's vertex/index ranges), remove
     * tombstones the subtree -- in_scene becomes 0, its primitives stop
     * drawing and picking, and the slots stay -- and reparent changes only the
     * parent, keeping the node's own local TRS. An entity index and a
     * MrEntityId therefore stay valid for the whole load generation; they do
     * not survive a load or a world-source change. mr_world_generation does
     * not move for an edit.
     *
     * Every edit drains the GPU before the tables change, so it may block for
     * a frame or two. duplicate refuses the whole call with MR_ERR_UNAVAILABLE
     * when the subtree owns a skinned or morphed primitive; the copies always
     * draw the source's level 0 geometry and are not part of an MSFT_lod
     * chain. A removed node keeps its index; mr_scene_node_count and
     * mr_entity_count keep reporting the table size, and a node's flags report
     * in_scene = 0. Removing a node does not remove its lights: a runtime
     * light attached to a removed node goes dark but stays in the table for
     * mr_light_remove, and imported lights are never removed.
     * ------------------------------------------------------------------- */

    /* The parent sentinel for mr_entity_add / mr_entity_reparent: a root. */
#define MR_ENTITY_INDEX_NONE UINT32_MAX

    /* Appends an empty node under parent (MR_ENTITY_INDEX_NONE for a root).
     * The new index is written to out_entity. */
    MR_API MrResult mr_entity_add(
        MrRenderer* renderer,
        uint32_t parent,
        uint32_t* out_entity);

    /* Deep-copies source's in-scene subtree and its static primitives. The new
     * root's index is written to out_entity. */
    MR_API MrResult mr_entity_duplicate(
        MrRenderer* renderer,
        uint32_t source,
        uint32_t* out_entity);

    /* Tombstones one node and its in-scene subtree. */
    MR_API MrResult mr_entity_remove(
        MrRenderer* renderer,
        uint32_t entity);

    /* Moves one node under new_parent (MR_ENTITY_INDEX_NONE for a root), keeping
     * its local TRS. new_parent must not be inside the moved subtree. */
    MR_API MrResult mr_entity_reparent(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t new_parent);

    /* ---------------------------------------------------------------------
     * Per-entity animation bindings (batch M18-01).
     *
     * A binding pins one scene node (and the subtree it owns) to one loaded
     * animation clip at its own clock: the clip's channels targeting inside
     * that subtree override the baseline at the binding's time, while the
     * global clip (mr_select_animation / mr_set_playback_params) skips the
     * subtree. Nodes outside any binding keep following the global clip.
     * Bindings carry their own time, speed, loop and paused state; every
     * scene install (load or world-source change) re-numbers node indices and
     * clears all bindings, so hosts re-bind after mr_world_generation
     * changes. Structural edits are append-only and keep bindings alive; a
     * tombstoned node's binding simply stops evaluating until the node is
     * restored.
     * ------------------------------------------------------------------- */

    /* One clip that visibly moves the subtree of the queried entity:
     * clip_index addresses the load's animation table (mr_select_animation
     * picks among the same list) and duration is that clip's length in
     * seconds. */
    typedef struct MrEntityClipInfo
    {
        uint32_t size;
        uint32_t clip_index;
        float duration;
    } MrEntityClipInfo;

#define MR_ENTITY_CLIP_INFO_V0_SIZE MR_FIELD_SPAN(MrEntityClipInfo, duration)

    /* Reports up to `capacity` clips whose channels target inside the
     * entity's subtree, in load order, and writes the total (which may exceed
     * capacity) to out_count. Refused with MR_ERR_INVALID_ARGUMENT for an
     * entity the scene does not reach. */
    MR_API MrResult mr_entity_clip_info(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t capacity,
        MrEntityClipInfo* out_clips,
        uint32_t* out_count);

    /* Pins the entity's subtree to one clip at time zero, speed one, playing
     * and looping. Rebinding an already-bound entity replaces its clip and
     * rewinds. Refused with MR_ERR_UNAVAILABLE while a load is pending or the
     * scene has no animation clips, and MR_ERR_INVALID_ARGUMENT for an
     * unreachable entity or an out-of-range clip index. */
    MR_API MrResult mr_entity_clip_bind(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t clip_index);

    /* Seeks and drives the entity's bound clip: time wraps into the clip by
     * the running frame's rule, speed clamps to 0..10, 0 holds the position.
     * Refused with MR_ERR_INVALID_ARGUMENT for an entity without a binding
     * (mr_entity_clip_bind first) or a non-finite time. */
    MR_API MrResult mr_entity_clip_set_playback(
        MrRenderer* renderer,
        uint32_t entity,
        const MrPlaybackParams* params);

    /* Removes the entity's binding; its subtree returns to the global clip
     * (or the static pose when no global clip is selected). Returns
     * MR_ERR_INVALID_ARGUMENT for an entity without a binding. */
    MR_API MrResult mr_entity_clip_unbind(
        MrRenderer* renderer,
        uint32_t entity);

    /* ---- M20-03: .mrpkg resource packages ---------------------------- */

    /* The package calls leave output arguments unchanged on failure. A C++
     * allocation exception returns MR_ERR_OUT_OF_MEMORY; any other C++
     * exception returns MR_ERR_INTERNAL. Use mr_get_last_error for details. */

    /* One entry of a mounted package (M20-03). name is NUL-terminated UTF-8
     * with '/' separators; type follows the package format's byte (0 = other,
     * 1 = glTF, 2 = KTX2, 3 = the scene marker). size_bytes and hash are the
     * entry's payload length and its FNV-1a 64 integrity hash as stored in
     * the package TOC. V0 ends at name; later batches may append fields after
     * it without moving this span. */
    typedef struct MrPackEntryInfo
    {
        uint32_t size;
        uint32_t type;
        uint64_t size_bytes;
        uint64_t hash;
        char name[256];
    } MrPackEntryInfo;

#define MR_PACK_ENTRY_INFO_V0_SIZE \
    MR_FIELD_SPAN(MrPackEntryInfo, name)

#define MR_PACK_ENTRY_INFO_INIT \
    { (uint32_t)sizeof(MrPackEntryInfo), 0, 0, 0, "" }

    /* Mounts a .mrpkg package (M20-03). The file is validated structurally
     * (magic, version, metadata ranges, payload alignment, UTF-8 names) and kept
     * for the session; the stable id lands in out_pack_id immediately.
     * Refused with MR_ERR_INVALID_ARGUMENT for a null/empty path or null
     * out_pack_id. Mounting does not touch the world. */
    MR_API MrResult mr_pack_mount(
        MrRenderer* renderer,
        const char* path,
        uint32_t* out_pack_id);

    /* Drops one mounted package (M20-03). The pack id goes stale immediately.
     * Queued and installed sources keep their extracted files until renderer
     * destruction. Refused with MR_ERR_INVALID_ARGUMENT for an unknown id. */
    MR_API MrResult mr_pack_unmount(
        MrRenderer* renderer,
        uint32_t pack_id);

    /* Writes the number of entries in one mounted package (M20-03).
     * Refused with MR_ERR_INVALID_ARGUMENT for an unknown id or null
     * out_count. */
    MR_API MrResult mr_pack_entry_count(
        MrRenderer* renderer,
        uint32_t pack_id,
        uint32_t* out_count);

    /* Fills one entry record of a mounted package (M20-03). size must be at
     * least MR_PACK_ENTRY_INFO_V0_SIZE. Refused with MR_ERR_INVALID_ARGUMENT
     * for an unknown pack id, an out-of-range index or a null/undersized
     * out_info. */
    MR_API MrResult mr_pack_entry_info(
        MrRenderer* renderer,
        uint32_t pack_id,
        uint32_t index,
        MrPackEntryInfo* out_info);

    /* Appends a glTF or scene-marked package entry as a world source (M20-03).
     * On first use, synchronously verifies and extracts all entries into an
     * isolated temporary directory; then queues the same asynchronous merge as
     * mr_world_load_add. The entry uses its own glTF default scene (or scene 0
     * if no default is declared), not MrDesc.scene_index. Other sources keep
     * their selections. The returned id belongs to that source id space,
     * writes do not survive the install and entity ids must be re-read.
     * Refused with MR_ERR_UNAVAILABLE while the scene is not ready, a load is
     * pending or the session runs the synchronous load path. Unknown ids/names,
     * other entry types, corrupt payloads, names that cannot be extracted
     * safely, and the 64-source cap are refused with MR_ERR_INVALID_ARGUMENT. */
    MR_API MrResult mr_pack_source_add(
        MrRenderer* renderer,
        uint32_t pack_id,
        const char* entry_name,
        uint32_t* out_source_id);

    /* ---------------------------------------------------------------------
     * M22 terrain and splat material (batch M22). A height field plus a splat
     * weight map selects up to four PBR layers. The CPU keeps the height copy
     * for sampling and ray casts; the layer textures decode asynchronously and
     * draw with a neutral fallback until they are ready.
     * ------------------------------------------------------------------- */

    /* Height grid, splat weight map and layer paths passed to
     * mr_terrain_create. Every field through layer_roughness is covered by the
     * v0 span (152 bytes on the 64-bit ABI). The M22-04 fields through
     * pack_entry extend the span to 168 bytes on the 64-bit ABI; a v0-sized
     * descriptor leaves them absent and keeps the host-memory path. */
    typedef struct MrTerrainDesc
    {
        uint32_t size;
        /* Height samples, row-major with X fastest. Each is 2..2048 and the
         * product is at most 2048*2048. */
        uint32_t height_width;
        uint32_t height_height;
        /* Splat weight texels, row-major RGBA8 with X fastest. Each is
         * 1..1024. A zero sum falls back to layer 0. */
        uint32_t splat_width;
        uint32_t splat_height;
        /* Active layers, 1..4. */
        uint32_t layer_count;
        /* Must be zero; a non-zero value is refused. */
        uint32_t reserved;
        /* World metres per height sample, finite and > 0. The world extent is
         * (height_width - 1) * spacing by (height_height - 1) * spacing. */
        float spacing;
        /* World XZ of sample (0, 0); finite. */
        float origin_x;
        float origin_z;
        /* height_width * height_height finite values in world metres (+Y).
         * Copied during the call. */
        const float* heights;
        /* splat_width * splat_height * 4 bytes. Copied during the call. */
        const uint8_t* splat_rgba;
        /* Layer maps. The first layer_count albedo paths are required and
         * non-empty; a normal path may be null (geometric normal is used). */
        const char* layer_albedo[4];
        const char* layer_normal[4];
        /* World XZ repeats per unit texture, finite and > 0. */
        float layer_tiling[4];
        /* Scalar layer roughness when no roughness map exists, clamped to
         * [0, 1]. */
        float layer_roughness[4];
        /* M22-04 package source. When pack_entry is non-null (and size covers
         * the fields through pack_entry), the terrain reads its MTR1 payload
         * from the entry name on the mounted package pack_id instead of the
         * host arrays above: height/splat dimensions, layer_count, spacing,
         * origin, tiling, roughness, heights and splat_rgba all come from the
         * entry. layer_albedo / layer_normal then name data entries in the
         * same package (first layer_count albedo names required; a null or
         * empty normal name uses the geometric normal). */
        uint32_t pack_id;
        /* Must be zero when the package source is used. */
        uint32_t pack_reserved;
        /* Entry name in pack_id, or null for the host-memory path. */
        const char* pack_entry;
    } MrTerrainDesc;

/* Span of the layout first published: every field through layer_roughness. */
#define MR_TERRAIN_DESC_V0_SIZE MR_FIELD_SPAN(MrTerrainDesc, layer_roughness)

/* Span including the M22-04 package-source fields through pack_entry. */
#define MR_TERRAIN_DESC_PACK_SIZE MR_FIELD_SPAN(MrTerrainDesc, pack_entry)

#define MR_TERRAIN_DESC_INIT                                                   \
    { (uint32_t)sizeof(MrTerrainDesc), 0, 0, 0, 0, 0, 0, 0.0f, 0.0f, 0.0f,     \
      NULL, NULL, { NULL, NULL, NULL, NULL }, { NULL, NULL, NULL, NULL },      \
      { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f },                  \
      0u, 0u, NULL }

    /* Per-frame terrain switches. visible and cast_shadows default to 1 at
     * creation; lod_bias is finite and clamped to [-4, 4], positive finer. */
    typedef struct MrTerrainParams
    {
        uint32_t size;
        uint32_t visible;
        uint32_t cast_shadows;
        float lod_bias;
    } MrTerrainParams;

/* Span of the layout first published: every field through lod_bias. */
#define MR_TERRAIN_PARAMS_V0_SIZE MR_FIELD_SPAN(MrTerrainParams, lod_bias)

#define MR_TERRAIN_PARAMS_INIT \
    { (uint32_t)sizeof(MrTerrainParams), 0, 0, 0.0f }

#define MR_TERRAIN_MAX_HEIGHT 2048u
#define MR_TERRAIN_MAX_SPLAT 1024u
#define MR_TERRAIN_MAX_LAYERS 4u
#define MR_TERRAIN_MAX_COUNT 1u

    /* Creates the renderer's terrain. Validates the descriptor synchronously,
     * copies the heights and splat weights, uploads the GPU height (R32F) and
     * splat (RGBA8) maps and starts decoding the layer textures on a worker;
     * until they arrive the terrain draws with neutral fallbacks. Returns the
     * terrain id in out_terrain. Refused with MR_ERR_INVALID_ARGUMENT for a
     * null or malformed descriptor, an unsupported count (second terrain) or
     * an invalid out pointer. With pack_entry set (M22-04) the descriptor is a
     * package source: pack_id must name a package mounted through
     * mr_pack_mount, pack_reserved must be zero and pack_entry must name a
     * data entry holding an MTR1 payload in that package; the layer names must
     * resolve to data entries of the same package. A missing, corrupt or
     * wrongly typed entry is refused with MR_ERR_INVALID_ARGUMENT. */
    MR_API MrResult mr_terrain_create(
        MrRenderer* renderer,
        const MrTerrainDesc* desc,
        uint32_t* out_terrain);

    /* Destroys one terrain. Ids are not reused; an unknown id is refused with
     * MR_ERR_INVALID_ARGUMENT. The call does not wait for frames in flight. */
    MR_API MrResult mr_terrain_destroy(
        MrRenderer* renderer,
        uint32_t terrain);

    /* Writes the terrain's per-frame parameters (tier A, next frame). */
    MR_API MrResult mr_terrain_set_params(
        MrRenderer* renderer,
        uint32_t terrain,
        const MrTerrainParams* params);

    /* Reads the terrain's per-frame parameters according to params->size. */
    MR_API MrResult mr_terrain_get_params(
        MrRenderer* renderer,
        uint32_t terrain,
        MrTerrainParams* params);

    /* Bilinear height at world XZ. An out-of-range XZ is refused with
     * MR_ERR_INVALID_ARGUMENT and out_height is left untouched. */
    MR_API MrResult mr_terrain_sample_height(
        MrRenderer* renderer,
        uint32_t terrain,
        float x,
        float z,
        float* out_height);

    /* Ray-casts the terrain height field using the mr_query_ray ray and hit
     * conventions. A hit writes terrain normal, t, position and splat UV, with
     * barycentric {0, 0} and the no-entity sentinels; a miss clears the record
     * with the same sentinels as mr_query_ray. */
    MR_API MrResult mr_terrain_raycast(
        MrRenderer* renderer,
        uint32_t terrain,
        const MrRay* ray,
        MrRayHit* out_hit);

    /* ---------------------------------------------------------------------
     * M23 fog, weather, particles and precipitation. All switches default to
     * off (zero) and leave every earlier frame byte-for-byte unchanged. Fog
     * and weather are global knobs that survive a scene adopt; particle
     * emitters are scene-scoped objects with monotonically increasing ids.
     * ------------------------------------------------------------------- */

#define MR_FOG_MODE_OFF 0u
#define MR_FOG_MODE_EXP 1u
#define MR_FOG_MODE_EXP2 2u
#define MR_FOG_MODE_HEIGHT 3u

    /* Analytic fog shared by scene, OIT, transmission, terrain, sky and
     * particle fragment stages. mode 0 leaves colour untouched; density,
     * height_falloff and start_distance are clamped >= 0; max_opacity and
     * sun_scatter are clamped to [0, 1]; negative colour components clamp to
     * 0. Unknown modes and non-finite values are refused as a whole. */
    typedef struct MrFogParams
    {
        uint32_t size;
        uint32_t mode;
        float density;
        float height_falloff;
        float base_height;
        float start_distance;
        float max_opacity;
        float color[3];
        float sun_scatter;
    } MrFogParams;

/* Span of the layout first published: every field through sun_scatter. */
#define MR_FOG_PARAMS_V0_SIZE MR_FIELD_SPAN(MrFogParams, sun_scatter)

#define MR_FOG_PARAMS_INIT                                                     \
    { (uint32_t)sizeof(MrFogParams), 0u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,        \
      { 0.0f, 0.0f, 0.0f }, 0.0f }

    /* Weather surface response and precipitation inputs. Wind components are
     * finite metres per second; wetness, snow_cover, rain and snow clamp to
     * [0, 1] and default to 0. */
    typedef struct MrWeatherParams
    {
        uint32_t size;
        float wind_x;
        float wind_z;
        float wetness;
        float snow_cover;
        float rain;
        float snow;
    } MrWeatherParams;

/* Span of the layout first published: every field through snow. */
#define MR_WEATHER_PARAMS_V0_SIZE MR_FIELD_SPAN(MrWeatherParams, snow)

#define MR_WEATHER_PARAMS_INIT                                                 \
    { (uint32_t)sizeof(MrWeatherParams), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }

#define MR_PARTICLE_FLAG_ADDITIVE (1u << 0)
#define MR_PARTICLE_FLAG_LIT (1u << 1)
#define MR_PARTICLE_FLAG_STRETCH (1u << 2)
#define MR_PARTICLE_FLAG_SOFT (1u << 3)
#define MR_PARTICLE_FLAG_DISABLED (1u << 4)

#define MR_PARTICLE_MAX_PER_EMITTER 16384u
#define MR_PARTICLE_MAX_TOTAL 65536u
#define MR_PARTICLE_MAX_EMITTERS 64u

    /* One emitter. flags accepts only the five bits above; max_particles is
     * 1..16384 and cannot change after creation; atlas_columns/rows are each
     * 1..16; direction must be finite with a non-zero length; lifetimes are
     * positive with min <= max; velocities are >= 0 with min <= max;
     * rotation min <= max; texture_path is required and non-empty. */
    typedef struct MrParticleEmitterDesc
    {
        uint32_t size;
        uint32_t flags;
        uint32_t max_particles;
        uint32_t atlas_columns;
        uint32_t atlas_rows;
        float position[3];
        float direction[3];
        float spread;
        float rate;
        float lifetime_min;
        float lifetime_max;
        float size_start;
        float size_end;
        float velocity_min;
        float velocity_max;
        float gravity[3];
        float drag;
        float rotation_min;
        float rotation_max;
        float color_start[4];
        float color_end[4];
        uint32_t reserved;
        const char* texture_path;
    } MrParticleEmitterDesc;

/* Span of the layout first published: every field through texture_path. */
#define MR_PARTICLE_EMITTER_DESC_V0_SIZE                                       \
    MR_FIELD_SPAN(MrParticleEmitterDesc, texture_path)

#define MR_PARTICLE_EMITTER_DESC_INIT                                          \
    { (uint32_t)sizeof(MrParticleEmitterDesc), 0u, 0u, 1u, 1u,                 \
      { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, 0.0f, 0.0f, 0.0f, 0.0f,      \
      0.0f, 0.0f, 0.0f, 0.0f, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f, 0.0f,         \
      { 1.0f, 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f }, 0u, NULL }

    /* Read-only particle readout. max_particles is the sum of every live
     * emitter's reserved capacity; dropped_spawns counts spawns rejected by
     * capacity since the last adopt. */
    typedef struct MrParticleStats
    {
        uint32_t size;
        uint32_t emitters;
        uint32_t active_particles;
        uint32_t max_particles;
        uint64_t dropped_spawns;
    } MrParticleStats;

/* Span of the layout first published: every field through dropped_spawns. */
#define MR_PARTICLE_STATS_V0_SIZE MR_FIELD_SPAN(MrParticleStats, dropped_spawns)

#define MR_PARTICLE_STATS_INIT                                                 \
    { (uint32_t)sizeof(MrParticleStats), 0u, 0u, 0u, 0ull }

    /* Writes the global fog parameters (tier A, next frame). Non-finite
     * values or a mode outside 0..3 are refused without changing any field. */
    MR_API MrResult mr_set_fog_params(
        MrRenderer* renderer,
        const MrFogParams* params);

    /* Reads the global fog parameters. */
    MR_API MrResult mr_get_fog_params(
        MrRenderer* renderer,
        MrFogParams* params);

    /* Writes the global weather parameters (tier A, next frame). Non-finite
     * values are refused without changing any field. */
    MR_API MrResult mr_set_weather_params(
        MrRenderer* renderer,
        const MrWeatherParams* params);

    /* Reads the global weather parameters. */
    MR_API MrResult mr_get_weather_params(
        MrRenderer* renderer,
        MrWeatherParams* params);

    /* Creates a particle emitter. Accepted only while a scene is ready and no
     * load is pending, otherwise refused with MR_ERR_UNAVAILABLE. The emitter
     * id is written to out_emitter. Creating past 64 emitters or past 65536
     * reserved particles is refused with MR_ERR_INVALID_ARGUMENT. */
    MR_API MrResult mr_particle_emitter_create(
        MrRenderer* renderer,
        const MrParticleEmitterDesc* desc,
        uint32_t* out_emitter);

    /* Replaces one emitter's parameters. max_particles cannot change; a
     * different value refuses the whole update. */
    MR_API MrResult mr_particle_emitter_set_params(
        MrRenderer* renderer,
        uint32_t emitter,
        const MrParticleEmitterDesc* desc);

    /* Destroys one emitter and the particles it owns. Unknown or destroyed
     * ids are refused with MR_ERR_INVALID_ARGUMENT. */
    MR_API MrResult mr_particle_emitter_destroy(
        MrRenderer* renderer,
        uint32_t emitter);

    /* Queues an immediate burst of count particles on one emitter. Capacity
     * is enforced at the next simulation step and counted in dropped_spawns;
     * count must be 1..65536. */
    MR_API MrResult mr_particle_emit(
        MrRenderer* renderer,
        uint32_t emitter,
        uint32_t count);

    /* Reads the read-only particle statistics. */
    MR_API MrResult mr_particle_stats(
        MrRenderer* renderer,
        MrParticleStats* stats);

    /* M26: runtime sky / IBL rebake modes. */
#define MR_SKY_MODE_LEGACY                                                    0u
#define MR_SKY_MODE_RUNTIME                                                   1u
#define MR_SKY_BAKE_QUICK                                                     0u
#define MR_SKY_BAKE_FULL                                                      1u

    /* Tier A runtime sky parameters. sun_direction points from the ground
     * toward the sun and is normalised internally; mode 0 restores the startup
     * environment and the glTF key light while still storing these fields. */
    typedef struct MrSkyParams
    {
        uint32_t size;
        uint32_t mode;
        float sun_direction[3];
        float sun_color[3];
        float zenith_color[3];
        float horizon_color[3];
        float ground_color[3];
    } MrSkyParams;

/* Span of the layout first published: every field through ground_color. */
#define MR_SKY_PARAMS_V0_SIZE MR_FIELD_SPAN(MrSkyParams, ground_color)

#define MR_SKY_PARAMS_INIT                                                     \
    { (uint32_t)sizeof(MrSkyParams), MR_SKY_MODE_LEGACY,                       \
      { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f },                             \
      { 0.05f, 0.12f, 0.35f }, { 0.55f, 0.68f, 0.85f },                       \
      { 0.10f, 0.09f, 0.08f } }

    /* Read-only status of the current sky environment generation. */
    typedef struct MrSkyStatus
    {
        uint32_t size;
        uint32_t pending;
        uint32_t generation;
        uint32_t baked_generation;
        float last_bake_ms;
    } MrSkyStatus;

/* Span of the layout first published: every field through last_bake_ms. */
#define MR_SKY_STATUS_V0_SIZE MR_FIELD_SPAN(MrSkyStatus, last_bake_ms)

#define MR_SKY_STATUS_INIT                                                     \
    { (uint32_t)sizeof(MrSkyStatus), 0u, 0u, 0u, 0.0f }

    /* Writes the runtime sky parameters (tier A, next frame). Only mode 0 or 1
     * is accepted; sun_direction must be finite with length > 1e-4 and all
     * colours must be finite (negative channels clamp to 0). */
    MR_API MrResult mr_set_sky_params(
        MrRenderer* renderer,
        const MrSkyParams* params);

    /* Reads the stored runtime sky parameters. */
    MR_API MrResult mr_get_sky_params(
        MrRenderer* renderer,
        MrSkyParams* params);

    /* Requests an explicit rebake of the runtime environment. Refused with
     * MR_ERR_UNAVAILABLE while in legacy mode. */
    MR_API MrResult mr_sky_bake(
        MrRenderer* renderer,
        uint32_t mode);

    /* Reads the read-only sky bake status. */
    MR_API MrResult mr_sky_status(
        MrRenderer* renderer,
        MrSkyStatus* status);

    /* M27: water bodies (river / lake / coast). */
#define MR_WATER_MAX_BODIES                                                   8u
#define MR_WATER_MAX_WAVE_HEIGHT                                              4.0f
#define MR_WATER_MAX_FLOW                                                     50.0f
#define MR_WATER_MAX_ABSORPTION                                               20.0f
#define MR_WATER_FLAG_WAVES                                                   1u
#define MR_WATER_FLAG_FLOW                                                     (1u << 1)
#define MR_WATER_FLAG_FOAM                                                     (1u << 2)
#define MR_WATER_FLAG_REFRACTION                                               (1u << 3)
#define MR_WATER_FLAG_REFLECTION                                               (1u << 4)
#define MR_WATER_FLAG_RECEIVE_SHADOWS                                          (1u << 5)

    /* World XZ rectangle at level; bed_height is only used when no terrain
     * exists, otherwise the terrain height field supplies the bed. */
    typedef struct MrWaterDesc
    {
        uint32_t size;
        uint32_t flags;
        float min_x;
        float min_z;
        float max_x;
        float max_z;
        float level;
        float bed_height;
        float flow_x;
        float flow_z;
        float wave_height;
        float wave_length;
        float wave_speed;
        float shallow_color[3];
        float deep_color[3];
        float absorption;
        float roughness;
        float refraction;
        float foam_width;
        float foam_intensity;
        uint32_t reserved;
    } MrWaterDesc;

#define MR_WATER_DESC_V0_SIZE MR_FIELD_SPAN(MrWaterDesc, reserved)

#define MR_WATER_DESC_INIT                                                     \
    { (uint32_t)sizeof(MrWaterDesc),                                           \
      MR_WATER_FLAG_WAVES | MR_WATER_FLAG_FLOW | MR_WATER_FLAG_FOAM |          \
          MR_WATER_FLAG_REFRACTION | MR_WATER_FLAG_REFLECTION |                \
          MR_WATER_FLAG_RECEIVE_SHADOWS,                                       \
      -20.0f, -20.0f, 20.0f, 20.0f, 0.0f, -3.0f, 0.0f, 1.0f, 0.25f,           \
      8.0f, 2.0f, { 0.18f, 0.55f, 0.48f }, { 0.01f, 0.09f, 0.19f },           \
      0.35f, 0.12f, 0.35f, 1.2f, 0.6f, 0u }

    /* Tier A runtime water parameters, applied on the next frame. */
    typedef struct MrWaterParams
    {
        uint32_t size;
        uint32_t visible;
        float level;
        float flow_x;
        float flow_z;
        float wave_height;
        float wave_speed;
        float foam_intensity;
        float roughness;
    } MrWaterParams;

#define MR_WATER_PARAMS_V0_SIZE MR_FIELD_SPAN(MrWaterParams, roughness)

#define MR_WATER_PARAMS_INIT                                                   \
    { (uint32_t)sizeof(MrWaterParams), 1u, 0.0f, 0.0f, 1.0f, 0.25f,            \
      2.0f, 0.6f, 0.12f }

    /* Read-only synchronous CPU water query; size must be set before the call. */
    typedef struct MrWaterSample
    {
        uint32_t size;
        uint32_t inside;
        float surface_y;
        float depth;
        float normal[3];
    } MrWaterSample;

#define MR_WATER_SAMPLE_V0_SIZE MR_FIELD_SPAN(MrWaterSample, normal)

#define MR_WATER_SAMPLE_INIT                                                   \
    { (uint32_t)sizeof(MrWaterSample), 0u, 0.0f, 0.0f, { 0.0f, 0.0f, 0.0f } }

    /* Creates a water body and returns its monotonic session id (1..8). */
    MR_API MrResult mr_water_create(
        MrRenderer* renderer,
        const MrWaterDesc* desc,
        uint32_t* out_water);

    /* Destroys a water body; existing ids are never reused. */
    MR_API MrResult mr_water_destroy(
        MrRenderer* renderer,
        uint32_t water);

    /* Updates tier A parameters as one group on the next frame. */
    MR_API MrResult mr_water_set_params(
        MrRenderer* renderer,
        uint32_t water,
        const MrWaterParams* params);

    /* Reads the currently active parameters. */
    MR_API MrResult mr_water_get_params(
        MrRenderer* renderer,
        uint32_t water,
        MrWaterParams* params);

    /* Synchronous CPU query of the same analytic wave field the GPU renders. */
    MR_API MrResult mr_water_sample(
        MrRenderer* renderer,
        uint32_t water,
        float x,
        float z,
        MrWaterSample* sample);

    /* ---- M24: TAA motion vectors, animation layers and clip events ------ */

#define MR_ENTITY_CLIP_MAX_LAYERS                                              4u
#define MR_CLIP_EVENT_MAX_PER_CLIP                                             64u
#define MR_CLIP_EVENT_MAX_TOTAL                                                1024u
#define MR_ENTITY_CLIP_EVENT_QUEUE                                             64u

#define MR_ENTITY_CLIP_LAYER_ALL                                               \
    ((uint32_t)0xffffffffu)

#define MR_ENTITY_CLIP_LAYER_FLAG_LOOP                                         (1u << 0)
#define MR_ENTITY_CLIP_LAYER_FLAG_PAUSED                                       (1u << 1)
#define MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE                                     (1u << 2)

    /* Tier A TAA resolve parameters. Invisible unless TAA is enabled. */
    typedef struct MrTaaParams
    {
        uint32_t size;
        float history_weight;
        float sharpening;
    } MrTaaParams;

#define MR_TAA_PARAMS_V0_SIZE MR_FIELD_SPAN(MrTaaParams, sharpening)

#define MR_TAA_PARAMS_INIT \
    { (uint32_t)sizeof(MrTaaParams), 0.9f, 0.0f }

    typedef struct MrEntityClipLayerParams
    {
        uint32_t size;
        uint32_t layer;
        uint32_t clip_index;
        uint32_t flags;
        float time;
        float speed;
        float weight;
    } MrEntityClipLayerParams;

#define MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE \
    MR_FIELD_SPAN(MrEntityClipLayerParams, weight)

#define MR_ENTITY_CLIP_LAYER_PARAMS_INIT \
    { (uint32_t)sizeof(MrEntityClipLayerParams), 0u, 0u, \
      MR_ENTITY_CLIP_LAYER_FLAG_LOOP, 0.0f, 1.0f, 1.0f }

    typedef struct MrClipEventDesc
    {
        uint32_t size;
        uint32_t clip_index;
        uint32_t event_id;
        float time_seconds;
    } MrClipEventDesc;

#define MR_CLIP_EVENT_DESC_V0_SIZE MR_FIELD_SPAN(MrClipEventDesc, time_seconds)

#define MR_CLIP_EVENT_DESC_INIT \
    { (uint32_t)sizeof(MrClipEventDesc), 0u, 0u, 0.0f }

    typedef struct MrClipEventTrigger
    {
        uint32_t size;
        uint32_t clip_index;
        uint32_t event_id;
        uint32_t layer;
        float clip_time;
    } MrClipEventTrigger;

#define MR_CLIP_EVENT_TRIGGER_V0_SIZE MR_FIELD_SPAN(MrClipEventTrigger, clip_time)

#define MR_CLIP_EVENT_TRIGGER_INIT \
    { (uint32_t)sizeof(MrClipEventTrigger), 0u, 0u, 0u, 0.0f }

    MR_API MrResult mr_set_taa_params(
        MrRenderer* renderer,
        const MrTaaParams* params);

    MR_API MrResult mr_get_taa_params(
        MrRenderer* renderer,
        MrTaaParams* params);

    /* The first successful layer set on an entity clears its legacy single
     * clip binding; mr_entity_clip_bind clears the layer table and any fade. */
    MR_API MrResult mr_entity_clip_layer_set(
        MrRenderer* renderer,
        uint32_t entity,
        const MrEntityClipLayerParams* params);

    /* layer == MR_ENTITY_CLIP_LAYER_ALL clears every layer. */
    MR_API MrResult mr_entity_clip_layer_clear(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t layer);

    /* duration <= 0 switches immediately; otherwise fades from the current
     * blended pose to the target clip at layer 0 over [0, 60] seconds. */
    MR_API MrResult mr_entity_clip_crossfade(
        MrRenderer* renderer,
        uint32_t entity,
        uint32_t clip_index,
        const MrPlaybackParams* playback,
        float duration_seconds);

    MR_API MrResult mr_clip_event_add(
        MrRenderer* renderer,
        const MrClipEventDesc* desc,
        uint32_t* out_event);

    /* FIFO drain; capacity == 0 is legal and consumes nothing. */
    MR_API MrResult mr_entity_clip_poll_events(
        MrRenderer* renderer,
        uint32_t entity,
        MrClipEventTrigger* out_events,
        uint32_t capacity,
        uint32_t* out_count);

    /* ---- M25: instance groups, HZB culling, structural edits ------------ */

#define MR_INSTANCE_GROUP_MAX_INSTANCES                                        65536u
#define MR_INSTANCE_GROUP_MAX_GROUPS                                           64u
#define MR_INSTANCE_GROUP_TOTAL_MAX                                            262144u
#define MR_INSTANCE_TRANSFORM_STRIDE                                           56u

    typedef struct MrInstanceGroupDesc
    {
        uint32_t size;
        uint32_t prototype_entity;
        uint32_t max_instances;
        uint32_t flags;
    } MrInstanceGroupDesc;

#define MR_INSTANCE_GROUP_DESC_V0_SIZE \
    MR_FIELD_SPAN(MrInstanceGroupDesc, flags)

#define MR_INSTANCE_GROUP_DESC_INIT \
    { (uint32_t)sizeof(MrInstanceGroupDesc), 0u, 0u, 0u }

    /* Array element with no size prefix; stride is pinned to 56 bytes. */
    typedef struct MrInstanceTransform
    {
        float translation[3];
        float rotation[4];
        float scale[3];
        float color[4];
    } MrInstanceTransform;

    MR_API MrResult mr_instance_group_create(
        MrRenderer* renderer,
        const MrInstanceGroupDesc* desc,
        uint32_t* out_group);

    MR_API MrResult mr_instance_group_destroy(
        MrRenderer* renderer,
        uint32_t group);

    MR_API MrResult mr_instance_group_set_transforms(
        MrRenderer* renderer,
        uint32_t group,
        const MrInstanceTransform* instances,
        uint32_t count);

    MR_API MrResult mr_instance_group_update_transforms(
        MrRenderer* renderer,
        uint32_t group,
        uint32_t first,
        const MrInstanceTransform* instances,
        uint32_t count);

    MR_API MrResult mr_instance_group_set_visible(
        MrRenderer* renderer,
        uint32_t group,
        uint32_t visible);

#if defined(__cplusplus)
}
#endif

#endif
