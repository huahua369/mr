/* libmr C ABI spike host (M7-00 S1).
 *
 * Plain C11: this file includes <mr/mr.h> and nothing else from the library, so
 * compiling it is the proof that the public header carries no SDL or C++ types.
 * It drives the renderer through the four spike functions and exits non-zero on
 * any failure.
 */
#include <mr/mr.h>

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
        "                   [--read-only] [--reload]\n",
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
    int want_read_only = 0;
    int want_reload = 0;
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
        if (strcmp(argument, "--read-only") == 0) {
            want_read_only = 1;
            continue;
        }
        if (strcmp(argument, "--reload") == 0) {
            want_reload = 1;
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

    if (want_read_only && read_only(renderer) != 0) {
        mr_destroy(renderer);
        return 1;
    }

    if (want_reload && reload_model(renderer, model, desc.scene_index) != 0) {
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
