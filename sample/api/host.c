/* libmr C ABI spike host (M7-00 S1).
 *
 * Plain C11: this file includes <mr/mr.h> and nothing else from the library, so
 * compiling it is the proof that the public header carries no SDL or C++ types.
 * It drives the renderer through the four spike functions and exits non-zero on
 * any failure.
 */
#include <mr/mr.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(void)
{
    fputs(
        "usage: mr_api_host [--model PATH] [--driver NAME] [--frames N]\n"
        "                   [--width N] [--height N] [--msaa N] [--scene N]\n"
        "                   [--shader-dir PATH] [--capture FILE]\n"
        "                   [--hidden] [--tier-a] [--selftest]\n"
        "                   [--read-only] [--reload] [--tier-b] [--tier-c]\n"
        "                   [--entities] [--introspect] [--material]\n"
        "                   [--material-override]\n"
        "                   [--pick] [--retain] [--declare BYTES]\n"
        "                   [--lines] [--camera-view] [--visibility]\n"
        "                   [--visibility-gaps]\n"
        "                   [--lights] [--lights-force-forward-plus] [--lights-disabled] [--lights-runtime]\n"
        "                   [--world-sources]\n"
        "                   [--sprites] [--ticks] [--structure] [--csm] [--terrain]\n"
        "                   [--terrain-pack PATH]\n"
        "                   [--fog-particles] [--sky] [--water] [--taa-layers] [--instances]\n",
        stderr);
}

static int parse_int(const char* text, int* out)
{
    char* end = NULL;
    long value;
    if (!text) {
        return 0;
    }
    value = strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        return 0;
    }
    *out = (int)value;
    return 1;
}

static void report(const char* stage)
{
    char message[512];
    const MrResult copied = mr_get_last_error(message, (uint32_t)sizeof(message));
    fprintf(stderr, "mr_api_host: %s (mr_get_last_error -> %d): %s\n", stage, copied, message);
}

/* The argument-error contract, checked before any device exists: a null handle
 * is an argument error, its text survives, and a short buffer reports the
 * truncation instead of overrunning. */
static int selftest(void)
{
    char message[256];
    if (mr_begin_frame(NULL, 0.0f) != MR_ERR_INVALID_ARGUMENT) {
        fputs("mr_api_host: selftest: null renderer is not an argument error\n", stderr);
        return 1;
    }
    if (mr_get_last_error(NULL, 0) != MR_ERR_INVALID_ARGUMENT) {
        fputs("mr_api_host: selftest: an empty buffer is not an argument error\n", stderr);
        return 1;
    }
    if (mr_get_last_error(message, 4) != MR_ERR_OUT_OF_MEMORY || strcmp(message, "mr_") != 0) {
        fputs("mr_api_host: selftest: a short buffer is not truncated as specified\n", stderr);
        return 1;
    }
    if (mr_get_last_error(message, (uint32_t)sizeof(message)) != MR_OK
        || strcmp(message, "mr_begin_frame: renderer is null.") != 0) {
        fputs("mr_api_host: selftest: the last error text is wrong\n", stderr);
        return 1;
    }
    /* Same rule for the capture entry: it is an argument error, not a crash,
     * and it needs no renderer and no device to say so. */
    if (mr_capture(NULL, "selftest.bmp") != MR_ERR_INVALID_ARGUMENT) {
        fputs("mr_api_host: selftest: null renderer is not an argument error\n", stderr);
        return 1;
    }
    if (mr_capture((MrRenderer*)1, NULL) != MR_ERR_INVALID_ARGUMENT) {
        fputs("mr_api_host: selftest: a null capture path is not an argument error\n", stderr);
        return 1;
    }
    printf("mr_api_host: selftest: ABI %d, argument errors and truncation as specified\n",
        MR_ABI_VERSION);
    return 0;
}

/* The tier A arm (M8-01 E1). Each group round-trips through the live renderer:
 * read what the frame path holds, write different values, run two frames, read
 * again and require the write to have landed, then restore. Playback is the one
 * group a scene without a clip cannot answer, and it reports which case it found
 * instead of failing -- the gate decides which line is the evidence. */
static int same_float(float a, float b)
{
    const float delta = a > b ? a - b : b - a;
    return delta < 1e-5f;
}

static int run_frames(MrRenderer* renderer, int count, const char* arm)
{
    int index;
    char stage[64];
    for (index = 0; index < count; ++index) {
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            snprintf(stage, sizeof(stage), "mr_begin_frame failed inside --%s", arm);
            report(stage);
            return 0;
        }
    }
    return 1;
}

static int refused(const char* arm, const char* entry, MrResult result)
{
    char message[256];
    if (result != MR_ERR_INVALID_ARGUMENT) {
        fprintf(stderr, "mr_api_host: %s: %s did not refuse what it must refuse\n", arm, entry);
        return 0;
    }
    if (mr_get_last_error(message, (uint32_t)sizeof(message)) != MR_OK || message[0] == '\0') {
        fprintf(stderr, "mr_api_host: %s: %s refused without leaving a reason\n", arm, entry);
        return 0;
    }
    return 1;
}

/* The two arms share the report shape, so the arm name is the only thing that
 * differs in their failure lines. */
#define ARM_EXPECT(arm, condition, text)                   \
    do {                                                   \
        if (!(condition)) {                                \
            fprintf(stderr, "mr_api_host: " arm ": " text "\n"); \
            ++failures;                                    \
        }                                                  \
    } while (0)

#define TIER_EXPECT(condition, text) ARM_EXPECT("tier-a", condition, text)

/* The refusals are counted, not asserted as a literal, because the line the gate
 * greps has to say what actually happened. */
#define ARM_REFUSE(arm, entry, call, refusals) \
    do {                                       \
        if (refused(arm, entry, call)) {       \
            ++(refusals);                      \
        } else {                               \
            ++failures;                        \
        }                                      \
    } while (0)

#define TIER_REFUSE(entry, call) ARM_REFUSE("tier-a", entry, call, refusals)

#define READ_ONLY_EXPECT(condition, text) ARM_EXPECT("read-only", condition, text)
#define READ_ONLY_REFUSE(entry, call) ARM_REFUSE("read-only", entry, call, refusals)
#define TIER_B_EXPECT(condition, text) ARM_EXPECT("tier-b", condition, text)
#define TIER_B_REFUSE(entry, call) ARM_REFUSE("tier-b", entry, call, refusals)

static int tier_a(MrRenderer* renderer)
{
    MrPostParams post = MR_POST_PARAMS_INIT;
    MrShadowParams shadow = MR_SHADOW_PARAMS_INIT;
    MrAoParams ao = MR_AO_PARAMS_INIT;
    MrLodParams lod = MR_LOD_PARAMS_INIT;
    MrPlaybackParams playback = MR_PLAYBACK_PARAMS_INIT;
    MrCameraParams camera = MR_CAMERA_PARAMS_INIT;
    MrDiagnosticsParams diagnostics = MR_DIAGNOSTICS_PARAMS_INIT;
    MrBatchingParams batching = MR_BATCHING_PARAMS_INIT;
    MrLoadTuningParams tuning = MR_LOAD_TUNING_PARAMS_INIT;
    MrPostParams tiny_post = MR_POST_PARAMS_INIT;
    MrShadowParams tiny_shadow = MR_SHADOW_PARAMS_INIT;
    int failures = 0;
    int refusals = 0;

    tiny_post.size = MR_POST_PARAMS_V0_SIZE - 4u;
    tiny_shadow.size = MR_SHADOW_PARAMS_V0_SIZE - 4u;

    /* Group 1. */
    if (mr_get_post_params(renderer, &post) != MR_OK) {
        report("mr_get_post_params");
        ++failures;
    } else {
        const MrPostParams before = post;
        post.exposure = 1.25f;
        post.bloom_threshold = 0.75f;
        post.bloom_intensity = 0.2f;
        TIER_EXPECT(mr_set_post_params(renderer, &post) == MR_OK, "group 1 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 1 frames failed");
        TIER_EXPECT(mr_get_post_params(renderer, &post) == MR_OK, "group 1 read failed");
        TIER_EXPECT(same_float(post.exposure, 1.25f) && same_float(post.bloom_threshold, 0.75f)
                && same_float(post.bloom_intensity, 0.2f),
            "group 1 did not land");
        printf("mr_api_host: tier-a: post exposure %.6f -> %.6f, bloom %.6f/%.6f\n",
            before.exposure, post.exposure, post.bloom_threshold, post.bloom_intensity);
        TIER_EXPECT(mr_set_post_params(renderer, &before) == MR_OK, "group 1 restore failed");
    }

    /* Group 2. */
    if (mr_get_shadow_params(renderer, &shadow) != MR_OK) {
        report("mr_get_shadow_params");
        ++failures;
    } else {
        const MrShadowParams before = shadow;
        shadow.shadows = 0u;
        shadow.shadow_debug = 0u;
        shadow.shadow_map_debug = 0u;
        shadow.bias = 0.002f;
        shadow.normal_offset_texels = 3.0f;
        shadow.pcf_radius = 2.0f;
        TIER_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK, "group 2 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 2 frames failed");
        TIER_EXPECT(mr_get_shadow_params(renderer, &shadow) == MR_OK, "group 2 read failed");
        TIER_EXPECT(shadow.shadows == 0u && shadow.shadow_debug == 0u
                && shadow.shadow_map_debug == 0u && same_float(shadow.bias, 0.002f)
                && same_float(shadow.normal_offset_texels, 3.0f)
                && same_float(shadow.pcf_radius, 2.0f),
            "group 2 did not land");
        printf("mr_api_host: tier-a: shadow bias %.6f, normal offset %.6f, pcf %.6f\n",
            shadow.bias, shadow.normal_offset_texels, shadow.pcf_radius);
        TIER_EXPECT(mr_set_shadow_params(renderer, &before) == MR_OK, "group 2 restore failed");
    }

    /* Group 3. */
    if (mr_get_ao_params(renderer, &ao) != MR_OK) {
        report("mr_get_ao_params");
        ++failures;
    } else {
        const MrAoParams before = ao;
        ao.intensity = 0.5f;
        ao.radius = 0.75f;
        TIER_EXPECT(mr_set_ao_params(renderer, &ao) == MR_OK, "group 3 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 3 frames failed");
        TIER_EXPECT(mr_get_ao_params(renderer, &ao) == MR_OK, "group 3 read failed");
        TIER_EXPECT(same_float(ao.intensity, 0.5f) && same_float(ao.radius, 0.75f),
            "group 3 did not land");
        printf("mr_api_host: tier-a: ao intensity %.6f, radius %.6f\n", ao.intensity, ao.radius);
        TIER_EXPECT(mr_set_ao_params(renderer, &before) == MR_OK, "group 3 restore failed");
    }

    /* Group 4. */
    if (mr_get_lod_params(renderer, &lod) != MR_OK) {
        report("mr_get_lod_params");
        ++failures;
    } else {
        const MrLodParams before = lod;
        lod.enabled = 0u;
        lod.max_level = 1;
        TIER_EXPECT(mr_set_lod_params(renderer, &lod) == MR_OK, "group 4 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 4 frames failed");
        TIER_EXPECT(mr_get_lod_params(renderer, &lod) == MR_OK, "group 4 read failed");
        TIER_EXPECT(lod.enabled == 0u && lod.max_level == 1, "group 4 did not land");
        printf("mr_api_host: tier-a: lod enabled %u, max level %d\n", lod.enabled, lod.max_level);
        TIER_EXPECT(mr_set_lod_params(renderer, &before) == MR_OK, "group 4 restore failed");
    }

    /* Group 5, including the two animation entries that take no struct. */
    if (mr_get_playback_params(renderer, &playback) != MR_OK) {
        report("mr_get_playback_params");
        ++failures;
    } else {
        const MrPlaybackParams before = playback;
        playback.paused = 1u;
        playback.loop = 0u;
        playback.time = 0.25f;
        playback.speed = 2.0f;
        TIER_EXPECT(mr_set_playback_params(renderer, &playback) == MR_OK, "group 5 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 5 frames failed");
        TIER_EXPECT(mr_get_playback_params(renderer, &playback) == MR_OK, "group 5 read failed");
        TIER_EXPECT(same_float(playback.speed, 2.0f), "group 5 speed did not land");
        if (same_float(playback.time, 0.25f) && playback.paused == 1u && playback.loop == 0u) {
            printf("mr_api_host: tier-a: playback clip seeks to %.6f, paused, no loop\n",
                playback.time);
        } else {
            printf("mr_api_host: tier-a: playback inert, this scene has no clip to hold\n");
        }
        TIER_EXPECT(mr_reset_animation(renderer) == MR_OK, "mr_reset_animation failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "reset frames failed");
        TIER_EXPECT(mr_get_playback_params(renderer, &playback) == MR_OK, "group 5 reread failed");
        TIER_EXPECT(mr_set_playback_params(renderer, &before) == MR_OK, "group 5 restore failed");
    }

    /* Group 6, including the camera claim. */
    if (mr_get_camera_params(renderer, &camera) != MR_OK) {
        report("mr_get_camera_params");
        ++failures;
    } else {
        const MrCameraParams before = camera;
        camera.mode = MR_CAMERA_FLY;
        TIER_EXPECT(mr_set_camera_params(renderer, &camera) == MR_OK, "group 6 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 6 frames failed");
        TIER_EXPECT(mr_get_camera_params(renderer, &camera) == MR_OK, "group 6 read failed");
        TIER_EXPECT(camera.mode == MR_CAMERA_FLY, "group 6 did not land");
        printf("mr_api_host: tier-a: camera mode %u\n", camera.mode);
        TIER_EXPECT(mr_mark_camera_user_adjusted(renderer) == MR_OK,
            "mr_mark_camera_user_adjusted failed");
        TIER_EXPECT(mr_set_camera_params(renderer, &before) == MR_OK, "group 6 restore failed");
    }

    /* Group 7. */
    if (mr_get_diagnostics_params(renderer, &diagnostics) != MR_OK) {
        report("mr_get_diagnostics_params");
        ++failures;
    } else {
        const MrDiagnosticsParams before = diagnostics;
        diagnostics.pass_timings = before.pass_timings ? 0u : 1u;
        TIER_EXPECT(mr_set_diagnostics_params(renderer, &diagnostics) == MR_OK,
            "group 7 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 7 frames failed");
        TIER_EXPECT(mr_get_diagnostics_params(renderer, &diagnostics) == MR_OK,
            "group 7 read failed");
        printf("mr_api_host: tier-a: pass timings %u\n", diagnostics.pass_timings);
        TIER_EXPECT(diagnostics.pass_timings != before.pass_timings, "group 7 did not land");
        TIER_EXPECT(mr_set_diagnostics_params(renderer, &before) == MR_OK,
            "group 7 restore failed");
    }

    /* Group 8. */
    if (mr_get_batching_params(renderer, &batching) != MR_OK) {
        report("mr_get_batching_params");
        ++failures;
    } else {
        const MrBatchingParams before = batching;
        batching.instancing = 0u;
        TIER_EXPECT(mr_set_batching_params(renderer, &batching) == MR_OK, "group 8 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 8 frames failed");
        TIER_EXPECT(mr_get_batching_params(renderer, &batching) == MR_OK, "group 8 read failed");
        TIER_EXPECT(batching.instancing == 0u, "group 8 did not land");
        printf("mr_api_host: tier-a: instancing %u\n", batching.instancing);
        TIER_EXPECT(mr_set_batching_params(renderer, &before) == MR_OK, "group 8 restore failed");
    }

    /* Group 9. */
    if (mr_get_load_tuning_params(renderer, &tuning) != MR_OK) {
        report("mr_get_load_tuning_params");
        ++failures;
    } else {
        const MrLoadTuningParams before = tuning;
        tuning.budget_kib = 1024u;
        tuning.time_slice_ms = 8u;
        TIER_EXPECT(mr_set_load_tuning_params(renderer, &tuning) == MR_OK, "group 9 write failed");
        TIER_EXPECT(run_frames(renderer, 2, "tier-a"), "group 9 frames failed");
        TIER_EXPECT(mr_get_load_tuning_params(renderer, &tuning) == MR_OK, "group 9 read failed");
        TIER_EXPECT(tuning.budget_kib == 1024u && tuning.time_slice_ms == 8u,
            "group 9 did not land");
        printf("mr_api_host: tier-a: load budget %u KiB, slice %u ms\n",
            tuning.budget_kib, tuning.time_slice_ms);
        TIER_EXPECT(mr_set_load_tuning_params(renderer, &before) == MR_OK,
            "group 9 restore failed");
    }

    /* The size-first rule and the null guards, which need no frames at all. */
    TIER_REFUSE("mr_set_post_params", mr_set_post_params(renderer, &tiny_post));
    TIER_REFUSE("mr_get_shadow_params", mr_get_shadow_params(renderer, &tiny_shadow));
    TIER_REFUSE("mr_set_ao_params", mr_set_ao_params(renderer, NULL));
    /* A mode number past the last enumerator is host input, so the entry has to
     * say no rather than cast the renderer into a mode it does not have. */
    camera.mode = 9u;
    TIER_REFUSE("mr_set_camera_params", mr_set_camera_params(renderer, &camera));
    TIER_REFUSE("mr_reset_animation", mr_reset_animation(NULL));
    TIER_REFUSE("mr_mark_camera_user_adjusted", mr_mark_camera_user_adjusted(NULL));
    printf("mr_api_host: tier-a: size-first and guards refused %d call(s)\n", refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: tier-a: FAIL (%d)\n", failures);
        return 1;
    }
    printf("mr_api_host: tier-a: PASS\n");
    return 0;
}

#undef TIER_EXPECT
#undef TIER_REFUSE

/* How long a swap may take before the arm calls it stuck. The budget is generous
 * on purpose: the point is to tell a stuck renderer from a slow machine, and the
 * line the arm prints reports how many frames it actually used. */
#define WAIT_FRAMES 600

/* Runs frames until the scene is adopted and nothing is in flight, answering the
 * two queries the library publishes rather than counting frames: an FFI or script
 * host has no other way to know, and this is the wait --capture-at does in the
 * CLI. Returns 0 when the budget ran out or a call failed. */
static int wait_for_scene(MrRenderer* renderer, const char* arm, int* waited)
{
    uint32_t ready = 0u;
    uint32_t pending = 1u;

    *waited = 0;
    while (pending != 0u || ready == 0u) {
        if (*waited >= WAIT_FRAMES) {
            fprintf(stderr, "mr_api_host: %s: still loading after %d frame(s)\n", arm, WAIT_FRAMES);
            return 0;
        }
        if (!run_frames(renderer, 1, arm)) {
            return 0;
        }
        if (mr_is_pending_load(renderer, &pending) != MR_OK
            || mr_is_scene_ready(renderer, &ready) != MR_OK) {
            report("a wait query failed inside the wait loop");
            return 0;
        }
        ++(*waited);
    }
    return 1;
}

/* Queues a path and waits for the scene it names, answering the queries the library
 * publishes rather than counting frames. It is the tier B arm's own wait: the swap
 * arm above has the same shape, and its printf texts are pinned by the m8-02 gate's
 * source assertions, so folding the two would move E2's evidence out of E2. */
static int swap_and_wait(
    MrRenderer* renderer,
    const char* model,
    int32_t scene_index,
    const char* arm,
    int* waited)
{
    uint32_t pending = 0u;
    uint32_t ready = 0u;
    uint32_t failed = 1u;

    *waited = 0;
    if (mr_load_model(renderer, model, scene_index) != MR_OK) {
        report("mr_load_model");
        return 0;
    }
    /* The model is resident or nearly so, so the request queues and the very next
     * query has to say a swap is on its way. A zero here would mean the identity of
     * the key moved, which is a different story than a slow machine. */
    if (mr_is_pending_load(renderer, &pending) != MR_OK || pending == 0u) {
        fprintf(stderr, "mr_api_host: %s: the swap was not pending when it was queued\n", arm);
        return 0;
    }
    if (!wait_for_scene(renderer, arm, waited)) {
        return 0;
    }
    if (!run_frames(renderer, 2, arm)) {
        return 0;
    }
    if (mr_is_scene_ready(renderer, &ready) != MR_OK || mr_load_failed(renderer, &failed) != MR_OK) {
        report("a scene query failed after the swap");
        return 0;
    }
    if (ready != 1u || failed != 0u) {
        fprintf(stderr, "mr_api_host: %s: the swap left nothing drawable (ready %u, failed %u)\n",
            arm,
            ready,
            failed);
        return 0;
    }
    return 1;
}

/* The tier B arm (M8-00 batch E3). Five groups of requests round-trip, the
 * malformed calls are refused without moving a request, and the requests survive
 * the load tail that consumes them. The tail is reached by asking mr_load_model for
 * the path the renderer already holds: the resident-hit path is deterministic, puts
 * no byte on the bus, and is the only entry point that runs after every frame fence
 * has passed, which is what makes it the landing channel for the two B-2 fields.
 *
 * The five getters report requests, not the state the current frame is drawing
 * with, so a round trip alone proves storage. The proof that a request landed is in
 * the log lines the tail writes -- the rebuilt shadow map, the rebuilt image based
 * lighting, the light bake's scale, the summary's skinning and morph rows -- and
 * those are what the gate greps. This arm prints only what the C face can see, and
 * it restores every request it moved, including one from tier A, because a load tail
 * that reset a knob the host had already written would be the bug this arm is here
 * to catch. */
static int tier_b(MrRenderer* renderer, const char* model, int32_t scene_index)
{
    MrPassToggleParams passes = MR_PASS_TOGGLE_PARAMS_INIT;
    MrPassToggleParams passesBefore = MR_PASS_TOGGLE_PARAMS_INIT;
    MrPassToggleParams tinyPasses = MR_PASS_TOGGLE_PARAMS_INIT;
    MrSceneResourceParams resources = MR_SCENE_RESOURCE_PARAMS_INIT;
    MrSceneResourceParams resourcesBefore = MR_SCENE_RESOURCE_PARAMS_INIT;
    MrAnimationParams animation = MR_ANIMATION_PARAMS_INIT;
    MrAnimationParams animationBefore = MR_ANIMATION_PARAMS_INIT;
    MrOverlayParams overlays = MR_OVERLAY_PARAMS_INIT;
    MrOverlayParams overlaysBefore = MR_OVERLAY_PARAMS_INIT;
    MrOverlayParams tinyOverlays = MR_OVERLAY_PARAMS_INIT;
    MrLightTuningParams lights = MR_LIGHT_TUNING_PARAMS_INIT;
    MrLightTuningParams lightsBefore = MR_LIGHT_TUNING_PARAMS_INIT;
    MrPlaybackParams playback = MR_PLAYBACK_PARAMS_INIT;
    MrPlaybackParams playbackBefore = MR_PLAYBACK_PARAMS_INIT;
    MrPostParams post = MR_POST_PARAMS_INIT;
    MrPostParams postBefore = MR_POST_PARAMS_INIT;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    char clip[64];
    char clipBefore[64];
    char shortClip[8];
    int shadowSize = 1024;
    int ibl = 0;
    int hasClip = 0;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    tinyPasses.size = MR_PASS_TOGGLE_PARAMS_V0_SIZE - 4u;
    tinyOverlays.size = MR_OVERLAY_PARAMS_V0_SIZE - 4u;
    clip[0] = '\0';
    clipBefore[0] = '\0';

    if (mr_get_pass_toggle_params(renderer, &passes) != MR_OK
        || mr_get_scene_resource_params(renderer, &resources) != MR_OK
        || mr_get_animation_params(renderer, &animation) != MR_OK
        || mr_get_overlay_params(renderer, &overlays) != MR_OK
        || mr_get_light_tuning_params(renderer, &lights) != MR_OK
        || mr_get_animation_selection(renderer, clip, (uint32_t)sizeof(clip)) != MR_OK
        || mr_get_post_params(renderer, &post) != MR_OK) {
        report("the first tier-b read of the requests");
        return 1;
    }
    passesBefore = passes;
    resourcesBefore = resources;
    animationBefore = animation;
    overlaysBefore = overlays;
    lightsBefore = lights;
    postBefore = post;
    snprintf(clipBefore, sizeof(clipBefore), "%s", clip);
    ibl = resources.ibl ? 0 : 1;
    /* The arm rebuilds the shadow map by asking for a size the create path did not
     * use. The desc face carries no size, so the value read above is the library's
     * own default, and an arm that happened to pick it would prove nothing. */
    TIER_B_EXPECT(resourcesBefore.shadow_map_size != shadowSize,
        "the create path already asked for the arm's shadow map size");
    TIER_B_EXPECT(clipBefore[0] == '\0', "the clip request was not empty before the arm wrote it");
    printf("mr_api_host: tier-b: create asked bloom %u, fxaa %u, oit %u, transmission %u, "
        "skinning %u, morph %u, ibl %u, shadow map %d, animation %u, lod debug %u, view %u, "
        "frustum %u, scale %.6f\n",
        passesBefore.bloom,
        passesBefore.fxaa,
        passesBefore.oit,
        passesBefore.transmission,
        resourcesBefore.skinning,
        resourcesBefore.morph,
        resourcesBefore.ibl,
        resourcesBefore.shadow_map_size,
        animationBefore.enabled,
        overlaysBefore.lod_debug,
        overlaysBefore.debug_view,
        overlaysBefore.shadow_frustum_debug,
        lightsBefore.scale);

    /* Group 10: both directions, because disabling retires the pass targets and
     * enabling allocates them again, and the frame that first sees the change is
     * where either happens. */
    passes.bloom = 0u;
    passes.fxaa = 0u;
    passes.oit = 0u;
    passes.transmission = 0u;
    TIER_B_EXPECT(mr_set_pass_toggle_params(renderer, &passes) == MR_OK, "group 10 off write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "group 10 off frames failed");
    TIER_B_EXPECT(mr_get_pass_toggle_params(renderer, &passes) == MR_OK, "group 10 off read failed");
    TIER_B_EXPECT(passes.bloom == 0u && passes.fxaa == 0u && passes.oit == 0u
            && passes.transmission == 0u,
        "group 10 did not hold the off request");
    passes.bloom = 1u;
    passes.fxaa = 1u;
    passes.oit = 1u;
    passes.transmission = 1u;
    TIER_B_EXPECT(mr_set_pass_toggle_params(renderer, &passes) == MR_OK, "group 10 on write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "group 10 on frames failed");
    TIER_B_EXPECT(mr_get_pass_toggle_params(renderer, &passes) == MR_OK, "group 10 on read failed");
    TIER_B_EXPECT(passes.bloom == 1u && passes.fxaa == 1u && passes.oit == 1u
            && passes.transmission == 1u,
        "group 10 did not hold the on request");
    printf("mr_api_host: tier-b: pass toggles held off and then on, targets rebuilt either way\n");

    /* Group 11: the two channels the next load reads plus the two fields that
     * rebuild a device object. Flipping image based lighting and asking for a
     * smaller depth map are the changes this arm carries into the swap below. */
    resources.skinning = 1u;
    resources.morph = 1u;
    resources.ibl = (uint32_t)ibl;
    resources.shadow_map_size = shadowSize;
    TIER_B_EXPECT(mr_set_scene_resource_params(renderer, &resources) == MR_OK,
        "group 11 write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "group 11 frames failed");
    TIER_B_EXPECT(mr_get_scene_resource_params(renderer, &resources) == MR_OK,
        "group 11 read failed");
    TIER_B_EXPECT(resources.skinning == 1u && resources.morph == 1u
            && resources.ibl == (uint32_t)ibl && resources.shadow_map_size == shadowSize,
        "group 11 did not land");
    printf("mr_api_host: tier-b: skinning %u -> %u, morph %u -> %u, ibl %u -> %d, "
        "shadow map %d -> %d\n",
        resourcesBefore.skinning,
        resources.skinning,
        resourcesBefore.morph,
        resources.morph,
        resourcesBefore.ibl,
        resources.ibl,
        resourcesBefore.shadow_map_size,
        resources.shadow_map_size);

    /* Group 12, struct half: turning the clips off and back on. The request lands
     * at the load tail either way, so both writes here are inert by design until the
     * swap below. */
    animation.enabled = 0u;
    TIER_B_EXPECT(mr_set_animation_params(renderer, &animation) == MR_OK, "group 12 off write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "group 12 off frames failed");
    TIER_B_EXPECT(mr_get_animation_params(renderer, &animation) == MR_OK, "group 12 off read failed");
    TIER_B_EXPECT(animation.enabled == 0u, "group 12 did not hold the off request");
    animation.enabled = 1u;
    TIER_B_EXPECT(mr_set_animation_params(renderer, &animation) == MR_OK, "group 12 on write failed");
    TIER_B_EXPECT(mr_get_animation_params(renderer, &animation) == MR_OK, "group 12 on read failed");
    TIER_B_EXPECT(animation.enabled == 1u, "group 12 did not hold the on request");
    printf("mr_api_host: tier-b: animation request held off and then on\n");

    /* Group 13: two overlays whose buffers are built at the load tail and one view
     * that needs no buffer at all. A view that replaces the lighting also takes
     * bloom, FXAA and OIT out of the frame, which is why this group runs after
     * group 10 restored nothing and before the swap that follows. */
    overlays.lod_debug = 1u;
    overlays.debug_view = MR_DEBUG_VIEW_NORMALS;
    overlays.shadow_frustum_debug = 1u;
    TIER_B_EXPECT(mr_set_overlay_params(renderer, &overlays) == MR_OK, "group 13 write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "group 13 frames failed");
    TIER_B_EXPECT(mr_get_overlay_params(renderer, &overlays) == MR_OK, "group 13 read failed");
    TIER_B_EXPECT(overlays.lod_debug == 1u && overlays.debug_view == MR_DEBUG_VIEW_NORMALS
            && overlays.shadow_frustum_debug == 1u,
        "group 13 did not land");
    /* The last published view name is the one a scene without screen space AO draws
     * as the lit frame: the request still lands, and what it is worth is the
     * create-face switch E4 carries. */
    overlays.debug_view = MR_DEBUG_VIEW_AO;
    TIER_B_EXPECT(mr_set_overlay_params(renderer, &overlays) == MR_OK,
        "group 13 ao view write failed");
    TIER_B_EXPECT(mr_get_overlay_params(renderer, &overlays) == MR_OK,
        "group 13 ao view read failed");
    TIER_B_EXPECT(overlays.debug_view == MR_DEBUG_VIEW_AO, "group 13 ao view did not land");
    overlays.debug_view = MR_DEBUG_VIEW_NORMALS;
    TIER_B_EXPECT(mr_set_overlay_params(renderer, &overlays) == MR_OK,
        "group 13 normals write failed");
    TIER_B_EXPECT(mr_get_overlay_params(renderer, &overlays) == MR_OK,
        "group 13 normals read failed");
    printf("mr_api_host: tier-b: lod debug %u, view %u -> %u -> %u, shadow frustum %u\n",
        overlays.lod_debug,
        overlaysBefore.debug_view,
        (uint32_t)MR_DEBUG_VIEW_AO,
        overlays.debug_view,
        overlays.shadow_frustum_debug);

    /* Group 14: the scale, and the negative request the header says is stored as
     * given and used as zero. The store is what the getter reports. */
    lights.scale = -1.0f;
    TIER_B_EXPECT(mr_set_light_tuning_params(renderer, &lights) == MR_OK,
        "group 14 negative write failed");
    TIER_B_EXPECT(mr_get_light_tuning_params(renderer, &lights) == MR_OK,
        "group 14 negative read failed");
    TIER_B_EXPECT(same_float(lights.scale, -1.0f), "group 14 did not store a negative request");
    lights.scale = 0.5f;
    TIER_B_EXPECT(mr_set_light_tuning_params(renderer, &lights) == MR_OK, "group 14 write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "group 14 frames failed");
    TIER_B_EXPECT(mr_get_light_tuning_params(renderer, &lights) == MR_OK, "group 14 read failed");
    TIER_B_EXPECT(same_float(lights.scale, 0.5f), "group 14 did not land");
    printf("mr_api_host: tier-b: light scale %.6f -> %.6f, negative request %.6f\n",
        lightsBefore.scale,
        lights.scale,
        -1.0f);

    /* Group 12, string half. A selection the fixture cannot answer is a load error,
     * and the C face publishes no clip count, so the playback group is the probe: a
     * seek that holds is a clip. Until the swap below, a written selection is only a
     * request, which is why a name the scene has never heard of is safe here. */
    TIER_B_EXPECT(mr_get_playback_params(renderer, &playback) == MR_OK, "probe read failed");
    playbackBefore = playback;
    playback.paused = 1u;
    playback.loop = 1u;
    playback.time = 0.25f;
    TIER_B_EXPECT(mr_set_playback_params(renderer, &playback) == MR_OK, "probe write failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "probe frames failed");
    TIER_B_EXPECT(mr_get_playback_params(renderer, &playback) == MR_OK, "probe reread failed");
    hasClip = same_float(playback.time, 0.25f) ? 1 : 0;
    TIER_B_EXPECT(mr_set_playback_params(renderer, &playbackBefore) == MR_OK,
        "probe restore failed");
    TIER_B_EXPECT(run_frames(renderer, 2, "tier-b"), "probe restore frames failed");
    if (hasClip) {
        printf("mr_api_host: tier-b: playback seek held %.6f, the fixture holds a clip\n",
            playback.time);
    } else {
        printf("mr_api_host: tier-b: playback seek inert, the fixture has no clip to hold\n");
    }

    /* The string round trip and the copy convention, on a name the scene cannot
     * resolve: mr_get_animation_selection reports requests, so nothing here reaches
     * the load tail and nothing here can fail one. */
    TIER_B_EXPECT(mr_select_animation(renderer, "gate-probe-clip") == MR_OK,
        "mr_select_animation write failed");
    TIER_B_EXPECT(mr_get_animation_selection(renderer, clip, (uint32_t)sizeof(clip)) == MR_OK,
        "clip request read failed");
    TIER_B_EXPECT(strcmp(clip, "gate-probe-clip") == 0, "the clip request did not land");
    TIER_B_EXPECT(mr_get_animation_selection(renderer, shortClip, (uint32_t)sizeof(shortClip))
            == MR_ERR_OUT_OF_MEMORY,
        "a short buffer was not reported as too short");
    TIER_B_EXPECT(strcmp(shortClip, "gate-pr") == 0, "a short buffer was not truncated as given");
    TIER_B_EXPECT(mr_select_animation(renderer, "") == MR_OK, "clearing the clip request failed");
    TIER_B_EXPECT(mr_get_animation_selection(renderer, clip, (uint32_t)sizeof(clip)) == MR_OK,
        "cleared clip request read failed");
    TIER_B_EXPECT(clip[0] == '\0', "an empty selection did not clear the request");
    printf("mr_api_host: tier-b: clip request round-tripped '%s' and truncated to '%s'\n",
        "gate-probe-clip",
        shortClip);

    /* The one tier A request the arm keeps across the tail. A load tail re-derives
     * members from the config it was handed, and an exposure the host wrote is not
     * the startup one; if the swap reset it, every knob E1 exported would be a
     * request the library forgets at the next load. */
    post.exposure = 1.125f;
    TIER_B_EXPECT(mr_set_post_params(renderer, &post) == MR_OK, "tier-a exposure write failed");

    /* A clip-bearing fixture is the only scene this can carry a selection into, and
     * "0" is a valid request for every one of them: the name is tried first and the
     * digits are the index, so the first clip answers whatever it is called. */
    if (hasClip) {
        TIER_B_EXPECT(mr_select_animation(renderer, "0") == MR_OK, "clip 0 write failed");
    }

    if (!swap_and_wait(renderer, model, scene_index, "tier-b", &waited)) {
        return 1;
    }
    TIER_B_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "stats after the swap failed");
    TIER_B_EXPECT(stats.draw_calls > 0u && stats.visible_primitives > 0u,
        "the swapped scene drew nothing");
    printf("mr_api_host: tier-b: swap adopted in %d frame(s), draws %u, visible %u, batches %u\n",
        waited,
        stats.draw_calls,
        stats.visible_primitives,
        stats.batches);

    /* Every request the arm wrote has to be what the getters still report: the tail
     * consumed them, and consuming a request does not clear it. */
    TIER_B_EXPECT(mr_get_pass_toggle_params(renderer, &passes) == MR_OK,
        "post-swap group 10 read failed");
    TIER_B_EXPECT(passes.bloom == 1u && passes.fxaa == 1u && passes.oit == 1u
            && passes.transmission == 1u,
        "the swap moved a pass toggle request");
    TIER_B_EXPECT(mr_get_scene_resource_params(renderer, &resources) == MR_OK,
        "post-swap group 11 read failed");
    TIER_B_EXPECT(resources.skinning == 1u && resources.morph == 1u
            && resources.ibl == (uint32_t)ibl && resources.shadow_map_size == shadowSize,
        "the swap moved a scene resource request");
    TIER_B_EXPECT(mr_get_animation_params(renderer, &animation) == MR_OK,
        "post-swap group 12 read failed");
    TIER_B_EXPECT(animation.enabled == 1u, "the swap moved the animation request");
    TIER_B_EXPECT(mr_get_overlay_params(renderer, &overlays) == MR_OK,
        "post-swap group 13 read failed");
    TIER_B_EXPECT(overlays.lod_debug == 1u && overlays.debug_view == MR_DEBUG_VIEW_NORMALS
            && overlays.shadow_frustum_debug == 1u,
        "the swap moved an overlay request");
    TIER_B_EXPECT(mr_get_light_tuning_params(renderer, &lights) == MR_OK,
        "post-swap group 14 read failed");
    TIER_B_EXPECT(same_float(lights.scale, 0.5f), "the swap moved the light scale request");
    TIER_B_EXPECT(mr_get_animation_selection(renderer, clip, (uint32_t)sizeof(clip)) == MR_OK,
        "post-swap clip request read failed");
    TIER_B_EXPECT(hasClip ? strcmp(clip, "0") == 0 : clip[0] == '\0',
        "the swap moved the clip request");
    TIER_B_EXPECT(mr_get_post_params(renderer, &post) == MR_OK,
        "post-swap tier-a exposure read failed");
    TIER_B_EXPECT(same_float(post.exposure, 1.125f), "the load tail reset a tier A request");
    printf("mr_api_host: tier-b: after the swap the five requests and the exposure held, "
        "clip request '%s'\n",
        clip);

    /* Back to what the create path asked for, through the same tail, so the gate's
     * pixels and the next arm both start where this one started. */
    passes = passesBefore;
    resources = resourcesBefore;
    animation = animationBefore;
    overlays = overlaysBefore;
    lights = lightsBefore;
    post = postBefore;
    TIER_B_EXPECT(mr_set_pass_toggle_params(renderer, &passes) == MR_OK, "group 10 restore failed");
    TIER_B_EXPECT(mr_set_scene_resource_params(renderer, &resources) == MR_OK,
        "group 11 restore failed");
    TIER_B_EXPECT(mr_set_animation_params(renderer, &animation) == MR_OK,
        "group 12 restore failed");
    TIER_B_EXPECT(mr_set_overlay_params(renderer, &overlays) == MR_OK, "group 13 restore failed");
    TIER_B_EXPECT(mr_set_light_tuning_params(renderer, &lights) == MR_OK,
        "group 14 restore failed");
    TIER_B_EXPECT(mr_set_post_params(renderer, &post) == MR_OK, "tier-a exposure restore failed");
    TIER_B_EXPECT(mr_select_animation(renderer, clipBefore) == MR_OK, "clip request restore failed");

    if (!swap_and_wait(renderer, model, scene_index, "tier-b", &waited)) {
        return 1;
    }
    TIER_B_EXPECT(mr_get_pass_toggle_params(renderer, &passes) == MR_OK,
        "restored group 10 read failed");
    TIER_B_EXPECT(mr_get_scene_resource_params(renderer, &resources) == MR_OK,
        "restored group 11 read failed");
    TIER_B_EXPECT(mr_get_animation_params(renderer, &animation) == MR_OK,
        "restored group 12 read failed");
    TIER_B_EXPECT(mr_get_overlay_params(renderer, &overlays) == MR_OK,
        "restored group 13 read failed");
    TIER_B_EXPECT(mr_get_light_tuning_params(renderer, &lights) == MR_OK,
        "restored group 14 read failed");
    TIER_B_EXPECT(mr_get_animation_selection(renderer, clip, (uint32_t)sizeof(clip)) == MR_OK,
        "restored clip request read failed");
    TIER_B_EXPECT(mr_get_post_params(renderer, &post) == MR_OK, "restored exposure read failed");
    TIER_B_EXPECT(memcmp(&passes, &passesBefore, sizeof(passes)) == 0
            && memcmp(&resources, &resourcesBefore, sizeof(resources)) == 0
            && memcmp(&animation, &animationBefore, sizeof(animation)) == 0
            && memcmp(&overlays, &overlaysBefore, sizeof(overlays)) == 0
            && memcmp(&lights, &lightsBefore, sizeof(lights)) == 0
            && same_float(post.exposure, postBefore.exposure) && strcmp(clip, clipBefore) == 0,
        "the second swap did not restore every request");
    printf("mr_api_host: tier-b: the second swap restored every request, %d frame(s)\n", waited);

    /* The guards, none of which needs a frame: a struct that declares less than the
     * published span, four nulls, a view past the six names and a null selection.
     * The reads after them prove a refused call wrote nothing at all. */
    TIER_B_REFUSE("mr_set_pass_toggle_params", mr_set_pass_toggle_params(renderer, &tinyPasses));
    TIER_B_REFUSE("mr_get_overlay_params", mr_get_overlay_params(renderer, &tinyOverlays));
    TIER_B_REFUSE("mr_set_scene_resource_params", mr_set_scene_resource_params(renderer, NULL));
    TIER_B_REFUSE("mr_set_animation_params", mr_set_animation_params(NULL, &animation));
    TIER_B_REFUSE("mr_get_light_tuning_params", mr_get_light_tuning_params(NULL, &lights));
    TIER_B_REFUSE("mr_select_animation", mr_select_animation(NULL, "0"));
    TIER_B_REFUSE("mr_select_animation", mr_select_animation(renderer, NULL));
    TIER_B_REFUSE("mr_get_animation_selection", mr_get_animation_selection(renderer, NULL, 16u));
    TIER_B_REFUSE("mr_get_animation_selection", mr_get_animation_selection(renderer, clip, 0u));
    overlays.debug_view = 6u;
    TIER_B_REFUSE("mr_set_overlay_params", mr_set_overlay_params(renderer, &overlays));
    printf("mr_api_host: tier-b: size-first and guards refused %d call(s)\n", refusals);
    TIER_B_EXPECT(mr_get_overlay_params(renderer, &overlays) == MR_OK,
        "the refused overlay span was not the only thing refused");
    TIER_B_EXPECT(memcmp(&overlays, &overlaysBefore, sizeof(overlays)) == 0,
        "a refused call moved an overlay request");

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: tier-b: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: tier-b: PASS\n");
    return 0;
}

#undef TIER_B_EXPECT
#undef TIER_B_REFUSE

/* mr_set_pipeline_params answers the same status code for three different gates, and
 * a host cannot tell them apart without the text, so the refusals this arm counts
 * also have to name the gate that answered. */
static int refused_named(
    const char* entry,
    MrResult result,
    const char* needle,
    char* reason,
    uint32_t reasonSize)
{
    reason[0] = '\0';
    if (result != MR_ERR_INVALID_ARGUMENT) {
        fprintf(stderr, "mr_api_host: tier-c: %s did not refuse what it must refuse\n", entry);
        return 0;
    }
    if (mr_get_last_error(reason, reasonSize) != MR_OK || reason[0] == '\0') {
        fprintf(stderr, "mr_api_host: tier-c: %s refused without leaving a reason\n", entry);
        return 0;
    }
    if (strstr(reason, needle) == NULL) {
        fprintf(stderr,
            "mr_api_host: tier-c: %s refused for \"%s\", not for \"%s\"\n",
            entry,
            reason,
            needle);
        return 0;
    }
    return 1;
}

#define TIER_C_EXPECT(condition, text) ARM_EXPECT("tier-c", condition, text)
#define TIER_C_REFUSE(entry, call) ARM_REFUSE("tier-c", entry, call, refusals)
#define TIER_C_REFUSE_NAMED(entry, call, needle)                  \
    do {                                                          \
        if (refused_named(entry, call, needle, reason,            \
                (uint32_t)sizeof(reason))) {                      \
            ++refusals;                                           \
            printf("mr_api_host: tier-c: refused as asked: %s\n", reason); \
        } else {                                                  \
            ++failures;                                           \
        }                                                         \
    } while (0)

/* The tier C arm (M8-00 batch E4). Group 15 decides which fragment stages and
 * pipelines exist, so the library accepts a write only while a load window is open:
 * after mr_load_model has queued a swap and before the tail that builds with the
 * request has run. This arm visits both states of that window, and it reads the
 * refusal text every time, because the status code cannot tell the window gate from
 * the value gate or from the sample count.
 *
 * The four stage fields are requests, and the fifth reports the count the create path
 * baked into the pipelines that outlive every load, so the restore goes through a
 * second window and ends where the run started. The gate's pixel arm captures after
 * this returns, and its bytes are the proof that the two tails built what was asked
 * and then built it back again. */
static int tier_c(MrRenderer* renderer, const char* model, int32_t scene_index)
{
    MrPipelineParams pipelines = MR_PIPELINE_PARAMS_INIT;
    MrPipelineParams pipelinesBefore = MR_PIPELINE_PARAMS_INIT;
    MrPipelineParams restored = MR_PIPELINE_PARAMS_INIT;
    MrPipelineParams unwritten = MR_PIPELINE_PARAMS_INIT;
    MrPipelineParams tinyPipelines = MR_PIPELINE_PARAMS_INIT;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    char reason[256];
    uint32_t pending = 0u;
    uint32_t live = 0u;
    uint32_t wantAo = 0u;
    uint32_t wantTier = 0u;
    uint32_t wantForwardPlus = 0u;
    uint32_t wantLights = 0u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    tinyPipelines.size = MR_PIPELINE_PARAMS_V0_SIZE - 4u;

    if (mr_get_pipeline_params(renderer, &pipelines) != MR_OK) {
        report("the first tier-c read of the pipeline requests");
        return 1;
    }
    pipelinesBefore = pipelines;
    live = pipelines.msaa;
    /* All four flip, so the arm asks for the state the create path did not build
     * whichever way the fixture was configured. The forward-plus request is a choice
     * of three names, and AUTO is the one the create path uses, so the arm moves it
     * to forced on and back. */
    wantAo = pipelinesBefore.screen_ao ? 0u : 1u;
    wantTier = pipelinesBefore.material_tier ? 0u : 1u;
    wantForwardPlus = pipelinesBefore.forward_plus == (uint32_t)MR_FORWARD_PLUS_AUTO
        ? (uint32_t)MR_FORWARD_PLUS_ON
        : (uint32_t)MR_FORWARD_PLUS_AUTO;
    wantLights = pipelinesBefore.gltf_lights ? 0u : 1u;
    printf("mr_api_host: tier-c: create baked msaa %u and asked screen ao %u, material tier %u, "
        "forward plus %u, gltf lights %u\n",
        live,
        pipelinesBefore.screen_ao,
        pipelinesBefore.material_tier,
        pipelinesBefore.forward_plus,
        pipelinesBefore.gltf_lights);

    /* The window the arm has to refuse inside is the one the create path closed, and
     * whether the frames main() ran already carried the scene in is a property of the
     * machine, not of the contract, so the arm waits for the answer rather than
     * assuming it. */
    if (!wait_for_scene(renderer, "tier-c", &waited)) {
        return 1;
    }

    pipelines.screen_ao = wantAo;
    pipelines.material_tier = wantTier;
    pipelines.forward_plus = wantForwardPlus;
    pipelines.gltf_lights = wantLights;
    TIER_C_REFUSE_NAMED("mr_set_pipeline_params",
        mr_set_pipeline_params(renderer, &pipelines),
        "no load window is open.");
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &pipelines) == MR_OK,
        "read after the shut-window refusal failed");
    TIER_C_EXPECT(memcmp(&pipelines, &pipelinesBefore, sizeof(pipelines)) == 0,
        "the write the shut window refused moved a request");

    /* The tail is reached the way the tier B arm reaches it: ask for the path the
     * renderer already holds, which queues a swap and puts no byte on the bus. The
     * queue is the window, so the write goes in before the wait. */
    if (mr_load_model(renderer, model, scene_index) != MR_OK) {
        report("mr_load_model for the first tier-c window");
        return 1;
    }
    if (mr_is_pending_load(renderer, &pending) != MR_OK || pending == 0u) {
        fprintf(stderr, "mr_api_host: tier-c: the queued load did not open a window\n");
        return 1;
    }
    /* The struct was read back after the refusal above, so it carries the create
     * path's values again; the arm has to ask for the other four once more. */
    pipelines.screen_ao = wantAo;
    pipelines.material_tier = wantTier;
    pipelines.forward_plus = wantForwardPlus;
    pipelines.gltf_lights = wantLights;
    TIER_C_EXPECT(mr_set_pipeline_params(renderer, &pipelines) == MR_OK,
        "the open window refused what the shut window refused");
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &pipelines) == MR_OK,
        "read inside the window failed");
    TIER_C_EXPECT(pipelines.screen_ao == wantAo && pipelines.material_tier == wantTier
            && pipelines.forward_plus == wantForwardPlus
            && pipelines.gltf_lights == wantLights && pipelines.msaa == live,
        "the write the open window took did not land in the requests");
    printf("mr_api_host: tier-c: the window took screen ao %u -> %u, material tier %u -> %u, "
        "forward plus %u -> %u, gltf lights %u -> %u\n",
        pipelinesBefore.screen_ao,
        wantAo,
        pipelinesBefore.material_tier,
        wantTier,
        pipelinesBefore.forward_plus,
        wantForwardPlus,
        pipelinesBefore.gltf_lights,
        wantLights);

    /* Two more refusals, both inside the open window, so neither can be the window's:
     * a fourth name for a three-name enum, and the struct a host that reached only
     * for the _INIT macro hands over. Its msaa of 0 matches no count the support
     * probe can choose, which is why that macro is not a way to ask for nothing. */
    pipelines.screen_ao = pipelinesBefore.screen_ao;
    pipelines.forward_plus = 3u;
    TIER_C_REFUSE_NAMED("mr_set_pipeline_params",
        mr_set_pipeline_params(renderer, &pipelines),
        "forward_plus is not one of the three published modes.");
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &pipelines) == MR_OK,
        "read after the value refusal failed");
    TIER_C_EXPECT(pipelines.screen_ao == wantAo && pipelines.material_tier == wantTier
            && pipelines.forward_plus == wantForwardPlus
            && pipelines.gltf_lights == wantLights,
        "the refused fourth mode moved a request the accepted write had stored");
    TIER_C_REFUSE_NAMED("mr_set_pipeline_params",
        mr_set_pipeline_params(renderer, &unwritten),
        "msaa is baked into the pipelines built at create.");
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &pipelines) == MR_OK,
        "read after the sample-count refusal failed");
    TIER_C_EXPECT(pipelines.screen_ao == wantAo && pipelines.material_tier == wantTier
            && pipelines.forward_plus == wantForwardPlus
            && pipelines.gltf_lights == wantLights,
        "the refused sample count half-applied the struct");

    /* The tail builds with what the window stored, and the frame after it draws with
     * what the tail built. The requests stay readable afterwards: consuming one does
     * not clear it. */
    if (!wait_for_scene(renderer, "tier-c", &waited)) {
        return 1;
    }
    TIER_C_EXPECT(run_frames(renderer, 2, "tier-c"), "frames after the tier-c tail failed");
    TIER_C_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "stats after the tier-c tail failed");
    TIER_C_EXPECT(stats.draw_calls > 0u && stats.visible_primitives > 0u,
        "the tail built stages for a scene that draws nothing");
    printf("mr_api_host: tier-c: tail built in %d frame(s), draws %u, visible %u, batches %u\n",
        waited,
        stats.draw_calls,
        stats.visible_primitives,
        stats.batches);
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &pipelines) == MR_OK,
        "read after the tier-c tail failed");
    TIER_C_EXPECT(pipelines.screen_ao == wantAo && pipelines.material_tier == wantTier
            && pipelines.forward_plus == wantForwardPlus
            && pipelines.gltf_lights == wantLights,
        "the tail cleared a request it consumed");

    /* The tail has run, so the window is shut again and the restore the arm wants has
     * to queue another load to get one. */
    TIER_C_REFUSE_NAMED("mr_set_pipeline_params",
        mr_set_pipeline_params(renderer, &pipelinesBefore),
        "no load window is open.");
    if (mr_load_model(renderer, model, scene_index) != MR_OK) {
        report("mr_load_model for the tier-c restore window");
        return 1;
    }
    if (mr_is_pending_load(renderer, &pending) != MR_OK || pending == 0u) {
        fprintf(stderr, "mr_api_host: tier-c: the restore did not open a second window\n");
        return 1;
    }
    TIER_C_EXPECT(mr_set_pipeline_params(renderer, &pipelinesBefore) == MR_OK,
        "the restore window refused the requests the create path asked for");
    if (!wait_for_scene(renderer, "tier-c", &waited)) {
        return 1;
    }
    TIER_C_EXPECT(run_frames(renderer, 2, "tier-c"), "frames after the tier-c restore failed");
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &restored) == MR_OK,
        "restored tier-c read failed");
    TIER_C_EXPECT(memcmp(&restored, &pipelinesBefore, sizeof(restored)) == 0,
        "the second tail did not restore every request");
    printf("mr_api_host: tier-c: the second window restored msaa %u, screen ao %u, "
        "material tier %u, forward plus %u, gltf lights %u, %d frame(s)\n",
        restored.msaa,
        restored.screen_ao,
        restored.material_tier,
        restored.forward_plus,
        restored.gltf_lights,
        waited);

    /* The guards, none of which needs a window or a frame: a struct that declares
     * less than the published span, a null struct on both directions and a null
     * handle on both. The read at the end is the arm's own claim that the run leaves
     * the renderer exactly as the create path handed it over. */
    TIER_C_REFUSE("mr_set_pipeline_params", mr_set_pipeline_params(renderer, &tinyPipelines));
    TIER_C_REFUSE("mr_set_pipeline_params", mr_set_pipeline_params(renderer, NULL));
    TIER_C_REFUSE("mr_set_pipeline_params", mr_set_pipeline_params(NULL, &pipelines));
    TIER_C_REFUSE("mr_get_pipeline_params", mr_get_pipeline_params(NULL, &pipelines));
    TIER_C_REFUSE("mr_get_pipeline_params", mr_get_pipeline_params(renderer, NULL));
    printf("mr_api_host: tier-c: the window, the value gates and the guards refused "
        "%d call(s)\n",
        refusals);
    TIER_C_EXPECT(mr_get_pipeline_params(renderer, &pipelines) == MR_OK,
        "the final tier-c read failed");
    TIER_C_EXPECT(memcmp(&pipelines, &pipelinesBefore, sizeof(pipelines)) == 0,
        "a refused call left a pipeline request moved");

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: tier-c: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: tier-c: PASS\n");
    return 0;
}

#undef TIER_C_EXPECT
#undef TIER_C_REFUSE
#undef TIER_C_REFUSE_NAMED

/* The read-only face (M8-01 batch E2): four queries and the counters. A refused
 * call must not have moved anything either, which the read-back after the
 * refusals proves. */
static int read_only(MrRenderer* renderer)
{
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    MrSceneStats again = MR_SCENE_STATS_INIT;
    MrSceneStats tiny = MR_SCENE_STATS_INIT;
    uint32_t ready = 0u;
    uint32_t pending = 1u;
    uint32_t failed = 1u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    tiny.size = MR_SCENE_STATS_V0_SIZE - 4u;

    READ_ONLY_EXPECT(wait_for_scene(renderer, "read-only", &waited), "the scene never arrived");
    READ_ONLY_EXPECT(mr_is_scene_ready(renderer, &ready) == MR_OK, "mr_is_scene_ready failed");
    READ_ONLY_EXPECT(mr_is_pending_load(renderer, &pending) == MR_OK, "mr_is_pending_load failed");
    READ_ONLY_EXPECT(mr_load_failed(renderer, &failed) == MR_OK, "mr_load_failed failed");
    READ_ONLY_EXPECT(ready == 1u && pending == 0u && failed == 0u,
        "the wait loop and the queries disagree");
    /* The frame budget above also has to have drawn: a skipped frame reports the
     * counters of the last frame that did, so draw_calls would be stale rather
     * than wrong, and the arm would be measuring nothing. */
    READ_ONLY_EXPECT(run_frames(renderer, 2, "read-only"), "the two counting frames failed");
    READ_ONLY_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "mr_scene_stats failed");
    READ_ONLY_EXPECT(stats.size == (uint32_t)sizeof(MrSceneStats),
        "mr_scene_stats wrote the host's size field");
    READ_ONLY_EXPECT(stats.frame_skipped == 0u, "the last frame drew nothing");
    READ_ONLY_EXPECT(stats.draw_calls > 0u, "a frame that drew reported no draw calls");
    READ_ONLY_EXPECT(stats.visible_primitives > 0u, "the scene reported no visible primitives");
    READ_ONLY_EXPECT(stats.batches > 0u, "the scene reported no batches");
    READ_ONLY_EXPECT(stats.shadow_draw_calls > 0u, "the shadow pass reported no draw calls");
    READ_ONLY_EXPECT(mr_scene_stats(renderer, &again) == MR_OK, "the second read failed");
    READ_ONLY_EXPECT(memcmp(&stats, &again, sizeof(stats)) == 0,
        "two reads of the counters disagreed: a query is consuming them");
    printf("mr_api_host: read-only: ready %u, pending %u, failed %u in %d frame(s) | "
        "draws %u + %u shadow, instances %u + %u shadow, batches %u, "
        "culled %u, visible %u, casters %u, skipped %u, retired %u\n",
        ready, pending, failed, waited,
        stats.draw_calls, stats.shadow_draw_calls, stats.instances, stats.shadow_instances,
        stats.batches, stats.culled_primitives, stats.visible_primitives,
        stats.shadow_casters, stats.frame_skipped, stats.retired_target_groups);

    /* The guards, which need no scene: five null handles, four null outputs, two
     * bad paths and one struct that declares less than the published span. */
    READ_ONLY_REFUSE("mr_load_model", mr_load_model(NULL, "assets/models/pbr_showcase.glb", -1));
    READ_ONLY_REFUSE("mr_is_scene_ready", mr_is_scene_ready(NULL, &ready));
    READ_ONLY_REFUSE("mr_is_pending_load", mr_is_pending_load(NULL, &pending));
    READ_ONLY_REFUSE("mr_load_failed", mr_load_failed(NULL, &failed));
    READ_ONLY_REFUSE("mr_scene_stats", mr_scene_stats(NULL, &stats));
    READ_ONLY_REFUSE("mr_is_scene_ready", mr_is_scene_ready(renderer, NULL));
    READ_ONLY_REFUSE("mr_is_pending_load", mr_is_pending_load(renderer, NULL));
    READ_ONLY_REFUSE("mr_load_failed", mr_load_failed(renderer, NULL));
    READ_ONLY_REFUSE("mr_scene_stats", mr_scene_stats(renderer, NULL));
    READ_ONLY_REFUSE("mr_load_model", mr_load_model(renderer, NULL, -1));
    READ_ONLY_REFUSE("mr_load_model", mr_load_model(renderer, "", -1));
    READ_ONLY_REFUSE("mr_scene_stats", mr_scene_stats(renderer, &tiny));
    printf("mr_api_host: read-only: guards refused %d call(s)\n", refusals);
    READ_ONLY_EXPECT(mr_scene_stats(renderer, &again) == MR_OK,
        "the refused stats span was not the only thing refused");
    READ_ONLY_EXPECT(memcmp(&stats, &again, sizeof(stats)) == 0,
        "a refused call moved the counters");

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: read-only: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: read-only: PASS\n");
    return 0;
}

/* The swap entry point, asked for the model the renderer already has: the key it
 * is filed under is built from the path string, so the identical string is what
 * reaches the resident-hit path and makes the wait deterministic rather than a
 * race against a decoder. */
static int reload_model(MrRenderer* renderer, const char* model, int32_t scene_index)
{
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    uint32_t pending = 0u;
    uint32_t ready = 0u;
    uint32_t failed = 1u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    READ_ONLY_REFUSE("mr_load_model", mr_load_model(NULL, model, scene_index));
    READ_ONLY_REFUSE("mr_load_model", mr_load_model(renderer, NULL, scene_index));

    if (mr_load_model(renderer, model, scene_index) != MR_OK) {
        report("mr_load_model");
        return 1;
    }
    printf("mr_api_host: reload: queued %s\n", model);
    /* The model is already resident, so the request queues a hit instead of a
     * decode and the very next query has to say a swap is on its way. A zero
     * here would mean the identity of the key moved, which is a different story
     * than a slow machine. */
    if (mr_is_pending_load(renderer, &pending) != MR_OK || pending == 0u) {
        fprintf(stderr, "mr_api_host: reload: the swap was not pending when it was queued\n");
        return 1;
    }
    if (!wait_for_scene(renderer, "reload", &waited)) {
        return 1;
    }
    if (!run_frames(renderer, 2, "reload")) {
        return 1;
    }
    READ_ONLY_EXPECT(mr_is_scene_ready(renderer, &ready) == MR_OK, "ready query failed");
    READ_ONLY_EXPECT(mr_load_failed(renderer, &failed) == MR_OK, "failure query failed");
    READ_ONLY_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "stats query failed");
    READ_ONLY_EXPECT(ready == 1u && failed == 0u, "the swap left nothing drawable");
    READ_ONLY_EXPECT(stats.draw_calls > 0u && stats.visible_primitives > 0u,
        "the swapped scene drew nothing");
    printf("mr_api_host: reload: adopted in %d frame(s), draws %u, visible %u, batches %u\n",
        waited, stats.draw_calls, stats.visible_primitives, stats.batches);
    printf("mr_api_host: reload: guards refused %d call(s)\n", refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: reload: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: reload: PASS\n");
    return 0;
}

#undef READ_ONLY_EXPECT
#undef READ_ONLY_REFUSE

#define ENTITIES_EXPECT(condition, text) ARM_EXPECT("entities", condition, text)
#define ENTITIES_REFUSE(entry, call) ARM_REFUSE("entities", entry, call, refusals)

/* The runtime entity arm (M7-03). minimal_cube.glb is one TRS node and no clip,
 * so entity 0 is the whole drawable scene: lifting it 100 units takes it out of
 * the main camera's cull, and the shadow fit has to follow the new bounds or
 * its caster count would fall to zero. The restore proves the write is not a
 * one-way door. The captures around this arm compare three pictures: the moved
 * state, the restored state the main flow captures, and the CLI's own frame.
 *
 * The ten refusals are counted. A refused write must also leave every stored
 * field alone, which is why the read before them and the read after them are
 * compared whole: nothing here is allowed to half-land. */
static int entities(MrRenderer* renderer, const char* capture)
{
    MrEntityTransform original = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform moved = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform readback = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform before = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform after = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform tiny = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform zeroRotation = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform nonFinite = MR_ENTITY_TRANSFORM_INIT;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    char movedCapture[512];
    uint32_t count = 0u;
    uint32_t baselineVisible = 0u;
    uint32_t movedVisible = 0u;
    int failures = 0;
    int refusals = 0;

    if (mr_entity_count(renderer, &count) != MR_OK) {
        report("mr_entity_count");
        return 1;
    }
    if (count == 0u) {
        fputs("mr_api_host: entities: the loaded scene has no entities\n", stderr);
        return 1;
    }
    ENTITIES_EXPECT(count == 1u, "minimal_cube should hold exactly one node");

    ENTITIES_EXPECT(mr_entity_get_transform(renderer, 0u, &original) == MR_OK,
        "the baseline read failed");

    if (!run_frames(renderer, 2, "entities")) {
        return 1;
    }
    ENTITIES_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the baseline stats failed");
    baselineVisible = stats.visible_primitives;
    ENTITIES_EXPECT(baselineVisible > 0u, "the baseline frame drew no primitive");

    moved = original;
    moved.translation[1] += 100.0f;
    ENTITIES_EXPECT(mr_entity_set_transform(renderer, 0u, &moved) == MR_OK,
        "the move write was refused");
    /* The read reports the stored baseline, so the write is visible before any
     * frame draws it. */
    ENTITIES_EXPECT(mr_entity_get_transform(renderer, 0u, &readback) == MR_OK,
        "the move read-back failed");
    ENTITIES_EXPECT(same_float(readback.translation[1], moved.translation[1]),
        "the write did not reach the stored baseline");

    if (!run_frames(renderer, 2, "entities")) {
        return 1;
    }
    ENTITIES_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the moved stats failed");
    movedVisible = stats.visible_primitives;
    ENTITIES_EXPECT(movedVisible == 0u, "the moved scene stayed inside the camera cull");
    /* Refit evidence: the shadow frustum is rebuilt from the moved bounds, so
     * the lifted cube is still a caster. A stale fit would report zero here. */
    ENTITIES_EXPECT(stats.shadow_casters > 0u, "the shadow fit did not follow the move");
    printf("mr_api_host: entities: moved visible %u, shadow casters %u\n",
        movedVisible, stats.shadow_casters);

    if (capture) {
        snprintf(movedCapture, sizeof(movedCapture), "%s.entities.bmp", capture);
        if (mr_capture(renderer, movedCapture) != MR_OK) {
            report("mr_capture (entities)");
            return 1;
        }
        printf("mr_api_host: entities: captured %s\n", movedCapture);
    }

    ENTITIES_EXPECT(mr_entity_set_transform(renderer, 0u, &original) == MR_OK,
        "the restore write was refused");
    if (!run_frames(renderer, 2, "entities")) {
        return 1;
    }
    ENTITIES_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the restored stats failed");
    ENTITIES_EXPECT(stats.visible_primitives == baselineVisible,
        "the restored scene did not come back into the cull");
    ENTITIES_EXPECT(stats.shadow_casters > 0u, "the restored shadow fit lost its casters");
    printf("mr_api_host: entities: count %u, visible %u -> %u -> %u, shadow casters %u\n",
        count, baselineVisible, movedVisible, stats.visible_primitives, stats.shadow_casters);

    ENTITIES_EXPECT(mr_entity_get_transform(renderer, 0u, &before) == MR_OK,
        "the pre-refusal read failed");
    ENTITIES_REFUSE("mr_entity_count", mr_entity_count(NULL, &count));
    ENTITIES_REFUSE("mr_entity_count", mr_entity_count(renderer, NULL));
    ENTITIES_REFUSE("mr_entity_get_transform",
        mr_entity_get_transform(renderer, 0u, NULL));
    ENTITIES_REFUSE("mr_entity_set_transform",
        mr_entity_set_transform(renderer, 0u, NULL));

    tiny.size = MR_ENTITY_TRANSFORM_V0_SIZE - 4u;
    ENTITIES_REFUSE("mr_entity_get_transform short span",
        mr_entity_get_transform(renderer, 0u, &tiny));
    ENTITIES_REFUSE("mr_entity_set_transform short span",
        mr_entity_set_transform(renderer, 0u, &tiny));

    ENTITIES_REFUSE("mr_entity_get_transform past the table",
        mr_entity_get_transform(renderer, count, &before));
    ENTITIES_REFUSE("mr_entity_set_transform past the table",
        mr_entity_set_transform(renderer, count, &moved));

    zeroRotation.rotation[3] = 0.0f;
    ENTITIES_REFUSE("mr_entity_set_transform zero quaternion",
        mr_entity_set_transform(renderer, 0u, &zeroRotation));

    nonFinite = original;
    nonFinite.translation[0] = INFINITY;
    ENTITIES_REFUSE("mr_entity_set_transform non-finite component",
        mr_entity_set_transform(renderer, 0u, &nonFinite));

    ENTITIES_EXPECT(mr_entity_get_transform(renderer, 0u, &after) == MR_OK,
        "the post-refusal read failed");
    ENTITIES_EXPECT(memcmp(&before, &after, sizeof(before)) == 0,
        "a refused write moved the stored baseline");
    printf("mr_api_host: entities: guards refused %d call(s)\n", refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: entities: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: entities: PASS\n");
    return 0;
}

#undef ENTITIES_EXPECT
#undef ENTITIES_REFUSE

#define INTROSPECT_EXPECT(condition, text) ARM_EXPECT("introspect", condition, text)
#define INTROSPECT_REFUSE(entry, call) ARM_REFUSE("introspect", entry, call, refusals)

/* The fixture this arm is written against: nine drawable nodes and one light,
 * nine materials, no clip, and eight images that only the extension texture
 * entries name. The rows below are the fixture's own table, read from the GLB:
 * the extension each material declares decides the flag word, and the maps its
 * entries name decide the parsed mask, one bit per TextureRef in declaration
 * order (0 baseColor, 7 clearcoat, 9 clearcoatNormal, 10 sheenColor, 12
 * anisotropy, 14 iridescenceThickness). */
static const char* const introspectNodeNames[10] = {
    "Ground node",
    "Plain node",
    "Clearcoat gloss node",
    "Clearcoat rough node",
    "Sheen node",
    "Anisotropy node",
    "Iridescence node",
    "Coated fabric node",
    "Full layered node",
    "Sun node"
};

static const char* const introspectMaterialNames[9] = {
    "Ground",
    "Plain",
    "Clearcoat gloss",
    "Clearcoat rough",
    "Sheen",
    "Anisotropy",
    "Iridescence",
    "Coated fabric",
    "Full layered"
};

static const uint32_t introspectMaterialFlags[9] = {
    0x00u, 0x00u, 0x10u, 0x10u, 0x20u, 0x40u, 0x80u, 0x30u, 0xf0u
};

static const uint32_t introspectMaterialMasks[9] = {
    0x0000u, 0x0000u, 0x0000u, 0x0200u, 0x0400u,
    0x1000u, 0x4000u, 0x0480u, 0x5200u
};

/* The scene-introspection arm (M11-02 E2). The fixture is static, so the pose
 * the frame draws and the stored baseline coincide: every node's published TRS
 * has to equal mr_entity_get_transform of the same index field for field. The
 * light node carries no geometry, so its subtree box is the contract's
 * zero-size box at the node origin. */
static int introspect(MrRenderer* renderer)
{
    MrNodeInfo info = MR_NODE_INFO_INIT;
    MrNodeInfo shortInfo = MR_NODE_INFO_INIT;
    MrPrimitiveInfo primitive = MR_PRIMITIVE_INFO_INIT;
    MrPrimitiveInfo shortPrimitive = MR_PRIMITIVE_INFO_INIT;
    MrMaterialInfo material = MR_MATERIAL_INFO_INIT;
    MrMaterialInfo shortMaterial = MR_MATERIAL_INFO_INIT;
    MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    uint64_t generation = 0u;
    uint32_t nodes = 0u;
    uint32_t entities = 0u;
    uint32_t primitives = 0u;
    uint32_t materials = 0u;
    uint32_t nodePrimitives[10];
    char name[128];
    char shortName[8];
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    uint32_t index;

    memset(nodePrimitives, 0, sizeof(nodePrimitives));

    INTROSPECT_EXPECT(wait_for_scene(renderer, "introspect", &waited),
        "the scene never arrived");
    if (!run_frames(renderer, 1, "introspect")) {
        return 1;
    }

    INTROSPECT_EXPECT(mr_world_generation(renderer, &generation) == MR_OK,
        "mr_world_generation failed");
    INTROSPECT_EXPECT(generation == 1u, "the first successful load is not generation 1");
    INTROSPECT_EXPECT(mr_scene_node_count(renderer, &nodes) == MR_OK,
        "mr_scene_node_count failed");
    INTROSPECT_EXPECT(mr_entity_count(renderer, &entities) == MR_OK,
        "mr_entity_count failed");
    INTROSPECT_EXPECT(nodes == entities, "the node count and mr_entity_count disagree");
    INTROSPECT_EXPECT(nodes == 10u, "material_layers_showcase should hold ten nodes");
    INTROSPECT_EXPECT(mr_scene_primitive_count(renderer, &primitives) == MR_OK,
        "mr_scene_primitive_count failed");
    INTROSPECT_EXPECT(primitives == 9u, "material_layers_showcase should hold nine primitives");
    INTROSPECT_EXPECT(mr_material_count(renderer, &materials) == MR_OK,
        "mr_material_count failed");
    INTROSPECT_EXPECT(materials == 9u, "material_layers_showcase should hold nine materials");

    for (index = 0; index < nodes; ++index) {
        if (mr_scene_node_info(renderer, index, &info) != MR_OK) {
            fprintf(stderr, "mr_api_host: introspect: node %u info failed\n", index);
            ++failures;
            continue;
        }
        if (info.size != (uint32_t)sizeof(MrNodeInfo)) {
            fprintf(stderr, "mr_api_host: introspect: node %u wrote the host's size field\n", index);
            ++failures;
        }
        if (info.id != (MrEntityId)index || info.parent != MR_ENTITY_ID_NONE) {
            fprintf(stderr, "mr_api_host: introspect: node %u identity is not its own root slot\n",
                index);
            ++failures;
        }
        /* The fixture authors TRS on every node and puts all ten in the scene. */
        if (info.flags != 1u) {
            fprintf(stderr, "mr_api_host: introspect: node %u flags 0x%x, wanted in_scene only\n",
                index, info.flags);
            ++failures;
        }
        if (mr_entity_get_transform(renderer, index, &transform) != MR_OK) {
            fprintf(stderr, "mr_api_host: introspect: node %u entity read failed\n", index);
            ++failures;
            continue;
        }
        if (!same_float(info.translation[0], transform.translation[0]) ||
            !same_float(info.translation[1], transform.translation[1]) ||
            !same_float(info.translation[2], transform.translation[2]) ||
            !same_float(info.rotation[0], transform.rotation[0]) ||
            !same_float(info.rotation[1], transform.rotation[1]) ||
            !same_float(info.rotation[2], transform.rotation[2]) ||
            !same_float(info.rotation[3], transform.rotation[3]) ||
            !same_float(info.scale[0], transform.scale[0]) ||
            !same_float(info.scale[1], transform.scale[1]) ||
            !same_float(info.scale[2], transform.scale[2])) {
            fprintf(stderr,
                "mr_api_host: introspect: node %u TRS differs from mr_entity_get_transform\n",
                index);
            ++failures;
        }
        {
            const float rotationLength = info.rotation[0] * info.rotation[0] +
                info.rotation[1] * info.rotation[1] +
                info.rotation[2] * info.rotation[2] +
                info.rotation[3] * info.rotation[3];
            if (fabsf(rotationLength - 1.0f) > 1.0e-3f) {
                fprintf(stderr, "mr_api_host: introspect: node %u rotation is not a unit quaternion\n",
                    index);
                ++failures;
            }
        }
        /* Every fixture node is a root, so its world matrix is its local TRS and
         * the published translation lands in the matrix's fourth column. */
        if (!same_float(info.world_matrix[12], info.translation[0]) ||
            !same_float(info.world_matrix[13], info.translation[1]) ||
            !same_float(info.world_matrix[14], info.translation[2])) {
            fprintf(stderr, "mr_api_host: introspect: node %u world matrix disagrees with its TRS\n",
                index);
            ++failures;
        }
        if (mr_scene_node_name(renderer, index, name, (uint32_t)sizeof(name)) != MR_OK) {
            fprintf(stderr, "mr_api_host: introspect: node %u name read failed\n", index);
            ++failures;
        } else if (strcmp(name, introspectNodeNames[index]) != 0) {
            fprintf(stderr, "mr_api_host: introspect: node %u name \"%s\", wanted \"%s\"\n",
                index, name, introspectNodeNames[index]);
            ++failures;
        }
        if (index == 9u) {
            /* The light node draws nothing, so its box is the zero-size box at
             * the node origin: the world translation, here the origin itself. */
            if (!same_float(info.world_aabb_min[0], info.world_matrix[12]) ||
                !same_float(info.world_aabb_min[1], info.world_matrix[13]) ||
                !same_float(info.world_aabb_min[2], info.world_matrix[14]) ||
                memcmp(info.world_aabb_min, info.world_aabb_max,
                    sizeof(info.world_aabb_min)) != 0) {
                fprintf(stderr, "mr_api_host: introspect: the empty subtree box is not the node origin\n");
                ++failures;
            }
        }
    }

    /* "Ground node" is twelve bytes with its terminator; eight bytes of storage
     * keep seven characters plus the terminator and report the truncation. */
    INTROSPECT_EXPECT(mr_scene_node_name(renderer, 0u, shortName, (uint32_t)sizeof(shortName))
            == MR_ERR_OUT_OF_MEMORY,
        "a short name buffer did not report the truncation");
    INTROSPECT_EXPECT(strcmp(shortName, "Ground ") == 0, "the truncated name is not the prefix");

    for (index = 0; index < primitives; ++index) {
        if (mr_scene_primitive_info(renderer, index, &primitive) != MR_OK) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u info failed\n", index);
            ++failures;
            continue;
        }
        if (primitive.size != (uint32_t)sizeof(MrPrimitiveInfo)) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u wrote the host's size field\n",
                index);
            ++failures;
        }
        if ((primitive.flags & ~3u) != 0u) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u flags 0x%x out of range\n",
                index, primitive.flags);
            ++failures;
        }
        if (primitive.node_index >= nodes || primitive.material >= materials) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u references past the tables\n",
                index);
            ++failures;
            continue;
        }
        if (primitive.node_id != (MrEntityId)primitive.node_index) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u id and index disagree\n", index);
            ++failures;
        }
        if (primitive.index_count == 0u || primitive.vertex_count == 0u) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u is empty\n", index);
            ++failures;
        }
        if (primitive.world_aabb_min[0] > primitive.world_aabb_max[0] ||
            primitive.world_aabb_min[1] > primitive.world_aabb_max[1] ||
            primitive.world_aabb_min[2] > primitive.world_aabb_max[2]) {
            fprintf(stderr, "mr_api_host: introspect: primitive %u has an inverted box\n", index);
            ++failures;
        }
        ++nodePrimitives[primitive.node_index];
    }
    for (index = 0; index < nodes; ++index) {
        /* Nine meshes on nodes 0..8; the light node owns none. */
        const uint32_t expected = index < 9u ? 1u : 0u;
        if (nodePrimitives[index] != expected) {
            fprintf(stderr, "mr_api_host: introspect: node %u owns %u primitive(s), wanted %u\n",
                index, nodePrimitives[index], expected);
            ++failures;
        }
    }

    for (index = 0; index < materials; ++index) {
        if (mr_material_info(renderer, index, &material) != MR_OK) {
            fprintf(stderr, "mr_api_host: introspect: material %u info failed\n", index);
            ++failures;
            continue;
        }
        if (material.size != (uint32_t)sizeof(MrMaterialInfo)) {
            fprintf(stderr, "mr_api_host: introspect: material %u wrote the host's size field\n",
                index);
            ++failures;
        }
        if (material.alpha_mode > 2u) {
            fprintf(stderr, "mr_api_host: introspect: material %u alpha mode %u out of range\n",
                index, material.alpha_mode);
            ++failures;
        }
        if ((material.flags & ~0x0fffu) != 0u) {
            fprintf(stderr, "mr_api_host: introspect: material %u flags 0x%x out of range\n",
                index, material.flags);
            ++failures;
        }
        if ((material.texture_mask & ~0x7ffffu) != 0u) {
            fprintf(stderr, "mr_api_host: introspect: material %u mask 0x%x out of range\n",
                index, material.texture_mask);
            ++failures;
        }
        if (material.flags != introspectMaterialFlags[index]) {
            fprintf(stderr, "mr_api_host: introspect: material %u flags 0x%x, wanted 0x%x\n",
                index, material.flags, introspectMaterialFlags[index]);
            ++failures;
        }
        if (material.texture_mask != introspectMaterialMasks[index]) {
            fprintf(stderr, "mr_api_host: introspect: material %u mask 0x%x, wanted 0x%x\n",
                index, material.texture_mask, introspectMaterialMasks[index]);
            ++failures;
        }
        /* No fixture material declares a volume, so the specification default
         * (+infinity, no attenuation) is what the struct has to report. */
        if (!isinf(material.attenuation_distance) || material.attenuation_distance < 0.0f) {
            fprintf(stderr, "mr_api_host: introspect: material %u attenuation is not the default\n",
                index);
            ++failures;
        }
        if (mr_material_name(renderer, index, name, (uint32_t)sizeof(name)) != MR_OK) {
            fprintf(stderr, "mr_api_host: introspect: material %u name read failed\n", index);
            ++failures;
        } else if (strcmp(name, introspectMaterialNames[index]) != 0) {
            fprintf(stderr, "mr_api_host: introspect: material %u name \"%s\", wanted \"%s\"\n",
                index, name, introspectMaterialNames[index]);
            ++failures;
        }
    }

    /* "Clearcoat rough" is sixteen bytes with its terminator; ten keep nine. */
    INTROSPECT_EXPECT(mr_material_name(renderer, 3u, shortName, 10u) == MR_ERR_OUT_OF_MEMORY,
        "a short material-name buffer did not report the truncation");
    INTROSPECT_EXPECT(strcmp(shortName, "Clearcoat") == 0, "the truncated material name is not the prefix");

    INTROSPECT_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "mr_scene_stats failed");
    INTROSPECT_EXPECT(stats.visible_primitives > 0u && stats.visible_primitives <= primitives,
        "the drawn primitives do not fit the primitive table");
    printf("mr_api_host: introspect: generation %llu | %u node(s), %u primitive(s), %u material(s) | "
        "visible %u\n",
        (unsigned long long)generation, nodes, primitives, materials, stats.visible_primitives);

    /* The guards. A refusal leaves neither the tables nor the last error empty,
     * and every entry has one. */
    shortInfo.size = MR_NODE_INFO_V0_SIZE - 4u;
    shortPrimitive.size = MR_PRIMITIVE_INFO_V0_SIZE - 4u;
    shortMaterial.size = MR_MATERIAL_INFO_V0_SIZE - 4u;

    INTROSPECT_REFUSE("mr_world_generation", mr_world_generation(NULL, &generation));
    INTROSPECT_REFUSE("mr_world_generation", mr_world_generation(renderer, NULL));
    INTROSPECT_REFUSE("mr_scene_node_count", mr_scene_node_count(NULL, &nodes));
    INTROSPECT_REFUSE("mr_scene_node_count", mr_scene_node_count(renderer, NULL));
    INTROSPECT_REFUSE("mr_scene_node_info", mr_scene_node_info(NULL, 0u, &info));
    INTROSPECT_REFUSE("mr_scene_node_info", mr_scene_node_info(renderer, 0u, NULL));
    INTROSPECT_REFUSE("mr_scene_node_info short span", mr_scene_node_info(renderer, 0u, &shortInfo));
    INTROSPECT_REFUSE("mr_scene_node_info past the table",
        mr_scene_node_info(renderer, nodes, &info));
    INTROSPECT_REFUSE("mr_scene_node_name", mr_scene_node_name(NULL, 0u, name, (uint32_t)sizeof(name)));
    INTROSPECT_REFUSE("mr_scene_node_name", mr_scene_node_name(renderer, 0u, NULL, (uint32_t)sizeof(name)));
    INTROSPECT_REFUSE("mr_scene_node_name", mr_scene_node_name(renderer, 0u, name, 0u));
    INTROSPECT_REFUSE("mr_scene_node_name past the table",
        mr_scene_node_name(renderer, nodes, name, (uint32_t)sizeof(name)));
    INTROSPECT_REFUSE("mr_scene_primitive_count", mr_scene_primitive_count(NULL, &primitives));
    INTROSPECT_REFUSE("mr_scene_primitive_count", mr_scene_primitive_count(renderer, NULL));
    INTROSPECT_REFUSE("mr_scene_primitive_info", mr_scene_primitive_info(NULL, 0u, &primitive));
    INTROSPECT_REFUSE("mr_scene_primitive_info", mr_scene_primitive_info(renderer, 0u, NULL));
    INTROSPECT_REFUSE("mr_scene_primitive_info short span",
        mr_scene_primitive_info(renderer, 0u, &shortPrimitive));
    INTROSPECT_REFUSE("mr_scene_primitive_info past the table",
        mr_scene_primitive_info(renderer, primitives, &primitive));
    INTROSPECT_REFUSE("mr_material_count", mr_material_count(NULL, &materials));
    INTROSPECT_REFUSE("mr_material_count", mr_material_count(renderer, NULL));
    INTROSPECT_REFUSE("mr_material_info", mr_material_info(NULL, 0u, &material));
    INTROSPECT_REFUSE("mr_material_info", mr_material_info(renderer, 0u, NULL));
    INTROSPECT_REFUSE("mr_material_info short span",
        mr_material_info(renderer, 0u, &shortMaterial));
    INTROSPECT_REFUSE("mr_material_info past the table",
        mr_material_info(renderer, materials, &material));
    INTROSPECT_REFUSE("mr_material_name", mr_material_name(NULL, 0u, name, (uint32_t)sizeof(name)));
    INTROSPECT_REFUSE("mr_material_name", mr_material_name(renderer, 0u, NULL, (uint32_t)sizeof(name)));
    INTROSPECT_REFUSE("mr_material_name", mr_material_name(renderer, 0u, name, 0u));
    INTROSPECT_REFUSE("mr_material_name past the table",
        mr_material_name(renderer, materials, name, (uint32_t)sizeof(name)));
    printf("mr_api_host: introspect: guards refused %d call(s)\n", refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: introspect: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: introspect: PASS\n");
    return 0;
}

#undef INTROSPECT_EXPECT
#undef INTROSPECT_REFUSE

#define MATERIAL_EXPECT(condition, text) ARM_EXPECT("material", condition, text)
#define MATERIAL_REFUSE(entry, call) ARM_REFUSE("material", entry, call, refusals)

/* The material-factor arm (M11-03 E3). minimal_cube.glb carries one material --
 * "Orange", baseColorFactor (0.9, 0.35, 0.08, 1) -- so index 0 is the whole
 * table and the painted frame has one obvious knob. The getter's record is
 * painted and read back field for field, then restored exactly; the main flow
 * captures the restored frame afterwards, and the gate compares it to the CLI's
 * own picture of the same scene. A write must not touch the flags, alpha mode
 * or texture mask, which live in mr_material_info and are load-owned.
 *
 * The eight refusals are counted. A refused write must leave the stored record
 * alone, which is why the read before them and the read after them are compared
 * whole. */
static int material(MrRenderer* renderer, const char* capture)
{
    MrMaterialParams original = MR_MATERIAL_PARAMS_INIT;
    MrMaterialParams painted = MR_MATERIAL_PARAMS_INIT;
    MrMaterialParams readback = MR_MATERIAL_PARAMS_INIT;
    MrMaterialParams before = MR_MATERIAL_PARAMS_INIT;
    MrMaterialParams after = MR_MATERIAL_PARAMS_INIT;
    MrMaterialParams tiny = MR_MATERIAL_PARAMS_INIT;
    MrMaterialInfo infoBefore = MR_MATERIAL_INFO_INIT;
    MrMaterialInfo infoAfter = MR_MATERIAL_INFO_INIT;
    char plainCapture[512];
    char paintedCapture[512];
    uint32_t count = 0u;
    int failures = 0;
    int refusals = 0;

    if (mr_material_count(renderer, &count) != MR_OK) {
        report("mr_material_count");
        return 1;
    }
    MATERIAL_EXPECT(count == 1u, "minimal_cube should hold exactly one material");
    if (count == 0u) {
        fputs("mr_api_host: material: the loaded scene has no materials\n", stderr);
        return 1;
    }

    MATERIAL_EXPECT(mr_material_get_params(renderer, 0u, &original) == MR_OK,
        "the baseline read failed");
    MATERIAL_EXPECT(mr_material_info(renderer, 0u, &infoBefore) == MR_OK,
        "the baseline info read failed");
    MATERIAL_EXPECT(same_float(original.base_color_factor[0], 0.9f) &&
            same_float(original.base_color_factor[1], 0.35f) &&
            same_float(original.base_color_factor[2], 0.08f) &&
            same_float(original.base_color_factor[3], 1.0f),
        "the baseline base color is not the fixture's");
    printf("mr_api_host: material: count %u, base color (%.6f, %.6f, %.6f, %.6f)\n",
        count,
        original.base_color_factor[0],
        original.base_color_factor[1],
        original.base_color_factor[2],
        original.base_color_factor[3]);

    if (!run_frames(renderer, 2, "material")) {
        return 1;
    }
    if (capture) {
        snprintf(plainCapture, sizeof(plainCapture), "%s.material.bmp", capture);
        if (mr_capture(renderer, plainCapture) != MR_OK) {
            report("mr_capture (material plain)");
            return 1;
        }
        printf("mr_api_host: material: captured %s\n", plainCapture);
    }

    painted = original;
    painted.base_color_factor[0] = 0.05f;
    painted.base_color_factor[1] = 0.20f;
    painted.base_color_factor[2] = 0.90f;
    painted.base_color_factor[3] = 1.0f;
    MATERIAL_EXPECT(mr_material_set_params(renderer, 0u, &painted) == MR_OK,
        "the paint write was refused");
    MATERIAL_EXPECT(mr_material_get_params(renderer, 0u, &readback) == MR_OK,
        "the paint read-back failed");
    MATERIAL_EXPECT(memcmp(&readback, &painted, sizeof(painted)) == 0,
        "the paint read-back does not match the written record field for field");
    MATERIAL_EXPECT(mr_material_info(renderer, 0u, &infoAfter) == MR_OK,
        "the painted info read failed");
    MATERIAL_EXPECT(infoAfter.flags == infoBefore.flags &&
            infoAfter.alpha_mode == infoBefore.alpha_mode &&
            infoAfter.texture_mask == infoBefore.texture_mask,
        "a factor write moved the flags, alpha mode or texture mask");

    if (!run_frames(renderer, 2, "material")) {
        return 1;
    }
    if (capture) {
        snprintf(paintedCapture, sizeof(paintedCapture), "%s.material.painted.bmp", capture);
        if (mr_capture(renderer, paintedCapture) != MR_OK) {
            report("mr_capture (material painted)");
            return 1;
        }
        printf("mr_api_host: material: captured %s\n", paintedCapture);
    }

    MATERIAL_EXPECT(mr_material_set_params(renderer, 0u, &original) == MR_OK,
        "the restore write was refused");
    MATERIAL_EXPECT(mr_material_get_params(renderer, 0u, &readback) == MR_OK,
        "the restore read-back failed");
    MATERIAL_EXPECT(memcmp(&readback, &original, sizeof(original)) == 0,
        "the restore read-back does not match the original record");
    if (!run_frames(renderer, 2, "material")) {
        return 1;
    }
    printf("mr_api_host: material: painted then restored, readback equal on 42 factors\n");

    MATERIAL_EXPECT(mr_material_get_params(renderer, 0u, &before) == MR_OK,
        "the pre-refusal read failed");
    MATERIAL_REFUSE("mr_material_get_params null renderer",
        mr_material_get_params(NULL, 0u, &before));
    MATERIAL_REFUSE("mr_material_get_params null out",
        mr_material_get_params(renderer, 0u, NULL));
    MATERIAL_REFUSE("mr_material_set_params null renderer",
        mr_material_set_params(NULL, 0u, &original));
    MATERIAL_REFUSE("mr_material_set_params null params",
        mr_material_set_params(renderer, 0u, NULL));

    tiny.size = MR_MATERIAL_PARAMS_V0_SIZE - 4u;
    MATERIAL_REFUSE("mr_material_get_params short span",
        mr_material_get_params(renderer, 0u, &tiny));
    MATERIAL_REFUSE("mr_material_set_params short span",
        mr_material_set_params(renderer, 0u, &tiny));

    MATERIAL_REFUSE("mr_material_get_params past the table",
        mr_material_get_params(renderer, count, &before));
    MATERIAL_REFUSE("mr_material_set_params past the table",
        mr_material_set_params(renderer, count, &painted));

    MATERIAL_EXPECT(mr_material_get_params(renderer, 0u, &after) == MR_OK,
        "the post-refusal read failed");
    MATERIAL_EXPECT(memcmp(&before, &after, sizeof(before)) == 0,
        "a refused write moved the stored factors");
    printf("mr_api_host: material: guards refused %d call(s)\n", refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: material: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: material: PASS\n");
    return 0;
}

#undef MATERIAL_EXPECT
#undef MATERIAL_REFUSE

#define PRIMITIVE_MATERIAL_EXPECT(condition, text) \
    ARM_EXPECT("material-override", condition, text)
#define PRIMITIVE_MATERIAL_REFUSE(entry, call) \
    ARM_REFUSE("material-override", entry, call, refusals)

/* The runtime material reference override (M7-04). The fixture must carry at
 * least two materials and at least one drawable primitive. The arm picks the
 * first target whose base color differs from the primitive's load-time one, so
 * the overridden frame has one visible knob; it then reads back the effective
 * material and the new flags bit, restores the load-time reference and reads
 * back again. Pixel equality is the gate's job: this arm only proves the
 * reported state and that the three captures exist.
 *
 * A refusal must leave the primitive alone, which is why the info records
 * around the five refusals are compared whole. */
static int material_override(MrRenderer* renderer, const char* capture)
{
    MrPrimitiveInfo primitiveBefore = MR_PRIMITIVE_INFO_INIT;
    MrPrimitiveInfo primitiveAfter = MR_PRIMITIVE_INFO_INIT;
    MrMaterialInfo baselineInfo = MR_MATERIAL_INFO_INIT;
    char plainCapture[512];
    char overriddenCapture[512];
    char restoredCapture[512];
    uint32_t primitives = 0u;
    uint32_t materials = 0u;
    uint32_t baseline = 0u;
    uint32_t target = UINT32_MAX;
    int failures = 0;
    int refusals = 0;

    if (mr_scene_primitive_count(renderer, &primitives) != MR_OK ||
        mr_material_count(renderer, &materials) != MR_OK) {
        report("mr_scene_primitive_count or mr_material_count");
        return 1;
    }
    PRIMITIVE_MATERIAL_EXPECT(primitives >= 1u,
        "the fixture needs at least one drawable primitive");
    PRIMITIVE_MATERIAL_EXPECT(materials >= 2u,
        "the fixture needs at least two materials");
    if (primitives == 0u || materials < 2u) {
        fprintf(stderr,
            "mr_api_host: material-override: the fixture is too small (%u primitive(s), %u material(s))\n",
            primitives, materials);
        return 1;
    }

    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_info(renderer, 0u, &primitiveBefore) == MR_OK,
        "the baseline primitive read failed");
    baseline = primitiveBefore.material;
    PRIMITIVE_MATERIAL_EXPECT((primitiveBefore.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0u,
        "the baseline primitive already reports an override");
    PRIMITIVE_MATERIAL_EXPECT(mr_material_info(renderer, baseline, &baselineInfo) == MR_OK,
        "the baseline material read failed");

    for (uint32_t index = 0u; index < materials; ++index) {
        MrMaterialInfo candidate = MR_MATERIAL_INFO_INIT;
        if (index == baseline || mr_material_info(renderer, index, &candidate) != MR_OK) {
            continue;
        }
        if (!same_float(candidate.base_color_factor[0], baselineInfo.base_color_factor[0]) ||
            !same_float(candidate.base_color_factor[1], baselineInfo.base_color_factor[1]) ||
            !same_float(candidate.base_color_factor[2], baselineInfo.base_color_factor[2]) ||
            !same_float(candidate.base_color_factor[3], baselineInfo.base_color_factor[3])) {
            target = index;
            break;
        }
    }
    PRIMITIVE_MATERIAL_EXPECT(target != UINT32_MAX,
        "no material with a visibly different base color");
    if (target == UINT32_MAX) {
        return 1;
    }
    printf("mr_api_host: material-override: primitive 0 material %u -> %u\n", baseline, target);

    if (!run_frames(renderer, 2, "material-override")) {
        return 1;
    }
    if (capture) {
        snprintf(plainCapture, sizeof(plainCapture), "%s.material-override.plain.bmp", capture);
        if (mr_capture(renderer, plainCapture) != MR_OK) {
            report("mr_capture (material-override plain)");
            return 1;
        }
        printf("mr_api_host: material-override: captured %s\n", plainCapture);
    }

    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_set_material(renderer, 0u, target) == MR_OK,
        "the override write was refused");
    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_info(renderer, 0u, &primitiveAfter) == MR_OK,
        "the overridden primitive read failed");
    PRIMITIVE_MATERIAL_EXPECT(primitiveAfter.material == target,
        "the overridden primitive does not report the target material");
    PRIMITIVE_MATERIAL_EXPECT((primitiveAfter.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) != 0u,
        "the overridden primitive does not report the override bit");
    if (!run_frames(renderer, 2, "material-override")) {
        return 1;
    }
    if (capture) {
        snprintf(overriddenCapture, sizeof(overriddenCapture), "%s.material-override.overridden.bmp", capture);
        if (mr_capture(renderer, overriddenCapture) != MR_OK) {
            report("mr_capture (material-override overridden)");
            return 1;
        }
        printf("mr_api_host: material-override: captured %s\n", overriddenCapture);
    }

    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_reset_material(renderer, 0u) == MR_OK,
        "the reset write was refused");
    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_info(renderer, 0u, &primitiveAfter) == MR_OK,
        "the restored primitive read failed");
    PRIMITIVE_MATERIAL_EXPECT(primitiveAfter.material == baseline,
        "the restored primitive does not report the load-time material");
    PRIMITIVE_MATERIAL_EXPECT((primitiveAfter.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0u,
        "the restored primitive still reports the override bit");
    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_set_material(renderer, 0u, baseline) == MR_OK,
        "setting the load-time material was refused");
    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_info(renderer, 0u, &primitiveAfter) == MR_OK,
        "the load-time material read failed");
    PRIMITIVE_MATERIAL_EXPECT((primitiveAfter.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0u,
        "setting the load-time material left the override bit on");
    if (!run_frames(renderer, 2, "material-override")) {
        return 1;
    }
    if (capture) {
        snprintf(restoredCapture, sizeof(restoredCapture), "%s.material-override.restored.bmp", capture);
        if (mr_capture(renderer, restoredCapture) != MR_OK) {
            report("mr_capture (material-override restored)");
            return 1;
        }
        printf("mr_api_host: material-override: captured %s\n", restoredCapture);
    }
    printf("mr_api_host: material-override: overridden then restored, flags follow the target\n");

    PRIMITIVE_MATERIAL_REFUSE("mr_scene_primitive_set_material null renderer",
        mr_scene_primitive_set_material(NULL, 0u, target));
    PRIMITIVE_MATERIAL_REFUSE("mr_scene_primitive_reset_material null renderer",
        mr_scene_primitive_reset_material(NULL, 0u));
    PRIMITIVE_MATERIAL_REFUSE("mr_scene_primitive_set_material primitive past the table",
        mr_scene_primitive_set_material(renderer, primitives, target));
    PRIMITIVE_MATERIAL_REFUSE("mr_scene_primitive_reset_material primitive past the table",
        mr_scene_primitive_reset_material(renderer, primitives));
    PRIMITIVE_MATERIAL_REFUSE("mr_scene_primitive_set_material material past the table",
        mr_scene_primitive_set_material(renderer, 0u, materials));

    PRIMITIVE_MATERIAL_EXPECT(mr_scene_primitive_info(renderer, 0u, &primitiveAfter) == MR_OK,
        "the post-refusal primitive read failed");
    PRIMITIVE_MATERIAL_EXPECT(primitiveAfter.material == baseline &&
            (primitiveAfter.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0u,
        "a refused write moved the effective material or the override bit");
    printf("mr_api_host: material-override: guards refused %d call(s)\n", refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: material-override: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: material-override: PASS\n");
    return 0;
}

#undef PRIMITIVE_MATERIAL_EXPECT
#undef PRIMITIVE_MATERIAL_REFUSE

#define PICK_EXPECT(condition, text) ARM_EXPECT("pick", condition, text)
#define PICK_REFUSE(entry, call) ARM_REFUSE("pick", entry, call, refusals)

/* A refusal that has to name both its code and its reason. The two query
 * entries answer three different failures -- an argument error, an unretained
 * session, and an array too small for the answer -- and "an error came back"
 * would not tell them apart. */
static int pick_refused(
    const char* entry,
    MrResult result,
    MrResult want,
    const char* needle,
    char* reason,
    uint32_t reasonSize)
{
    reason[0] = '\0';
    if (result != want) {
        fprintf(stderr, "mr_api_host: pick: %s answered %d, not %d\n", entry, result, want);
        return 0;
    }
    if (mr_get_last_error(reason, reasonSize) != MR_OK || reason[0] == '\0') {
        fprintf(stderr, "mr_api_host: pick: %s refused without leaving a reason\n", entry);
        return 0;
    }
    if (strstr(reason, needle) == NULL) {
        fprintf(stderr,
            "mr_api_host: pick: %s refused for \"%s\", not for \"%s\"\n",
            entry,
            reason,
            needle);
        return 0;
    }
    return 1;
}

#define PICK_REFUSE_AS(entry, call, want, needle)                  \
    do {                                                           \
        if (pick_refused(entry, call, want, needle, reason,       \
                (uint32_t)sizeof(reason))) {                       \
            ++refusals;                                            \
        } else {                                                   \
            ++failures;                                            \
        }                                                          \
    } while (0)

/* A call that has to answer. Every entry clears the reason text on the way in,
 * so a refusal is the only case that leaves one behind -- report covers both. */
#define PICK_OK(entry, call)           \
    do {                               \
        if ((call) != MR_OK) {         \
            report(entry);             \
            ++failures;                \
        }                              \
    } while (0)

/* The geometry-query arm (M11-04 E4). minimal_cube.glb is one node, one
 * primitive and twelve triangles spanning +/- 0.75, so the answers below are
 * analytic: a ray from (0, 0, -3) along +z crosses the -Z face at t = 2.25 with
 * the normal (0, 0, -1), and the fixture's only node is entity 0.
 *
 * declared is what the descriptor said about itself, which decides the first
 * half of the contract: a span that stops before MR_DESC_RETAIN_GEOMETRY_SIZE
 * cannot have set retain_geometry, and the bytes behind it are 0xDD -- non-zero,
 * so a library that read them would answer this ray instead of refusing it. The
 * rest of the arm needs the retained session the other half of the flag buys. */
static int pick(MrRenderer* renderer, uint32_t declared, int retained, const char* capture)
{
    MrRay ray = MR_RAY_INIT;
    MrRayHit hit = MR_RAY_HIT_INIT;
    MrRay tiny = MR_RAY_INIT;
    MrRayHit tinyHit = MR_RAY_HIT_INIT;
    MrBox box = MR_BOX_INIT;
    MrEntityList list = MR_ENTITY_LIST_INIT;
    MrEntityId ids[4] = { 0, 0, 0, 0 };
    MrEntityTransform original = MR_ENTITY_TRANSFORM_INIT;
    MrEntityTransform moved = MR_ENTITY_TRANSFORM_INIT;
    char reason[256];
    char movedCapture[512];
    float third;
    uint32_t count = 0u;
    int failures = 0;
    int refusals = 0;

    /* The guards come before the availability verdict, so every lifetime answers
     * them -- including the three spans that never reach the E4 field. */
    tiny.size = MR_RAY_V0_SIZE - 4u;
    tinyHit.size = MR_RAY_HIT_V0_SIZE - 4u;
    PICK_REFUSE("mr_query_ray", mr_query_ray(NULL, &ray, &hit));
    PICK_REFUSE("mr_query_ray", mr_query_ray(renderer, NULL, &hit));
    PICK_REFUSE("mr_query_ray", mr_query_ray(renderer, &ray, NULL));
    PICK_REFUSE("mr_query_ray short ray span", mr_query_ray(renderer, &tiny, &hit));
    PICK_REFUSE("mr_query_ray short hit span", mr_query_ray(renderer, &ray, &tinyHit));
    PICK_REFUSE("mr_query_box", mr_query_box(NULL, &box, &list));
    PICK_REFUSE("mr_query_box", mr_query_box(renderer, &box, NULL));

    ray.origin[0] = 0.0f;
    ray.origin[1] = 0.0f;
    ray.origin[2] = -3.0f;
    ray.direction[0] = 0.0f;
    ray.direction[1] = 0.0f;
    ray.direction[2] = 1.0f;
    box.center[0] = 0.0f;
    box.center[1] = 0.0f;
    box.center[2] = 0.0f;
    box.half_extent[0] = 1.0f;
    box.half_extent[1] = 1.0f;
    box.half_extent[2] = 1.0f;

    /* The box query reads the node boxes the pose pass already maintains, so it
     * answers whether or not the CPU geometry was kept. The ray does not. */
    list.capacity = 4u;
    list.entities = ids;
    PICK_OK("mr_query_box", mr_query_box(renderer, &box, &list));
    PICK_EXPECT(list.count == 1u && ids[0] == 0u,
        "the box over the origin should match the fixture's one node");
    if (list.count != 1u) {
        fprintf(stderr, "mr_api_host: pick: node count read as %u, not 1\n", list.count);
    }

    if (declared < MR_DESC_RETAIN_GEOMETRY_SIZE || !retained) {
        PICK_REFUSE_AS("mr_query_ray unavailable",
            mr_query_ray(renderer, &ray, &hit),
            MR_ERR_UNAVAILABLE,
            "retain_geometry was zero");
        printf("mr_api_host: pick: declared %u of %u bytes, ray refused, box matched %u\n",
            declared,
            (uint32_t)sizeof(MrDesc),
            list.count);
        printf("mr_api_host: pick: guards refused %d call(s)\n", refusals);
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: pick: FAIL (%d problem(s))\n", failures);
            return 1;
        }
        printf("mr_api_host: pick: PASS\n");
        return 0;
    }

    PICK_EXPECT(mr_entity_count(renderer, &count) == MR_OK && count == 1u,
        "the picking arm expects one entity");

    /* Five fields, each with its own reason to be what it is. */
    PICK_OK("mr_query_ray", mr_query_ray(renderer, &ray, &hit));
    PICK_EXPECT(hit.hit == 1u, "the ray through the cube centre missed");
    if (hit.hit == 1u) {
        PICK_EXPECT(hit.entity_index == 0u && hit.entity_id == 0u,
            "the hit names an entity the fixture does not have");
        PICK_EXPECT(hit.primitive == 0u, "the hit names a second primitive");
        PICK_EXPECT(hit.triangle < 12u, "the triangle index is outside 36 indices");
        PICK_EXPECT(same_float(hit.t, 2.25f), "t is not the distance to the face at -0.75");
        third = 1.0f - hit.barycentric[0] - hit.barycentric[1];
        PICK_EXPECT(hit.barycentric[0] >= -1.0e-5f && hit.barycentric[1] >= -1.0e-5f
                && third >= -1.0e-5f,
            "the three weights do not add up to one inside the triangle");
        PICK_EXPECT(same_float(hit.position[0], 0.0f)
                && same_float(hit.position[1], 0.0f)
                && same_float(hit.position[2], -0.75f),
            "the hit point is not where the ray crossed the face");
        PICK_EXPECT(same_float(hit.normal[0], 0.0f) && same_float(hit.normal[1], 0.0f)
                && same_float(hit.normal[2], -1.0f),
            "the interpolated normal is not the -Z face");
        PICK_EXPECT(hit.uv[0] >= 0.0f && hit.uv[0] <= 1.0f
                && hit.uv[1] >= 0.0f && hit.uv[1] <= 1.0f,
            "the interpolated uv left the texture");
        printf("mr_api_host: pick: centre hit node %u primitive %u triangle %u, "
            "t %.6f, barycentric %.6f/%.6f/%.6f, normal %.4f/%.4f/%.4f, "
            "uv %.4f/%.4f\n",
            hit.entity_index,
            hit.primitive,
            hit.triangle,
            hit.t,
            hit.barycentric[0],
            hit.barycentric[1],
            third,
            hit.normal[0],
            hit.normal[1],
            hit.normal[2],
            hit.uv[0],
            hit.uv[1]);

        /* A miss clears the record it was handed, so a host that reuses one
         * struct across clicks cannot read the previous hit. */
        ray.origin[0] = 3.0f;
        ray.origin[1] = 3.0f;
        PICK_OK("mr_query_ray", mr_query_ray(renderer, &ray, &hit));
        PICK_EXPECT(hit.hit == 0u, "the ray that goes wide still reported a hit");
        PICK_EXPECT(hit.entity_id == MR_ENTITY_ID_NONE
                && hit.entity_index == UINT32_MAX,
            "the miss left an entity behind instead of the sentinels");
        PICK_EXPECT(same_float(hit.t, 0.0f) && hit.triangle == 0u && hit.primitive == 0u
                && same_float(hit.position[2], 0.0f) && same_float(hit.normal[2], 0.0f)
                && same_float(hit.uv[0], 0.0f),
            "the miss left geometry answers behind instead of clearing them");
        printf("mr_api_host: pick: miss cleared entity, triangle, t and normal to (%.4f, "
            "%.4f, %.4f)\n",
            hit.normal[0],
            hit.normal[1],
            hit.normal[2]);
        ray.origin[0] = 0.0f;
        ray.origin[1] = 0.0f;
    }

    /* The list arithmetic: one node, so a capacity below one is the short array,
     * and the count-only call must not touch the storage it was not given. */
    memset(ids, 0xAA, sizeof(ids));
    list.capacity = 0u;
    list.entities = NULL;
    /* The count-only question is a legal call, and the answer that it is too
     * small for the array is the short-array verdict -- no reason text, because
     * nothing was refused about the arguments. */
    PICK_EXPECT(mr_query_box(renderer, &box, &list) == MR_ERR_OUT_OF_MEMORY,
        "a capacity of zero did not report the size needed");
    PICK_EXPECT(list.count == 1u, "the count-only call did not report the size needed");
    PICK_EXPECT(ids[0] == 0xAAAAAAAAAAAAAAAAull,
        "a capacity of zero wrote into the array anyway");
    list.capacity = 1u;
    list.entities = ids;
    PICK_OK("mr_query_box", mr_query_box(renderer, &box, &list));
    PICK_EXPECT(list.count == 1u && ids[0] == 0u, "the one-slot array did not get the node");
    box.center[0] = 5.0f;
    box.center[1] = 5.0f;
    box.center[2] = 5.0f;
    box.half_extent[0] = 0.5f;
    box.half_extent[1] = 0.5f;
    box.half_extent[2] = 0.5f;
    PICK_OK("mr_query_box", mr_query_box(renderer, &box, &list));
    PICK_EXPECT(list.count == 0u, "a box five units away still matched the cube");
    box.center[0] = 0.0f;
    box.center[1] = 0.0f;
    box.center[2] = 0.0f;
    box.half_extent[0] = 1.0f;
    box.half_extent[1] = 1.0f;
    box.half_extent[2] = 1.0f;

    /* The arguments the entries refuse rather than guess about. */
    ray.direction[2] = 0.0f;
    PICK_REFUSE_AS("mr_query_ray zero direction", mr_query_ray(renderer, &ray, &hit),
        MR_ERR_INVALID_ARGUMENT, "non-zero direction");
    ray.direction[2] = 1.0f;
    ray.origin[0] = NAN;
    PICK_REFUSE_AS("mr_query_ray non-finite origin", mr_query_ray(renderer, &ray, &hit),
        MR_ERR_INVALID_ARGUMENT, "finite components");
    ray.origin[0] = 0.0f;
    box.half_extent[0] = INFINITY;
    PICK_REFUSE_AS("mr_query_box non-finite box", mr_query_box(renderer, &box, &list),
        MR_ERR_INVALID_ARGUMENT, "finite components");
    box.half_extent[0] = 1.0f;
    list.size = MR_ENTITY_LIST_V0_SIZE - 4u;
    PICK_REFUSE("mr_query_box short list span", mr_query_box(renderer, &box, &list));
    list.size = MR_ENTITY_LIST_V0_SIZE;
    list.capacity = 4u;
    list.entities = NULL;
    PICK_REFUSE("mr_query_box no array", mr_query_box(renderer, &box, &list));
    list.entities = ids;

    /* The M7-03 write moves what both queries answer: the box because the pose
     * pass refits it, the ray because the query maps through the current world
     * transform. Two frames is what the dirty flag costs. */
    if (mr_entity_get_transform(renderer, 0u, &original) != MR_OK) {
        report("mr_entity_get_transform");
        return 1;
    }
    moved = original;
    moved.translation[1] += 100.0f;
    PICK_OK("mr_entity_set_transform", mr_entity_set_transform(renderer, 0u, &moved));
    if (!run_frames(renderer, 2, "pick")) {
        return 1;
    }
    PICK_OK("mr_query_box", mr_query_box(renderer, &box, &list));
    PICK_EXPECT(list.count == 0u, "the box at the origin still held the lifted cube");
    box.center[1] = 100.0f;
    PICK_OK("mr_query_box", mr_query_box(renderer, &box, &list));
    PICK_EXPECT(list.count == 1u && ids[0] == 0u,
        "the box where the cube moved to did not find it");
    box.center[1] = 0.0f;
    PICK_OK("mr_query_ray", mr_query_ray(renderer, &ray, &hit));
    PICK_EXPECT(hit.hit == 0u, "the ray still hit where the cube used to be");

    PICK_OK("mr_entity_set_transform", mr_entity_set_transform(renderer, 0u, &original));
    if (!run_frames(renderer, 2, "pick")) {
        return 1;
    }
    PICK_OK("mr_query_box", mr_query_box(renderer, &box, &list));
    PICK_EXPECT(list.count == 1u, "the restored cube did not come back into the box");
    PICK_OK("mr_query_ray", mr_query_ray(renderer, &ray, &hit));
    PICK_EXPECT(hit.hit == 1u && same_float(hit.t, 2.25f),
        "the restored surface did not answer the same t");
    printf("mr_api_host: pick: box and ray followed the move and came back, t %.6f\n",
        hit.t);

    /* The capture is of the restored scene, so the gate can compare it against
     * the picture the same host takes without the arm: queries draw nothing. */
    if (capture) {
        snprintf(movedCapture, sizeof(movedCapture), "%s.pick.bmp", capture);
        if (mr_capture(renderer, movedCapture) != MR_OK) {
            report("mr_capture (pick)");
            return 1;
        }
        printf("mr_api_host: pick: captured %s\n", movedCapture);
    }

    printf("mr_api_host: pick: declared %u of %u bytes, guards refused %d call(s)\n",
        declared,
        (uint32_t)sizeof(MrDesc),
        refusals);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: pick: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: pick: PASS\n");
    return 0;
}

#undef PICK_EXPECT
#undef PICK_REFUSE
#undef PICK_REFUSE_AS

#define LINES_EXPECT(condition, text) ARM_EXPECT("lines", condition, text)
#define LINES_REFUSE(entry, call) ARM_REFUSE("lines", entry, call, refusals)

/* The ceiling and the null array both answer MR_ERR_INVALID_ARGUMENT, so only
 * the reason text says which refusal actually answered -- and the order between
 * them is part of the contract this arm is checking. */
static int lines_refused(
    const char* entry,
    MrResult result,
    const char* needle,
    char* reason,
    uint32_t reasonSize)
{
    reason[0] = '\0';
    if (result != MR_ERR_INVALID_ARGUMENT) {
        fprintf(stderr, "mr_api_host: lines: %s answered %d, not an argument error\n",
            entry, result);
        return 0;
    }
    if (mr_get_last_error(reason, reasonSize) != MR_OK || reason[0] == '\0') {
        fprintf(stderr, "mr_api_host: lines: %s refused without leaving a reason\n", entry);
        return 0;
    }
    if (strstr(reason, needle) == NULL) {
        fprintf(stderr,
            "mr_api_host: lines: %s refused for \"%s\", not for \"%s\"\n",
            entry,
            reason,
            needle);
        return 0;
    }
    return 1;
}

#define LINES_REFUSE_AS(entry, call, needle)                     \
    do {                                                         \
        if (lines_refused(entry, call, needle, reason,           \
                (uint32_t)sizeof(reason))) {                     \
            ++refusals;                                          \
        } else {                                                 \
            ++failures;                                          \
        }                                                        \
    } while (0)

/* One endpoint, written field by field: the struct is two float4s and a
 * compound literal would hide which component carries what. */
static void lineVertex(
    MrLineVertex* vertex,
    float x,
    float y,
    float z,
    float red,
    float green,
    float blue)
{
    vertex->position[0] = x;
    vertex->position[1] = y;
    vertex->position[2] = z;
    vertex->position[3] = 1.0f;
    vertex->color[0] = red;
    vertex->color[1] = green;
    vertex->color[2] = blue;
    vertex->color[3] = 1.0f;
}

/* The host line-list arm (M11-05 E5). The shape is what an editor draws: a box
 * around the fixture and one line through its middle, in world units. The line
 * crosses the face the camera sees, so the only way it can appear whole over the
 * cube is the overlay pipeline ignoring depth -- which is the published promise.
 *
 * The colours are above 1.0 on purpose: the values reach the HDR target ahead of
 * tone mapping, which is what the published record says a host may write. */
static int lines(MrRenderer* renderer, const char* capture)
{
    MrLineVertex gizmo[11];
    MrLineVertex* overCap;
    char reason[256];
    char linesPath[512];
    char oddPath[512];
    char clearPath[512];
    char plainPath[512];
    int failures = 0;
    int refusals = 0;
    uint32_t index = 0u;

    /* A square in the XY plane, four lines, then the one through the middle.
     * The sizes come from the framing the library picks for this fixture: the
     * camera sits 2.78 units out at 60 degrees, which puts about 1.4 world units
     * between the centre and the top of the frame, so +/- 1.2 is the largest
     * square that stays whole on screen and +/- 1.9 the longest X line that does.
     * Both clear the cube's +/- 0.75, which is what makes the square read as a
     * selection box and the long line read as crossing in front of the face. */
    lineVertex(&gizmo[0], -1.2f, -1.2f, 0.0f, 2.0f, 0.0f, 0.0f);
    lineVertex(&gizmo[1], 1.2f, -1.2f, 0.0f, 2.0f, 0.0f, 0.0f);
    lineVertex(&gizmo[2], 1.2f, -1.2f, 0.0f, 2.0f, 1.0f, 0.0f);
    lineVertex(&gizmo[3], 1.2f, 1.2f, 0.0f, 2.0f, 1.0f, 0.0f);
    lineVertex(&gizmo[4], 1.2f, 1.2f, 0.0f, 0.0f, 2.0f, 1.0f);
    lineVertex(&gizmo[5], -1.2f, 1.2f, 0.0f, 0.0f, 2.0f, 1.0f);
    lineVertex(&gizmo[6], -1.2f, 1.2f, 0.0f, 0.0f, 2.0f, 1.0f);
    lineVertex(&gizmo[7], -1.2f, -1.2f, 0.0f, 0.0f, 2.0f, 1.0f);
    lineVertex(&gizmo[8], -1.9f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
    lineVertex(&gizmo[9], 1.9f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
    /* The dangling endpoint of the odd leg below: it must change nothing. */
    lineVertex(&gizmo[10], 0.0f, -3.0f, 0.0f, 1.0f, 0.0f, 0.0f);

    LINES_REFUSE("mr_overlay_set_lines", mr_overlay_set_lines(NULL, gizmo, 10u));
    LINES_REFUSE("mr_overlay_clear", mr_overlay_clear(NULL));
    LINES_REFUSE_AS("mr_overlay_set_lines null array",
        mr_overlay_set_lines(renderer, NULL, 2u),
        "vertices is null");

    /* One past the ceiling, refused on the count alone -- once with a real array
     * and once without, which is how the arm shows the ceiling answers before the
     * null-array check does. */
    LINES_REFUSE_AS("mr_overlay_set_lines over ceiling",
        mr_overlay_set_lines(renderer, gizmo, MR_OVERLAY_MAX_VERTICES + 1u),
        "MR_OVERLAY_MAX_VERTICES");
    LINES_REFUSE_AS("mr_overlay_set_lines over ceiling, null array",
        mr_overlay_set_lines(renderer, NULL, MR_OVERLAY_MAX_VERTICES + 1u),
        "MR_OVERLAY_MAX_VERTICES");

    /* The ceiling itself is the last count that is not refused. The array is the
     * host's own 32 MiB, and no frame runs between this and the clear below, so
     * the library copies the list and gives it back without ever uploading: the
     * leg pins the boundary, not the bandwidth. */
    overCap = (MrLineVertex*)malloc(sizeof(MrLineVertex) * MR_OVERLAY_MAX_VERTICES);
    if (!overCap) {
        fputs("mr_api_host: lines: the ceiling array could not be allocated\n", stderr);
        ++failures;
    } else {
        for (index = 0; index < MR_OVERLAY_MAX_VERTICES; ++index) {
            overCap[index] = gizmo[index % 10];
        }
        if (mr_overlay_set_lines(renderer, overCap, MR_OVERLAY_MAX_VERTICES) != MR_OK) {
            report("mr_overlay_set_lines at the ceiling");
            ++failures;
        }
        if (mr_overlay_clear(renderer) != MR_OK) {
            report("mr_overlay_clear after the ceiling");
            ++failures;
        }
        free(overCap);
    }

    /* A clear with no list is an OK, not a refusal, and a null array with zero
     * count is the documented form of the same thing. */
    if (mr_overlay_clear(renderer) != MR_OK) {
        report("mr_overlay_clear on an empty list");
        ++failures;
    }
    if (mr_overlay_set_lines(renderer, NULL, 0u) != MR_OK) {
        report("mr_overlay_set_lines with null and zero");
        ++failures;
    }

    if (!capture) {
        printf("mr_api_host: lines: no --capture, the draw legs were skipped\n");
        printf("mr_api_host: lines: guards refused %d call(s)\n", refusals);
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: lines: FAIL (%d problem(s))\n", failures);
            return 1;
        }
        printf("mr_api_host: lines: PASS\n");
        return 0;
    }

    snprintf(plainPath, sizeof(plainPath), "%s.lines-plain.bmp", capture);
    snprintf(linesPath, sizeof(linesPath), "%s.lines.bmp", capture);
    snprintf(oddPath, sizeof(oddPath), "%s.lines-odd.bmp", capture);
    snprintf(clearPath, sizeof(clearPath), "%s.lines-clear.bmp", capture);

    /* Four states, one frame apart, so the four pictures are the same camera:
     * nothing drawn, the gizmo, the gizmo plus a dangling endpoint, nothing
     * drawn again. The gate compares them with cmp: plain against clear is what
     * says a clear returns the frame to the state it was in, and the ten against
     * the eleven says a lone trailing vertex draws nothing. */
    if (mr_capture(renderer, plainPath) != MR_OK) {
        report("mr_capture (lines plain)");
        ++failures;
    }
    if (mr_overlay_set_lines(renderer, gizmo, 10u) != MR_OK) {
        report("mr_overlay_set_lines(10)");
        ++failures;
    }
    if (failures == 0 && !run_frames(renderer, 2, "lines")) {
        ++failures;
    }
    if (mr_capture(renderer, linesPath) != MR_OK) {
        report("mr_capture (lines)");
        ++failures;
    }
    if (mr_overlay_set_lines(renderer, gizmo, 11u) != MR_OK) {
        report("mr_overlay_set_lines(11)");
        ++failures;
    }
    if (failures == 0 && !run_frames(renderer, 2, "lines")) {
        ++failures;
    }
    if (mr_capture(renderer, oddPath) != MR_OK) {
        report("mr_capture (lines odd)");
        ++failures;
    }
    if (mr_overlay_clear(renderer) != MR_OK) {
        report("mr_overlay_clear after the draw legs");
        ++failures;
    }
    if (failures == 0 && !run_frames(renderer, 2, "lines")) {
        ++failures;
    }
    if (mr_capture(renderer, clearPath) != MR_OK) {
        report("mr_capture (lines clear)");
        ++failures;
    }

    printf("mr_api_host: lines: 5 line(s) drawn twice, guards refused %d call(s)\n",
        refusals);
    printf("mr_api_host: lines: captured %s, %s, %s, %s\n",
        plainPath, linesPath, oddPath, clearPath);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: lines: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: lines: PASS\n");
    return 0;
}

#undef LINES_EXPECT
#undef LINES_REFUSE
#undef LINES_REFUSE_AS

/* The main-camera pose arm (M12-01 batch E1). The gate's hard judgement is
 * byte-level: the capture after mr_reset_camera_view must equal the capture
 * taken before any override existed, and the override capture must differ from
 * both. Everything before that is the argument surface -- six refusals and one
 * normalized read-back. */
#define CAMERA_REFUSE(entry, call, want)                                      \
    do {                                                                      \
        const MrResult result_ = (call);                                      \
        if (result_ != MR_ERR_INVALID_ARGUMENT) {                             \
            fprintf(stderr, "mr_api_host: camera: %s answered %d, wanted %d\n", \
                (entry), (int)result_, (int)MR_ERR_INVALID_ARGUMENT);         \
            ++failures;                                                       \
        } else {                                                              \
            char text_[192];                                                  \
            if (mr_get_last_error(text_, (uint32_t)sizeof(text_)) == MR_OK && \
                strcmp(text_, (want)) != 0) {                                 \
                fprintf(stderr, "mr_api_host: camera: %s text \"%s\", wanted \"%s\"\n", \
                    (entry), text_, (want));                                  \
                ++failures;                                                   \
            } else {                                                          \
                ++refusals;                                                   \
            }                                                                 \
        }                                                                     \
    } while (0)

#define CAMERA_EXPECT(condition, message)                                     \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: camera: %s\n", (message));          \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static int sameView(const MrCameraView* first, const MrCameraView* second)
{
    int index;
    for (index = 0; index < 3; ++index) {
        if (first->position[index] != second->position[index]) {
            return 0;
        }
        if (first->target[index] != second->target[index]) {
            return 0;
        }
        if (first->up[index] != second->up[index]) {
            return 0;
        }
    }
    return 1;
}

static int camera_view(MrRenderer* renderer, const char* capture)
{
    MrCameraView baseline = MR_CAMERA_VIEW_INIT;
    MrCameraView written = MR_CAMERA_VIEW_INIT;
    MrCameraView readback = MR_CAMERA_VIEW_INIT;
    MrCameraView scaled = MR_CAMERA_VIEW_INIT;
    MrCameraView after = MR_CAMERA_VIEW_INIT;
    MrCameraView empty = MR_CAMERA_VIEW_INIT;
    MrCameraView parallel = MR_CAMERA_VIEW_INIT;
    MrCameraView nonFinite = MR_CAMERA_VIEW_INIT;
    MrCameraView closed = MR_CAMERA_VIEW_INIT;
    char basePath[512];
    char movedPath[512];
    char resetPath[512];
    int failures = 0;
    int refusals = 0;

    CAMERA_REFUSE("mr_set_camera_view",
        mr_set_camera_view(NULL, &written), "mr_set_camera_view: renderer is null.");
    CAMERA_REFUSE("mr_get_camera_view",
        mr_get_camera_view(NULL, &readback), "mr_get_camera_view: renderer is null.");
    CAMERA_REFUSE("mr_reset_camera_view",
        mr_reset_camera_view(NULL), "mr_reset_camera_view: renderer is null.");

    if (mr_get_camera_view(renderer, &baseline) != MR_OK) {
        report("mr_get_camera_view (baseline)");
        return 1;
    }
    CAMERA_EXPECT(baseline.up[0] == 0.0f && baseline.up[1] == 1.0f &&
            baseline.up[2] == 0.0f, "the convenience camera's up is not world-up");
    CAMERA_EXPECT(baseline.position[0] != 0.0f || baseline.position[1] != 0.0f ||
            baseline.position[2] != 0.0f, "the convenience camera sits at the origin");

    written.position[0] = 3.0f;
    written.position[1] = 2.0f;
    written.position[2] = 3.0f;
    written.target[0] = 0.0f;
    written.target[1] = 0.0f;
    written.target[2] = 0.0f;
    written.up[0] = 0.0f;
    written.up[1] = 1.0f;
    written.up[2] = 0.0f;
    if (mr_set_camera_view(renderer, &written) != MR_OK) {
        report("mr_set_camera_view");
        return 1;
    }
    if (mr_get_camera_view(renderer, &readback) != MR_OK ||
        !sameView(&readback, &written)) {
        CAMERA_EXPECT(0, "the pose did not round trip");
    } else {
        printf("mr_api_host: camera: eye %.3f %.3f %.3f, target %.3f %.3f %.3f\n",
            (double)readback.position[0], (double)readback.position[1],
            (double)readback.position[2], (double)readback.target[0],
            (double)readback.target[1], (double)readback.target[2]);
    }

    /* A scaled up is normalized on the way in. */
    scaled = written;
    scaled.up[1] = 7.0f;
    if (mr_set_camera_view(renderer, &scaled) != MR_OK) {
        CAMERA_EXPECT(0, "the scaled-up write was refused");
    } else if (mr_get_camera_view(renderer, &after) != MR_OK ||
        after.up[1] != 1.0f || after.up[0] != 0.0f || after.up[2] != 0.0f) {
        CAMERA_EXPECT(0, "the stored up is not the unit vector");
    }

    empty = written;
    empty.up[0] = 0.0f;
    empty.up[1] = 0.0f;
    empty.up[2] = 0.0f;
    CAMERA_REFUSE("mr_set_camera_view", mr_set_camera_view(renderer, &empty),
        "mr_set_camera_view: up has zero length.");
    parallel = written;
    parallel.target[0] = 3.0f;
    parallel.target[1] = 2.0f;
    parallel.target[2] = 3.0f;
    CAMERA_REFUSE("mr_set_camera_view", mr_set_camera_view(renderer, &parallel),
        "mr_set_camera_view: target coincides with position.");
    closed = written;
    closed.up[0] = 0.0f;
    closed.up[1] = 0.0f;
    closed.up[2] = 1.0f;
    closed.position[0] = 0.0f;
    closed.position[1] = 0.0f;
    closed.position[2] = 3.0f;
    closed.target[0] = 0.0f;
    closed.target[1] = 0.0f;
    closed.target[2] = 0.0f;
    CAMERA_REFUSE("mr_set_camera_view", mr_set_camera_view(renderer, &closed),
        "mr_set_camera_view: up is parallel to the view direction.");
    nonFinite = written;
    nonFinite.position[0] = nanf("");
    CAMERA_REFUSE("mr_set_camera_view", mr_set_camera_view(renderer, &nonFinite),
        "mr_set_camera_view: position has a non-finite component.");

    /* A refused write stores nothing: the pose is still the override above. */
    if (mr_get_camera_view(renderer, &after) != MR_OK ||
        after.position[0] != 3.0f || after.position[1] != 2.0f ||
        after.position[2] != 3.0f) {
        CAMERA_EXPECT(0, "a refused write moved the stored pose");
    }

    if (!capture) {
        printf("mr_api_host: camera: no --capture, the draw legs were skipped\n");
        printf("mr_api_host: camera: guards refused %d call(s)\n", refusals);
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: camera: FAIL (%d problem(s))\n", failures);
            return 1;
        }
        printf("mr_api_host: camera: PASS\n");
        return 0;
    }

    /* The baseline is taken after clearing the override, so the three pictures
     * share one convenience pose. */
    if (mr_reset_camera_view(renderer) != MR_OK) {
        report("mr_reset_camera_view (baseline)");
        ++failures;
    }
    if (mr_get_camera_view(renderer, &baseline) != MR_OK) {
        CAMERA_EXPECT(0, "the reset baseline could not be read");
    }
    snprintf(basePath, sizeof(basePath), "%s.camera-base.bmp", capture);
    snprintf(movedPath, sizeof(movedPath), "%s.camera-moved.bmp", capture);
    snprintf(resetPath, sizeof(resetPath), "%s.camera-reset.bmp", capture);

    if (!run_frames(renderer, 2, "camera")) {
        return 1;
    }
    if (mr_capture(renderer, basePath) != MR_OK) {
        report("mr_capture (camera base)");
        ++failures;
    }
    if (mr_set_camera_view(renderer, &written) != MR_OK) {
        report("mr_set_camera_view (drawing)");
        ++failures;
    }
    if (!run_frames(renderer, 2, "camera")) {
        return 1;
    }
    if (mr_capture(renderer, movedPath) != MR_OK) {
        report("mr_capture (camera moved)");
        ++failures;
    }
    if (mr_reset_camera_view(renderer) != MR_OK) {
        report("mr_reset_camera_view (drawing)");
        ++failures;
    }
    if (!run_frames(renderer, 2, "camera")) {
        return 1;
    }
    if (mr_capture(renderer, resetPath) != MR_OK) {
        report("mr_capture (camera reset)");
        ++failures;
    }
    if (mr_get_camera_view(renderer, &after) != MR_OK ||
        !sameView(&after, &baseline)) {
        CAMERA_EXPECT(0, "the reset did not restore the convenience pose");
    }
    printf("mr_api_host: camera: baseline, override and reset captured\n");
    printf("mr_api_host: camera: guards refused %d call(s)\n", refusals);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: camera: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: camera: PASS\n");
    return 0;
}

/* The visibility arm (M12-02 batch E2). pbr_showcase.glb carries a parent with no
 * mesh and a child with one, so the inheritance claim is measured by hiding the
 * parent alone and reading the child back. The counting claim -- a hidden
 * primitive is neither visible nor culled -- is read off mr_scene_stats and
 * mr_scene_primitive_count, not inferred from the picture. */
#define VISIBILITY_EXPECT(condition, message)                                 \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: visibility: %s\n", (message));      \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static int visibility_arm(MrRenderer* renderer, const char* capture)
{
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    char basePath[512];
    char hiddenPath[512];
    char restoredPath[512];
    char name[128];
    uint32_t nodes = 0u;
    uint32_t primitives = 0u;
    uint32_t visible = 7u;
    uint32_t baselineVisible = 0u;
    uint32_t hiddenVisible = 0u;
    uint32_t hiddenCulled = 0u;
    int parent = -1;
    int child = -1;
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    uint32_t entity = 0u;

    /* The arm reads the scene, so it waits for the loader rather than trusting
     * the frame count the caller passed. */
    if (!wait_for_scene(renderer, "visibility", &waited)) {
        return 1;
    }
    if (mr_scene_node_count(renderer, &nodes) != MR_OK ||
        mr_scene_primitive_count(renderer, &primitives) != MR_OK) {
        report("visibility: the scene counts");
        return 1;
    }
    for (entity = 0u; entity < nodes; ++entity) {
        name[0] = '\0';
        if (mr_scene_node_name(renderer, entity, name, (uint32_t)sizeof(name)) != MR_OK) {
            continue;
        }
        if (strcmp(name, "Textured parent") == 0) {
            parent = (int)entity;
        } else if (strcmp(name, "Textured child") == 0) {
            child = (int)entity;
        }
    }
    VISIBILITY_EXPECT(parent >= 0 && child >= 0,
        "the fixture lost its Textured parent / child pair");
    if (parent < 0 || child < 0) {
        return failures;
    }

    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, (uint32_t)parent, &visible) == MR_OK &&
            visible == 1u, "the parent does not start visible");
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, (uint32_t)child, &visible) == MR_OK &&
            visible == 1u, "the child does not start visible");

    /* Four refusals: past the table once per entry, plus the null out pointer. */
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, nodes, 0u) ==
            MR_ERR_INVALID_ARGUMENT, "a write past the table was accepted");
    ++refusals;
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, nodes, &visible) ==
            MR_ERR_INVALID_ARGUMENT, "a read past the table was accepted");
    ++refusals;
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, 0u, NULL) ==
            MR_ERR_INVALID_ARGUMENT, "a read with no out pointer was accepted");
    ++refusals;

    if (!run_frames(renderer, 2, "visibility")) {
        return 1;
    }
    VISIBILITY_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the baseline stats failed");
    baselineVisible = stats.visible_primitives;
    VISIBILITY_EXPECT(baselineVisible > 0u, "the baseline frame drew no primitive");

    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)parent, 0u) == MR_OK,
        "hiding the parent failed");
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, (uint32_t)parent, &visible) == MR_OK &&
            visible == 0u, "the parent still reads visible");
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, (uint32_t)child, &visible) == MR_OK &&
            visible == 0u, "the child did not inherit the hidden parent");
    if (!run_frames(renderer, 2, "visibility")) {
        return 1;
    }
    VISIBILITY_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the hidden stats failed");
    hiddenVisible = stats.visible_primitives;
    hiddenCulled = stats.culled_primitives;
    VISIBILITY_EXPECT(hiddenVisible < baselineVisible, "hiding moved no primitive");
    VISIBILITY_EXPECT(hiddenVisible + hiddenCulled < primitives,
        "a hidden primitive was counted as culled");
    printf("mr_api_host: visibility: parent %d, child %d, visible %u -> %u, "
        "culled %u of %u\n",
        parent, child, (unsigned)baselineVisible, (unsigned)hiddenVisible,
        (unsigned)hiddenCulled, (unsigned)primitives);

    /* The child's own switch survives the parent being shown again. */
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)child, 0u) == MR_OK,
        "hiding the child failed");
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)parent, 1u) == MR_OK,
        "showing the parent failed");
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, (uint32_t)child, &visible) == MR_OK &&
            visible == 0u, "showing the parent overrode the child's own flag");
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)child, 1u) == MR_OK,
        "showing the child failed");
    VISIBILITY_EXPECT(mr_entity_get_visible(renderer, (uint32_t)child, &visible) == MR_OK &&
            visible == 1u, "the child stayed hidden after both flags were 1");
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)parent, 9u) == MR_OK &&
            mr_entity_get_visible(renderer, (uint32_t)parent, &visible) == MR_OK &&
            visible == 1u, "a non-zero flag did not read back as visible");

    if (!capture) {
        printf("mr_api_host: visibility: no --capture, the draw legs were skipped\n");
        printf("mr_api_host: visibility: guards refused %d call(s)\n", refusals);
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: visibility: FAIL (%d problem(s))\n", failures);
            return 1;
        }
        printf("mr_api_host: visibility: PASS\n");
        return 0;
    }

    snprintf(basePath, sizeof(basePath), "%s.visibility-base.bmp", capture);
    snprintf(hiddenPath, sizeof(hiddenPath), "%s.visibility-hidden.bmp", capture);
    snprintf(restoredPath, sizeof(restoredPath), "%s.visibility-restored.bmp", capture);

    if (!run_frames(renderer, 2, "visibility")) {
        return 1;
    }
    if (mr_capture(renderer, basePath) != MR_OK) {
        report("mr_capture (visibility base)");
        ++failures;
    }
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)parent, 0u) == MR_OK,
        "hiding the parent for the capture failed");
    if (!run_frames(renderer, 2, "visibility")) {
        return 1;
    }
    if (mr_capture(renderer, hiddenPath) != MR_OK) {
        report("mr_capture (visibility hidden)");
        ++failures;
    }
    VISIBILITY_EXPECT(mr_entity_set_visible(renderer, (uint32_t)parent, 1u) == MR_OK,
        "restoring the parent failed");
    if (!run_frames(renderer, 2, "visibility")) {
        return 1;
    }
    if (mr_capture(renderer, restoredPath) != MR_OK) {
        report("mr_capture (visibility restored)");
        ++failures;
    }
    printf("mr_api_host: visibility: baseline, hidden and restored captured\n");
    printf("mr_api_host: visibility: guards refused %d call(s)\n", refusals);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: visibility: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: visibility: PASS\n");
    return 0;
}

/* The not-in-scene leg of M12-02 E2. pbr_showcase has every node in the selected
 * scene, so the gap case needs a fixture that keeps unreferenced nodes:
 * lod_showcase.glb has 37 nodes and 13 in the selected scene. The arm finds a
 * row the library calls "not part of the scene" through the oldest rejecting
 * entry, then proves both visibility entries refuse it with their own sentence
 * and that a refused read leaves the output where the caller put it. */
#define GAPS_EXPECT(condition, message)                                       \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: visibility-gaps: %s\n", (message)); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static int visibility_gaps(MrRenderer* renderer)
{
    MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
    char message[256];
    uint32_t count = 0u;
    uint32_t entity = 0u;
    uint32_t inScene = 0u;
    uint32_t gap = 0u;
    uint32_t visible = 7u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    if (!wait_for_scene(renderer, "visibility-gaps", &waited)) {
        return 1;
    }
    if (mr_entity_count(renderer, &count) != MR_OK || count == 0u) {
        report("visibility-gaps: mr_entity_count");
        return 1;
    }
    gap = count;
    inScene = count;
    for (entity = 0u; entity < count; ++entity) {
        if (mr_entity_get_transform(renderer, entity, &transform) == MR_OK) {
            if (inScene == count) {
                inScene = entity;
            }
            continue;
        }
        if (gap == count &&
            mr_get_last_error(message, (uint32_t)sizeof(message)) == MR_OK &&
            strcmp(message,
                "mr_entity_get_transform: entity is not part of the scene.") == 0) {
            /* The arm needs one row of each kind, so the first gap ends the scan;
               every further gap would only repeat the same rejection line. */
            gap = entity;
            break;
        }
    }
    GAPS_EXPECT(gap < count, "the fixture has no node outside the selected scene");
    GAPS_EXPECT(inScene < count, "the fixture has no node inside the selected scene");
    if (gap >= count || inScene >= count) {
        return failures;
    }

    MrResult result = mr_entity_set_visible(renderer, gap, 0u);
    MrResult copied = mr_get_last_error(message, (uint32_t)sizeof(message));
    if (result == MR_ERR_INVALID_ARGUMENT && copied == MR_OK &&
        strcmp(message,
            "mr_entity_set_visible: entity is not part of the scene.") == 0) {
        ++refusals;
    } else {
        fprintf(stderr,
            "mr_api_host: visibility-gaps: a write to node %u answered %d / %d '%s'\n",
            (unsigned)gap, result, copied, message);
        ++failures;
    }
    visible = 7u;
    result = mr_entity_get_visible(renderer, gap, &visible);
    copied = mr_get_last_error(message, (uint32_t)sizeof(message));
    if (result == MR_ERR_INVALID_ARGUMENT && copied == MR_OK &&
        strcmp(message,
            "mr_entity_get_visible: entity is not part of the scene.") == 0 &&
        visible == 7u) {
        ++refusals;
    } else {
        fprintf(stderr,
            "mr_api_host: visibility-gaps: a read of node %u answered %d / %d '%s', visible %u\n",
            (unsigned)gap, result, copied, message, (unsigned)visible);
        ++failures;
    }
    /* The refusal is about the row, not the asset: an in-scene row still answers. */
    GAPS_EXPECT(mr_entity_get_visible(renderer, inScene, &visible) == MR_OK &&
            visible == 1u, "an in-scene node did not read back visible");
    printf("mr_api_host: visibility-gaps: gap %u of %u, in-scene %u, output untouched\n",
        (unsigned)gap, (unsigned)count, (unsigned)inScene);
    printf("mr_api_host: visibility-gaps: guards refused %d call(s)\n", refusals);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: visibility-gaps: FAIL (%d problem(s))\n", failures);
        return failures;
    }
    printf("mr_api_host: visibility-gaps: PASS\n");
    return 0;
}

/* Runtime scene-structure edits (M17-01). minimal_cube is the fixture: one
 * node, one primitive. The arm adds an empty grouping node, duplicates the
 * cube beside it, moves the copy under the group, translates the group, then
 * removes the copy and the group. Counters prove the table grew without
 * compacting, the copy drew, and the removed frame came back to the baseline;
 * the gate compares the four BMPs byte for byte. */
#define STRUCTURE_EXPECT(condition, message)                                  \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: structure: %s\n", (message));       \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static int structure_arm(MrRenderer* renderer, const char* capture)
{
    MrEntityTransform offset = MR_ENTITY_TRANSFORM_INIT;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    MrNodeInfo info = MR_NODE_INFO_INIT;
    char baseCapture[512];
    char duplicateCapture[512];
    char shiftedCapture[512];
    char removedCapture[512];
    uint64_t generation0 = 0u;
    uint64_t generation1 = 0u;
    uint32_t count0 = 0u;
    uint32_t count1 = 0u;
    uint32_t baselineVisible = 0u;
    uint32_t duplicateVisible = 0u;
    uint32_t removedVisible = 0u;
    uint32_t group = MR_ENTITY_INDEX_NONE;
    uint32_t duplicate = MR_ENTITY_INDEX_NONE;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    if (!wait_for_scene(renderer, "structure", &waited)) {
        return 1;
    }
    if (mr_entity_count(renderer, &count0) != MR_OK ||
        mr_world_generation(renderer, &generation0) != MR_OK) {
        report("structure: the scene counts");
        return 1;
    }
    STRUCTURE_EXPECT(count0 == 1u, "minimal_cube should hold exactly one node");
    if (!run_frames(renderer, 2, "structure")) {
        return 1;
    }
    if (mr_scene_stats(renderer, &stats) != MR_OK) {
        report("structure: the baseline stats");
        return 1;
    }
    baselineVisible = stats.visible_primitives;
    STRUCTURE_EXPECT(baselineVisible > 0u, "the baseline frame drew no primitive");

    if (capture) {
        snprintf(baseCapture, sizeof(baseCapture), "%s.structure.base.bmp", capture);
        if (mr_capture(renderer, baseCapture) != MR_OK) {
            report("mr_capture (structure base)");
            return 1;
        }
    }

    STRUCTURE_EXPECT(mr_entity_add(renderer, MR_ENTITY_INDEX_NONE, NULL) ==
            MR_ERR_INVALID_ARGUMENT, "an add with no out pointer was accepted");
    ++refusals;
    STRUCTURE_EXPECT(mr_entity_duplicate(renderer, 0u, NULL) ==
            MR_ERR_INVALID_ARGUMENT, "a duplicate with no out pointer was accepted");
    ++refusals;
    STRUCTURE_EXPECT(mr_entity_add(renderer, count0, &group) ==
            MR_ERR_INVALID_ARGUMENT, "an add past the table was accepted");
    ++refusals;
    STRUCTURE_EXPECT(mr_entity_remove(renderer, count0) ==
            MR_ERR_INVALID_ARGUMENT, "a remove past the table was accepted");
    ++refusals;
    STRUCTURE_EXPECT(mr_entity_reparent(renderer, 0u, 0u) ==
            MR_ERR_INVALID_ARGUMENT, "reparenting a node under itself was accepted");
    ++refusals;

    STRUCTURE_EXPECT(mr_entity_add(renderer, MR_ENTITY_INDEX_NONE, &group) == MR_OK,
        "the grouping node was refused");
    STRUCTURE_EXPECT(mr_entity_duplicate(renderer, 0u, &duplicate) == MR_OK,
        "the cube duplicate was refused");
    offset.translation[0] = 2.0f;
    STRUCTURE_EXPECT(mr_entity_set_transform(renderer, duplicate, &offset) == MR_OK,
        "moving the duplicate was refused");
    if (!run_frames(renderer, 2, "structure")) {
        return 1;
    }
    if (mr_scene_stats(renderer, &stats) != MR_OK) {
        report("structure: the duplicate stats");
        return 1;
    }
    duplicateVisible = stats.visible_primitives;
    STRUCTURE_EXPECT(duplicateVisible > baselineVisible,
        "the duplicate did not add a visible primitive");
    if (capture) {
        snprintf(duplicateCapture, sizeof(duplicateCapture),
            "%s.structure.duplicate.bmp", capture);
        if (mr_capture(renderer, duplicateCapture) != MR_OK) {
            report("mr_capture (structure duplicate)");
            return 1;
        }
    }

    STRUCTURE_EXPECT(mr_entity_reparent(renderer, duplicate, group) == MR_OK,
        "reparenting the duplicate was refused");
    info.size = (uint32_t)sizeof(info);
    STRUCTURE_EXPECT(mr_scene_node_info(renderer, duplicate, &info) == MR_OK &&
            info.parent == group, "the parent read-back did not follow");
    offset = (MrEntityTransform)MR_ENTITY_TRANSFORM_INIT;
    offset.translation[0] = 1.5f;
    STRUCTURE_EXPECT(mr_entity_set_transform(renderer, group, &offset) == MR_OK,
        "moving the group was refused");
    if (!run_frames(renderer, 2, "structure")) {
        return 1;
    }
    if (capture) {
        snprintf(shiftedCapture, sizeof(shiftedCapture),
            "%s.structure.shifted.bmp", capture);
        if (mr_capture(renderer, shiftedCapture) != MR_OK) {
            report("mr_capture (structure shifted)");
            return 1;
        }
    }

    STRUCTURE_EXPECT(mr_entity_remove(renderer, duplicate) == MR_OK,
        "removing the duplicate was refused");
    STRUCTURE_EXPECT(mr_entity_remove(renderer, group) == MR_OK,
        "removing the group was refused");
    if (!run_frames(renderer, 2, "structure")) {
        return 1;
    }
    if (mr_scene_stats(renderer, &stats) != MR_OK ||
        mr_entity_count(renderer, &count1) != MR_OK ||
        mr_world_generation(renderer, &generation1) != MR_OK) {
        report("structure: the restored counts");
        return 1;
    }
    removedVisible = stats.visible_primitives;
    STRUCTURE_EXPECT(removedVisible == baselineVisible,
        "the removed frame did not come back to the baseline");
    STRUCTURE_EXPECT(count1 == count0 + 2u, "the removals compacted the node table");
    STRUCTURE_EXPECT(generation1 == generation0,
        "a structural edit moved the world generation");
    info.size = (uint32_t)sizeof(info);
    STRUCTURE_EXPECT(mr_scene_node_info(renderer, duplicate, &info) == MR_OK &&
            (info.flags & 1u) == 0u, "the removed node is still in the scene");
    if (capture) {
        snprintf(removedCapture, sizeof(removedCapture),
            "%s.structure.removed.bmp", capture);
        if (mr_capture(renderer, removedCapture) != MR_OK) {
            report("mr_capture (structure removed)");
            return 1;
        }
    }
    printf("mr_api_host: structure: nodes %u -> %u, visible %u -> %u -> %u, "
        "generation %llu, guards refused %d call(s)\n",
        (unsigned)count0, (unsigned)count1, (unsigned)baselineVisible,
        (unsigned)duplicateVisible, (unsigned)removedVisible,
        (unsigned long long)generation1, refusals);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: structure: FAIL (%d problem(s))\n", failures);
        return failures;
    }
    printf("mr_api_host: structure: PASS\n");
    return 0;
}
/* The imported-light arm (M12-03 batch E3). lights_showcase.glb is the fixture:
 * four lights in import order (directional key, two points, one spot) on nodes
 * 10..13. The arm reads the whole table, refuses every boundary the header
 * names, and then judges the write path in pixels and counters -- a point
 * light's intensity, the key light's color and intensity, and a range that
 * moves a light between pools. Mode 1 forces Forward+ on before the first frame
 * so the pooled re-selection is observable; mode 2 turns the imported lights off
 * and proves the write still stores and reads back without moving a pixel. */
#define LIGHTS_EXPECT(condition, message)                                     \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: lights: %s\n", (message));          \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

#define LIGHTS_REFUSE(entry, call, want)                                      \
    do {                                                                      \
        const MrResult result_ = (call);                                      \
        if (result_ != MR_ERR_INVALID_ARGUMENT) {                             \
            fprintf(stderr, "mr_api_host: lights: %s answered %d, wanted %d\n", \
                (entry), (int)result_, (int)MR_ERR_INVALID_ARGUMENT);         \
            ++failures;                                                       \
        } else {                                                              \
            char text_[192];                                                  \
            if (mr_get_last_error(text_, (uint32_t)sizeof(text_)) == MR_OK && \
                strcmp(text_, (want)) != 0) {                                 \
                fprintf(stderr, "mr_api_host: lights: %s text \"%s\", wanted \"%s\"\n", \
                    (entry), text_, (want));                                  \
                ++failures;                                                   \
            } else {                                                          \
                ++refusals;                                                   \
            }                                                                 \
        }                                                                     \
    } while (0)

static int sameLight(const MrLightParams* first, const MrLightParams* second)
{
    int index;
    if (first->type != second->type || first->node_index != second->node_index) {
        return 0;
    }
    for (index = 0; index < 3; ++index) {
        if (!same_float(first->color[index], second->color[index])) {
            return 0;
        }
    }
    return same_float(first->intensity, second->intensity) &&
        same_float(first->range, second->range) &&
        same_float(first->inner_cone_cos, second->inner_cone_cos) &&
        same_float(first->outer_cone_cos, second->outer_cone_cos);
}

static int lights_take(MrRenderer* renderer, uint32_t index, MrLightParams* out)
{
    memset(out, 0, sizeof(*out));
    out->size = (uint32_t)sizeof(MrLightParams);
    if (mr_light_get_params(renderer, index, out) != MR_OK) {
        report("mr_light_get_params");
        return 0;
    }
    return 1;
}

static int lights_write(MrRenderer* renderer, uint32_t index,
    const MrLightParams* params, const char* stage)
{
    if (mr_light_set_params(renderer, index, params) != MR_OK) {
        report(stage);
        return 0;
    }
    return 1;
}

static int lights_arm(MrRenderer* renderer, int mode, const char* capture)
{
    MrLightParams light[4];
    MrLightParams before = MR_LIGHT_PARAMS_INIT;
    MrLightParams written = MR_LIGHT_PARAMS_INIT;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    char path[512];
    uint32_t count = 0u;
    uint32_t index;
    uint32_t baselineShadow = 0u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;

    if (!wait_for_scene(renderer, "lights", &waited)) {
        return 1;
    }
    if (mr_light_count(renderer, &count) != MR_OK) {
        report("mr_light_count");
        return 1;
    }
    LIGHTS_EXPECT(count == 4u, "the fixture lost its four lights");
    if (count != 4u) {
        return failures;
    }
    for (index = 0u; index < count; ++index) {
        if (!lights_take(renderer, index, &light[index])) {
            return 1;
        }
    }
    /* The fixture table, read off assets/models/lights_showcase.glb. */
    LIGHTS_EXPECT(light[0].type == 0u && light[1].type == 1u &&
            light[2].type == 1u && light[3].type == 2u,
        "the fixture's light types moved");
    LIGHTS_EXPECT(light[0].node_index == 10 && light[1].node_index == 11 &&
            light[2].node_index == 12 && light[3].node_index == 13,
        "the fixture's light nodes moved");
    LIGHTS_EXPECT(same_float(light[0].intensity, 1.4f) &&
            same_float(light[1].intensity, 26.0f) &&
            same_float(light[2].intensity, 26.0f) &&
            same_float(light[3].intensity, 80.0f),
        "the fixture's intensities moved");
    LIGHTS_EXPECT(same_float(light[1].range, 8.0f) &&
            same_float(light[2].range, 8.0f) &&
            same_float(light[3].range, 12.0f),
        "the fixture's ranges moved");
    LIGHTS_EXPECT(same_float(light[3].inner_cone_cos, cosf(0.28f)) &&
            same_float(light[3].outer_cone_cos, cosf(0.46f)),
        "the fixture's spot cone moved");

    if (mode == 1) {
        /* Forward+ forced on: the range write must move the point light from
         * the clustered pool to the global one while the activation word stays
         * "on". The gate reads the three Forward+ lines this produces. */
        written = light[1];
        written.range = 0.0f;
        if (!lights_write(renderer, 1u, &written, "forcing the pooled write")) {
            return 1;
        }
        if (!run_frames(renderer, 2, "lights")) {
            return 1;
        }
        if (!lights_take(renderer, 1u, &before) ||
            !same_float(before.range, 0.0f)) {
            LIGHTS_EXPECT(0, "the zero range did not read back");
        }
        written.range = 8.0f;
        if (!lights_write(renderer, 1u, &written, "restoring the pooled range")) {
            return 1;
        }
        if (!run_frames(renderer, 2, "lights")) {
            return 1;
        }
        printf("mr_api_host: lights: forced Forward+, range moved the point light and the activation held\n");
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: lights: FAIL (%d problem(s))\n", failures);
            return failures;
        }
        printf("mr_api_host: lights: PASS\n");
        return 0;
    }

    if (mode == 2) {
        /* Imported lights off: the write stores and reads back, the frame does
         * not consume it. */
        if (!run_frames(renderer, 2, "lights")) {
            return 1;
        }
        if (!capture) {
            printf("mr_api_host: lights: no --capture, the disabled draw leg was skipped\n");
            printf("mr_api_host: lights: PASS\n");
            return 0;
        }
        snprintf(path, sizeof(path), "%s.lights-disabled-base.bmp", capture);
        if (mr_capture(renderer, path) != MR_OK) {
            report("mr_capture (lights disabled base)");
            return 1;
        }
        written = light[1];
        written.intensity = 0.0f;
        if (!lights_write(renderer, 1u, &written, "writing a disabled light")) {
            return 1;
        }
        if (!run_frames(renderer, 2, "lights")) {
            return 1;
        }
        if (!lights_take(renderer, 1u, &before)) {
            return 1;
        }
        LIGHTS_EXPECT(same_float(before.intensity, 0.0f),
            "a disabled light did not read back the write");
        snprintf(path, sizeof(path), "%s.lights-disabled-write.bmp", capture);
        if (mr_capture(renderer, path) != MR_OK) {
            report("mr_capture (lights disabled write)");
            return 1;
        }
        written.intensity = 26.0f;
        if (!lights_write(renderer, 1u, &written, "restoring a disabled light")) {
            return 1;
        }
        if (!run_frames(renderer, 2, "lights")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.lights-disabled-restored.bmp", capture);
        if (mr_capture(renderer, path) != MR_OK) {
            report("mr_capture (lights disabled restored)");
            return 1;
        }
        printf("mr_api_host: lights: disabled writes stored and read back\n");
        printf("mr_api_host: lights: PASS\n");
        return failures;
    }

    /* The argument surface. The reads land in locals, the writes are refused
     * before they touch the scene, and the compare below proves nothing
     * half-landed. */
    LIGHTS_REFUSE("mr_light_get_params past the table",
        mr_light_get_params(renderer, count, &before),
        "mr_light_get_params: light is at or past the light table size.");
    LIGHTS_REFUSE("mr_light_set_params past the table",
        mr_light_set_params(renderer, count, &light[1]),
        "mr_light_set_params: light is at or past the light table size.");
    LIGHTS_REFUSE("mr_light_get_params null params",
        mr_light_get_params(renderer, 0u, NULL),
        "mr_light_get_params: params is null.");
    LIGHTS_REFUSE("mr_light_set_params null params",
        mr_light_set_params(renderer, 0u, NULL),
        "mr_light_set_params: params is null.");

    written = light[0];
    written.type = 1u;
    LIGHTS_REFUSE("mr_light_set_params type", mr_light_set_params(renderer, 0u, &written),
        "mr_light_set_params: type does not match the imported light.");
    written = light[0];
    written.node_index += 1;
    LIGHTS_REFUSE("mr_light_set_params node", mr_light_set_params(renderer, 0u, &written),
        "mr_light_set_params: node_index does not match the imported light.");
    written = light[0];
    written.color[0] = nanf("");
    LIGHTS_REFUSE("mr_light_set_params color finite",
        mr_light_set_params(renderer, 0u, &written),
        "mr_light_set_params: color has a non-finite component.");
    written = light[0];
    written.color[2] = -0.25f;
    LIGHTS_REFUSE("mr_light_set_params color negative",
        mr_light_set_params(renderer, 0u, &written),
        "mr_light_set_params: color has a negative component.");
    written = light[0];
    written.intensity = nanf("");
    LIGHTS_REFUSE("mr_light_set_params intensity finite",
        mr_light_set_params(renderer, 0u, &written),
        "mr_light_set_params: intensity has a non-finite component.");
    written = light[0];
    written.intensity = -1.0f;
    LIGHTS_REFUSE("mr_light_set_params intensity negative",
        mr_light_set_params(renderer, 0u, &written),
        "mr_light_set_params: intensity is negative.");
    written = light[1];
    written.range = nanf("");
    LIGHTS_REFUSE("mr_light_set_params range finite",
        mr_light_set_params(renderer, 1u, &written),
        "mr_light_set_params: range has a non-finite component.");
    written = light[1];
    written.range = -1.0f;
    LIGHTS_REFUSE("mr_light_set_params range negative",
        mr_light_set_params(renderer, 1u, &written),
        "mr_light_set_params: range is negative.");
    written = light[3];
    written.outer_cone_cos = 1.5f;
    LIGHTS_REFUSE("mr_light_set_params outer cone range",
        mr_light_set_params(renderer, 3u, &written),
        "mr_light_set_params: outer_cone_cos is outside [0, 1].");
    written = light[3];
    written.inner_cone_cos = -0.1f;
    LIGHTS_REFUSE("mr_light_set_params inner cone range",
        mr_light_set_params(renderer, 3u, &written),
        "mr_light_set_params: inner_cone_cos is outside [0, 1].");
    written = light[3];
    written.inner_cone_cos = 0.5f;
    written.outer_cone_cos = 0.75f;
    LIGHTS_REFUSE("mr_light_set_params cone order",
        mr_light_set_params(renderer, 3u, &written),
        "mr_light_set_params: inner_cone_cos is below outer_cone_cos.");

    if (!lights_take(renderer, 1u, &before)) {
        return 1;
    }
    LIGHTS_EXPECT(sameLight(&before, &light[1]),
        "a refused write moved the stored light");

    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    LIGHTS_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the baseline stats failed");
    baselineShadow = stats.shadow_casters;
    LIGHTS_EXPECT(baselineShadow > 0u, "the baseline frame cast no shadow");

    if (!capture) {
        printf("mr_api_host: lights: no --capture, the draw legs were skipped\n");
        printf("mr_api_host: lights: guards refused %d call(s)\n", refusals);
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: lights: FAIL (%d problem(s))\n", failures);
            return failures;
        }
        printf("mr_api_host: lights: PASS\n");
        return 0;
    }

    snprintf(path, sizeof(path), "%s.lights-base.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights base)");
        return 1;
    }

    /* A point light's intensity: the frame must change, the shadow fit must
     * not, and the restore must be the baseline again. */
    written = light[1];
    written.intensity = 0.0f;
    if (!lights_write(renderer, 1u, &written, "zeroing a point intensity")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    LIGHTS_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the zero-intensity stats failed");
    LIGHTS_EXPECT(stats.shadow_casters == baselineShadow,
        "zeroing a point light moved the shadow casters");
    snprintf(path, sizeof(path), "%s.lights-intensity-zero.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights intensity zero)");
        return 1;
    }
    written.intensity = 26.0f;
    if (!lights_write(renderer, 1u, &written, "restoring a point intensity")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-restored.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights restored)");
        return 1;
    }

    /* The key light's color and intensity: both reach the frame, neither moves
     * the shadow casters when it is only the intensity. */
    written = light[0];
    written.color[0] = 0.2f;
    written.color[1] = 0.2f;
    written.color[2] = 1.0f;
    if (!lights_write(renderer, 0u, &written, "recoloring the key")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-key-color.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights key color)");
        return 1;
    }
    written = light[0];
    if (!lights_write(renderer, 0u, &written, "restoring the key color")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-key-restored.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights key restored)");
        return 1;
    }

    written = light[0];
    written.intensity = 0.0f;
    if (!lights_write(renderer, 0u, &written, "zeroing the key")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    LIGHTS_EXPECT(mr_scene_stats(renderer, &stats) == MR_OK, "the zero-key stats failed");
    LIGHTS_EXPECT(stats.shadow_casters == baselineShadow,
        "zeroing the key intensity moved the shadow casters");
    snprintf(path, sizeof(path), "%s.lights-key-zero.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights key zero)");
        return 1;
    }
    written = light[0];
    if (!lights_write(renderer, 0u, &written, "restoring the key intensity")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-key-zero-restored.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights key zero restored)");
        return 1;
    }

    /* A range that empties the pooled membership: with Forward+ off the light
     * leaves the global selection (the Forward+ line records it), and the
     * restore puts it back. */
    written = light[1];
    written.range = 0.0f;
    if (!lights_write(renderer, 1u, &written, "zeroing a point range")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-range-zero.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights range zero)");
        return 1;
    }
    written = light[1];
    if (!lights_write(renderer, 1u, &written, "restoring a point range")) {
        return 1;
    }
    if (!run_frames(renderer, 2, "lights")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-range-restored.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights range restored)");
        return 1;
    }

    printf("mr_api_host: lights: %u lights, key node %d, %u shadow casters\n",
        (unsigned)count, (int)light[0].node_index, (unsigned)baselineShadow);
    printf("mr_api_host: lights: baselines, writes and restores captured\n");
    printf("mr_api_host: lights: guards refused %d call(s)\n", refusals);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: lights: FAIL (%d problem(s))\n", failures);
        return failures;
    }
    printf("mr_api_host: lights: PASS\n");
    return 0;
}

/* Runtime light add/remove arm (M7-05), on lights_showcase.glb: four imported
 * lights, key node 10, the rest on nodes 11..13. Two zero-intensity additions
 * grow the table without moving the picture, lighting them up moves it, four
 * more push Auto over the eight-slot cap so the next drawn frame switches the
 * Forward+ family, and removing every runtime light returns the picture to the
 * imported baseline. Captures are <capture>.lights-runtime-<leg>.bmp. */
#define RUNTIME_EXPECT(condition, message)                                    \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: lights-runtime: %s\n", (message));  \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

#define RUNTIME_UNAVAILABLE(entry, call, want)                                \
    do {                                                                      \
        char text_[192];                                                      \
        if ((call) != MR_ERR_UNAVAILABLE) {                                   \
            fprintf(stderr, "mr_api_host: lights-runtime: %s did not refuse\n", \
                (entry));                                                     \
            ++failures;                                                       \
        } else if (mr_get_last_error(text_, (uint32_t)sizeof(text_)) != MR_OK || \
            strcmp(text_, (want)) != 0) {                                     \
            fprintf(stderr, "mr_api_host: lights-runtime: %s text \"%s\"\n",  \
                (entry), text_);                                              \
            ++failures;                                                       \
        } else {                                                              \
            ++refusals;                                                       \
        }                                                                     \
    } while (0)

static int lights_runtime_arm(MrRenderer* renderer, int disabled, const char* capture)
{
    MrLightParams params = MR_LIGHT_PARAMS_INIT;
    MrLightParams readback = MR_LIGHT_PARAMS_INIT;
    MrLightParams shifted = MR_LIGHT_PARAMS_INIT;
    char path[512];
    uint32_t count = 0u;
    uint32_t index = 0u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int step;

    if (!wait_for_scene(renderer, "lights-runtime", &waited)) {
        return 1;
    }
    if (mr_light_count(renderer, &count) != MR_OK) {
        report("mr_light_count (lights-runtime)");
        return 1;
    }
    RUNTIME_EXPECT(count == 4u, "the fixture lost its four imported lights");
    if (count != 4u) {
        return failures;
    }

    params.type = 1u;
    params.node_index = 11;
    params.intensity = 0.0f;
    params.range = 8.0f;
    params.inner_cone_cos = 1.0f;
    params.outer_cone_cos = 0.0f;

    if (disabled) {
        RUNTIME_UNAVAILABLE("mr_light_add disabled",
            mr_light_add(renderer, &params, &index),
            "mr_light_add: glTF punctual lights are disabled for this session.");
        RUNTIME_UNAVAILABLE("mr_light_remove disabled",
            mr_light_remove(renderer, 4u),
            "mr_light_remove: glTF punctual lights are disabled for this session.");
        printf("mr_api_host: lights-runtime: disabled session refused %d call(s)\n",
            refusals);
        if (failures != 0) {
            fprintf(stderr, "mr_api_host: lights-runtime: FAIL (%d problem(s))\n",
                failures);
            return failures;
        }
        printf("mr_api_host: lights-runtime: PASS\n");
        return 0;
    }

    if (!capture) {
        printf("mr_api_host: lights-runtime: no --capture, the draw legs were skipped\n");
        printf("mr_api_host: lights-runtime: PASS\n");
        return 0;
    }

    if (!run_frames(renderer, 2, "lights-runtime")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-runtime-base.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights-runtime base)");
        return 1;
    }

    /* Two zero-intensity additions: the table grows, the picture must not. */
    params.color[0] = 1.0f;
    params.color[1] = 0.2f;
    params.color[2] = 0.2f;
    for (step = 0; step < 2; ++step) {
        if (mr_light_add(renderer, &params, &index) != MR_OK) {
            report("mr_light_add (zero intensity)");
            return 1;
        }
        RUNTIME_EXPECT(index == count,
            "the added light did not land on the table tail");
        ++count;
    }
    if (!run_frames(renderer, 2, "lights-runtime")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-runtime-zero.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights-runtime zero)");
        return 1;
    }
    if (!lights_take(renderer, 4u, &readback)) {
        return 1;
    }
    RUNTIME_EXPECT(readback.type == 1u && readback.node_index == 11 &&
            same_float(readback.intensity, 0.0f) &&
            same_float(readback.range, 8.0f) &&
            same_float(readback.color[1], 0.2f),
        "the added light did not round-trip its identity and values");

    /* Lighting the two runtime lights moves the picture without changing count. */
    params.intensity = 25.0f;
    if (mr_light_set_params(renderer, 4u, &params) != MR_OK ||
        mr_light_set_params(renderer, 5u, &params) != MR_OK) {
        report("mr_light_set_params (runtime lights)");
        return 1;
    }
    if (!run_frames(renderer, 2, "lights-runtime")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-runtime-lit.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights-runtime lit)");
        return 1;
    }

    /* Four more runtime lights: nine non-key candidates, so Auto has to leave
     * the eight-slot global pool and the family switch lands on the next frame. */
    for (step = 0; step < 4; ++step) {
        params.color[0] = 0.1f;
        params.color[1] = 1.0f;
        params.color[2] = 0.1f;
        params.intensity = 10.0f + (float)step;
        if (mr_light_add(renderer, &params, &index) != MR_OK) {
            report("mr_light_add (flip)");
            return 1;
        }
        ++count;
    }
    if (!run_frames(renderer, 2, "lights-runtime")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-runtime-flipped.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights-runtime flipped)");
        return 1;
    }

    /* Removal compacts only the runtime suffix: after removing index 5 the old
     * index 6 record sits at 5. */
    if (!lights_take(renderer, 6u, &shifted)) {
        return 1;
    }
    if (mr_light_remove(renderer, 5u) != MR_OK) {
        report("mr_light_remove (middle)");
        return 1;
    }
    if (!lights_take(renderer, 5u, &readback)) {
        return 1;
    }
    RUNTIME_EXPECT(sameLight(&readback, &shifted),
        "the runtime suffix did not shift down after a removal");
    --count;

    /* Restore: drop every runtime light and the picture returns to the imported
     * baseline; Auto drops back to the legacy family on the next frame. */
    while (count > 4u) {
        if (mr_light_remove(renderer, 4u) != MR_OK) {
            report("mr_light_remove (restore)");
            return 1;
        }
        --count;
    }
    if (!run_frames(renderer, 2, "lights-runtime")) {
        return 1;
    }
    snprintf(path, sizeof(path), "%s.lights-runtime-restored.bmp", capture);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (lights-runtime restored)");
        return 1;
    }

    /* Argument surface. None of these lands; the count above is the evidence. */
    LIGHTS_REFUSE("mr_light_remove imported",
        mr_light_remove(renderer, 0u),
        "mr_light_remove: light was imported by the load and cannot be removed.");
    LIGHTS_REFUSE("mr_light_remove past the table",
        mr_light_remove(renderer, count),
        "mr_light_remove: light is at or past the light table size.");
    params = readback;
    params.node_index = -1;
    LIGHTS_REFUSE("mr_light_add node -1",
        mr_light_add(renderer, &params, &index),
        "mr_light_add: node_index is at or past the node table size.");
    params.node_index = 9999;
    LIGHTS_REFUSE("mr_light_add node past the table",
        mr_light_add(renderer, &params, &index),
        "mr_light_add: node_index is at or past the node table size.");
    params.node_index = 11;
    params.type = 3u;
    LIGHTS_REFUSE("mr_light_add type",
        mr_light_add(renderer, &params, &index),
        "mr_light_add: type is not a light type.");
    params.type = 1u;
    params.intensity = -1.0f;
    LIGHTS_REFUSE("mr_light_add negative intensity",
        mr_light_add(renderer, &params, &index),
        "mr_light_add: intensity is negative.");
    params.intensity = 1.0f;
    LIGHTS_REFUSE("mr_light_add null out",
        mr_light_add(renderer, &params, NULL),
        "mr_light_add: out_light is null.");

    printf("mr_api_host: lights-runtime: count 4 -> 10 -> %u, %d refusal(s)\n",
        (unsigned)count, refusals);
    printf("mr_api_host: lights-runtime: zero, lit, flipped and restored captured\n");
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: lights-runtime: FAIL (%d problem(s))\n",
            failures);
        return failures;
    }
    printf("mr_api_host: lights-runtime: PASS\n");
    return 0;
}

#undef RUNTIME_EXPECT
#undef RUNTIME_UNAVAILABLE

/* Runtime world source add/remove arm (M7-06). The session starts on one
 * source; a second GLB is merged in, removed again, and the same path is added
 * until the 64-source cap refuses the next one. Captures are
 * <capture>.world-sources-<leg>.bmp. */
#define WORLD_EXPECT(condition, message)                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "mr_api_host: world-sources: %s\n", (message));   \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

#define WORLD_REFUSE(entry, call, code, want)                                 \
    do {                                                                      \
        char text_[192];                                                      \
        if ((call) != (code)) {                                               \
            fprintf(stderr, "mr_api_host: world-sources: %s did not refuse\n", \
                (entry));                                                     \
            ++failures;                                                       \
        } else if (mr_get_last_error(text_, (uint32_t)sizeof(text_)) != MR_OK || \
            strcmp(text_, (want)) != 0) {                                     \
            fprintf(stderr, "mr_api_host: world-sources: %s text \"%s\"\n",   \
                (entry), text_);                                              \
            ++failures;                                                       \
        } else {                                                              \
            ++refusals;                                                       \
        }                                                                     \
    } while (0)

static int wait_for_world_generation(MrRenderer* renderer, uint64_t before)
{
    int frame;
    for (frame = 0; frame < 600; ++frame) {
        uint64_t now = 0u;
        uint32_t ready = 0;
        uint32_t pending = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            return 0;
        }
        if (mr_world_generation(renderer, &now) != MR_OK ||
            mr_is_scene_ready(renderer, &ready) != MR_OK ||
            mr_is_pending_load(renderer, &pending) != MR_OK) {
            return 0;
        }
        if (ready == 1 && pending == 0 && now != before) {
            return 1;
        }
    }
    return 0;
}

static int world_sources_arm(MrRenderer* renderer, const char* capture)
{
    MrWorldSourceInfo info = MR_WORLD_SOURCE_INFO_INIT;
    char path[512];
    uint32_t count = 0u;
    uint32_t added = 0u;
    uint32_t first_count = 0u;
    uint64_t generation = 0u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int index;

    if (!wait_for_scene(renderer, "world-sources", &waited)) {
        return 1;
    }
    if (mr_world_generation(renderer, &generation) != MR_OK) {
        report("mr_world_generation (world-sources)");
        return 1;
    }
    if (mr_world_source_count(renderer, &count) != MR_OK || count != 1u) {
        fprintf(stderr, "mr_api_host: world-sources: the world starts on %u source(s)\n",
            (unsigned)count);
        return 1;
    }
    if (mr_world_source_info(renderer, 0u, &info) != MR_OK ||
        info.id != 0u || info.first_node != 0u || info.node_count == 0u) {
        report("mr_world_source_info (first source)");
        return 1;
    }
    first_count = info.node_count;

    if (capture) {
        snprintf(path, sizeof(path), "%s.world-sources-base.bmp", capture);
        if (mr_capture(renderer, path) != MR_OK) {
            report("mr_capture (world-sources base)");
            return 1;
        }
    }

    WORLD_REFUSE("mr_world_load_add null path",
        mr_world_load_add(renderer, NULL, &added),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_load_add: path is null or empty.");
    WORLD_REFUSE("mr_world_load_add empty path",
        mr_world_load_add(renderer, "", &added),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_load_add: path is null or empty.");
    WORLD_REFUSE("mr_world_load_add null out",
        mr_world_load_add(renderer, "assets/models/lights_showcase.glb", NULL),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_load_add: out_source_id is null.");
    WORLD_REFUSE("mr_world_source_count null out",
        mr_world_source_count(renderer, NULL),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_source_count: out is null.");
    WORLD_REFUSE("mr_world_source_info null",
        mr_world_source_info(renderer, 0u, NULL),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_source_info: params is null.");
    {
        MrWorldSourceInfo short_info = MR_WORLD_SOURCE_INFO_INIT;
        short_info.size = 4u;
        WORLD_REFUSE("mr_world_source_info short",
            mr_world_source_info(renderer, 0u, &short_info),
            MR_ERR_INVALID_ARGUMENT,
            "mr_world_source_info: struct size is below the v0 layout size.");
    }

    WORLD_EXPECT(mr_world_load_add(renderer, "assets/models/lights_showcase.glb",
                     &added) == MR_OK,
        "adding the second source");
    WORLD_EXPECT(added == 1u, "the second source id is not 1");
    WORLD_REFUSE("mr_world_load_add pending",
        mr_world_load_add(renderer, "assets/models/lights_showcase.glb", &added),
        MR_ERR_UNAVAILABLE,
        "mr_world_load_add: the scene is not ready or a load is pending.");
    WORLD_EXPECT(wait_for_world_generation(renderer, generation),
        "the added source did not adopt");
    if (mr_world_generation(renderer, &generation) != MR_OK ||
        mr_world_source_count(renderer, &count) != MR_OK || count != 2u) {
        fprintf(stderr, "mr_api_host: world-sources: the added world reports "
            "%u source(s)\n", (unsigned)count);
        ++failures;
    }
    info = (MrWorldSourceInfo)MR_WORLD_SOURCE_INFO_INIT;
    if (mr_world_source_info(renderer, 1u, &info) != MR_OK ||
        info.id != 1u || info.first_node != first_count || info.node_count == 0u) {
        fprintf(stderr, "mr_api_host: world-sources: the second record is wrong\n");
        ++failures;
    }
    if (capture) {
        snprintf(path, sizeof(path), "%s.world-sources-added.bmp", capture);
        if (mr_capture(renderer, path) != MR_OK) {
            report("mr_capture (world-sources added)");
            return 1;
        }
    }

    WORLD_REFUSE("mr_world_source_info unknown",
        mr_world_source_info(renderer, 99u, &info),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_source_info: source is not in the world.");
    WORLD_REFUSE("mr_world_load_remove unknown",
        mr_world_load_remove(renderer, 99u),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_load_remove: source is not in the world.");

    WORLD_EXPECT(mr_world_load_remove(renderer, 1u) == MR_OK,
        "removing the second source");
    WORLD_REFUSE("mr_world_load_remove pending",
        mr_world_load_remove(renderer, 0u),
        MR_ERR_UNAVAILABLE,
        "mr_world_load_remove: the scene is not ready or a load is pending.");
    WORLD_EXPECT(wait_for_world_generation(renderer, generation),
        "the removed source did not adopt");
    if (mr_world_generation(renderer, &generation) != MR_OK ||
        mr_world_source_count(renderer, &count) != MR_OK || count != 1u) {
        fprintf(stderr, "mr_api_host: world-sources: the restored world reports "
            "%u source(s)\n", (unsigned)count);
        ++failures;
    }
    if (capture) {
        snprintf(path, sizeof(path), "%s.world-sources-restored.bmp", capture);
        if (mr_capture(renderer, path) != MR_OK) {
            report("mr_capture (world-sources restored)");
            return 1;
        }
    }

    WORLD_REFUSE("mr_world_load_remove last",
        mr_world_load_remove(renderer, 0u),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_load_remove: the last source cannot be removed.");

    for (index = 0; count < 64u && index < 80; ++index) {
        if (mr_world_load_add(renderer, "assets/models/minimal_cube.glb",
                &added) != MR_OK) {
            break;
        }
        if (!wait_for_world_generation(renderer, generation) ||
            mr_world_generation(renderer, &generation) != MR_OK ||
            mr_world_source_count(renderer, &count) != MR_OK) {
            break;
        }
    }
    WORLD_EXPECT(count == 64u, "the world did not reach the 64-source cap");
    WORLD_REFUSE("mr_world_load_add cap",
        mr_world_load_add(renderer, "assets/models/minimal_cube.glb", &added),
        MR_ERR_INVALID_ARGUMENT,
        "mr_world_load_add: the world already holds the maximum of 64 sources.");

    printf("mr_api_host: world-sources: 1 -> 2 -> 1, cap %u, %d refusal(s)\n",
        (unsigned)count, refusals);
    printf("mr_api_host: world-sources: base, added and restored captured\n");
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: world-sources: FAIL (%d problem(s))\n",
            failures);
        return failures;
    }
    printf("mr_api_host: world-sources: PASS\n");
    return 0;
}

#undef WORLD_EXPECT
#undef WORLD_REFUSE
#undef LIGHTS_EXPECT
#undef LIGHTS_REFUSE

/* Sprite batch arm (M13-01 E1). minimal_cube.glb spans +/- 0.75; the arm
 * reads the camera's eye and target so the billboards sit in front of the cube
 * along the view axis, and puts one small quad behind it to prove the depth
 * test. Every capture is named <capture>.sprites.<leg>.bmp so the gate can
 * compare legs without parsing the host's wording. */
static void sprite_fill(
    MrSpriteInstance* sprite,
    const float position[3],
    float width,
    float height,
    float rotation,
    float r,
    float g,
    float b,
    float a,
    float u0,
    float v0,
    float u1,
    float v1)
{
    memset(sprite, 0, sizeof(*sprite));
    sprite->position[0] = position[0];
    sprite->position[1] = position[1];
    sprite->position[2] = position[2];
    sprite->size[0] = width;
    sprite->size[1] = height;
    sprite->rotation = rotation;
    sprite->color[0] = r;
    sprite->color[1] = g;
    sprite->color[2] = b;
    sprite->color[3] = a;
    sprite->uv_rect[0] = u0;
    sprite->uv_rect[1] = v0;
    sprite->uv_rect[2] = u1;
    sprite->uv_rect[3] = v1;
}

static void sprite_offset(
    float out[3],
    const float base[3],
    const float right[3],
    const float up[3],
    float x,
    float y)
{
    out[0] = base[0] + right[0] * x + up[0] * y;
    out[1] = base[1] + right[1] * x + up[1] * y;
    out[2] = base[2] + right[2] * x + up[2] * y;
}

static int sprite_capture(MrRenderer* renderer, const char* capture, const char* leg)
{
    char path[512];
    snprintf(path, sizeof(path), "%s.sprites.%s.bmp", capture, leg);
    if (mr_capture(renderer, path) != MR_OK) {
        report("mr_capture (sprites)");
        return 0;
    }
    printf("mr_api_host: sprites: captured %s\n", path);
    return 1;
}

static int sprites_arm(MrRenderer* renderer, const char* capture)
{
    MrCameraView view = MR_CAMERA_VIEW_INIT;
    MrSpriteInstance batch[3];
    MrSpriteInstance one;
    float forward[3];
    float right[3];
    float up[3];
    float center[3];
    float front[3];
    float behind[3];
    float farPosition[3];
    float nearPosition[3];
    float position[3];
    float length;
    int waited = 0;
    int failures = 0;
    int refusals = 0;
    int index;

    if (!wait_for_scene(renderer, "sprites", &waited)) {
        return 1;
    }
    if (!run_frames(renderer, 2, "sprites")) {
        return 1;
    }
    if (mr_get_camera_view(renderer, &view) != MR_OK) {
        report("mr_get_camera_view (sprites)");
        return 1;
    }
    /* The convenience camera frames the fixture tightly; pin a known pose so
     * the quads sit between the eye and the cube on every machine. */
    memset(&view, 0, sizeof(view));
    view.size = (uint32_t)sizeof(view);
    view.position[0] = 3.0f;
    view.position[1] = 2.0f;
    view.position[2] = 3.0f;
    view.target[0] = 0.0f;
    view.target[1] = 0.0f;
    view.target[2] = 0.0f;
    view.up[0] = 0.0f;
    view.up[1] = 1.0f;
    view.up[2] = 0.0f;
    if (mr_set_camera_view(renderer, &view) != MR_OK) {
        report("mr_set_camera_view (sprites)");
        return 1;
    }
    if (!run_frames(renderer, 2, "sprites")) {
        return 1;
    }

    forward[0] = view.target[0] - view.position[0];
    forward[1] = view.target[1] - view.position[1];
    forward[2] = view.target[2] - view.position[2];
    length = sqrtf(forward[0] * forward[0] + forward[1] * forward[1]
        + forward[2] * forward[2]);
    if (length < 1.0e-4f) {
        fputs("mr_api_host: sprites: the camera eye and target coincide\n", stderr);
        return 1;
    }
    forward[0] /= length;
    forward[1] /= length;
    forward[2] /= length;
    right[0] = forward[1] * view.up[2] - forward[2] * view.up[1];
    right[1] = forward[2] * view.up[0] - forward[0] * view.up[2];
    right[2] = forward[0] * view.up[1] - forward[1] * view.up[0];
    length = sqrtf(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    if (length < 1.0e-4f) {
        fputs("mr_api_host: sprites: the camera up is parallel to the view\n", stderr);
        return 1;
    }
    right[0] /= length;
    right[1] /= length;
    right[2] /= length;
    up[0] = right[1] * forward[2] - right[2] * forward[1];
    up[1] = right[2] * forward[0] - right[0] * forward[2];
    up[2] = right[0] * forward[1] - right[1] * forward[0];

    center[0] = view.target[0];
    center[1] = view.target[1];
    center[2] = view.target[2];
    front[0] = center[0] - forward[0] * 2.0f;
    front[1] = center[1] - forward[1] * 2.0f;
    front[2] = center[2] - forward[2] * 2.0f;
    behind[0] = center[0] + forward[0] * 2.0f;
    behind[1] = center[1] + forward[1] * 2.0f;
    behind[2] = center[2] + forward[2] * 2.0f;
    farPosition[0] = front[0] + forward[0] * 0.8f;
    farPosition[1] = front[1] + forward[1] * 0.8f;
    farPosition[2] = front[2] + forward[2] * 0.8f;
    nearPosition[0] = front[0] - forward[0] * 0.8f;
    nearPosition[1] = front[1] - forward[1] * 0.8f;
    nearPosition[2] = front[2] - forward[2] * 0.8f;

    if (!sprite_capture(renderer, capture, "baseline")) {
        return 1;
    }

    /* Three tinted quads without a texture: the white 1x1 fallback is what
     * makes colour-only sprites usable. */
    for (index = 0; index < 3; ++index) {
        sprite_offset(position, front, right, up, (float)(index - 1) * 0.5f, 0.25f);
        sprite_fill(&batch[index], position, 0.4f, 0.4f, 0.0f,
            1.0f, 0.2f, 0.2f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    }
    if (mr_sprite_set_instances(renderer, batch, 3) != MR_OK) {
        report("mr_sprite_set_instances (tint)");
        return 1;
    }
    if (!run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "tint")) {
        return 1;
    }

    if (mr_sprite_set_texture(renderer, "assets/textures/checker.bmp") != MR_OK) {
        report("mr_sprite_set_texture (checker)");
        return 1;
    }
    sprite_fill(&one, front, 1.2f, 1.2f, 0.0f,
        1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK) {
        report("mr_sprite_set_instances (texture)");
        return 1;
    }
    if (!run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "texture")) {
        return 1;
    }

    one.uv_rect[0] = 0.0f;
    one.uv_rect[1] = 0.0f;
    one.uv_rect[2] = 0.5f;
    one.uv_rect[3] = 0.5f;
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "uv-left")) {
        return 1;
    }
    one.uv_rect[0] = 0.5f;
    one.uv_rect[1] = 0.5f;
    one.uv_rect[2] = 1.0f;
    one.uv_rect[3] = 1.0f;
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "uv-right")) {
        return 1;
    }

    one.uv_rect[0] = 0.0f;
    one.uv_rect[1] = 0.0f;
    one.uv_rect[2] = 1.0f;
    one.uv_rect[3] = 1.0f;
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "rotation-0")) {
        return 1;
    }
    one.rotation = 0.7853981633974483f;
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "rotation-45")) {
        return 1;
    }
    one.rotation = 0.0f;
    one.size[0] = 0.6f;
    one.size[1] = 0.6f;
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "size-small")) {
        return 1;
    }
    one.size[0] = 1.2f;
    one.size[1] = 1.2f;
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "size-large")) {
        return 1;
    }

    /* Two overlapping quads at different depths: sorted far-to-near, the two
     * host orders must produce the same picture. */
    sprite_fill(&batch[0], farPosition, 0.8f, 0.8f, 0.0f,
        1.0f, 0.2f, 0.2f, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f);
    sprite_fill(&batch[1], nearPosition, 0.8f, 0.8f, 0.0f,
        0.2f, 1.0f, 0.2f, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, batch, 2) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "sort-far-near")) {
        return 1;
    }
    sprite_fill(&batch[0], nearPosition, 0.8f, 0.8f, 0.0f,
        0.2f, 1.0f, 0.2f, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f);
    sprite_fill(&batch[1], farPosition, 0.8f, 0.8f, 0.0f,
        1.0f, 0.2f, 0.2f, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, batch, 2) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "sort-near-far")) {
        return 1;
    }

    /* Depth: a small quad wholly behind the cube must not change the baseline,
     * while the same quad in front must. */
    sprite_fill(&one, behind, 0.2f, 0.2f, 0.0f,
        1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "occluded")) {
        return 1;
    }
    sprite_fill(&one, front, 0.2f, 0.2f, 0.0f,
        1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "in-front")) {
        return 1;
    }

    if (mr_sprite_clear(renderer) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "clear")) {
        return 1;
    }

    /* Guards: a valid batch is captured first, then every refused write must
     * leave that batch in place. */
    sprite_fill(&one, front, 0.4f, 0.4f, 0.0f,
        0.2f, 0.4f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "guards-before")) {
        return 1;
    }
    if (refused("sprites", "mr_sprite_set_texture null",
            mr_sprite_set_texture(renderer, NULL))) {
        ++refusals;
    } else {
        ++failures;
    }
    if (refused("sprites", "mr_sprite_set_texture empty",
            mr_sprite_set_texture(renderer, ""))) {
        ++refusals;
    } else {
        ++failures;
    }
    if (refused("sprites", "mr_sprite_set_instances null",
            mr_sprite_set_instances(renderer, NULL, 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    if (refused("sprites", "mr_sprite_set_instances cap",
            mr_sprite_set_instances(renderer, NULL, MR_SPRITE_MAX_INSTANCES + 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    one.position[0] = NAN;
    if (refused("sprites", "mr_sprite_set_instances position",
            mr_sprite_set_instances(renderer, &one, 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    one.position[0] = front[0];
    one.size[0] = NAN;
    if (refused("sprites", "mr_sprite_set_instances size",
            mr_sprite_set_instances(renderer, &one, 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    one.size[0] = 0.4f;
    one.rotation = NAN;
    if (refused("sprites", "mr_sprite_set_instances rotation",
            mr_sprite_set_instances(renderer, &one, 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    one.rotation = 0.0f;
    one.color[0] = NAN;
    if (refused("sprites", "mr_sprite_set_instances color",
            mr_sprite_set_instances(renderer, &one, 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    one.color[0] = 0.2f;
    one.uv_rect[0] = NAN;
    if (refused("sprites", "mr_sprite_set_instances uv_rect",
            mr_sprite_set_instances(renderer, &one, 1u))) {
        ++refusals;
    } else {
        ++failures;
    }
    one.uv_rect[0] = 0.0f;
    if (!run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "guards-after")) {
        return 1;
    }

    /* A texture failure is a warning and the previous texture stays bound. */
    if (mr_sprite_set_texture(renderer, "assets/textures/checker.bmp") != MR_OK) {
        report("mr_sprite_set_texture (checker retry)");
        return 1;
    }
    sprite_fill(&one, front, 0.8f, 0.8f, 0.0f,
        1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    if (mr_sprite_set_instances(renderer, &one, 1) != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "texture-ok")) {
        return 1;
    }
    if (mr_sprite_set_texture(renderer, "assets/textures/does-not-exist.png") != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "texture-missing")) {
        return 1;
    }
    if (mr_sprite_set_texture(renderer, "assets/models/minimal_cube.glb") != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "texture-unsupported")) {
        return 1;
    }
    if (mr_sprite_set_texture(renderer, "assets/textures/checker.bmp") != MR_OK
        || !run_frames(renderer, 2, "sprites")
        || !sprite_capture(renderer, capture, "texture-retry")) {
        return 1;
    }

    printf("mr_api_host: sprites: waited %d frame(s), guards refused %d call(s)\n",
        waited,
        refusals);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: sprites: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: sprites: PASS\n");
    return 0;
}

/* Fixed-step tick arm (M9-01). Three systems prove the order and the context:
 * the first one registers a third from inside a step and removes the second,
 * both of which must land only at the end of the frame, and every callback
 * checks the five context fields it can see. A splitmix64 stream is run twice
 * from the same seed and compared byte for byte, then the 64-system cap and
 * the frozen refusal texts close the arm. */
typedef struct TickArmState
{
    MrRenderer* renderer;
    uint32_t first_id;
    uint32_t second_id;
    uint32_t third_id;
    int first_calls;
    int second_calls;
    int third_calls;
    int first_expected;
    int second_expected;
    int third_expected;
    int log_left;
    int order_count;
    char order[64];
    int failures;
    int block_third;
    int remove_second;
    uint64_t seed;
    uint64_t hash;
    uint32_t generation;
} TickArmState;

static TickArmState g_ticks;

#define TICK_EXPECT(condition, text) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "mr_api_host: ticks: %s\n", (text)); \
            ++g_ticks.failures; \
        } \
    } while (0)

static uint64_t ticks_splitmix(uint64_t value)
{
    value += 0x9E3779B97F4A7C15ull;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

static void ticks_order(char symbol)
{
    if (g_ticks.order_count + 1 < (int)sizeof(g_ticks.order)) {
        g_ticks.order[g_ticks.order_count++] = symbol;
        g_ticks.order[g_ticks.order_count] = '\0';
    }
}

static void ticks_check(const char* name, uint32_t id, int* expected,
    const MrTickContext* context)
{
    if (context->size != (uint32_t)sizeof(MrTickContext)) {
        fprintf(stderr, "mr_api_host: ticks: %s context size is %u\n",
            name, (unsigned)context->size);
        ++g_ticks.failures;
    }
    if (context->seed != g_ticks.seed) {
        fprintf(stderr, "mr_api_host: ticks: %s saw seed 0x%016llx\n",
            name, (unsigned long long)context->seed);
        ++g_ticks.failures;
    }
    if (!(context->fixed_dt_seconds > 0.009999f && context->fixed_dt_seconds < 0.010001f)) {
        fprintf(stderr, "mr_api_host: ticks: %s saw fixed_dt %.6f\n",
            name, (double)context->fixed_dt_seconds);
        ++g_ticks.failures;
    }
    if (context->world_generation != g_ticks.generation) {
        fprintf(stderr, "mr_api_host: ticks: %s saw generation %u\n",
            name, (unsigned)context->world_generation);
        ++g_ticks.failures;
    }
    if (g_ticks.log_left > 0) {
        printf("mr_api_host: ticks: system %u %s tick %llu | fixed_dt %.6f | "
               "seed 0x%016llx | generation %u | size %u\n",
            (unsigned)id, name, (unsigned long long)context->tick_index,
            (double)context->fixed_dt_seconds,
            (unsigned long long)context->seed,
            (unsigned)context->world_generation, (unsigned)context->size);
        --g_ticks.log_left;
    }
    if (*expected >= 0) {
        if ((uint64_t)*expected != context->tick_index) {
            fprintf(stderr, "mr_api_host: ticks: %s jumped from turn %d to %llu\n",
                name, *expected, (unsigned long long)context->tick_index);
            ++g_ticks.failures;
        }
        *expected = (int)context->tick_index + 1;
    }
}

static void ticks_step_third(void* user, const MrTickContext* context)
{
    (void)user;
    ticks_order('C');
    ticks_check("third", g_ticks.third_id, &g_ticks.third_expected, context);
    ++g_ticks.third_calls;
}

static void ticks_step_second(void* user, const MrTickContext* context)
{
    (void)user;
    ticks_order('B');
    ticks_check("second", g_ticks.second_id, &g_ticks.second_expected, context);
    ++g_ticks.second_calls;
}

static void ticks_step_first(void* user, const MrTickContext* context)
{
    (void)user;
    ticks_order('A');
    ticks_check("first", g_ticks.first_id, &g_ticks.first_expected, context);
    ++g_ticks.first_calls;
    g_ticks.hash = ticks_splitmix(
        g_ticks.hash ^ (g_ticks.seed + (uint64_t)g_ticks.first_calls));
    if (g_ticks.first_calls == 1 && !g_ticks.block_third) {
        MrSystemDesc desc = MR_SYSTEM_DESC_INIT;
        desc.step = ticks_step_third;
        if (mr_system_register(g_ticks.renderer, &desc, &g_ticks.third_id) != MR_OK) {
            fprintf(stderr, "mr_api_host: ticks: registering the third system from a "
                "step failed\n");
            ++g_ticks.failures;
        } else {
            g_ticks.third_expected = (int)context->tick_index + 2;
        }
    }
    if (g_ticks.first_calls == 2 && g_ticks.remove_second) {
        if (mr_system_unregister(g_ticks.renderer, g_ticks.second_id) != MR_OK) {
            fprintf(stderr, "mr_api_host: ticks: unregistering the second system from "
                "a step failed\n");
            ++g_ticks.failures;
        }
    }
}

static void ticks_step_noop(void* user, const MrTickContext* context)
{
    (void)user;
    (void)context;
}

static int ticks_register(MrRenderer* renderer, void (*step)(void*, const MrTickContext*),
    uint32_t* out_id)
{
    MrSystemDesc desc = MR_SYSTEM_DESC_INIT;
    desc.step = step;
    if (mr_system_register(renderer, &desc, out_id) != MR_OK) {
        report("mr_system_register (ticks)");
        return 0;
    }
    return 1;
}

static int ticks_refuse(const char* label, MrResult got, const char* want)
{
    char message[256];
    if (got != MR_ERR_INVALID_ARGUMENT) {
        fprintf(stderr, "mr_api_host: ticks: %s was not refused\n", label);
        return 0;
    }
    if (mr_get_last_error(message, (uint32_t)sizeof(message)) != MR_OK
        || strcmp(message, want) != 0) {
        fprintf(stderr, "mr_api_host: ticks: %s refused with %s\n", label, message);
        return 0;
    }
    return 1;
}

static int ticks_arm(MrRenderer* renderer)
{
    MrTickParams params = MR_TICK_PARAMS_INIT;
    MrTickParams read = MR_TICK_PARAMS_INIT;
    MrSystemDesc desc = MR_SYSTEM_DESC_INIT;
    uint32_t refusals = 0u;
    uint32_t ids[64];
    uint64_t count = 0u;
    uint64_t base = 0u;
    uint64_t stopped = 0u;
    uint64_t world = 0u;
    uint64_t first_hash = 0u;
    uint64_t second_hash = 0u;
    int waited = 0;
    int index;

    memset(&g_ticks, 0, sizeof(g_ticks));
    g_ticks.renderer = renderer;
    g_ticks.log_left = 3;
    g_ticks.remove_second = 1;
    g_ticks.first_expected = -1;
    g_ticks.second_expected = -1;
    g_ticks.third_expected = -1;

    if (!wait_for_scene(renderer, "ticks", &waited)) {
        return 1;
    }
    if (mr_get_tick_params(renderer, &read) != MR_OK) {
        report("mr_get_tick_params (defaults)");
        return 1;
    }
    TICK_EXPECT(read.fixed_dt_seconds == 0.0f && read.max_ticks_per_frame == 8u
            && read.seed == 0u,
        "the stored defaults are not fixed_dt 0 / cap 8 / seed 0");
    if (mr_tick_count(renderer, &count) != MR_OK || count != 0u) {
        fprintf(stderr, "mr_api_host: ticks: a fresh session reports %llu tick(s)\n",
            (unsigned long long)count);
        ++g_ticks.failures;
    }
    if (!run_frames(renderer, 2, "ticks")) {
        return 1;
    }
    if (mr_tick_count(renderer, &count) != MR_OK || count != 0u) {
        fprintf(stderr, "mr_api_host: ticks: the per-frame path reports %llu tick(s)\n",
            (unsigned long long)count);
        ++g_ticks.failures;
    }

    {
        MrTickParams short_params = MR_TICK_PARAMS_INIT;
        short_params.size = MR_TICK_PARAMS_V0_SIZE - 1u;
        short_params.fixed_dt_seconds = 0.01f;
        short_params.max_ticks_per_frame = 8u;
        if (ticks_refuse("mr_set_tick_params short",
                mr_set_tick_params(renderer, &short_params),
                "mr_set_tick_params: struct size is below the v0 layout size.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
    }
    {
        MrTickParams bad = MR_TICK_PARAMS_INIT;
        bad.fixed_dt_seconds = 0.0005f;
        bad.max_ticks_per_frame = 8u;
        if (ticks_refuse("mr_set_tick_params step",
                mr_set_tick_params(renderer, &bad),
                "mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
                "and max_ticks_per_frame within 1..64.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
    }
    {
        MrTickParams bad = MR_TICK_PARAMS_INIT;
        bad.fixed_dt_seconds = 0.01f;
        bad.max_ticks_per_frame = 65u;
        if (ticks_refuse("mr_set_tick_params cap",
                mr_set_tick_params(renderer, &bad),
                "mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
                "and max_ticks_per_frame within 1..64.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
    }
    if (ticks_refuse("mr_set_tick_params null",
            mr_set_tick_params(renderer, NULL),
            "mr_set_tick_params: params is null.")) {
        ++refusals;
    } else {
        ++g_ticks.failures;
    }
    {
        MrSystemDesc short_desc = MR_SYSTEM_DESC_INIT;
        uint32_t out = 0u;
        short_desc.size = MR_SYSTEM_DESC_V0_SIZE - 1u;
        short_desc.step = ticks_step_noop;
        if (ticks_refuse("mr_system_register short",
                mr_system_register(renderer, &short_desc, &out),
                "mr_system_register: struct size is below the v0 layout size.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
    }
    {
        uint32_t out = 0u;
        desc.step = ticks_step_noop;
        if (ticks_refuse("mr_system_register null out",
                mr_system_register(renderer, &desc, NULL),
                "mr_system_register: out is null.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
        desc.step = NULL;
        if (ticks_refuse("mr_system_register null step",
                mr_system_register(renderer, &desc, &out),
                "mr_system_register: step is null.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
    }
    if (ticks_refuse("mr_system_unregister unknown",
            mr_system_unregister(renderer, 999u),
            "mr_system_unregister: system is not registered.")) {
        ++refusals;
    } else {
        ++g_ticks.failures;
    }
    if (ticks_refuse("mr_tick_count null",
            mr_tick_count(renderer, NULL),
            "mr_tick_count: out is null.")) {
        ++refusals;
    } else {
        ++g_ticks.failures;
    }

    params.fixed_dt_seconds = 0.01f;
    params.max_ticks_per_frame = 8u;
    params.seed = 0x0123456789ABCDEFull;
    if (mr_set_tick_params(renderer, &params) != MR_OK) {
        report("mr_set_tick_params (fixed step)");
        return 1;
    }
    read = (MrTickParams)MR_TICK_PARAMS_INIT;
    if (mr_get_tick_params(renderer, &read) != MR_OK) {
        report("mr_get_tick_params (fixed step)");
        return 1;
    }
    TICK_EXPECT(read.fixed_dt_seconds > 0.009999f && read.fixed_dt_seconds < 0.010001f
            && read.max_ticks_per_frame == 8u && read.seed == params.seed,
        "the tick parameters did not round-trip");
    g_ticks.seed = params.seed;
    if (mr_world_generation(renderer, &world) != MR_OK) {
        report("mr_world_generation (ticks)");
        return 1;
    }
    g_ticks.generation = (uint32_t)world;

    if (mr_begin_frame(renderer, 0.05f) != MR_OK) {
        report("mr_begin_frame (ticks, 50 ms)");
        return 1;
    }
    if (mr_tick_count(renderer, &count) != MR_OK || count != 5u) {
        fprintf(stderr, "mr_api_host: ticks: 50 ms at 10 ms made %llu tick(s)\n",
            (unsigned long long)count);
        ++g_ticks.failures;
    }
    base = count;

    if (!ticks_register(renderer, ticks_step_first, &g_ticks.first_id)
        || !ticks_register(renderer, ticks_step_second, &g_ticks.second_id)) {
        return 1;
    }
    TICK_EXPECT(g_ticks.first_id != 0u && g_ticks.second_id == g_ticks.first_id + 1u,
        "the system ids are not monotonic from 1");
    g_ticks.first_expected = (int)base;
    g_ticks.second_expected = (int)base;

    if (mr_begin_frame(renderer, 0.02f) != MR_OK) {
        report("mr_begin_frame (ticks, deferral)");
        return 1;
    }
    TICK_EXPECT(g_ticks.first_calls == 2 && g_ticks.second_calls == 2
            && g_ticks.third_calls == 0,
        "the first frame did not call first=2 second=2 third=0");
    TICK_EXPECT(strcmp(g_ticks.order, "ABAB") == 0,
        "the first frame order is not ABAB");
    if (mr_begin_frame(renderer, 0.02f) != MR_OK) {
        report("mr_begin_frame (ticks, deferred apply)");
        return 1;
    }
    TICK_EXPECT(g_ticks.first_calls == 4 && g_ticks.second_calls == 2
            && g_ticks.third_calls == 2,
        "the second frame did not call first=4 second=2 third=2");
    TICK_EXPECT(strcmp(g_ticks.order, "ABABACAC") == 0,
        "the deferral order is not ABABACAC");
    TICK_EXPECT(g_ticks.third_id != 0u, "the deferred registration returned no id");

    if (mr_system_unregister(renderer, g_ticks.first_id) != MR_OK
        || mr_system_unregister(renderer, g_ticks.third_id) != MR_OK) {
        report("mr_system_unregister (ticks, reset)");
        return 1;
    }
    g_ticks.first_calls = 0;
    g_ticks.first_expected = -1;
    g_ticks.remove_second = 0;
    g_ticks.block_third = 1;
    g_ticks.hash = 0u;
    if (!ticks_register(renderer, ticks_step_first, &g_ticks.first_id)) {
        return 1;
    }
    if (mr_begin_frame(renderer, 0.05f) != MR_OK
        || mr_begin_frame(renderer, 0.05f) != MR_OK) {
        report("mr_begin_frame (ticks, first determinism run)");
        return 1;
    }
    first_hash = g_ticks.hash;
    g_ticks.first_calls = 0;
    g_ticks.hash = 0u;
    if (mr_begin_frame(renderer, 0.05f) != MR_OK
        || mr_begin_frame(renderer, 0.05f) != MR_OK) {
        report("mr_begin_frame (ticks, second determinism run)");
        return 1;
    }
    second_hash = g_ticks.hash;
    TICK_EXPECT(first_hash == second_hash, "the two tick sequences diverged");
    printf("mr_api_host: ticks: sequence 0x%016llx twice\n",
        (unsigned long long)first_hash);
    if (mr_system_unregister(renderer, g_ticks.first_id) != MR_OK) {
        report("mr_system_unregister (ticks, determinism)");
        return 1;
    }

    for (index = 0; index < 64; ++index) {
        if (!ticks_register(renderer, ticks_step_noop, &ids[index])) {
            break;
        }
    }
    TICK_EXPECT(index == 64, "the system table did not accept 64 systems");
    desc = (MrSystemDesc)MR_SYSTEM_DESC_INIT;
    desc.step = ticks_step_noop;
    {
        uint32_t out = 0u;
        if (ticks_refuse("mr_system_register cap",
                mr_system_register(renderer, &desc, &out),
                "mr_system_register: the system table already holds the maximum of "
                "64 systems.")) {
            ++refusals;
        } else {
            ++g_ticks.failures;
        }
    }
    for (index = 0; index < 64; ++index) {
        if (mr_system_unregister(renderer, ids[index]) != MR_OK) {
            report("mr_system_unregister (ticks, cap reset)");
            return 1;
        }
    }

    params = (MrTickParams)MR_TICK_PARAMS_INIT;
    if (mr_set_tick_params(renderer, &params) != MR_OK) {
        report("mr_set_tick_params (ticks, disable)");
        return 1;
    }
    if (mr_tick_count(renderer, &stopped) != MR_OK) {
        report("mr_tick_count (ticks, disable)");
        return 1;
    }
    if (!run_frames(renderer, 1, "ticks")) {
        return 1;
    }
    if (mr_tick_count(renderer, &count) != MR_OK || count != stopped) {
        fprintf(stderr, "mr_api_host: ticks: fixed_dt 0 still reports %llu tick(s)\n",
            (unsigned long long)count);
        ++g_ticks.failures;
    }

    printf("mr_api_host: ticks: waited %d frame(s), order ABABACAC, %u refusal(s)\n",
        waited, (unsigned)refusals);
    if (g_ticks.failures != 0) {
        fprintf(stderr, "mr_api_host: ticks: FAIL (%d problem(s))\n", g_ticks.failures);
        return 1;
    }
    printf("mr_api_host: ticks: PASS\n");
    return 0;
}

#undef TICK_EXPECT

/* M21-03 cascade arm. The ABI half checks the appended fields first: the
 * cascade trio applies as one group at MR_SHADOW_PARAMS_CASCADE_SIZE and is
 * left untouched by a V0 write, the cascade count is stored as written while
 * the load tail clamps it, and an undersized struct is refused without moving
 * anything. The draw half needs --capture: it renders the same poses with the
 * default single map and with four cascades, writes a blend-off comparison
 * and a 120-frame lateral pan sequence for the gate's pixel statistics. */
#define CSM_EXPECT(condition, text) ARM_EXPECT("csm", condition, text)
#define CSM_REFUSE(entry, call) ARM_REFUSE("csm", entry, call, refusals)

static int csm_set_view(
    MrRenderer* renderer,
    float eye_x, float eye_y, float eye_z,
    float target_x, float target_y, float target_z)
{
    MrCameraView view = MR_CAMERA_VIEW_INIT;
    view.size = (uint32_t)sizeof(view);
    view.position[0] = eye_x;
    view.position[1] = eye_y;
    view.position[2] = eye_z;
    view.target[0] = target_x;
    view.target[1] = target_y;
    view.target[2] = target_z;
    return mr_set_camera_view(renderer, &view) == MR_OK;
}

static int csm_arm(MrRenderer* renderer, const char* model, int32_t scene_index, const char* capture)
{
    MrShadowParams shadow = MR_SHADOW_PARAMS_INIT;
    MrShadowParams initialShadow = MR_SHADOW_PARAMS_INIT;
    MrShadowParams readback = MR_SHADOW_PARAMS_INIT;
    MrShadowParams tuned = MR_SHADOW_PARAMS_INIT;
    MrSceneResourceParams resource = MR_SCENE_RESOURCE_PARAMS_INIT;
    MrSceneResourceParams initialResource = MR_SCENE_RESOURCE_PARAMS_INIT;
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int frame;
    char path[600];

    if (!wait_for_scene(renderer, "csm", &waited)) {
        return 1;
    }

    shadow.size = (uint32_t)sizeof(shadow);
    CSM_EXPECT(mr_get_shadow_params(renderer, &shadow) == MR_OK, "the initial shadow get failed");
    initialShadow = shadow;
    CSM_EXPECT(same_float(shadow.cascade_lambda, 0.5f) &&
            same_float(shadow.cascade_max_distance, 0.0f) &&
            same_float(shadow.cascade_blend, 0.0f),
        "the shadow cascade defaults are not 0.5 / 0 / 0");

    /* Grouped write at the cascade span: all three fields round-trip. */
    shadow.cascade_lambda = 0.75f;
    shadow.cascade_max_distance = 90.0f;
    shadow.cascade_blend = 0.25f;
    CSM_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK, "the cascade trio write failed");
    readback.size = (uint32_t)sizeof(readback);
    CSM_EXPECT(mr_get_shadow_params(renderer, &readback) == MR_OK &&
            same_float(readback.cascade_lambda, 0.75f) &&
            same_float(readback.cascade_max_distance, 90.0f) &&
            same_float(readback.cascade_blend, 0.25f),
        "the cascade trio did not round-trip");

    /* The setters clamp: lambda to [0, 1], distance to >= 0, blend to [0, 0.5]. */
    shadow.cascade_lambda = -2.0f;
    shadow.cascade_max_distance = -5.0f;
    shadow.cascade_blend = 2.0f;
    CSM_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK, "the out-of-range trio write failed");
    readback.size = (uint32_t)sizeof(readback);
    CSM_EXPECT(mr_get_shadow_params(renderer, &readback) == MR_OK &&
            same_float(readback.cascade_lambda, 0.0f) &&
            same_float(readback.cascade_max_distance, 0.0f) &&
            same_float(readback.cascade_blend, 0.5f),
        "the cascade trio did not clamp to 0 / 0 / 0.5");

    /* A V0 write changes the old fields and leaves the appended trio alone. */
    shadow = readback;
    shadow.size = (uint32_t)MR_SHADOW_PARAMS_V0_SIZE;
    shadow.bias = 0.0025f;
    shadow.cascade_lambda = 0.125f;
    shadow.cascade_max_distance = 12.0f;
    shadow.cascade_blend = 0.125f;
    CSM_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK, "the v0 shadow write failed");
    readback.size = (uint32_t)sizeof(readback);
    CSM_EXPECT(mr_get_shadow_params(renderer, &readback) == MR_OK &&
            same_float(readback.bias, 0.0025f) &&
            same_float(readback.cascade_lambda, 0.0f) &&
            same_float(readback.cascade_max_distance, 0.0f) &&
            same_float(readback.cascade_blend, 0.5f),
        "a v0 shadow write moved the cascade trio");

    /* The tuned values the draw legs run with. */
    tuned = initialShadow;
    tuned.cascade_lambda = 0.6f;
    tuned.cascade_max_distance = 120.0f;
    tuned.cascade_blend = 0.25f;
    CSM_EXPECT(mr_set_shadow_params(renderer, &tuned) == MR_OK, "the tuned shadow write failed");
    readback.size = (uint32_t)sizeof(readback);
    CSM_EXPECT(mr_get_shadow_params(renderer, &readback) == MR_OK &&
            same_float(readback.cascade_lambda, 0.6f) &&
            same_float(readback.cascade_max_distance, 120.0f) &&
            same_float(readback.cascade_blend, 0.25f),
        "the tuned cascade trio did not round-trip");

    /* Refusals: undersized spans and null pointers leave the trio where it was. */
    shadow = tuned;
    shadow.size = (uint32_t)(MR_SHADOW_PARAMS_V0_SIZE - 1u);
    CSM_REFUSE("mr_set_shadow_params", mr_set_shadow_params(renderer, &shadow));
    CSM_REFUSE("mr_set_shadow_params", mr_set_shadow_params(NULL, &tuned));
    CSM_REFUSE("mr_set_shadow_params", mr_set_shadow_params(renderer, NULL));
    CSM_REFUSE("mr_get_shadow_params", mr_get_shadow_params(renderer, NULL));
    readback = tuned;
    readback.size = (uint32_t)(MR_SHADOW_PARAMS_V0_SIZE - 1u);
    CSM_REFUSE("mr_get_shadow_params", mr_get_shadow_params(renderer, &readback));
    readback = tuned;
    readback.size = (uint32_t)sizeof(readback);
    CSM_EXPECT(mr_get_shadow_params(renderer, &readback) == MR_OK &&
            same_float(readback.cascade_lambda, 0.6f) &&
            same_float(readback.cascade_max_distance, 120.0f) &&
            same_float(readback.cascade_blend, 0.25f),
        "a refused shadow call moved the cascade trio");

    /* Scene resource params: the cascade count sits beyond the V0 span. */
    resource.size = (uint32_t)sizeof(resource);
    CSM_EXPECT(mr_get_scene_resource_params(renderer, &resource) == MR_OK,
        "the initial scene resource get failed");
    initialResource = resource;
    CSM_EXPECT(resource.shadow_cascades == 1u, "the default shadow_cascades is not 1");
    resource.shadow_cascades = 9u;
    CSM_EXPECT(mr_set_scene_resource_params(renderer, &resource) == MR_OK,
        "the cascade count write failed");
    {
        MrSceneResourceParams check = MR_SCENE_RESOURCE_PARAMS_INIT;
        check.size = (uint32_t)sizeof(check);
        CSM_EXPECT(mr_get_scene_resource_params(renderer, &check) == MR_OK &&
                check.shadow_cascades == 9u,
            "shadow_cascades does not read back the stored request");
        /* V0-sized and partial-tail writes leave the count alone. */
        check = resource;
        check.size = (uint32_t)MR_SCENE_RESOURCE_PARAMS_V0_SIZE;
        check.shadow_cascades = 7u;
        check.shadow_map_size = initialResource.shadow_map_size;
        CSM_EXPECT(mr_set_scene_resource_params(renderer, &check) == MR_OK,
            "the v0 scene resource write failed");
        check = resource;
        check.size = (uint32_t)(MR_SCENE_RESOURCE_PARAMS_V0_SIZE + 3u);
        check.shadow_cascades = 5u;
        check.shadow_map_size = initialResource.shadow_map_size;
        CSM_EXPECT(mr_set_scene_resource_params(renderer, &check) == MR_OK,
            "the partial-tail scene resource write failed");
        check = resource;
        check.size = (uint32_t)sizeof(check);
        CSM_EXPECT(mr_get_scene_resource_params(renderer, &check) == MR_OK &&
                check.shadow_cascades == 9u,
            "a shorter scene resource write moved shadow_cascades");
    }
    {
        MrSceneResourceParams tiny = MR_SCENE_RESOURCE_PARAMS_INIT;
        tiny.size = (uint32_t)(MR_SCENE_RESOURCE_PARAMS_V0_SIZE - 1u);
        CSM_REFUSE("mr_set_scene_resource_params",
            mr_set_scene_resource_params(renderer, &tiny));
    }
    CSM_REFUSE("mr_set_scene_resource_params", mr_set_scene_resource_params(NULL, &initialResource));
    CSM_REFUSE("mr_set_scene_resource_params", mr_set_scene_resource_params(renderer, NULL));
    CSM_REFUSE("mr_get_scene_resource_params", mr_get_scene_resource_params(renderer, NULL));
    {
        MrSceneResourceParams shortGet = MR_SCENE_RESOURCE_PARAMS_INIT;
        shortGet.size = (uint32_t)(MR_SCENE_RESOURCE_PARAMS_V0_SIZE - 1u);
        CSM_REFUSE("mr_get_scene_resource_params",
            mr_get_scene_resource_params(renderer, &shortGet));
    }
    CSM_EXPECT(mr_get_scene_resource_params(renderer, &resource) == MR_OK &&
            resource.shadow_cascades == 9u && resource.size == (uint32_t)sizeof(resource),
        "a refused scene resource call moved shadow_cascades");

    /* Restore the single-map request before the draw legs. */
    resource = initialResource;
    resource.size = (uint32_t)sizeof(resource);
    CSM_EXPECT(mr_set_scene_resource_params(renderer, &resource) == MR_OK,
        "restoring the initial scene resource request failed");

    printf("mr_api_host: csm: API round trips held, clamped 0/0/0.5, %d refusal(s)\n", refusals);

    if (capture) {
        /* Single map at both poses. */
        CSM_EXPECT(csm_set_view(renderer, 0.0f, 1.7f, 14.0f, 0.0f, 2.2f, -30.0f),
            "the near camera override failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.csm-near-single.bmp", capture);
        CSM_EXPECT(mr_capture(renderer, path) == MR_OK, "the near single capture failed");
        CSM_EXPECT(csm_set_view(renderer, 24.0f, 34.0f, 16.0f, 0.0f, 0.0f, -80.0f),
            "the far camera override failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.csm-far-single.bmp", capture);
        CSM_EXPECT(mr_capture(renderer, path) == MR_OK, "the far single capture failed");

        /* Four cascades: the request only lands at the load tail, so the arm
         * reloads the resident model and waits for the swap. */
        resource = initialResource;
        resource.size = (uint32_t)sizeof(resource);
        resource.shadow_cascades = 4u;
        CSM_EXPECT(mr_set_scene_resource_params(renderer, &resource) == MR_OK,
            "the four-cascade request failed");
        if (!swap_and_wait(renderer, model, scene_index, "csm", &waited)) {
            return 1;
        }
        {
            MrSceneResourceParams check = MR_SCENE_RESOURCE_PARAMS_INIT;
            check.size = (uint32_t)sizeof(check);
            CSM_EXPECT(mr_get_scene_resource_params(renderer, &check) == MR_OK &&
                    check.shadow_cascades == 4u,
                "the load tail dropped the four-cascade request");
        }
        CSM_EXPECT(csm_set_view(renderer, 0.0f, 1.7f, 14.0f, 0.0f, 2.2f, -30.0f),
            "the near camera override for four cascades failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.csm-near-four.bmp", capture);
        CSM_EXPECT(mr_capture(renderer, path) == MR_OK, "the near four capture failed");
        CSM_EXPECT(csm_set_view(renderer, 24.0f, 34.0f, 16.0f, 0.0f, 0.0f, -80.0f),
            "the far camera override for four cascades failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.csm-far-four.bmp", capture);
        CSM_EXPECT(mr_capture(renderer, path) == MR_OK, "the far four capture failed");

        /* The tunables are per-frame uniforms: blend 0 needs no reload. */
        shadow = tuned;
        shadow.cascade_blend = 0.0f;
        CSM_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK,
            "the blend-off shadow write failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.csm-far-four-blend0.bmp", capture);
        CSM_EXPECT(mr_capture(renderer, path) == MR_OK, "the blend-off capture failed");
        CSM_EXPECT(mr_set_shadow_params(renderer, &tuned) == MR_OK,
            "restoring the blend shadow write failed");

        /* 120-frame lateral pan at the near pose, four cascades with blend on.
         * The pan is captured in the grayscale shadow-debug view so the gate's
         * flicker statistic counts shadow-factor edges rather than surface
         * detail. */
        shadow = tuned;
        shadow.shadow_debug = 1u;
        CSM_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK,
            "the shadow-debug shadow write failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        for (frame = 0; frame < 120; ++frame) {
            const float shift = -1.5f + 3.0f * ((float)frame / 119.0f);
            if (!csm_set_view(renderer, shift, 1.7f, 14.0f, shift, 2.2f, -30.0f)) {
                CSM_EXPECT(0, "the pan camera override failed");
                break;
            }
            if (!run_frames(renderer, 1, "csm")) {
                return 1;
            }
            snprintf(path, sizeof(path), "%s.csm-pan-%03d.bmp", capture, frame);
            if (mr_capture(renderer, path) != MR_OK) {
                CSM_EXPECT(0, "a pan capture failed");
                break;
            }
        }
        CSM_EXPECT(mr_set_shadow_params(renderer, &tuned) == MR_OK,
            "restoring the tuned shadow after the pan failed");

        /* Restore everything and prove the single map is back on the far pose. */
        CSM_EXPECT(mr_set_shadow_params(renderer, &initialShadow) == MR_OK,
            "restoring the initial shadow params failed");
        CSM_EXPECT(mr_set_scene_resource_params(renderer, &initialResource) == MR_OK,
            "restoring the initial scene resource params failed");
        if (!swap_and_wait(renderer, model, scene_index, "csm", &waited)) {
            return 1;
        }
        CSM_EXPECT(csm_set_view(renderer, 24.0f, 34.0f, 16.0f, 0.0f, 0.0f, -80.0f),
            "the far camera override for the restore failed");
        if (!run_frames(renderer, 2, "csm")) {
            return 1;
        }
        snprintf(path, sizeof(path), "%s.csm-restored.bmp", capture);
        CSM_EXPECT(mr_capture(renderer, path) == MR_OK, "the restored capture failed");
        printf("mr_api_host: csm: single / four / blend-off / pan / restored captured\n");
    } else {
        printf("mr_api_host: csm: no --capture, the draw legs were skipped\n");
    }

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: csm: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: csm: PASS\n");
    return 0;
}

/* The terrain arm (M22-03). It copies a fixture grid through the public
 * descriptor, proves the CPU height copy is independent of the host buffer,
 * round-trips the visible / cast_shadows / lod_bias switches with their clamp
 * and refusal rules, samples and ray-casts the height field, and (with
 * --capture) renders the four fixture terrains, the zero-weight and explicit
 * layer-0 fallback, a missing layer texture, and the 120-frame seam sweep. */
#define TERRAIN_EXPECT(condition, text) ARM_EXPECT("terrain", condition, text)
#define TERRAIN_REFUSE(entry, call) ARM_REFUSE("terrain", entry, call, refusals)

typedef struct TerrainFixture
{
    uint32_t height_width;
    uint32_t height_height;
    uint32_t splat_width;
    uint32_t splat_height;
    uint32_t layer_count;
    float spacing;
    float origin_x;
    float origin_z;
    float tiling[4];
    float roughness[4];
    float* heights;
    unsigned char* splat_rgba;
} TerrainFixture;

static int terrain_near(float a, float b, float tolerance)
{
    return fabsf(a - b) <= tolerance;
}

static uint32_t terrain_le32(const unsigned char* bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) |
        ((uint32_t)bytes[3] << 24);
}

static float terrain_lef32(const unsigned char* bytes)
{
    const uint32_t bits = terrain_le32(bytes);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void terrain_release_fixture(TerrainFixture* fixture)
{
    free(fixture->heights);
    free(fixture->splat_rgba);
    fixture->heights = NULL;
    fixture->splat_rgba = NULL;
}

static int terrain_read_fixture(const char* name, TerrainFixture* fixture)
{
    unsigned char header[72];
    char path[600];
    FILE* file;
    size_t height_bytes;
    size_t splat_bytes;
    int written;
    int layer;

#ifdef MR_HOST_ASSET_ROOT
    written = snprintf(path, sizeof(path), "%s/assets/terrain/terrain_%s.tbin",
        MR_HOST_ASSET_ROOT, name);
#else
    written = snprintf(path, sizeof(path), "assets/terrain/terrain_%s.tbin", name);
#endif
    if (written <= 0 || (size_t)written >= sizeof(path)) {
        fprintf(stderr, "mr_api_host: terrain: fixture path too long for %s\n", name);
        return 0;
    }
    file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "mr_api_host: terrain: could not open %s\n", path);
        return 0;
    }
    memset(fixture, 0, sizeof(*fixture));
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, "MTR1", 4) != 0) {
        fprintf(stderr, "mr_api_host: terrain: bad fixture header in %s\n", path);
        fclose(file);
        return 0;
    }
    fixture->height_width = terrain_le32(header + 4);
    fixture->height_height = terrain_le32(header + 8);
    fixture->splat_width = terrain_le32(header + 12);
    fixture->splat_height = terrain_le32(header + 16);
    fixture->layer_count = terrain_le32(header + 20);
    fixture->spacing = terrain_lef32(header + 28);
    fixture->origin_x = terrain_lef32(header + 32);
    fixture->origin_z = terrain_lef32(header + 36);
    for (layer = 0; layer < 4; ++layer) {
        fixture->tiling[layer] = terrain_lef32(header + 40 + 4 * layer);
        fixture->roughness[layer] = terrain_lef32(header + 56 + 4 * layer);
    }
    if (fixture->height_width < 2u || fixture->height_width > MR_TERRAIN_MAX_HEIGHT ||
        fixture->height_height < 2u || fixture->height_height > MR_TERRAIN_MAX_HEIGHT ||
        (uint64_t)fixture->height_width * fixture->height_height >
            (uint64_t)MR_TERRAIN_MAX_HEIGHT * MR_TERRAIN_MAX_HEIGHT ||
        fixture->splat_width < 1u || fixture->splat_width > MR_TERRAIN_MAX_SPLAT ||
        fixture->splat_height < 1u || fixture->splat_height > MR_TERRAIN_MAX_SPLAT ||
        fixture->layer_count < 1u || fixture->layer_count > MR_TERRAIN_MAX_LAYERS) {
        fprintf(stderr, "mr_api_host: terrain: fixture dimensions out of range in %s\n", path);
        fclose(file);
        return 0;
    }
    height_bytes = (size_t)fixture->height_width * fixture->height_height * sizeof(float);
    splat_bytes = (size_t)fixture->splat_width * fixture->splat_height * 4u;
    fixture->heights = (float*)malloc(height_bytes);
    fixture->splat_rgba = (unsigned char*)malloc(splat_bytes);
    if (!fixture->heights || !fixture->splat_rgba ||
        fread(fixture->heights, 1, height_bytes, file) != height_bytes ||
        fread(fixture->splat_rgba, 1, splat_bytes, file) != splat_bytes) {
        fprintf(stderr, "mr_api_host: terrain: truncated fixture %s\n", path);
        fclose(file);
        terrain_release_fixture(fixture);
        return 0;
    }
    fclose(file);
    return 1;
}

static void terrain_fill_desc(const TerrainFixture* fixture, MrTerrainDesc* desc)
{
    static const char* const albedo[4] = {
        "assets/textures/terrain_grass_albedo.png",
        "assets/textures/terrain_rock_albedo.png",
        "assets/textures/terrain_sand_albedo.png",
        "assets/textures/terrain_snow_albedo.png"
    };
    static const char* const normal[4] = {
        "assets/textures/terrain_grass_normal.png",
        "assets/textures/terrain_rock_normal.png",
        "assets/textures/terrain_sand_normal.png",
        "assets/textures/terrain_snow_normal.png"
    };
    MrTerrainDesc value = MR_TERRAIN_DESC_INIT;
    int layer;

    value.size = (uint32_t)sizeof(MrTerrainDesc);
    value.height_width = fixture->height_width;
    value.height_height = fixture->height_height;
    value.splat_width = fixture->splat_width;
    value.splat_height = fixture->splat_height;
    value.layer_count = fixture->layer_count;
    value.spacing = fixture->spacing;
    value.origin_x = fixture->origin_x;
    value.origin_z = fixture->origin_z;
    value.heights = fixture->heights;
    value.splat_rgba = fixture->splat_rgba;
    for (layer = 0; layer < 4; ++layer) {
        if ((uint32_t)layer < fixture->layer_count) {
            value.layer_albedo[layer] = albedo[layer];
            value.layer_normal[layer] = normal[layer];
        }
        value.layer_tiling[layer] = fixture->tiling[layer];
        value.layer_roughness[layer] = fixture->roughness[layer];
    }
    *desc = value;
}

static int terrain_shoot(MrRenderer* renderer, const char* capture, const char* suffix)
{
    char path[600];
    const int written = snprintf(path, sizeof(path), "%s-terrain-%s.bmp", capture, suffix);
    if (written <= 0 || (size_t)written >= sizeof(path)) {
        return 0;
    }
    return mr_capture(renderer, path) == MR_OK;
}

static int terrain_arm(MrRenderer* renderer, const char* model, int32_t scene_index, const char* capture)
{
    static const char* const fixture_names[4] = { "flat", "steep", "blended", "mountain" };
    static const float pose_eye[4][3] = {
        { 0.0f, 8.0f, 74.0f }, { -38.0f, 52.0f, 86.0f },
        { 38.0f, 16.0f, 78.0f }, { -12.0f, 48.0f, 98.0f }
    };
    static const float pose_target[4][3] = {
        { 0.0f, 0.0f, 0.0f }, { 6.0f, 24.0f, 16.0f },
        { 0.0f, 3.0f, -8.0f }, { -8.0f, 10.0f, -5.0f }
    };
    TerrainFixture blended;
    TerrainFixture fixture;
    MrTerrainDesc desc = MR_TERRAIN_DESC_INIT;
    MrTerrainDesc bad = MR_TERRAIN_DESC_INIT;
    MrTerrainParams params = MR_TERRAIN_PARAMS_INIT;
    MrTerrainParams readback = MR_TERRAIN_PARAMS_INIT;
    MrSceneResourceParams resource = MR_SCENE_RESOURCE_PARAMS_INIT;
    MrOverlayParams overlay = MR_OVERLAY_PARAMS_INIT;
    MrShadowParams shadow = MR_SHADOW_PARAMS_INIT;
    uint32_t terrain_id = 0u;
    uint32_t again = 0u;
    uint32_t entity_total = 0u;
    uint32_t entity_index = 0u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int index;
    int frame;
    int captured = 0;

    if (!wait_for_scene(renderer, "terrain", &waited)) {
        return 1;
    }
    printf("mr_api_host: terrain: the village arrived after %d frame(s)\n", waited);
    memset(&blended, 0, sizeof(blended));
    if (!terrain_read_fixture("blended", &blended)) {
        return 1;
    }

    /* Four cascades first: the terrain draws into the shadow pass and casts
     * against the same cascade set as the village buildings. */
    resource.size = (uint32_t)sizeof(resource);
    TERRAIN_EXPECT(mr_get_scene_resource_params(renderer, &resource) == MR_OK,
        "the scene resource get failed");
    resource.shadow_cascades = 4u;
    TERRAIN_EXPECT(mr_set_scene_resource_params(renderer, &resource) == MR_OK,
        "the four-cascade request failed");
    if (!swap_and_wait(renderer, model, scene_index, "terrain", &waited)) {
        terrain_release_fixture(&blended);
        return 1;
    }
    /* The cascade endpoint stops at the 120 m the village occupies; left at 0
     * the four cascades stretch to the camera far plane (tens of km) and no
     * building shadow resolves on the terrain. */
    shadow.size = (uint32_t)sizeof(shadow);
    TERRAIN_EXPECT(mr_get_shadow_params(renderer, &shadow) == MR_OK,
        "the terrain shadow get failed");
    shadow.cascade_max_distance = 120.0f;
    shadow.cascade_blend = 0.25f;
    TERRAIN_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK,
        "the terrain cascade range failed");
    shadow.size = (uint32_t)sizeof(shadow);
    TERRAIN_EXPECT(mr_get_shadow_params(renderer, &shadow) == MR_OK &&
            terrain_near(shadow.cascade_max_distance, 120.0f, 1e-3f) &&
            terrain_near(shadow.cascade_blend, 0.25f, 1e-3f),
        "the cascade range did not read back");

    /* Device-free guards: every malformed descriptor is refused before it can
     * touch the GPU or leave an id behind. */
    terrain_fill_desc(&blended, &desc);
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(NULL, &desc, &terrain_id));
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, NULL, &terrain_id));
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &desc, NULL));
    bad = desc;
    bad.size = (uint32_t)(MR_TERRAIN_DESC_V0_SIZE - 1u);
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.reserved = 1u;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.height_width = 1u;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.layer_count = 5u;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.spacing = 0.0f;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.heights = NULL;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.splat_rgba = NULL;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.layer_albedo[1] = NULL;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &bad, &terrain_id));
    TERRAIN_EXPECT(terrain_id == 0u, "a refused create wrote out_terrain");

    if (mr_terrain_create(renderer, &desc, &terrain_id) != MR_OK) {
        report("mr_terrain_create");
        terrain_release_fixture(&blended);
        return 1;
    }

    readback.size = (uint32_t)sizeof(readback);
    TERRAIN_EXPECT(mr_terrain_get_params(renderer, terrain_id, &readback) == MR_OK &&
            readback.visible == 1u && readback.cast_shadows == 1u &&
            same_float(readback.lod_bias, 0.0f),
        "the terrain defaults are not 1 / 1 / 0");
    params.size = (uint32_t)sizeof(params);
    params.visible = 0u;
    params.cast_shadows = 0u;
    params.lod_bias = 99.0f;
    TERRAIN_EXPECT(mr_terrain_set_params(renderer, terrain_id, &params) == MR_OK,
        "the terrain params write failed");
    readback.size = (uint32_t)sizeof(readback);
    TERRAIN_EXPECT(mr_terrain_get_params(renderer, terrain_id, &readback) == MR_OK &&
            readback.visible == 0u && readback.cast_shadows == 0u &&
            same_float(readback.lod_bias, 4.0f),
        "lod_bias did not clamp to 4");
    params.lod_bias = -99.0f;
    TERRAIN_EXPECT(mr_terrain_set_params(renderer, terrain_id, &params) == MR_OK,
        "the low lod_bias write failed");
    readback.size = (uint32_t)sizeof(readback);
    TERRAIN_EXPECT(mr_terrain_get_params(renderer, terrain_id, &readback) == MR_OK &&
            same_float(readback.lod_bias, -4.0f),
        "lod_bias did not clamp to -4");
    params.visible = 1u;
    params.cast_shadows = 1u;
    params.lod_bias = NAN;
    TERRAIN_REFUSE("mr_terrain_set_params",
        mr_terrain_set_params(renderer, terrain_id, &params));
    readback.size = (uint32_t)sizeof(readback);
    TERRAIN_EXPECT(mr_terrain_get_params(renderer, terrain_id, &readback) == MR_OK &&
            readback.visible == 0u && readback.cast_shadows == 0u &&
            same_float(readback.lod_bias, -4.0f),
        "a refused NaN write moved the terrain params");
    params.visible = 1u;
    params.cast_shadows = 1u;
    params.lod_bias = 0.0f;
    TERRAIN_EXPECT(mr_terrain_set_params(renderer, terrain_id, &params) == MR_OK,
        "restoring the terrain params failed");

    /* Sampling: the origin and the half-cell bilinear midpoint, then the two
     * refusals. */
    {
        const uint32_t width = blended.height_width;
        const float expected_origin = blended.heights[0];
        const float expected_mid = (blended.heights[0] + blended.heights[1] +
            blended.heights[width] + blended.heights[width + 1u]) * 0.25f;
        float sample = -999.0f;
        TERRAIN_EXPECT(mr_terrain_sample_height(renderer, terrain_id,
                blended.origin_x, blended.origin_z, &sample) == MR_OK &&
                terrain_near(sample, expected_origin, 1e-3f),
            "the origin sample is not the first height");
        sample = -999.0f;
        TERRAIN_EXPECT(mr_terrain_sample_height(renderer, terrain_id,
                blended.origin_x + 0.5f * blended.spacing,
                blended.origin_z + 0.5f * blended.spacing, &sample) == MR_OK &&
                terrain_near(sample, expected_mid, 1e-3f),
            "the half-cell sample is not the bilinear midpoint");
        sample = -777.0f;
        TERRAIN_REFUSE("mr_terrain_sample_height",
            mr_terrain_sample_height(renderer, terrain_id, 150.0f, 0.0f, &sample));
        TERRAIN_EXPECT(sample == -777.0f, "an out-of-range sample wrote out_height");
        TERRAIN_REFUSE("mr_terrain_sample_height",
            mr_terrain_sample_height(renderer, terrain_id, 0.0f, 0.0f, NULL));
    }

    /* Ray casts against the center of the blended grid. */
    {
        const uint32_t width = blended.height_width;
        const float center_h = blended.heights[100u * width + 100u];
        MrRay ray = MR_RAY_INIT;
        MrRayHit hit = MR_RAY_HIT_INIT;
        ray.size = (uint32_t)sizeof(ray);
        ray.origin[0] = 0.0f;
        ray.origin[1] = center_h + 40.0f;
        ray.origin[2] = 0.0f;
        ray.direction[0] = 0.0f;
        ray.direction[1] = -2.0f;
        ray.direction[2] = 0.0f;
        hit.size = (uint32_t)sizeof(hit);
        TERRAIN_EXPECT(mr_terrain_raycast(renderer, terrain_id, &ray, &hit) == MR_OK &&
                hit.hit == 1u,
            "the downward terrain raycast missed");
        TERRAIN_EXPECT(terrain_near(hit.position[1], center_h, 1e-2f) &&
                terrain_near(hit.position[0], 0.0f, 2e-2f) &&
                terrain_near(hit.position[2], 0.0f, 2e-2f),
            "the terrain raycast position is off");
        TERRAIN_EXPECT(terrain_near(hit.uv[0], 0.5f, 2e-2f) &&
                terrain_near(hit.uv[1], 0.5f, 2e-2f),
            "the terrain raycast uv is not the splat centre");
        TERRAIN_EXPECT(terrain_near(hit.t, 40.0f, 1e-2f), "the terrain raycast t is not 40");
        TERRAIN_EXPECT(hit.entity_id == MR_ENTITY_ID_NONE &&
                hit.entity_index == MR_ENTITY_INDEX_NONE &&
                hit.primitive == UINT32_MAX && hit.triangle == UINT32_MAX &&
                hit.barycentric[0] == 0.0f && hit.barycentric[1] == 0.0f,
            "the terrain raycast sentinels or barycentric are wrong");
        TERRAIN_EXPECT(hit.normal[1] > 0.5f, "the terrain raycast normal does not face up");
        ray.origin[1] = center_h + 5.0f;
        ray.direction[1] = 1.0f;
        hit.hit = 7u;
        hit.t = 9.0f;
        TERRAIN_EXPECT(mr_terrain_raycast(renderer, terrain_id, &ray, &hit) == MR_OK &&
                hit.hit == 0u && hit.t == 0.0f && hit.position[1] == 0.0f &&
                hit.entity_id == MR_ENTITY_ID_NONE &&
                hit.entity_index == MR_ENTITY_INDEX_NONE &&
                hit.primitive == 0u && hit.triangle == 0u,
            "the upward terrain raycast did not clear the hit record");
        ray.direction[0] = 0.0f;
        ray.direction[1] = 0.0f;
        ray.direction[2] = 0.0f;
        TERRAIN_REFUSE("mr_terrain_raycast",
            mr_terrain_raycast(renderer, terrain_id, &ray, &hit));
        TERRAIN_REFUSE("mr_terrain_raycast",
            mr_terrain_raycast(renderer, terrain_id, NULL, &hit));
    }

    /* Copy proof: mutating the host's input buffers after create must not move
     * the CPU field the renderer kept. */
    {
        const uint32_t width = blended.height_width;
        const float expected = blended.heights[50u * width + 50u];
        const float sx = blended.origin_x + 50.0f * blended.spacing;
        const float sz = blended.origin_z + 50.0f * blended.spacing;
        float sample = -999.0f;
        blended.heights[50u * width + 50u] += 1000.0f;
        blended.splat_rgba[0] = 0u;
        TERRAIN_EXPECT(mr_terrain_sample_height(renderer, terrain_id, sx, sz, &sample) == MR_OK &&
                terrain_near(sample, expected, 1e-3f),
            "the terrain did not copy the host height buffer");
    }

    readback.size = (uint32_t)sizeof(readback);
    TERRAIN_REFUSE("mr_terrain_get_params", mr_terrain_get_params(renderer, 9999u, &readback));
    TERRAIN_REFUSE("mr_terrain_set_params", mr_terrain_set_params(renderer, 9999u, &params));
    TERRAIN_REFUSE("mr_terrain_destroy", mr_terrain_destroy(renderer, 9999u));
    TERRAIN_REFUSE("mr_terrain_destroy", mr_terrain_destroy(NULL, terrain_id));
    TERRAIN_REFUSE("mr_terrain_get_params", mr_terrain_get_params(NULL, terrain_id, &readback));
    again = 0u;
    TERRAIN_REFUSE("mr_terrain_create", mr_terrain_create(renderer, &desc, &again));
    TERRAIN_EXPECT(again == 0u, "a refused second terrain wrote out_terrain");

    TERRAIN_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
        "the terrain destroy failed");
    readback.size = (uint32_t)sizeof(readback);
    TERRAIN_REFUSE("mr_terrain_get_params", mr_terrain_get_params(renderer, terrain_id, &readback));

    /* Ids are not reused, and a successful scene adopt clears the terrain. */
    again = 0u;
    TERRAIN_EXPECT(mr_terrain_create(renderer, &desc, &again) == MR_OK && again != terrain_id,
        "a destroyed terrain id was reused");
    if (again != 0u) {
        TERRAIN_EXPECT(mr_load_model(renderer, model, scene_index) == MR_OK &&
                wait_for_scene(renderer, "terrain", &waited),
            "the terrain adopt reload failed");
        readback.size = (uint32_t)sizeof(readback);
        TERRAIN_REFUSE("mr_terrain_get_params", mr_terrain_get_params(renderer, again, &readback));
    } else {
        ++failures;
    }

    printf("mr_api_host: terrain: API round trips held, clamped lod [-4, 4], %d refusal(s)\n",
        refusals);

    if (capture) {
        for (index = 0; index < 4; ++index) {
            memset(&fixture, 0, sizeof(fixture));
            if (!terrain_read_fixture(fixture_names[index], &fixture)) {
                ++failures;
                continue;
            }
            terrain_fill_desc(&fixture, &bad);
            terrain_id = 0u;
            if (mr_terrain_create(renderer, &bad, &terrain_id) != MR_OK) {
                report("mr_terrain_create fixture");
                ++failures;
                terrain_release_fixture(&fixture);
                continue;
            }
            TERRAIN_EXPECT(csm_set_view(renderer,
                    pose_eye[index][0], pose_eye[index][1], pose_eye[index][2],
                    pose_target[index][0], pose_target[index][1], pose_target[index][2]) &&
                    run_frames(renderer, 16, "terrain") &&
                    terrain_shoot(renderer, capture, fixture_names[index]),
                "a fixture pose or capture failed");
            if (index == 2 || index == 3) {
                shadow.size = (uint32_t)sizeof(shadow);
                TERRAIN_EXPECT(mr_get_shadow_params(renderer, &shadow) == MR_OK,
                    "the terrain shadow get failed");
                shadow.shadows = 0u;
                TERRAIN_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK &&
                        run_frames(renderer, 2, "terrain"),
                    "the no-shadow switch failed");
                {
                    char suffix[32];
                    snprintf(suffix, sizeof(suffix), "%s-noshadow", fixture_names[index]);
                    TERRAIN_EXPECT(terrain_shoot(renderer, capture, suffix),
                        "the no-shadow terrain capture failed");
                }
                shadow.shadows = 1u;
                TERRAIN_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK,
                    "restoring shadows failed");
            }
            TERRAIN_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
                "a fixture terrain destroy failed");
            terrain_release_fixture(&fixture);
        }

        /* All-zero splat weights fall back to layer 0; explicit layer 0 matches. */
        memset(&fixture, 0, sizeof(fixture));
        if (terrain_read_fixture("blended", &fixture)) {
            memset(fixture.splat_rgba, 0,
                (size_t)fixture.splat_width * fixture.splat_height * 4u);
            terrain_fill_desc(&fixture, &bad);
            terrain_id = 0u;
            if (mr_terrain_create(renderer, &bad, &terrain_id) == MR_OK) {
                TERRAIN_EXPECT(csm_set_view(renderer, 38.0f, 16.0f, 78.0f, 0.0f, 3.0f, -8.0f) &&
                        run_frames(renderer, 12, "terrain") &&
                        terrain_shoot(renderer, capture, "zero"),
                    "the zero-weight capture failed");
                TERRAIN_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
                    "the zero-weight terrain destroy failed");
            } else {
                report("mr_terrain_create zero");
                ++failures;
            }
        } else {
            ++failures;
        }
        terrain_release_fixture(&fixture);

        memset(&fixture, 0, sizeof(fixture));
        if (terrain_read_fixture("blended", &fixture)) {
            size_t offset;
            for (offset = 0; offset < (size_t)fixture.splat_width * fixture.splat_height * 4u;
                 offset += 4u) {
                fixture.splat_rgba[offset] = 255u;
                fixture.splat_rgba[offset + 1u] = 0u;
                fixture.splat_rgba[offset + 2u] = 0u;
                fixture.splat_rgba[offset + 3u] = 0u;
            }
            terrain_fill_desc(&fixture, &bad);
            terrain_id = 0u;
            if (mr_terrain_create(renderer, &bad, &terrain_id) == MR_OK) {
                TERRAIN_EXPECT(csm_set_view(renderer, 38.0f, 16.0f, 78.0f, 0.0f, 3.0f, -8.0f) &&
                        run_frames(renderer, 12, "terrain") &&
                        terrain_shoot(renderer, capture, "layer0"),
                    "the layer-0 capture failed");
                TERRAIN_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
                    "the layer-0 terrain destroy failed");
            } else {
                report("mr_terrain_create layer0");
                ++failures;
            }
        } else {
            ++failures;
        }
        terrain_release_fixture(&fixture);

        /* A missing layer texture must not fail the create: the fallback draws. */
        memset(&fixture, 0, sizeof(fixture));
        if (terrain_read_fixture("blended", &fixture)) {
            terrain_fill_desc(&fixture, &bad);
            bad.layer_albedo[1] = "assets/textures/terrain_missing_layer.png";
            terrain_id = 0u;
            if (mr_terrain_create(renderer, &bad, &terrain_id) == MR_OK) {
                TERRAIN_EXPECT(csm_set_view(renderer, 38.0f, 16.0f, 78.0f, 0.0f, 3.0f, -8.0f) &&
                        run_frames(renderer, 12, "terrain") &&
                        terrain_shoot(renderer, capture, "fallback"),
                    "the fallback terrain capture failed");
                TERRAIN_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
                    "the fallback terrain destroy failed");
                printf("mr_api_host: terrain: missing layer fell back and create stayed MR_OK\n");
            } else {
                report("mr_terrain_create fallback");
                ++failures;
            }
        } else {
            ++failures;
        }
        terrain_release_fixture(&fixture);

        /* 120-frame seam sweep in the material debug view: cracks would show
         * the sky through the terrain sheet at the ring boundaries. The scene
         * nodes are hidden for the sweep so the only non-terrain pixels in the
         * ground band are sky showing through a gap. */
        TERRAIN_EXPECT(mr_entity_count(renderer, &entity_total) == MR_OK && entity_total > 0u,
            "the seam entity count failed");
        for (entity_index = 0u; entity_index < entity_total; ++entity_index) {
            TERRAIN_EXPECT(mr_entity_set_visible(renderer, entity_index, 0u) == MR_OK,
                "hiding a scene node for the seam sweep failed");
        }
        overlay.size = (uint32_t)sizeof(overlay);
        TERRAIN_EXPECT(mr_get_overlay_params(renderer, &overlay) == MR_OK,
            "the terrain overlay get failed");
        overlay.debug_view = 4u;
        TERRAIN_EXPECT(mr_set_overlay_params(renderer, &overlay) == MR_OK,
            "the material debug view write failed");
        memset(&fixture, 0, sizeof(fixture));
        if (terrain_read_fixture("blended", &fixture)) {
            terrain_fill_desc(&fixture, &bad);
            terrain_id = 0u;
            if (mr_terrain_create(renderer, &bad, &terrain_id) == MR_OK) {
                if (!run_frames(renderer, 8, "terrain")) {
                    ++failures;
                }
                for (frame = 0; frame < 120; ++frame) {
                    const float t = (float)frame / 119.0f;
                    const float x = -24.0f + 48.0f * t;
                    const float z = 78.0f - 56.0f * t;
                    float sample = 0.0f;
                    float ahead = 0.0f;
                    char suffix[32];
                    if (mr_terrain_sample_height(renderer, terrain_id, x, z, &sample) != MR_OK ||
                        mr_terrain_sample_height(renderer, terrain_id, x, z - 30.0f, &ahead) != MR_OK) {
                        TERRAIN_EXPECT(0, "the seam sample failed");
                        break;
                    }
                    if (!csm_set_view(renderer, x, sample + 3.2f, z, x, ahead + 0.6f, z - 30.0f) ||
                        !run_frames(renderer, 1, "terrain")) {
                        ++failures;
                        break;
                    }
                    snprintf(suffix, sizeof(suffix), "seam-%03d", frame);
                    if (!terrain_shoot(renderer, capture, suffix)) {
                        TERRAIN_EXPECT(0, "a seam capture failed");
                        break;
                    }
                    ++captured;
                }
                TERRAIN_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
                    "the seam terrain destroy failed");
            } else {
                report("mr_terrain_create seam");
                ++failures;
            }
        } else {
            ++failures;
        }
        terrain_release_fixture(&fixture);
        overlay.debug_view = 0u;
        TERRAIN_EXPECT(mr_set_overlay_params(renderer, &overlay) == MR_OK,
            "restoring the overlay view failed");
        for (entity_index = 0u; entity_index < entity_total; ++entity_index) {
            TERRAIN_EXPECT(mr_entity_set_visible(renderer, entity_index, 1u) == MR_OK,
                "restoring a scene node after the seam sweep failed");
        }
        TERRAIN_EXPECT(captured == 120, "the seam sweep stopped early");
        printf("mr_api_host: terrain: seam sweep captured %d frame(s)\n", captured);
        printf("mr_api_host: terrain: flat / steep / blended / mountain / zero / layer0 / "
            "fallback / seam captured\n");
    } else {
        printf("mr_api_host: terrain: no --capture, the draw legs were skipped\n");
    }

    terrain_release_fixture(&blended);

    if (failures != 0) {
        fprintf(stderr, "mr_api_host: terrain: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: terrain: PASS\n");
    return 0;
}

/* M22-04 package-source arm: creates the blended terrain from a .mrpkg mounted
 * through mr_pack_mount (an MTR1 data entry plus four albedo / normal entries),
 * checks the refusals for malformed pack references, and with --capture renders
 * the packed terrain and a host-memory terrain at the same view so the gate can
 * compare them byte for byte. */
#define TERRAIN_PACK_EXPECT(condition, text) ARM_EXPECT("terrain-pack", condition, text)
#define TERRAIN_PACK_REFUSE(entry, call) ARM_REFUSE("terrain-pack", entry, call, refusals)

static int terrain_pack_arm(
    MrRenderer* renderer,
    const char* model,
    int32_t scene_index,
    const char* capture,
    const char* pack_path)
{
    TerrainFixture blended;
    MrTerrainDesc desc = MR_TERRAIN_DESC_INIT;
    MrTerrainDesc bad = MR_TERRAIN_DESC_INIT;
    MrSceneResourceParams resource = MR_SCENE_RESOURCE_PARAMS_INIT;
    MrShadowParams shadow = MR_SHADOW_PARAMS_INIT;
    const char* albedo_names[4];
    const char* normal_names[4];
    const char* albedo_entries[4];
    const char* normal_entries[4];
    uint32_t pack_id = 0u;
    uint32_t terrain_id = 0u;
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int layer;

    if (!wait_for_scene(renderer, "terrain-pack", &waited)) {
        return 1;
    }
    printf("mr_api_host: terrain-pack: the village arrived after %d frame(s)\n", waited);
    memset(&blended, 0, sizeof(blended));
    if (!terrain_read_fixture("blended", &blended)) {
        return 1;
    }
    /* The host path resolves the same texture files; the packed path names the
     * entries the gate put in the package from those files. */
    albedo_names[0] = "assets/textures/terrain_grass_albedo.png";
    albedo_names[1] = "assets/textures/terrain_rock_albedo.png";
    albedo_names[2] = "assets/textures/terrain_sand_albedo.png";
    albedo_names[3] = "assets/textures/terrain_snow_albedo.png";
    normal_names[0] = "assets/textures/terrain_grass_normal.png";
    normal_names[1] = "assets/textures/terrain_rock_normal.png";
    normal_names[2] = "assets/textures/terrain_sand_normal.png";
    normal_names[3] = "assets/textures/terrain_snow_normal.png";
    albedo_entries[0] = "terrain/grass_albedo.png";
    albedo_entries[1] = "terrain/rock_albedo.png";
    albedo_entries[2] = "terrain/sand_albedo.png";
    albedo_entries[3] = "terrain/snow_albedo.png";
    normal_entries[0] = "terrain/grass_normal.png";
    normal_entries[1] = "terrain/rock_normal.png";
    normal_entries[2] = "terrain/sand_normal.png";
    normal_entries[3] = "terrain/snow_normal.png";

    resource.size = (uint32_t)sizeof(resource);
    TERRAIN_PACK_EXPECT(mr_get_scene_resource_params(renderer, &resource) == MR_OK,
        "the scene resource get failed");
    resource.shadow_cascades = 4u;
    TERRAIN_PACK_EXPECT(mr_set_scene_resource_params(renderer, &resource) == MR_OK,
        "the four-cascade request failed");
    if (!swap_and_wait(renderer, model, scene_index, "terrain-pack", &waited)) {
        terrain_release_fixture(&blended);
        return 1;
    }
    shadow.size = (uint32_t)sizeof(shadow);
    TERRAIN_PACK_EXPECT(mr_get_shadow_params(renderer, &shadow) == MR_OK,
        "the terrain-pack shadow get failed");
    shadow.cascade_max_distance = 120.0f;
    shadow.cascade_blend = 0.25f;
    TERRAIN_PACK_EXPECT(mr_set_shadow_params(renderer, &shadow) == MR_OK,
        "the terrain-pack cascade range failed");

    if (mr_pack_mount(renderer, pack_path, &pack_id) != MR_OK) {
        report("mr_pack_mount");
        terrain_release_fixture(&blended);
        fprintf(stderr, "mr_api_host: terrain-pack: FAIL (%d problem(s))\n", failures + 1);
        return 1;
    }
    printf("mr_api_host: terrain-pack: package mounted id=%u\n", pack_id);

    desc.size = (uint32_t)sizeof(desc);
    desc.pack_id = pack_id;
    desc.pack_reserved = 0u;
    desc.pack_entry = "terrain/blended.tbin";
    for (layer = 0; layer < 4; ++layer) {
        desc.layer_albedo[layer] = albedo_entries[layer];
        desc.layer_normal[layer] = normal_entries[layer];
    }

    bad = desc;
    bad.pack_reserved = 1u;
    TERRAIN_PACK_REFUSE("mr_terrain_create (pack_reserved)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.pack_id = 0u;
    TERRAIN_PACK_REFUSE("mr_terrain_create (pack_id)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.pack_id = pack_id + 100u;
    TERRAIN_PACK_REFUSE("mr_terrain_create (mounted pack)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.pack_entry = "terrain/missing.tbin";
    TERRAIN_PACK_REFUSE("mr_terrain_create (missing entry)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.pack_entry = "terrain/grass_albedo.png";
    TERRAIN_PACK_REFUSE("mr_terrain_create (non-tbin entry)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.layer_albedo[1] = "terrain/missing_albedo.png";
    TERRAIN_PACK_REFUSE("mr_terrain_create (missing layer)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.layer_albedo[1] = NULL;
    TERRAIN_PACK_REFUSE("mr_terrain_create (empty layer)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    bad = desc;
    bad.size = (uint32_t)MR_TERRAIN_DESC_V0_SIZE;
    TERRAIN_PACK_REFUSE("mr_terrain_create (v0 span)",
        mr_terrain_create(renderer, &bad, &terrain_id));
    TERRAIN_PACK_EXPECT(terrain_id == 0u, "a refused pack create wrote out_terrain");

    if (mr_terrain_create(renderer, &desc, &terrain_id) != MR_OK) {
        report("mr_terrain_create pack");
        terrain_release_fixture(&blended);
        fprintf(stderr, "mr_api_host: terrain-pack: FAIL (%d problem(s))\n", failures + 1);
        return 1;
    }
    /* The package data was copied and its entries extracted during create;
     * unmounting the pack must not move the terrain or its ongoing decode. */
    TERRAIN_PACK_EXPECT(mr_pack_unmount(renderer, pack_id) == MR_OK,
        "unmounting the pack after create failed");
    {
        const uint32_t width = blended.height_width;
        const float expected = blended.heights[100u * width + 100u];
        float sample = -999.0f;
        TERRAIN_PACK_EXPECT(mr_terrain_sample_height(renderer, terrain_id,
                blended.origin_x + 100.0f * blended.spacing,
                blended.origin_z + 100.0f * blended.spacing, &sample) == MR_OK &&
                terrain_near(sample, expected, 1e-3f),
            "the packed terrain height copy does not match the fixture");
    }
    printf("mr_api_host: terrain-pack: pack source accepted, %d refusal(s)\n", refusals);

    if (capture) {
        TERRAIN_PACK_EXPECT(csm_set_view(renderer, 38.0f, 16.0f, 78.0f, 0.0f, 3.0f, -8.0f) &&
                run_frames(renderer, 16, "terrain-pack") &&
                terrain_shoot(renderer, capture, "packed"),
            "the packed terrain capture failed");
        TERRAIN_PACK_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
            "the packed terrain destroy failed");
        terrain_id = 0u;

        terrain_fill_desc(&blended, &bad);
        if (mr_terrain_create(renderer, &bad, &terrain_id) != MR_OK) {
            report("mr_terrain_create host path");
            ++failures;
        } else {
            TERRAIN_PACK_EXPECT(
                csm_set_view(renderer, 38.0f, 16.0f, 78.0f, 0.0f, 3.0f, -8.0f) &&
                    run_frames(renderer, 16, "terrain-pack") &&
                    terrain_shoot(renderer, capture, "path"),
                "the host-path terrain capture failed");
            TERRAIN_PACK_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
                "the host-path terrain destroy failed");
        }
        printf("mr_api_host: terrain-pack: packed and host-path captures ready\n");
    } else {
        TERRAIN_PACK_EXPECT(mr_terrain_destroy(renderer, terrain_id) == MR_OK,
            "the packed terrain destroy failed");
        printf("mr_api_host: terrain-pack: no --capture, the capture legs were skipped\n");
    }

    terrain_release_fixture(&blended);
    if (failures != 0) {
        fprintf(stderr, "mr_api_host: terrain-pack: FAIL (%d problem(s))\n", failures);
        return 1;
    }
    printf("mr_api_host: terrain-pack: PASS\n");
    return 0;
}

/* M23 fog / weather / particle acceptance arm (C host). */
#define M23_EXPECT(condition, text) ARM_EXPECT("fog-particles", condition, text)
#define M23_REFUSE(entry, call) ARM_REFUSE("fog-particles", entry, call, refusals)
#define M23_UNAVAILABLE(entry, call)                                          \
    do {                                                                      \
        char text_[256];                                                      \
        if ((call) != MR_ERR_UNAVAILABLE) {                                   \
            fprintf(stderr, "mr_api_host: fog-particles: %s did not refuse "  \
                "what it must refuse\n", (entry));                            \
            ++failures;                                                       \
        } else if (mr_get_last_error(text_, (uint32_t)sizeof(text_)) != MR_OK || \
            text_[0] == '\0') {                                               \
            fprintf(stderr, "mr_api_host: fog-particles: %s refused without " \
                "leaving a reason\n", (entry));                               \
            ++failures;                                                       \
        } else {                                                              \
            ++refusals;                                                       \
        }                                                                     \
    } while (0)

static int m23_shoot(MrRenderer* renderer, const char* capture, const char* suffix)
{
    char path[600];
    const int written = snprintf(path, sizeof(path), "%s-fog-particles-%s.bmp", capture, suffix);
    if (written <= 0 || (size_t)written >= sizeof(path)) {
        return 0;
    }
    return mr_capture(renderer, path) == MR_OK;
}

static int fog_particles_arm(
    MrRenderer* renderer,
    const char* model,
    int32_t scene_index,
    const char* capture)
{
    static const char* const atlases[5] = {
        "assets/particles/smoke.png",
        "assets/particles/fire.png",
        "assets/particles/dust.png",
        "assets/particles/rain.png",
        "assets/particles/snow.png"
    };
    static const uint32_t flags[5] = {
        0u, MR_PARTICLE_FLAG_LIT | MR_PARTICLE_FLAG_STRETCH,
        MR_PARTICLE_FLAG_SOFT, MR_PARTICLE_FLAG_ADDITIVE,
        MR_PARTICLE_FLAG_DISABLED
    };
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int index;
    int captured = 0;
    uint32_t emitter = 0u;
    uint32_t last_id = 0u;
    MrFogParams fog = MR_FOG_PARAMS_INIT;
    MrFogParams fog_read = MR_FOG_PARAMS_INIT;
    MrFogParams fog_bad = (MrFogParams)MR_FOG_PARAMS_INIT;
    MrWeatherParams weather = MR_WEATHER_PARAMS_INIT;
    MrWeatherParams weather_read = MR_WEATHER_PARAMS_INIT;
    MrWeatherParams weather_bad = (MrWeatherParams)MR_WEATHER_PARAMS_INIT;
    MrParticleEmitterDesc desc = (MrParticleEmitterDesc)MR_PARTICLE_EMITTER_DESC_INIT;
    MrParticleEmitterDesc changed = MR_PARTICLE_EMITTER_DESC_INIT;
    MrParticleStats stats = MR_PARTICLE_STATS_INIT;
    MrSceneStats scene_before = MR_SCENE_STATS_INIT;
    MrSceneStats scene_after = MR_SCENE_STATS_INIT;
    uint64_t active_before_rain = 0ull;
    uint64_t active_before_far = 0ull;

    if (!wait_for_scene(renderer, "fog-particles", &waited)) {
        return 1;
    }
    printf("mr_api_host: fog-particles: the scene arrived after %d frame(s)\n", waited);

    /* Default identity: zero fog and zero weather. */
    M23_EXPECT(mr_get_fog_params(renderer, &fog_read) == MR_OK &&
            fog_read.mode == 0u && fog_read.density == 0.0f &&
            fog_read.max_opacity == 0.0f && fog_read.color[0] == 0.0f,
        "the default fog is the zero identity");
    M23_EXPECT(mr_get_weather_params(renderer, &weather_read) == MR_OK &&
            weather_read.wind_x == 0.0f && weather_read.rain == 0.0f &&
            weather_read.snow == 0.0f && weather_read.wetness == 0.0f,
        "the default weather is the zero identity");

    /* Guards: short span, unknown mode, non-finite float. */
    fog_bad.size = 4u;
    M23_REFUSE("mr_set_fog_params (short span)", mr_set_fog_params(renderer, &fog_bad));
    fog_bad = fog;
    fog_bad.mode = 4u;
    M23_REFUSE("mr_set_fog_params (mode)", mr_set_fog_params(renderer, &fog_bad));
    fog_bad = fog;
    fog_bad.density = (float)INFINITY;
    M23_REFUSE("mr_set_fog_params (non-finite)", mr_set_fog_params(renderer, &fog_bad));
    weather_bad.size = 4u;
    M23_REFUSE("mr_set_weather_params (short span)", mr_set_weather_params(renderer, &weather_bad));
    weather_bad = weather;
    weather_bad.wind_x = (float)NAN;
    M23_REFUSE("mr_set_weather_params (non-finite)", mr_set_weather_params(renderer, &weather_bad));

    /* Clamping and full round-trip of both global knobs. */
    fog.mode = MR_FOG_MODE_HEIGHT;
    fog.density = 0.02f;
    fog.height_falloff = 0.05f;
    fog.base_height = -1.5f;
    fog.start_distance = -5.0f;
    fog.max_opacity = 1.4f;
    fog.color[0] = -0.3f;
    fog.color[1] = 0.6f;
    fog.color[2] = 0.7f;
    fog.sun_scatter = 2.0f;
    M23_EXPECT(mr_set_fog_params(renderer, &fog) == MR_OK, "the fog write failed");
    M23_EXPECT(mr_get_fog_params(renderer, &fog_read) == MR_OK &&
            fog_read.mode == MR_FOG_MODE_HEIGHT &&
            fog_read.density == 0.02f && fog_read.height_falloff == 0.05f &&
            fog_read.base_height == -1.5f && fog_read.start_distance == 0.0f &&
            fog_read.max_opacity == 1.0f && fog_read.color[0] == 0.0f &&
            fog_read.color[1] == 0.6f && fog_read.color[2] == 0.7f &&
            fog_read.sun_scatter == 1.0f,
        "the fog clamps did not read back");

    weather.wind_x = 1.5f;
    weather.wind_z = -0.7f;
    weather.wetness = 1.4f;
    weather.snow_cover = -0.2f;
    weather.rain = 0.0f;
    weather.snow = 0.0f;
    M23_EXPECT(mr_set_weather_params(renderer, &weather) == MR_OK, "the weather write failed");
    M23_EXPECT(mr_get_weather_params(renderer, &weather_read) == MR_OK &&
            weather_read.wind_x == 1.5f && weather_read.wind_z == -0.7f &&
            weather_read.wetness == 1.0f && weather_read.snow_cover == 0.0f,
        "the weather clamps did not read back");

    /* G5: emitter creation is refused while a load is pending, then G4: both
     * global knobs survive the adopt while the emitter table stays empty. */
    if (mr_load_model(renderer, model, scene_index) != MR_OK) {
        report("mr_load_model for the fog-particles adopt");
        return 1;
    }
    desc = (MrParticleEmitterDesc)MR_PARTICLE_EMITTER_DESC_INIT;
    desc.max_particles = 64u;
    desc.lifetime_min = 1.0f;
    desc.lifetime_max = 2.0f;
    desc.texture_path = atlases[0];
    M23_UNAVAILABLE("mr_particle_emitter_create (pending load)",
        mr_particle_emitter_create(renderer, &desc, &emitter));
    if (!wait_for_scene(renderer, "fog-particles", &waited)) {
        return 1;
    }
    M23_EXPECT(mr_get_fog_params(renderer, &fog_read) == MR_OK &&
            fog_read.mode == MR_FOG_MODE_HEIGHT && fog_read.density == 0.02f,
        "fog did not survive the adopt");
    M23_EXPECT(mr_get_weather_params(renderer, &weather_read) == MR_OK &&
            weather_read.wind_x == 1.5f && weather_read.wetness == 1.0f,
        "weather did not survive the adopt");
    M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
            stats.emitters == 0u && stats.active_particles == 0u &&
            stats.max_particles == 0u && stats.dropped_spawns == 0ull,
        "the adopt left emitters behind");

    /* Five named fixtures with five distinct shading modes. */
    for (index = 0; index < 5; ++index) {
        desc = (MrParticleEmitterDesc)MR_PARTICLE_EMITTER_DESC_INIT;
        desc.flags = flags[index];
        desc.max_particles = 64u;
        desc.atlas_columns = 4u;
        desc.atlas_rows = 4u;
        desc.position[0] = (float)index * 0.7f - 1.4f;
        desc.position[1] = 1.0f;
        desc.lifetime_min = 1.0f;
        desc.lifetime_max = 2.0f;
        desc.size_start = 0.6f;
        desc.size_end = 0.2f;
        desc.velocity_min = 0.5f;
        desc.velocity_max = 1.5f;
        desc.rate = 12.0f;
        desc.gravity[1] = index == 4 ? 0.0f : -0.5f;
        desc.texture_path = atlases[index];
        M23_EXPECT(mr_particle_emitter_create(renderer, &desc, &emitter) == MR_OK &&
                emitter == (uint32_t)(index + 1),
            "an emitter could not be created");
        last_id = emitter;
    }
    M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
            stats.emitters == 5u && stats.max_particles == 320u,
        "the emitter stats did not read back");
    M23_EXPECT(mr_particle_emit(renderer, 1u, 16u) == MR_OK,
        "the immediate burst was refused");

    /* Device-free descriptor guards. */
    changed = desc;
    changed.max_particles = 128u;
    M23_REFUSE("mr_particle_emitter_set_params (max_particles)",
        mr_particle_emitter_set_params(renderer, 1u, &changed));
    changed = desc;
    changed.flags = 1u << 9;
    M23_REFUSE("mr_particle_emitter_set_params (unknown flag)",
        mr_particle_emitter_set_params(renderer, 1u, &changed));
    changed = desc;
    changed.reserved = 1u;
    M23_REFUSE("mr_particle_emitter_set_params (reserved)",
        mr_particle_emitter_set_params(renderer, 1u, &changed));
    changed = desc;
    changed.texture_path = NULL;
    M23_REFUSE("mr_particle_emitter_set_params (no texture)",
        mr_particle_emitter_set_params(renderer, 1u, &changed));
    changed = desc;
    changed.direction[0] = 0.0f;
    changed.direction[1] = 0.0f;
    changed.direction[2] = 0.0f;
    M23_REFUSE("mr_particle_emitter_set_params (zero direction)",
        mr_particle_emitter_set_params(renderer, 1u, &changed));
    changed = desc;
    changed.lifetime_min = 2.0f;
    changed.lifetime_max = 1.0f;
    M23_REFUSE("mr_particle_emitter_set_params (lifetime order)",
        mr_particle_emitter_set_params(renderer, 1u, &changed));
    changed = desc;
    M23_EXPECT(mr_particle_emitter_set_params(renderer, 1u, &changed) == MR_OK,
        "a valid parameter update was refused");
    M23_REFUSE("mr_particle_emitter_set_params (unknown id)",
        mr_particle_emitter_set_params(renderer, 9999u, &changed));
    M23_REFUSE("mr_particle_emitter_destroy (unknown id)",
        mr_particle_emitter_destroy(renderer, 9999u));
    M23_REFUSE("mr_particle_emit (unknown id)", mr_particle_emit(renderer, 9999u, 1u));
    M23_REFUSE("mr_particle_emit (zero count)", mr_particle_emit(renderer, 1u, 0u));
    M23_REFUSE("mr_particle_emitter_create (null desc)",
        mr_particle_emitter_create(renderer, NULL, &emitter));
    M23_REFUSE("mr_particle_stats (null out)", mr_particle_stats(renderer, NULL));

    /* A tiny emitter demonstrates dropped_spawns, then runs four frames. */
    desc = (MrParticleEmitterDesc)MR_PARTICLE_EMITTER_DESC_INIT;
    desc.max_particles = 4u;
    desc.lifetime_min = 5.0f;
    desc.lifetime_max = 5.0f;
    desc.texture_path = atlases[0];
    M23_EXPECT(mr_particle_emitter_create(renderer, &desc, &emitter) == MR_OK &&
            emitter == last_id + 1u,
        "the tiny emitter did not get the next monotonic id");
    M23_EXPECT(mr_particle_emit(renderer, emitter, 20u) == MR_OK, "the tiny burst was refused");
    if (!run_frames(renderer, 4, "fog-particles")) {
        return 1;
    }
    M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
            stats.emitters == 6u && stats.dropped_spawns == 16ull,
        "the dropped spawns were not counted");

    if (capture) {
        /* Rain and snow are stateless GPU precipitation: with the same number
         * of emitter steps, the emitter readout must not depend on them. */
        if (!run_frames(renderer, 2, "fog-particles")) {
            return 1;
        }
        M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK,
            "the dry baseline stats failed");
        active_before_rain = stats.active_particles;
        weather.rain = 0.6f;
        weather.snow = 0.0f;
        weather.wetness = 0.8f;
        M23_EXPECT(mr_set_weather_params(renderer, &weather) == MR_OK &&
                run_frames(renderer, 2, "fog-particles"),
            "the rain leg failed");
        M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
                stats.active_particles == active_before_rain &&
                stats.emitters == 6u && stats.dropped_spawns == 16ull,
            "rain changed the emitter particle count");
        M23_EXPECT(m23_shoot(renderer, capture, "rain"), "the rain capture failed");
        ++captured;

        weather.rain = 0.0f;
        weather.snow = 0.6f;
        weather.snow_cover = 0.5f;
        M23_EXPECT(mr_set_weather_params(renderer, &weather) == MR_OK &&
                run_frames(renderer, 2, "fog-particles"),
            "the snow leg failed");
        M23_EXPECT(m23_shoot(renderer, capture, "snow"), "the snow capture failed");
        ++captured;

        weather.rain = 0.0f;
        weather.snow = 0.0f;
        M23_EXPECT(mr_set_weather_params(renderer, &weather) == MR_OK &&
                run_frames(renderer, 2, "fog-particles"),
            "the emitters leg failed");
        M23_EXPECT(m23_shoot(renderer, capture, "emitters"), "the emitters capture failed");
        ++captured;

        fog.mode = MR_FOG_MODE_OFF;
        fog.density = 0.0f;
        fog.max_opacity = 0.0f;
        weather.wind_x = 0.0f;
        weather.wind_z = 0.0f;
        weather.wetness = 0.0f;
        weather.snow_cover = 0.0f;
        M23_EXPECT(mr_set_fog_params(renderer, &fog) == MR_OK &&
                mr_set_weather_params(renderer, &weather) == MR_OK &&
                run_frames(renderer, 2, "fog-particles"),
            "the off leg failed");
        M23_EXPECT(m23_shoot(renderer, capture, "off"), "the off capture failed");
        ++captured;
    }

    /* M23 follow-up: an emitter outside the camera frustum is culled whole.
     * Its particles keep simulating, but it adds no draw call and no pixel.
     * Warm up past the first continuous spawn so every enabled emitter already
     * owns a batch; the draw-call comparison then isolates the far emitter. */
    if (!run_frames(renderer, 6, "fog-particles")) {
        return 1;
    }
    M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
            mr_scene_stats(renderer, &scene_before) == MR_OK,
        "the pre-cull stats failed");
    active_before_far = stats.active_particles;
    desc = (MrParticleEmitterDesc)MR_PARTICLE_EMITTER_DESC_INIT;
    desc.max_particles = 64u;
    desc.position[0] = 0.0f;
    desc.position[1] = 4.0f;
    desc.position[2] = 4096.0f;
    desc.lifetime_min = 10.0f;
    desc.lifetime_max = 10.0f;
    desc.size_start = 2.0f;
    desc.size_end = 2.0f;
    desc.texture_path = atlases[0];
    M23_EXPECT(mr_particle_emitter_create(renderer, &desc, &emitter) == MR_OK &&
            emitter == last_id + 2u,
        "the far emitter did not get the next id");
    M23_EXPECT(mr_particle_emit(renderer, emitter, 16u) == MR_OK,
        "the far burst was refused");
    if (!run_frames(renderer, 2, "fog-particles")) {
        return 1;
    }
    M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
            stats.emitters == 7u && stats.dropped_spawns == 16ull &&
            stats.active_particles >= active_before_far + 16ull,
        "the far emitter was not simulated");
    M23_EXPECT(mr_scene_stats(renderer, &scene_after) == MR_OK &&
            scene_after.draw_calls == scene_before.draw_calls &&
            scene_after.shadow_draw_calls == scene_before.shadow_draw_calls,
        "the frustum-culled emitter added a draw call");

    /* Destroy every emitter: the readout goes back to zero. */
    for (index = 0; index < 7; ++index) {
        M23_EXPECT(mr_particle_emitter_destroy(renderer, (uint32_t)(index + 1)) == MR_OK,
            "an emitter destroy failed");
    }
    M23_EXPECT(mr_particle_stats(renderer, &stats) == MR_OK &&
            stats.emitters == 0u && stats.active_particles == 0u &&
            stats.max_particles == 0u,
        "destroy did not release the emitters");

    if (failures != 0 || refusals < 18) {
        fprintf(stderr, "mr_api_host: fog-particles: FAIL (%d check(s), %d refusal(s))\n",
            failures, refusals);
        return 1;
    }
    printf("mr_api_host: fog-particles: API round trips held, clamped 0/0/0.5, "
        "%d refusal(s)\n", refusals);
    printf("mr_api_host: fog-particles: rain / snow / emitters / off captured\n");
    printf("mr_api_host: fog-particles: far emitter culled, 16 particle(s) skipped, "
        "draw calls held at %u\n", scene_after.draw_calls);
    printf("mr_api_host: fog-particles: PASS\n");
    (void)captured;
    return 0;
}

/* M26 runtime sky / IBL rebake acceptance arm (C host). */
#define M26_EXPECT(condition, text) ARM_EXPECT("sky", condition, text)
#define M26_REFUSE(entry, call) ARM_REFUSE("sky", entry, call, refusals)
#define M26_UNAVAILABLE(entry, call)                                          \
    do {                                                                      \
        char text_[256];                                                      \
        if ((call) != MR_ERR_UNAVAILABLE) {                                   \
            fprintf(stderr, "mr_api_host: sky: %s did not refuse "            \
                "what it must refuse\n", (entry));                            \
            ++failures;                                                       \
        } else if (mr_get_last_error(text_, (uint32_t)sizeof(text_)) != MR_OK || \
            text_[0] == '\0') {                                               \
            fprintf(stderr, "mr_api_host: sky: %s refused without "           \
                "leaving a reason\n", (entry));                               \
            ++failures;                                                       \
        } else {                                                              \
            ++refusals;                                                       \
        }                                                                     \
    } while (0)

static void m26_sky_preset(MrSkyParams* out, int index)
{
    static const float sun_dir[3][3] = {
        { 0.35f, 0.90f, 0.25f }, { -0.86f, 0.22f, 0.46f }, { -0.32f, 0.55f, -0.77f }
    };
    static const float sun_color[3][3] = {
        { 1.0f, 0.96f, 0.88f }, { 1.35f, 0.52f, 0.18f }, { 0.22f, 0.30f, 0.52f }
    };
    static const float zenith[3][3] = {
        { 0.05f, 0.16f, 0.42f }, { 0.10f, 0.08f, 0.24f }, { 0.008f, 0.012f, 0.035f }
    };
    static const float horizon[3][3] = {
        { 0.55f, 0.70f, 0.88f }, { 0.85f, 0.34f, 0.14f }, { 0.025f, 0.035f, 0.075f }
    };
    static const float ground[3][3] = {
        { 0.10f, 0.10f, 0.09f }, { 0.08f, 0.06f, 0.06f }, { 0.012f, 0.014f, 0.020f }
    };
    int channel;
    *out = (MrSkyParams)MR_SKY_PARAMS_INIT;
    out->mode = MR_SKY_MODE_RUNTIME;
    for (channel = 0; channel < 3; ++channel) {
        out->sun_direction[channel] = sun_dir[index][channel];
        out->sun_color[channel] = sun_color[index][channel];
        out->zenith_color[channel] = zenith[index][channel];
        out->horizon_color[channel] = horizon[index][channel];
        out->ground_color[channel] = ground[index][channel];
    }
}

static int m26_sky_path(const char* capture, const char* suffix, char* path, size_t size)
{
    const int written = snprintf(path, size, "%s-sky-%s.bmp", capture, suffix);
    return written > 0 && (size_t)written < size;
}

static int m26_shoot(MrRenderer* renderer, const char* capture, const char* suffix)
{
    char path[600];
    if (!m26_sky_path(capture, suffix, path, sizeof(path))) {
        return 0;
    }
    return mr_capture(renderer, path) == MR_OK;
}

static int m26_sky_files_equal(const char* capture, const char* first, const char* second)
{
    char path[600];
    char a[4096];
    char b[4096];
    FILE* left = NULL;
    FILE* right = NULL;
    size_t got_a;
    size_t got_b;
    int equal = 1;

    if (!m26_sky_path(capture, first, path, sizeof(path))) {
        return 0;
    }
    left = fopen(path, "rb");
    if (!left) {
        return 0;
    }
    if (!m26_sky_path(capture, second, path, sizeof(path))) {
        fclose(left);
        return 0;
    }
    right = fopen(path, "rb");
    if (!right) {
        fclose(left);
        return 0;
    }
    for (;;) {
        got_a = fread(a, 1u, sizeof(a), left);
        got_b = fread(b, 1u, sizeof(b), right);
        if (got_a != got_b || memcmp(a, b, got_a) != 0) {
            equal = 0;
            break;
        }
        if (got_a == 0u) {
            break;
        }
    }
    fclose(left);
    fclose(right);
    return equal;
}

static int sky_arm(MrRenderer* renderer, const char* capture)
{
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    int index;
    int captured = 0;
    MrSkyParams params = MR_SKY_PARAMS_INIT;
    MrSkyParams read = MR_SKY_PARAMS_INIT;
    MrSkyParams bad = (MrSkyParams)MR_SKY_PARAMS_INIT;
    MrSkyStatus status = MR_SKY_STATUS_INIT;

    if (!wait_for_scene(renderer, "sky", &waited)) {
        return 1;
    }
    printf("mr_api_host: sky: the scene arrived after %d frame(s)\n", waited);

    M26_EXPECT(mr_get_sky_params(renderer, &read) == MR_OK &&
            read.mode == MR_SKY_MODE_LEGACY &&
            read.sun_direction[1] == 1.0f && read.sun_color[0] == 1.0f,
        "the default sky is not the legacy identity");
    M26_EXPECT(mr_sky_status(renderer, &status) == MR_OK &&
            status.pending == 0u && status.generation == 0u &&
            status.baked_generation == 0u && status.last_bake_ms == 0.0f,
        "the initial sky status is not the zero generation");

    bad = (MrSkyParams)MR_SKY_PARAMS_INIT;
    bad.size = 4u;
    M26_REFUSE("mr_set_sky_params short", mr_set_sky_params(renderer, &bad));
    M26_REFUSE("mr_get_sky_params short", mr_get_sky_params(renderer, &bad));
    bad = (MrSkyParams)MR_SKY_PARAMS_INIT;
    bad.mode = 2u;
    M26_REFUSE("mr_set_sky_params mode", mr_set_sky_params(renderer, &bad));
    bad = (MrSkyParams)MR_SKY_PARAMS_INIT;
    bad.sun_direction[0] = NAN;
    M26_REFUSE("mr_set_sky_params nan", mr_set_sky_params(renderer, &bad));
    bad = (MrSkyParams)MR_SKY_PARAMS_INIT;
    bad.zenith_color[2] = INFINITY;
    M26_REFUSE("mr_set_sky_params inf", mr_set_sky_params(renderer, &bad));
    bad = (MrSkyParams)MR_SKY_PARAMS_INIT;
    bad.sun_direction[0] = bad.sun_direction[1] = bad.sun_direction[2] = 0.0f;
    M26_REFUSE("mr_set_sky_params zero direction", mr_set_sky_params(renderer, &bad));
    M26_REFUSE("mr_sky_bake bad mode", mr_sky_bake(renderer, 2u));
    M26_UNAVAILABLE("mr_sky_bake legacy", mr_sky_bake(renderer, MR_SKY_BAKE_FULL));
    {
        MrSkyStatus short_status = (MrSkyStatus)MR_SKY_STATUS_INIT;
        short_status.size = 4u;
        M26_REFUSE("mr_sky_status short", mr_sky_status(renderer, &short_status));
    }

    params = (MrSkyParams)MR_SKY_PARAMS_INIT;
    params.mode = MR_SKY_MODE_RUNTIME;
    params.sun_direction[1] = 6.0f;
    params.sun_color[0] = -1.0f;
    params.sun_color[1] = 0.5f;
    params.sun_color[2] = 2.0f;
    params.horizon_color[0] = -0.25f;
    M26_EXPECT(mr_set_sky_params(renderer, &params) == MR_OK,
        "the clamp round-trip set failed");
    M26_EXPECT(mr_get_sky_params(renderer, &read) == MR_OK &&
            read.mode == MR_SKY_MODE_RUNTIME &&
            read.sun_direction[1] == 1.0f && read.sun_color[0] == 0.0f &&
            read.sun_color[1] == 0.5f && read.sun_color[2] == 2.0f &&
            read.horizon_color[0] == 0.0f,
        "the sky clamps did not read back");
    M26_EXPECT(mr_sky_status(renderer, &status) == MR_OK && status.generation == 1u,
        "the sky generation did not advance");
    for (index = 0; index < 30; ++index) {
        M26_EXPECT(mr_sky_status(renderer, &status) == MR_OK, "mr_sky_status failed");
        if (status.pending == 0u && status.generation == status.baked_generation) {
            break;
        }
        M26_EXPECT(run_frames(renderer, 1, "sky"), "bake frames failed");
    }
    M26_EXPECT(status.baked_generation == 1u && status.pending == 0u &&
            status.last_bake_ms > 0.0f,
        "the first runtime sky bake did not commit");

    if (capture) {
        M26_EXPECT(mr_set_sky_params(renderer, &(MrSkyParams)MR_SKY_PARAMS_INIT) == MR_OK,
            "the legacy restore failed");
        M26_EXPECT(run_frames(renderer, 2, "sky"), "legacy frames failed");
        M26_EXPECT(m26_shoot(renderer, capture, "legacy"), "the legacy capture failed");
        for (index = 0; index < 3; ++index) {
            m26_sky_preset(&params, index);
            M26_EXPECT(mr_set_sky_params(renderer, &params) == MR_OK,
                "a sky preset set failed");
            for (;;) {
                M26_EXPECT(mr_sky_status(renderer, &status) == MR_OK,
                    "mr_sky_status failed");
                if (status.pending == 0u && status.generation == status.baked_generation) {
                    break;
                }
                M26_EXPECT(run_frames(renderer, 1, "sky"), "preset bake frames failed");
            }
            M26_EXPECT(m26_shoot(renderer, capture,
                index == 0 ? "noon" : (index == 1 ? "dusk" : "night")),
                "a sky preset capture failed");
            ++captured;
        }
        m26_sky_preset(&params, 1);
        M26_EXPECT(mr_set_sky_params(renderer, &params) == MR_OK &&
                mr_sky_bake(renderer, MR_SKY_BAKE_FULL) == MR_OK,
            "the explicit FULL rebake failed");
        for (;;) {
            M26_EXPECT(mr_sky_status(renderer, &status) == MR_OK, "mr_sky_status failed");
            if (status.pending == 0u && status.generation == status.baked_generation) {
                break;
            }
            M26_EXPECT(run_frames(renderer, 1, "sky"), "FULL bake frames failed");
        }
        M26_EXPECT(m26_shoot(renderer, capture, "dusk-full"), "the FULL capture failed");
        for (index = 0; index < 20; ++index) {
            m26_sky_preset(&params, index % 3);
            M26_EXPECT(mr_set_sky_params(renderer, &params) == MR_OK,
                "a stress sky switch failed");
            M26_EXPECT(run_frames(renderer, 1, "sky"), "a stress frame failed");
        }
        for (index = 0; index < 60; ++index) {
            M26_EXPECT(mr_sky_status(renderer, &status) == MR_OK, "mr_sky_status failed");
            if (status.pending == 0u && status.generation == status.baked_generation) {
                break;
            }
            M26_EXPECT(run_frames(renderer, 1, "sky"), "stress bake frames failed");
        }
        M26_EXPECT(status.pending == 0u && status.baked_generation == status.generation,
            "the 20-switch stress run left a pending bake");
        M26_EXPECT(mr_set_sky_params(renderer, &(MrSkyParams)MR_SKY_PARAMS_INIT) == MR_OK,
            "the final legacy restore failed");
        M26_EXPECT(run_frames(renderer, 2, "sky"), "final legacy frames failed");
        M26_EXPECT(m26_shoot(renderer, capture, "legacy-return"),
            "the legacy-return capture failed");
        M26_EXPECT(m26_sky_files_equal(capture, "legacy", "legacy-return"),
            "the returned legacy pixel baseline drifted");
    }

    if (failures != 0 || refusals < 9) {
        fprintf(stderr, "mr_api_host: sky: FAIL (%d check(s), %d refusal(s))\n",
            failures, refusals);
        return 1;
    }
    printf("mr_api_host: sky: API round trips held, %d refusal(s)\n", refusals);
    if (capture) {
        printf("mr_api_host: sky: legacy / noon / dusk / night / full / "
            "20-switch stress captured\n");
    }
    printf("mr_api_host: sky: PASS\n");
    (void)captured;
    return 0;
}

/* M27 water body / tier-A params / synchronous analytic sample arm (C host). */
#define M27_EXPECT(condition, text) ARM_EXPECT("water", condition, text)
#define M27_REFUSE(entry, call) ARM_REFUSE("water", entry, call, refusals)

static int m27_water_path(const char* capture, const char* suffix,
    char* path, size_t size)
{
    const int written = snprintf(path, size, "%s-water-%s.bmp", capture, suffix);
    return written > 0 && (size_t)written < size;
}

static void m27_water_capture(MrRenderer* renderer, const char* capture,
    const char* suffix, int* failures)
{
    char path[1024];
    if (!capture || !m27_water_path(capture, suffix, path, sizeof(path))) {
        return;
    }
    if (mr_capture(renderer, path) != MR_OK) {
        fprintf(stderr, "mr_api_host: water: capture %s failed\n", path);
        ++(*failures);
    }
}

static int water_arm(MrRenderer* renderer, const char* capture)
{
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    uint32_t wid = 0u;
    uint32_t next_id = 0u;
    const MrWaterDesc clean_desc = MR_WATER_DESC_INIT;
    MrWaterDesc desc = MR_WATER_DESC_INIT;
    MrWaterDesc bad_desc;
    MrWaterParams params = MR_WATER_PARAMS_INIT;
    MrWaterParams read = MR_WATER_PARAMS_INIT;
    MrWaterSample sample = MR_WATER_SAMPLE_INIT;
    MrWaterSample bad_sample = MR_WATER_SAMPLE_INIT;
    uint32_t ids[MR_WATER_MAX_BODIES];
    int index;

    _Static_assert(sizeof(MrWaterDesc) == 100, "MrWaterDesc must be 100 bytes");
    _Static_assert(sizeof(MrWaterParams) == 36, "MrWaterParams must be 36 bytes");
    _Static_assert(sizeof(MrWaterSample) == 28, "MrWaterSample must be 28 bytes");
    _Static_assert(MR_WATER_DESC_V0_SIZE == 100, "MrWaterDesc v0 span");
    _Static_assert(MR_WATER_PARAMS_V0_SIZE == 36, "MrWaterParams v0 span");
    _Static_assert(MR_WATER_SAMPLE_V0_SIZE == 28, "MrWaterSample v0 span");

    if (!wait_for_scene(renderer, "water", &waited)) {
        return 1;
    }
    printf("mr_api_host: water: the scene arrived after %d frame(s)\n", waited);

    M27_REFUSE("create null", mr_water_create(NULL, &desc, &wid));
    M27_REFUSE("destroy null", mr_water_destroy(NULL, 1u));
    M27_REFUSE("set_params null", mr_water_set_params(NULL, 1u, &params));
    M27_REFUSE("get_params null", mr_water_get_params(NULL, 1u, &read));
    M27_REFUSE("sample null", mr_water_sample(NULL, 1u, 0.0f, 0.0f, &sample));
    M27_REFUSE("destroy unknown", mr_water_destroy(renderer, 999u));
    M27_REFUSE("get_params unknown", mr_water_get_params(renderer, 999u, &read));
    M27_REFUSE("sample unknown",
        mr_water_sample(renderer, 999u, 0.0f, 0.0f, &sample));

    m27_water_capture(renderer, capture, "base", &failures);

    bad_desc = desc;
    bad_desc.size = MR_WATER_DESC_V0_SIZE - 4u;
    M27_REFUSE("create short", mr_water_create(renderer, &bad_desc, &next_id));
    bad_desc = desc;
    bad_desc.flags = 1u << 10;
    M27_REFUSE("create flags", mr_water_create(renderer, &bad_desc, &next_id));
    bad_desc = desc;
    bad_desc.reserved = 1u;
    M27_REFUSE("create reserved", mr_water_create(renderer, &bad_desc, &next_id));
    bad_desc = desc;
    bad_desc.min_x = 30.0f;
    M27_REFUSE("create bounds", mr_water_create(renderer, &bad_desc, &next_id));
    bad_desc = desc;
    bad_desc.wave_length = 0.0f;
    M27_REFUSE("create wave_length", mr_water_create(renderer, &bad_desc, &next_id));
    bad_desc = desc;
    bad_desc.flow_x = NAN;
    M27_REFUSE("create nan", mr_water_create(renderer, &bad_desc, &next_id));

    /* Clamping lands on create and reads back through get_params. */
    desc.flow_x = 80.0f;
    desc.flow_z = 0.0f;
    desc.wave_height = 9.0f;
    desc.wave_speed = 99.0f;
    desc.absorption = 77.0f;
    desc.roughness = -0.5f;
    M27_EXPECT(mr_water_create(renderer, &desc, &wid) == MR_OK && wid == 1u,
        "clamped water create failed or consumed the wrong id");
    M27_EXPECT(mr_water_get_params(renderer, wid, &read) == MR_OK &&
        read.flow_x == MR_WATER_MAX_FLOW && read.flow_z == 0.0f &&
        read.wave_height == MR_WATER_MAX_WAVE_HEIGHT &&
        read.wave_speed == MR_WATER_MAX_FLOW && read.roughness == 0.0f,
        "the water clamps did not read back");

    M27_EXPECT(mr_water_set_params(renderer, wid, &params) == MR_OK,
        "canonical set_params failed");
    M27_EXPECT(run_frames(renderer, 6, "water"), "water frames failed");
    M27_EXPECT(mr_water_sample(renderer, wid, 0.0f, 0.0f, &sample) == MR_OK &&
        sample.inside == 1u && fabsf(sample.surface_y) <= 0.25f + 1.0e-4f,
        "interior water sample is inconsistent");
    M27_EXPECT(mr_water_sample(renderer, wid, 1000.0f, 1000.0f, &sample) == MR_OK &&
        sample.inside == 0u && sample.surface_y == 0.0f && sample.depth == 0.0f &&
        sample.normal[0] == 0.0f && sample.normal[1] == 0.0f &&
        sample.normal[2] == 0.0f,
        "outside water sample is not zeroed");
    M27_REFUSE("sample nan x",
        mr_water_sample(renderer, wid, NAN, 0.0f, &sample));
    bad_sample.size = MR_WATER_SAMPLE_V0_SIZE - 4u;
    M27_REFUSE("sample short",
        mr_water_sample(renderer, wid, 0.0f, 0.0f, &bad_sample));

    m27_water_capture(renderer, capture, "visible", &failures);

    params.visible = 0u;
    M27_EXPECT(mr_water_set_params(renderer, wid, &params) == MR_OK,
        "hide set_params failed");
    M27_EXPECT(run_frames(renderer, 3, "water"), "hidden frames failed");
    M27_EXPECT(mr_water_sample(renderer, wid, 0.0f, 0.0f, &sample) == MR_OK &&
        sample.inside == 0u, "hidden water must report inside = 0");
    m27_water_capture(renderer, capture, "hidden", &failures);
    params.visible = 1u;
    M27_EXPECT(mr_water_set_params(renderer, wid, &params) == MR_OK,
        "show set_params failed");

    ids[0] = wid;
    for (index = 1; index < MR_WATER_MAX_BODIES; ++index) {
        MrWaterDesc extra = clean_desc;
        const float offset = 40.0f * (float)index;
        extra.min_x = offset - 15.0f;
        extra.max_x = offset + 15.0f;
        extra.min_z = -15.0f;
        extra.max_z = 15.0f;
        M27_EXPECT(mr_water_create(renderer, &extra, &ids[index]) == MR_OK &&
            ids[index] == (uint32_t)(index + 1),
            "the water id sequence is not monotonic");
    }
    bad_desc = clean_desc;
    bad_desc.min_x = 400.0f;
    bad_desc.max_x = 430.0f;
    M27_REFUSE("create ninth", mr_water_create(renderer, &bad_desc, &next_id));
    M27_EXPECT(run_frames(renderer, 120, "water"), "120-frame sweep failed");
    M27_EXPECT(mr_water_destroy(renderer, ids[MR_WATER_MAX_BODIES - 1]) == MR_OK,
        "destroy last water failed");
    bad_desc = clean_desc;
    bad_desc.min_x = 400.0f;
    bad_desc.max_x = 430.0f;
    M27_EXPECT(mr_water_create(renderer, &bad_desc, &next_id) == MR_OK &&
        next_id == MR_WATER_MAX_BODIES + 1u,
        "destroyed water id was reused");
    M27_EXPECT(mr_water_destroy(renderer, next_id) == MR_OK,
        "destroy replacement failed");
    for (index = 0; index < MR_WATER_MAX_BODIES - 1; ++index) {
        M27_EXPECT(mr_water_destroy(renderer, ids[index]) == MR_OK,
            "destroy water failed");
    }
    M27_EXPECT(run_frames(renderer, 4, "water"), "post-destroy frames failed");
    m27_water_capture(renderer, capture, "after", &failures);

    if (failures != 0 || refusals < 16) {
        fprintf(stderr, "mr_api_host: water: FAIL (%d check(s), %d refusal(s))\n",
            failures, refusals);
        return 1;
    }
    printf("mr_api_host: water: API round trips held, %d refusal(s)\n", refusals);
    if (capture) {
        printf("mr_api_host: water: base / visible / hidden / after captured\n");
    }
    printf("mr_api_host: water: PASS\n");
    return 0;
}

/* M24 TAA motion vectors + animation layer / clip event arm (C host). */
#define M24_EXPECT(condition, text) ARM_EXPECT("taa-layers", condition, text)
#define M24_REFUSE(entry, call) ARM_REFUSE("taa-layers", entry, call, refusals)

static int m24_shoot(MrRenderer* renderer, const char* capture, const char* suffix)
{
    char path[1024];
    const int written = snprintf(path, sizeof(path), "%s-taa-layers-%s.bmp",
        capture, suffix);
    if (!capture || written <= 0 || (size_t)written >= sizeof(path)) {
        return 0;
    }
    if (mr_capture(renderer, path) != MR_OK) {
        fprintf(stderr, "mr_api_host: taa-layers: capture %s failed\n", path);
        return 0;
    }
    return 1;
}

static int taa_layers_arm(MrRenderer* renderer, const char* capture)
{
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    uint32_t entity = 0u;
    uint32_t clip_count = 0u;
    uint32_t event_id = 0u;
    uint32_t triggered = 0u;
    MrTaaParams taa = MR_TAA_PARAMS_INIT;
    MrTaaParams read = MR_TAA_PARAMS_INIT;
    MrEntityClipLayerParams layer = MR_ENTITY_CLIP_LAYER_PARAMS_INIT;
    MrClipEventDesc event = MR_CLIP_EVENT_DESC_INIT;
    MrClipEventTrigger triggers[8];
    MrPlaybackParams playback = MR_PLAYBACK_PARAMS_INIT;

    _Static_assert(sizeof(MrTaaParams) == 12, "MrTaaParams must be 12 bytes");
    _Static_assert(sizeof(MrEntityClipLayerParams) == 28,
        "MrEntityClipLayerParams must be 28 bytes");
    _Static_assert(sizeof(MrClipEventDesc) == 16, "MrClipEventDesc must be 16 bytes");
    _Static_assert(sizeof(MrClipEventTrigger) == 20, "MrClipEventTrigger must be 20 bytes");
    _Static_assert(MR_TAA_PARAMS_V0_SIZE == 12, "MrTaaParams span");
    _Static_assert(MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE == 28,
        "MrEntityClipLayerParams span");
    _Static_assert(MR_CLIP_EVENT_DESC_V0_SIZE == 16, "MrClipEventDesc span");
    _Static_assert(MR_CLIP_EVENT_TRIGGER_V0_SIZE == 20, "MrClipEventTrigger span");

    if (!wait_for_scene(renderer, "taa-layers", &waited)) {
        return 1;
    }
    printf("mr_api_host: taa-layers: the scene arrived after %d frame(s)\n", waited);

    M24_REFUSE("set_taa_params null", mr_set_taa_params(NULL, &taa));
    M24_REFUSE("get_taa_params null", mr_get_taa_params(NULL, &read));
    M24_REFUSE("layer_set null", mr_entity_clip_layer_set(NULL, 0u, &layer));
    M24_REFUSE("layer_clear null", mr_entity_clip_layer_clear(NULL, 0u, 0u));
    M24_REFUSE("crossfade null", mr_entity_clip_crossfade(NULL, 0u, 0u, NULL, 0.0f));
    M24_REFUSE("clip_event_add null", mr_clip_event_add(NULL, &event, &event_id));
    M24_REFUSE("poll_events null", mr_entity_clip_poll_events(NULL, 0u, triggers, 8u, &triggered));

    if (mr_set_taa_params(renderer, &taa) != MR_ERR_UNAVAILABLE) {
        M24_EXPECT(0, "set_taa_params without TAA did not refuse as UNAVAILABLE");
    } else {
        char reason[256];
        M24_EXPECT(mr_get_last_error(reason, (uint32_t)sizeof(reason)) == MR_OK &&
            reason[0] != '\0',
            "set_taa_params refused without leaving a reason");
        ++refusals;
    }
    {
        MrPassToggleParams toggles = MR_PASS_TOGGLE_PARAMS_INIT;
        MrPassToggleParams restore = MR_PASS_TOGGLE_PARAMS_INIT;
        M24_EXPECT(mr_get_pass_toggle_params(renderer, &restore) == MR_OK,
            "TAA toggle readback failed");
        toggles = restore;
        toggles.taa = 1u;
        M24_EXPECT(mr_set_pass_toggle_params(renderer, &toggles) == MR_OK,
            "enabling TAA failed");
        M24_EXPECT(mr_get_taa_params(renderer, &read) == MR_OK &&
            read.history_weight == 0.9f && read.sharpening == 0.0f,
            "the default TAA params did not read back");
        taa.history_weight = 0.75f;
        taa.sharpening = 0.20f;
        M24_EXPECT(mr_set_taa_params(renderer, &taa) == MR_OK &&
            mr_get_taa_params(renderer, &read) == MR_OK &&
            read.history_weight == 0.75f && read.sharpening == 0.20f,
            "TAA params round trip failed");
        M24_EXPECT(mr_set_pass_toggle_params(renderer, &restore) == MR_OK,
            "restoring TAA toggle failed");
    }

    {
        uint32_t total = 0u;
        uint32_t candidate;
        M24_EXPECT(mr_entity_count(renderer, &total) == MR_OK && total > 0u,
            "the fixture has no entity");
        entity = 0u;
        clip_count = 0u;
        for (candidate = 0u; candidate < total; ++candidate) {
            uint32_t count = 0u;
            if (mr_entity_clip_info(renderer, candidate, 0u, NULL, &count) == MR_OK &&
                count >= 2u) {
                entity = candidate;
                clip_count = count;
                break;
            }
        }
    }
    M24_EXPECT(clip_count >= 2u,
        "the animation_layers fixture needs a multi-clip entity");

    layer.layer = 0u;
    layer.clip_index = 0u;
    layer.flags = MR_ENTITY_CLIP_LAYER_FLAG_LOOP;
    layer.time = 0.1f;
    layer.speed = 1.0f;
    layer.weight = 1.0f;
    M24_EXPECT(mr_entity_clip_layer_set(renderer, entity, &layer) == MR_OK,
        "layer 0 set failed");
    layer.layer = 1u;
    layer.clip_index = 1u;
    layer.flags = MR_ENTITY_CLIP_LAYER_FLAG_LOOP |
        MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE;
    layer.weight = 0.25f;
    M24_EXPECT(mr_entity_clip_layer_set(renderer, entity, &layer) == MR_OK,
        "additive layer 1 set failed");
    if (mr_entity_clip_set_playback(renderer, entity, &playback) != MR_ERR_UNAVAILABLE) {
        M24_EXPECT(0, "legacy playback while layered did not refuse as UNAVAILABLE");
    } else {
        ++refusals;
    }

    event.clip_index = 0u;
    event.event_id = 0x1234u;
    event.time_seconds = 0.5f;
    M24_EXPECT(mr_clip_event_add(renderer, &event, &event_id) == MR_OK,
        "clip event add failed");
    M24_EXPECT(run_frames(renderer, 60, "taa-layers"), "layered frames failed");
    M24_EXPECT(mr_entity_clip_poll_events(renderer, entity, triggers, 8u, &triggered) == MR_OK &&
        triggered >= 1u,
        "no clip event fired across 60 frames");
    if (capture) {
        M24_EXPECT(m24_shoot(renderer, capture, "layers"), "layers capture failed");
    }

    playback.loop = 1u;
    playback.speed = 1.0f;
    M24_EXPECT(mr_entity_clip_crossfade(renderer, entity, 1u, &playback, 0.0f) == MR_OK,
        "crossfade failed");
    M24_EXPECT(mr_entity_clip_layer_clear(renderer, entity,
        MR_ENTITY_CLIP_LAYER_ALL) == MR_OK,
        "clear all layers failed");
    M24_EXPECT(mr_entity_clip_bind(renderer, entity, 0u) == MR_OK,
        "legacy bind failed");
    M24_EXPECT(mr_entity_clip_unbind(renderer, entity) == MR_OK,
        "legacy unbind failed");
    M24_EXPECT(run_frames(renderer, 4, "taa-layers"), "legacy restore frames failed");
    if (capture) {
        M24_EXPECT(m24_shoot(renderer, capture, "legacy-return"),
            "legacy-return capture failed");
    }

    if (failures != 0 || refusals < 9) {
        fprintf(stderr, "mr_api_host: taa-layers: FAIL (%d check(s), %d refusal(s))\n",
            failures, refusals);
        return 1;
    }
    printf("mr_api_host: taa-layers: TAA params, 2 clip(s), %d FIFO trigger(s), "
        "crossfade and legacy path held, %d refusal(s)\n", (int)triggered, refusals);
    if (capture) {
        printf("mr_api_host: taa-layers: layers / legacy-return captured\n");
    }
    printf("mr_api_host: taa-layers: PASS\n");
    return 0;
}

/* M25 instance groups, HZB culling and incremental structural edits (C host). */
#define M25_EXPECT(condition, text) ARM_EXPECT("instances", condition, text)
#define M25_REFUSE(entry, call) ARM_REFUSE("instances", entry, call, refusals)

static int instances_skinned_arm(MrRenderer* renderer, const char* capture);

static int m25_shoot(MrRenderer* renderer, const char* capture, const char* suffix)
{
    char path[1024];
    const int written = snprintf(path, sizeof(path), "%s-instances-%s.bmp",
        capture, suffix);
    if (!capture || written <= 0 || (size_t)written >= sizeof(path)) {
        return 0;
    }
    if (mr_capture(renderer, path) != MR_OK) {
        fprintf(stderr, "mr_api_host: instances: capture %s failed\n", path);
        return 0;
    }
    return 1;
}

static int instances_arm(MrRenderer* renderer, const char* capture)
{
    int failures = 0;
    int refusals = 0;
    int waited = 0;
    uint32_t gid = 0u;
    uint32_t entity = 0u;
    uint32_t index;
    MrInstanceGroupDesc gdesc = MR_INSTANCE_GROUP_DESC_INIT;
    MrInstanceTransform* transforms;
    MrInstanceTransform patch[4];
    MrPassToggleParams toggles = MR_PASS_TOGGLE_PARAMS_INIT;
    MrPassToggleParams readback = MR_PASS_TOGGLE_PARAMS_INIT;
    MrPlaybackParams playback_saved = MR_PLAYBACK_PARAMS_INIT;
    MrPlaybackParams playback_frozen = MR_PLAYBACK_PARAMS_INIT;

    _Static_assert(sizeof(MrInstanceGroupDesc) == 16,
        "MrInstanceGroupDesc must be 16 bytes");
    _Static_assert(sizeof(MrInstanceTransform) == 56,
        "MrInstanceTransform must be 56 bytes");
    _Static_assert(MR_INSTANCE_GROUP_DESC_V0_SIZE == 16, "MrInstanceGroupDesc span");
    _Static_assert(MR_INSTANCE_TRANSFORM_STRIDE == 56, "MrInstanceTransform stride");
    _Static_assert(MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE == 28,
        "MrPassToggleParams occlusion span");
    _Static_assert(MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE == 32,
        "MrPassToggleParams CPU occlusion span");

    if (!wait_for_scene(renderer, "instances", &waited)) {
        return 1;
    }
    printf("mr_api_host: instances: the scene arrived after %d frame(s)\n", waited);

    /* Freeze the villagers' sway so the off / on / hidden captures compare the
     * same pose; restored before the skinned crowd arm starts. */
    if (mr_get_playback_params(renderer, &playback_saved) == MR_OK) {
        playback_frozen = playback_saved;
        playback_frozen.paused = 1u;
        M25_EXPECT(mr_set_playback_params(renderer, &playback_frozen) == MR_OK,
            "instances pause failed");
    } else {
        M25_EXPECT(0, "instances playback readback failed");
    }
    M25_EXPECT(run_frames(renderer, 2, "instances"), "paused frames failed");

    M25_REFUSE("create null", mr_instance_group_create(NULL, &gdesc, &gid));
    M25_REFUSE("destroy null", mr_instance_group_destroy(NULL, 1u));
    M25_REFUSE("set_transforms null",
        mr_instance_group_set_transforms(NULL, 1u, NULL, 0u));
    M25_REFUSE("update_transforms null",
        mr_instance_group_update_transforms(NULL, 1u, 0u, NULL, 0u));
    M25_REFUSE("set_visible null", mr_instance_group_set_visible(NULL, 1u, 1u));

    gdesc.prototype_entity = 0u;
    gdesc.max_instances = 10000u;
    M25_EXPECT(mr_instance_group_create(renderer, &gdesc, &gid) == MR_OK && gid == 1u,
        "static instance group create failed");
    transforms = (MrInstanceTransform*)calloc(10000u, sizeof(MrInstanceTransform));
    M25_EXPECT(transforms != NULL, "calloc for 10000 transforms failed");
    if (!transforms) {
        return 1;
    }
    for (index = 0u; index < 10000u; ++index) {
        MrInstanceTransform* item = &transforms[index];
        item->translation[0] = (float)(index % 100u) * 1.5f - 75.0f;
        item->translation[1] = 0.0f;
        item->translation[2] = (float)(index / 100u) * 1.5f - 75.0f;
        item->rotation[3] = 1.0f;
        item->scale[0] = item->scale[1] = item->scale[2] = 0.4f;
        item->color[0] = item->color[1] = item->color[2] = item->color[3] = 1.0f;
    }
    M25_EXPECT(mr_instance_group_set_transforms(renderer, gid, transforms, 10000u) == MR_OK,
        "set_transforms failed");
    for (index = 0u; index < 4u; ++index) {
        patch[index] = transforms[16u + index];
        patch[index].translation[0] = 3.0f + (float)index;
    }
    M25_EXPECT(mr_instance_group_update_transforms(renderer, gid, 16u, patch, 4u) == MR_OK,
        "dirty patch failed");
    M25_EXPECT(run_frames(renderer, 6, "instances"), "group frames failed");
    if (capture) {
        M25_EXPECT(m25_shoot(renderer, capture, "off"), "off capture failed");
    }

    M25_EXPECT(mr_get_pass_toggle_params(renderer, &toggles) == MR_OK,
        "pass toggle readback failed");
    toggles.occlusion_culling = 1u;
    M25_EXPECT(mr_set_pass_toggle_params(renderer, &toggles) == MR_OK,
        "occlusion culling enable failed");
    M25_EXPECT(mr_get_pass_toggle_params(renderer, &readback) == MR_OK &&
        readback.occlusion_culling == 1u,
        "occlusion culling readback failed");
    toggles.occlusion_culling_cpu = 1u;
    M25_EXPECT(mr_set_pass_toggle_params(renderer, &toggles) == MR_OK,
        "CPU occlusion culling enable failed");
    M25_EXPECT(mr_get_pass_toggle_params(renderer, &readback) == MR_OK &&
        readback.occlusion_culling == 1u &&
        readback.occlusion_culling_cpu == 1u,
        "CPU occlusion culling readback failed");
    toggles.occlusion_culling_cpu = 0u;
    M25_EXPECT(mr_set_pass_toggle_params(renderer, &toggles) == MR_OK,
        "CPU occlusion culling disable failed");
    M25_EXPECT(mr_get_pass_toggle_params(renderer, &readback) == MR_OK &&
        readback.occlusion_culling_cpu == 0u,
        "CPU occlusion culling disable readback failed");
    M25_EXPECT(run_frames(renderer, 6, "instances"), "HZB frames failed");
    if (capture) {
        M25_EXPECT(m25_shoot(renderer, capture, "on"), "on capture failed");
    }
    M25_EXPECT(mr_instance_group_set_visible(renderer, gid, 0u) == MR_OK,
        "hide group failed");
    M25_EXPECT(run_frames(renderer, 4, "instances"), "hidden frames failed");
    if (capture) {
        M25_EXPECT(m25_shoot(renderer, capture, "hidden"), "hidden capture failed");
    }
    M25_EXPECT(mr_instance_group_set_visible(renderer, gid, 1u) == MR_OK,
        "show group failed");
    for (index = 0u; index < 100u; ++index) {
        uint32_t added = 0u;
        M25_EXPECT(mr_entity_add(renderer, 0u, &added) == MR_OK,
            "structural edit add failed");
        if (mr_entity_remove(renderer, added) != MR_OK) {
            M25_EXPECT(0, "structural edit remove failed");
            break;
        }
    }
    M25_EXPECT(run_frames(renderer, 4, "instances"), "post-edit frames failed");
    M25_EXPECT(mr_instance_group_destroy(renderer, gid) == MR_OK,
        "destroy group failed");
    M25_REFUSE("destroy twice", mr_instance_group_destroy(renderer, gid));
    free(transforms);
    M25_EXPECT(mr_set_playback_params(renderer, &playback_saved) == MR_OK,
        "instances resume failed");

    failures += instances_skinned_arm(renderer, capture);

    if (failures != 0 || refusals < 6) {
        fprintf(stderr, "mr_api_host: instances: FAIL (%d check(s), %d refusal(s))\n",
            failures, refusals);
        return 1;
    }
    printf("mr_api_host: instances: 10000 transforms, dirty patch, HZB, "
        "100 structural edit pair(s), %d refusal(s)\n", refusals);
    if (capture) {
        printf("mr_api_host: instances: off / on / hidden captured\n");
    }
    printf("mr_api_host: instances: PASS\n");
    return 0;
}

/* M25-02: 1,000 same-prototype skinned villagers share one palette storage
 * buffer and one draw. The fixture pins the 30-joint villager's root joint at
 * node 18 (mesh node 17); duplicating that subtree copies the skeleton, the
 * skin and the skinned primitive together. */
static int instances_skinned_arm(MrRenderer* renderer, const char* capture)
{
    int failures = 0;
    int index;
    uint32_t copies[1000];
    uint32_t copy_count = 0u;
    uint32_t clip_count = 0u;
    MrSceneStats base = MR_SCENE_STATS_INIT;
    MrSceneStats crowd = MR_SCENE_STATS_INIT;
    MrSceneStats paused = MR_SCENE_STATS_INIT;
    MrEntityTransform move = MR_ENTITY_TRANSFORM_INIT;
    MrPlaybackParams saved = MR_PLAYBACK_PARAMS_INIT;
    MrPlaybackParams playback = MR_PLAYBACK_PARAMS_INIT;
    MrEntityClipLayerParams layers[4];
    MrEntityClipLayerParams template_layer = MR_ENTITY_CLIP_LAYER_PARAMS_INIT;
    const uint32_t villager30_root = 18u;

    /* The group destroy above only takes effect on the next presented frame;
     * render past it so the baseline does not still count the 10,000 group. */
    M25_EXPECT(run_frames(renderer, 2, "instances"), "post-group frames failed");
    M25_EXPECT(mr_scene_stats(renderer, &base) == MR_OK, "crowd baseline stats failed");
    M25_EXPECT(mr_get_playback_params(renderer, &saved) == MR_OK,
        "crowd playback readback failed");
    for (index = 0; index < 1000; ++index) {
        uint32_t created = 0xFFFFFFFFu;
        if (mr_entity_duplicate(renderer, villager30_root, &created) != MR_OK) {
            M25_EXPECT(0, "skinned duplicate was refused");
            break;
        }
        copies[copy_count++] = created;
    }
    M25_EXPECT(copy_count == 1000u, "the skinned crowd did not reach 1000 entities");
    for (index = 0; index < (int)copy_count; ++index) {
        move.translation[0] = (float)(index % 40) * 1.2f - 24.0f;
        move.translation[1] = 0.0f;
        move.translation[2] = (float)(index / 40) * 1.2f - 14.0f;
        if (mr_entity_set_transform(renderer, copies[index], &move) != MR_OK) {
            M25_EXPECT(0, "skinned crowd transform failed");
            break;
        }
    }
    /* A duplicated skeleton resolves the prototype's clip through its node map. */
    if (copy_count > 0u) {
        M25_EXPECT(mr_entity_clip_info(renderer, copies[0], 0u, NULL, &clip_count) == MR_OK &&
            clip_count == 1u, "the duplicated skeleton does not resolve the sway clip");
    }
    M25_EXPECT(run_frames(renderer, 8, "instances"), "crowd frames failed");
    M25_EXPECT(mr_scene_stats(renderer, &crowd) == MR_OK, "crowd stats failed");
    M25_EXPECT(crowd.instances == base.instances + 1000u,
        "crowd instances were not counted per villager");
    M25_EXPECT(crowd.shadow_instances == base.shadow_instances + 1000u,
        "crowd shadow instances were not counted per villager");
    M25_EXPECT(crowd.draw_calls == base.draw_calls,
        "the skinned crowd did not merge into the prototype's draw call");
    M25_EXPECT(crowd.shadow_draw_calls == base.shadow_draw_calls,
        "the skinned crowd did not merge into the prototype's shadow draw call");
    if (capture) {
        M25_EXPECT(m25_shoot(renderer, capture, "crowd"), "crowd capture failed");
    }
    /* M24 4-layer mixing on duplicated skeletons: base, blended and additive. */
    if (copy_count > 0u) {
        for (index = 0; index < 4; ++index) {
            layers[index] = template_layer;
            layers[index].layer = (uint32_t)index;
            layers[index].clip_index = 0u;
            layers[index].flags = MR_ENTITY_CLIP_LAYER_FLAG_LOOP |
                (((index % 2) != 0) ? MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE : 0u);
            layers[index].weight = index == 0 ? 1.0f : (index == 1 ? 0.5f : 0.25f);
        }
        M25_EXPECT(
            mr_entity_clip_layer_set(renderer, copies[0], &layers[0]) == MR_OK &&
            mr_entity_clip_layer_set(renderer, copies[0], &layers[1]) == MR_OK &&
            mr_entity_clip_layer_set(renderer, copies[0], &layers[2]) == MR_OK &&
            mr_entity_clip_layer_set(renderer, copies[0], &layers[3]) == MR_OK,
            "the four-layer table on a duplicated skeleton was refused");
        M25_EXPECT(
            mr_entity_clip_layer_set(renderer, copies[copy_count - 1u], &layers[1]) == MR_OK,
            "the layered duplicate at the end of the crowd was refused");
        M25_EXPECT(run_frames(renderer, 4, "instances"), "layered crowd frames failed");
        M25_EXPECT(
            mr_entity_clip_layer_clear(renderer, copies[0], MR_ENTITY_CLIP_LAYER_ALL) == MR_OK,
            "clearing the four-layer table failed");
        M25_EXPECT(
            mr_entity_clip_layer_clear(renderer, copies[copy_count - 1u],
                MR_ENTITY_CLIP_LAYER_ALL) == MR_OK,
            "clearing the additive layer failed");
    }
    /* Pause the global clip: nothing moves, so the palette upload goes idle. */
    playback = saved;
    playback.paused = 1u;
    M25_EXPECT(mr_set_playback_params(renderer, &playback) == MR_OK, "crowd pause failed");
    M25_EXPECT(run_frames(renderer, 6, "instances"), "paused crowd frames failed");
    M25_EXPECT(mr_scene_stats(renderer, &paused) == MR_OK, "paused crowd stats failed");
    M25_EXPECT(paused.instances == base.instances + 1000u,
        "pausing the crowd changed the drawn instances");
    playback = saved;
    M25_EXPECT(mr_set_playback_params(renderer, &playback) == MR_OK, "crowd resume failed");
    for (index = 0; index < (int)copy_count; ++index) {
        if (mr_entity_remove(renderer, copies[index]) != MR_OK) {
            M25_EXPECT(0, "crowd removal failed");
            break;
        }
    }
    M25_EXPECT(run_frames(renderer, 4, "instances"), "post-crowd frames failed");
    M25_EXPECT(mr_scene_stats(renderer, &crowd) == MR_OK &&
        crowd.instances == base.instances && crowd.draw_calls == base.draw_calls &&
        crowd.shadow_instances == base.shadow_instances,
        "removing the crowd did not restore the draw counters");
    if (failures == 0) {
        printf("mr_api_host: instances: skinned crowd 1000 x 30 joints, 1 draw "
            "(%u -> %u -> %u draw call(s)), clip %u, 4-layer mix, idle upload\n",
            base.draw_calls, crowd.draw_calls, paused.draw_calls, clip_count);
    }
    return failures;
}

int main(int argc, char** argv)
{
    MrDesc desc = MR_DESC_INIT;
    MrRenderer* renderer = NULL;
    const char* model = NULL;
    const char* driver = NULL;
    const char* capture = NULL;
    int frames = 120;
    int selftest_only = 0;
    int want_tier_a = 0;
    int want_tier_b = 0;
    int want_tier_c = 0;
    int want_read_only = 0;
    int want_reload = 0;
    int want_entities = 0;
    int want_introspect = 0;
    int want_material = 0;
    int want_material_override = 0;
    int want_pick = 0;
    int want_lines = 0;
    int want_camera = 0;
    int want_visibility = 0;
    int want_visibility_gaps = 0;
    int want_lights = 0;
    int want_lights_runtime = 0;
    int want_world_sources = 0;
    int want_sprites = 0;
    int want_ticks = 0;
    int want_structure = 0;
    int want_csm = 0;
    int want_terrain = 0;
    int want_terrain_pack = 0;
    const char* terrain_pack = NULL;
    int want_fog_particles = 0;
    int want_sky = 0;
    int want_water = 0;
    int want_taa_layers = 0;
    int want_instances = 0;
    int lights_mode = 0;
    int retained = 0;
    int declare_bytes = 0;
    uint32_t declared = 0u;
    union
    {
        MrDesc view;
        unsigned char bytes[sizeof(MrDesc)];
    } block;
    int number = 0;
    int index;
    int frame;

    for (index = 1; index < argc; ++index) {
        const char* argument = argv[index];
        const char* value = index + 1 < argc ? argv[index + 1] : NULL;
        if (strcmp(argument, "--hidden") == 0) {
            desc.hidden = 1u;
            continue;
        }
        if (strcmp(argument, "--selftest") == 0) {
            selftest_only = 1;
            continue;
        }
        if (strcmp(argument, "--tier-a") == 0) {
            want_tier_a = 1;
            continue;
        }
        if (strcmp(argument, "--tier-b") == 0) {
            want_tier_b = 1;
            continue;
        }
        if (strcmp(argument, "--tier-c") == 0) {
            want_tier_c = 1;
            continue;
        }
        if (strcmp(argument, "--read-only") == 0) {
            want_read_only = 1;
            continue;
        }
        if (strcmp(argument, "--reload") == 0) {
            want_reload = 1;
            continue;
        }
        if (strcmp(argument, "--entities") == 0) {
            want_entities = 1;
            continue;
        }
        if (strcmp(argument, "--introspect") == 0) {
            want_introspect = 1;
            continue;
        }
        if (strcmp(argument, "--material") == 0) {
            want_material = 1;
            continue;
        }
        if (strcmp(argument, "--material-override") == 0) {
            want_material_override = 1;
            continue;
        }
        if (strcmp(argument, "--pick") == 0) {
            want_pick = 1;
            continue;
        }
        if (strcmp(argument, "--lines") == 0) {
            want_lines = 1;
            continue;
        }
        if (strcmp(argument, "--camera-view") == 0) {
            want_camera = 1;
            continue;
        }
        if (strcmp(argument, "--visibility") == 0) {
            want_visibility = 1;
            continue;
        }
        if (strcmp(argument, "--visibility-gaps") == 0) {
            want_visibility_gaps = 1;
            continue;
        }
        if (strcmp(argument, "--structure") == 0) {
            want_structure = 1;
            continue;
        }
        if (strcmp(argument, "--lights") == 0) {
            want_lights = 1;
            continue;
        }
        if (strcmp(argument, "--lights-runtime") == 0) {
            want_lights_runtime = 1;
            continue;
        }
        if (strcmp(argument, "--lights-force-forward-plus") == 0) {
            lights_mode = 1;
            continue;
        }
        if (strcmp(argument, "--lights-disabled") == 0) {
            lights_mode = 2;
            continue;
        }
        if (strcmp(argument, "--sprites") == 0) {
            want_sprites = 1;
            continue;
        }
        if (strcmp(argument, "--world-sources") == 0) {
            want_world_sources = 1;
            continue;
        }
        if (strcmp(argument, "--ticks") == 0) {
            want_ticks = 1;
            continue;
        }
        if (strcmp(argument, "--csm") == 0) {
            want_csm = 1;
            continue;
        }
        if (strcmp(argument, "--terrain") == 0) {
            want_terrain = 1;
            continue;
        }
        if (strcmp(argument, "--fog-particles") == 0) {
            want_fog_particles = 1;
            continue;
        }
        if (strcmp(argument, "--water") == 0) {
            want_water = 1;
            continue;
        }
        if (strcmp(argument, "--sky") == 0) {
            want_sky = 1;
            continue;
        }
        if (strcmp(argument, "--taa-layers") == 0) {
            want_taa_layers = 1;
            continue;
        }
        if (strcmp(argument, "--instances") == 0) {
            want_instances = 1;
            continue;
        }
        if (strcmp(argument, "--retain") == 0) {
            desc.retain_geometry = 1u;
            retained = 1;
            continue;
        }
        if (!value) {
            fprintf(stderr, "mr_api_host: %s needs a value\n", argument);
            usage();
            return 1;
        }
        if (strcmp(argument, "--model") == 0) {
            model = value;
        } else if (strcmp(argument, "--driver") == 0) {
            driver = value;
        } else if (strcmp(argument, "--frames") == 0 && parse_int(value, &frames)) {
            /* keep the parsed count */
        } else if (strcmp(argument, "--width") == 0 && parse_int(value, &number)) {
            desc.width = (uint32_t)number;
        } else if (strcmp(argument, "--height") == 0 && parse_int(value, &number)) {
            desc.height = (uint32_t)number;
        } else if (strcmp(argument, "--msaa") == 0 && parse_int(value, &number)) {
            desc.msaa = (uint32_t)number;
        } else if (strcmp(argument, "--scene") == 0 && parse_int(value, &number)) {
            desc.scene_index = number;
        } else if (strcmp(argument, "--shader-dir") == 0) {
            desc.shader_dir = value;
        } else if (strcmp(argument, "--declare") == 0 && parse_int(value, &number)) {
            declare_bytes = number;
        } else if (strcmp(argument, "--terrain-pack") == 0) {
            want_terrain_pack = 1;
            terrain_pack = value;
        } else if (strcmp(argument, "--capture") == 0) {
            capture = value;
        } else {
            fprintf(stderr, "mr_api_host: unknown or malformed argument \"%s\"\n", argument);
            usage();
            return 1;
        }
        ++index;
    }

    if (selftest_only) {
        return selftest();
    }

    if (frames < 0 || frames > 10000) {
        fputs("mr_api_host: --frames must be within 0..10000\n", stderr);
        return 1;
    }
    /* The swap arm is asked for the path the renderer already holds, and the host
     * has no way to know that path unless the command line says it: mr.h publishes
     * no query for the current model. */
    if (want_reload && !model) {
        fputs("mr_api_host: --reload needs --model PATH\n", stderr);
        return 1;
    }
    /* The tier B arm reaches the load tail the same way, so it needs the same path. */
    if (want_tier_b && !model) {
        fputs("mr_api_host: --tier-b needs --model PATH\n", stderr);
        return 1;
    }
    /* The tier C arm opens and closes that path's window twice, so it needs it too. */
    if (want_tier_c && !model) {
        fputs("mr_api_host: --tier-c needs --model PATH\n", stderr);
        return 1;
    }
    /* The picking arm is the one that reads the verdict --declare produces, so a
     * span with no arm would silently measure nothing. */
    if (declare_bytes != 0 && !want_pick) {
        fputs("mr_api_host: --declare needs --pick\n", stderr);
        return 1;
    }
    /* Every answer the picking arm expects is analytic -- one node, one primitive,
     * twelve triangles spanning +/- 0.75 -- so it needs the cube fixture by name,
     * not the showcase the descriptor defaults to. */
    if (want_pick && !model) {
        fputs("mr_api_host: --pick needs --model PATH\n", stderr);
        return 1;
    }
    /* The line arm sizes its square against the same fixture the picking arm
     * reads: the gizmo clears a cube that spans +/- 0.75 and runs a line behind
     * its front face, which is what makes the depth-free overlay observable. */
    if (want_lines && !model) {
        fputs("mr_api_host: --lines needs --model PATH\n", stderr);
        return 1;
    }
    /* The sprite arm reads the cube fixture's camera and writes a capture per
     * leg, so both the model and the output prefix have to be given. */
    if (want_sprites && (!model || !capture)) {
        fputs("mr_api_host: --sprites needs --model PATH and --capture FILE\n", stderr);
        return 1;
    }
    /* The cascade arm reloads the resident model to reach the load tail that
     * rebuilds the shadow texture array, so it needs the path by name. */
    if (want_csm && !model) {
        fputs("mr_api_host: --csm needs --model PATH\n", stderr);
        return 1;
    }
    /* The terrain arm copies a height grid and renders four fixture terrains,
     * so it takes the village path by name like the cascade arm. */
    if (want_terrain && !model) {
        fputs("mr_api_host: --terrain needs --model PATH\n", stderr);
        return 1;
    }
    if (want_terrain_pack && (!model || !terrain_pack)) {
        fputs("mr_api_host: --terrain-pack needs --model PATH and a package path\n", stderr);
        return 1;
    }
    if (want_fog_particles && !model) {
        fputs("mr_api_host: --fog-particles needs --model PATH\n", stderr);
        return 1;
    }
    if (want_sky && !model) {
        fputs("mr_api_host: --sky needs --model PATH\n", stderr);
        return 1;
    }
    if (want_water && !model) {
        fputs("mr_api_host: --water needs --model PATH\n", stderr);
        return 1;
    }
    if (want_taa_layers && !model) {
        fputs("mr_api_host: --taa-layers needs --model PATH\n", stderr);
        return 1;
    }
    if (want_instances && !model) {
        fputs("mr_api_host: --instances needs --model PATH\n", stderr);
        return 1;
    }

    desc.model_path = model;
    desc.driver = driver;
#ifdef MR_HOST_ASSET_ROOT
    desc.asset_root = MR_HOST_ASSET_ROOT;
#endif

    printf("mr_api_host: ABI %d | libmr %s | driver %s | %ux%u | %d frame(s)\n",
        MR_ABI_VERSION,
        MR_VERSION_STRING,
        driver ? driver : "default",
        desc.width,
        desc.height,
        frames);

    /* --declare is what a host compiled against an older header looks like: the
     * descriptor says it covers fewer bytes than this one has, so the tail it
     * never mentioned is poisoned with 0xDD -- a value that is non-zero on
     * purpose. A library that read past the declared span would act on that
     * byte, and the --pick arm would then get a hit where it must get a
     * refusal. The union is what keeps the block aligned as a MrDesc. */
    if (declare_bytes != 0) {
        declared = (uint32_t)declare_bytes;
        if (declared < MR_DESC_V0_SIZE || declared > (uint32_t)sizeof(MrDesc)) {
            fprintf(stderr,
                "mr_api_host: --declare must be within %u..%u bytes\n",
                MR_DESC_V0_SIZE,
                (uint32_t)sizeof(MrDesc));
            return 1;
        }
        memset(block.bytes, 0xDD, sizeof(block.bytes));
        memcpy(block.bytes, &desc, declared);
        block.view.size = declared;
        /* Only the shortened run says so: every other host in every other gate
         * keeps the output it had before this flag existed. */
        printf("mr_api_host: declaring MrDesc %u of %u bytes, retain_geometry asked %u\n",
            declared,
            (uint32_t)sizeof(MrDesc),
            desc.retain_geometry);
    } else {
        declared = (uint32_t)sizeof(MrDesc);
    }
    renderer = declare_bytes != 0 ? mr_create(&block.view) : mr_create(&desc);
    if (!renderer) {
        report("mr_create failed");
        return 1;
    }

    /* The two light-arm modes are pipeline-family switches: they have to be in
     * place before the first load decides the stage set, which is the load
     * window the C setter is allowed in. */
    if ((want_lights || want_lights_runtime) && lights_mode != 0) {
        MrPipelineParams pipeline = MR_PIPELINE_PARAMS_INIT;
        if (mr_get_pipeline_params(renderer, &pipeline) != MR_OK) {
            report("mr_get_pipeline_params before the light arm");
            mr_destroy(renderer);
            return 1;
        }
        if (lights_mode == 1) {
            pipeline.forward_plus = MR_FORWARD_PLUS_ON;
        }
        if (lights_mode == 2) {
            pipeline.gltf_lights = 0u;
        }
        if (mr_set_pipeline_params(renderer, &pipeline) != MR_OK) {
            report("mr_set_pipeline_params before the light arm");
            mr_destroy(renderer);
            return 1;
        }
    }

    for (frame = 0; frame < frames; ++frame) {
        const MrResult result = mr_begin_frame(renderer, 1.0f / 60.0f);
        if (result != MR_OK) {
            char stage[64];
            snprintf(stage, sizeof(stage), "mr_begin_frame failed at frame %d", frame);
            report(stage);
            mr_destroy(renderer);
            return 1;
        }
    }

    if (want_tier_a && tier_a(renderer) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_tier_b && tier_b(renderer, model, desc.scene_index) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_tier_c && tier_c(renderer, model, desc.scene_index) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_read_only && read_only(renderer) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_reload && reload_model(renderer, model, desc.scene_index) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_entities && entities(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_introspect && introspect(renderer) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_material && material(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_material_override && material_override(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_pick && pick(renderer, declared, retained, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_lines && lines(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_camera && camera_view(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_visibility && visibility_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_visibility_gaps && visibility_gaps(renderer) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_structure && structure_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_lights && lights_arm(renderer, lights_mode, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_lights_runtime &&
        lights_runtime_arm(renderer, lights_mode == 2, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_sprites && sprites_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_world_sources && world_sources_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_ticks && ticks_arm(renderer) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_csm && csm_arm(renderer, model, desc.scene_index, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_terrain && terrain_arm(renderer, model, desc.scene_index, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_terrain_pack &&
        terrain_pack_arm(renderer, model, desc.scene_index, capture, terrain_pack) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_fog_particles &&
        fog_particles_arm(renderer, model, desc.scene_index, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_sky && sky_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_water && water_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_taa_layers && taa_layers_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_instances && instances_arm(renderer, capture) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (capture) {
        /* The host decides when the scene is worth looking at; the library only
         * writes what the renderer holds at that moment. */
        if (mr_capture(renderer, capture) != MR_OK) {
            report("mr_capture failed");
            mr_destroy(renderer);
            return 1;
        }
        printf("mr_api_host: captured %s\n", capture);
    }

    mr_destroy(renderer);
    printf("mr_api_host: %d frame(s) presented, destroyed\n", frames);
    return 0;
}
