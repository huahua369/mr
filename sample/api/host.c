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
        "                   [--hidden] [--selftest]\n",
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

int main(int argc, char** argv)
{
    MrDesc desc = MR_DESC_INIT;
    MrRenderer* renderer = NULL;
    const char* model = NULL;
    const char* driver = NULL;
    const char* capture = NULL;
    int frames = 120;
    int selftest_only = 0;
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
