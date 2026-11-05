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
        "                   [--entities]\n",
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

    renderer = mr_create(&desc);
    if (!renderer) {
        report("mr_create failed");
        return 1;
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
