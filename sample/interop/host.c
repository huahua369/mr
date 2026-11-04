/* Interop host for the libmr C ABI (M8-01 batch E6).

   Where sample/api/host.c proves that a host needs nothing but mr.h and the
   import library, this one proves the other half of the contract: a host that
   owns its window and, on the full arm, its own GPU device, and hands them in
   through include/mr/mr_interop.h. That needs the two sides to share one SDL
   runtime, so this target links the static form of the ABI; mr.dll embeds SDL
   and a host that loads it has a second copy, whose handles mean nothing here.

   Every arm ends with one PASS line on stdout and exit 0; a refusal arm prints
   the exact text it expected back from mr_get_last_error. */

#include <mr/mr.h>
#include <mr/mr_interop.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INTEROP_USAGE \
    "usage: mr_interop_host --window | --device | --refuse | --span | --events\n" \
    "                     [--model PATH] [--frames N] [--capture PATH]\n" \
    "                     [--driver NAME] [--shader-dir PATH]\n"

/* Same shape as sample/api/host.c: a value that is not a whole number is an
 * argument error, not a frame count of zero, because a zero-frame arm would
 * still print PASS. */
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

/* Reports a failed ABI call the way the library expects: the text is always
 * available, so a bare "mr_create failed" would throw away the reason. */
static void report(const char* stage)
{
    char text[256];
    if (mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK) {
        printf("mr_interop_host: %s: %s\n", stage, text);
    } else {
        printf("mr_interop_host: %s\n", stage);
    }
}

/* A host that refuses to check the returned code is a host that ships a blank
 * window, so the error slot's content is part of every arm's verdict. */
static int expectRefusal(const MrDesc* desc, const char* want)
{
    char text[256];
    MrRenderer* renderer = mr_create(desc);
    if (renderer) {
        printf("mr_interop_host: expected a refusal, got a renderer\n");
        mr_destroy(renderer);
        return 1;
    }
    if (mr_get_last_error(text, (uint32_t)sizeof(text)) != MR_OK || strcmp(text, want) != 0) {
        printf("mr_interop_host: refusal text is \"%s\", wanted \"%s\"\n", text, want);
        return 1;
    }
    printf("mr_interop_host: refused as expected: %s\n", text);
    return 0;
}

/* The device the library asks SDL for, re-declared here: SPIR-V and DXIL, the
 * draw-parameters feature Slang's SV_VertexID lowering needs, and the two
 * storage-image-without-format features the mip chain needs. src/gpu/device.cpp
 * builds the same chain, and the mirror is the point -- a host can satisfy the
 * requirement from the public header alone, which is what mr_interop.h claims.
 * The three numbers are VkPhysicalDeviceShaderDrawParametersFeatures' sType and
 * the two feature indices, hand-mirrored so this host needs no Vulkan headers. */
static SDL_GPUDevice* createHostDevice(const char* driver, char* reason, size_t capacity)
{
    struct DrawParametersFeatures
    {
        Uint32 sType;
        const void* next;
        Uint32 shaderDrawParameters;
    } drawParameters = {1000063000U, NULL, 1U};
    Uint32 vulkan10Features[55];
    SDL_GPUVulkanOptions options;
    SDL_PropertiesID properties;
    SDL_GPUDevice* device;
    size_t index;

    for (index = 0; index < 55; ++index) {
        vulkan10Features[index] = 0U;
    }
    vulkan10Features[31] = 1U;
    vulkan10Features[32] = 1U;

    memset(&options, 0, sizeof(options));
    options.vulkan_api_version = 0x401000U;
    options.feature_list = &drawParameters;
    options.vulkan_10_physical_device_features = vulkan10Features;

    properties = SDL_CreateProperties();
    SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, true);
    /* Property-for-property what src/gpu/device.cpp asks for, including the
     * debug layer off and the Vulkan options only where they are read: the host
     * has to hand over the device the library would have made for itself. */
    SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
    if (driver && *driver) {
        SDL_SetStringProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
    }
    if (!driver || strcmp(driver, "vulkan") == 0) {
        SDL_SetPointerProperty(
            properties, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &options);
    }
    device = SDL_CreateGPUDeviceWithProperties(properties);
    SDL_DestroyProperties(properties);
    if (!device) {
        snprintf(reason, capacity, "%s", SDL_GetError());
    }
    return device;
}

/* The width and height fields of a BMP file header, which is what a capture is
 * stored as. The events arm compares this against the size the host reported
 * through mr_notify_resize rather than guessing from the file listing. */
static int readBmpSize(const char* path, int* width, int* height)
{
    unsigned char header[26];
    FILE* file = fopen(path, "rb");
    size_t got;

    if (!file) {
        return 0;
    }
    got = fread(header, 1, sizeof(header), file);
    fclose(file);
    if (got != sizeof(header) || header[0] != 'B' || header[1] != 'M') {
        return 0;
    }
    *width = (int)((unsigned)header[18] | ((unsigned)header[19] << 8) |
        ((unsigned)header[20] << 16) | ((unsigned)header[21] << 24));
    *height = (int)((unsigned)header[22] | ((unsigned)header[23] << 8) |
        ((unsigned)header[24] << 16) | ((unsigned)header[25] << 24));
    return 1;
}

/* Byte comparison, because a pushed event has to show up in the picture and not
 * merely in a return code. Both files were written by this process. */
static int filesDiffer(const char* first, const char* second)
{
    unsigned char leftBytes[4096];
    unsigned char rightBytes[4096];
    FILE* left = fopen(first, "rb");
    FILE* right = fopen(second, "rb");
    int differ = 0;

    if (!left || !right) {
        if (left) {
            fclose(left);
        }
        if (right) {
            fclose(right);
        }
        return 0;
    }
    for (;;) {
        const size_t leftCount = fread(leftBytes, 1, sizeof(leftBytes), left);
        const size_t rightCount = fread(rightBytes, 1, sizeof(rightBytes), right);
        if (leftCount != rightCount || memcmp(leftBytes, rightBytes, leftCount) != 0) {
            differ = 1;
            break;
        }
        if (leftCount == 0) {
            break;
        }
    }
    fclose(left);
    fclose(right);
    return differ;
}

/* The `<capture>-key.bmp` / `<capture>-mouse.bmp` siblings, derived next to the
 * path the gate handed over so one --capture names the whole set. */
static void derivePath(const char* base, const char* suffix, char* out, size_t capacity)
{
    const char* dot = strrchr(base, '.');
    if (dot) {
        snprintf(out, capacity, "%.*s-%s%s", (int)(dot - base), base, suffix, dot);
    } else {
        snprintf(out, capacity, "%s-%s", base, suffix);
    }
}

/* The input entries' refusals, text included: a host switches on the string, so
 * comparing only the code would hide a wording change the ABI froze. */
static int expectAbiRefusal(const char* stage, MrResult result, const char* want)
{
    char text[256];
    if (result != MR_ERR_INVALID_ARGUMENT) {
        printf("mr_interop_host: events: %s answered %d, wanted %d\n",
            stage, (int)result, (int)MR_ERR_INVALID_ARGUMENT);
        return 1;
    }
    if (mr_get_last_error(text, (uint32_t)sizeof(text)) != MR_OK || strcmp(text, want) != 0) {
        printf("mr_interop_host: events: %s refusal text is \"%s\", wanted \"%s\"\n",
            stage, text, want);
        return 1;
    }
    printf("mr_interop_host: events: %s refused with the frozen text\n", stage);
    return 0;
}

/* The outbound arm (M8-01 batch E7). This is the only host in the tree that
 * owns both halves of one SDL runtime, so this is where the six entries do
 * something a scripting host cannot fake: the getters hand back the very window
 * pointer the host passed in, a notification alone changes the size the library
 * renders at, a minimized frame reports itself skipped while the loader keeps
 * its budget, and a pushed key and a pushed drag each change the next capture. */
static int runEventsArm(MrDesc* desc, SDL_Window* window, const char* capture)
{
    MrRenderer* renderer = NULL;
    MrSceneStats stats = MR_SCENE_STATS_INIT;
    MrCameraParams camera = MR_CAMERA_PARAMS_INIT;
    MrEvent event;
    char keyPath[512];
    char mousePath[512];
    void* nativeWindow = NULL;
    void* nativeDevice = NULL;
    int width = 0;
    int height = 0;
    int failures = 0;
    int frame = 0;
    int index = 0;
    int ready = 0;

    renderer = mr_create(desc);
    if (!renderer) {
        report("events: mr_create failed");
        return 1;
    }

    for (frame = 0; frame < 600 && !ready; ++frame) {
        uint32_t isReady = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("events: mr_begin_frame failed while waiting for the scene");
            mr_destroy(renderer);
            return 1;
        }
        if (mr_is_scene_ready(renderer, &isReady) == MR_OK && isReady) {
            ready = 1;
        }
    }
    if (!ready) {
        printf("mr_interop_host: events: the scene never became ready\n");
        mr_destroy(renderer);
        return 1;
    }

    /* Borrowed in both directions: the window is the host's own pointer, and the
     * device is the library's because this arm adopts only the window. */
    if (mr_get_native_window(renderer, &nativeWindow) != MR_OK ||
        nativeWindow != (void*)window) {
        printf("mr_interop_host: events: mr_get_native_window did not return the "
            "host window\n");
        failures += 1;
    } else {
        printf("mr_interop_host: events: native window is the host's own pointer\n");
    }
    if (mr_get_native_device(renderer, &nativeDevice) != MR_OK || !nativeDevice) {
        printf("mr_interop_host: events: mr_get_native_device returned null\n");
        failures += 1;
    } else {
        printf("mr_interop_host: events: native device borrowed, non-null\n");
    }

    /* From the first notification on, the host owns the drawable size. 640x360
     * is not the window's own 1280x720, so a capture at that size can only come
     * from the renderer reading what it was told. */
    if (mr_notify_resize(renderer, 640u, 360u) != MR_OK) {
        report("events: mr_notify_resize failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    for (frame = 0; frame < 3; ++frame) {
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("events: mr_begin_frame failed after the resize");
            mr_destroy(renderer);
            return failures + 1;
        }
    }
    if (mr_capture(renderer, capture) != MR_OK) {
        report("events: mr_capture failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!readBmpSize(capture, &width, &height) || width != 640 || height != 360) {
        printf("mr_interop_host: events: the capture is %dx%d, wanted 640x360\n",
            width, height);
        failures += 1;
    } else {
        printf("mr_interop_host: events: captured at the host-reported 640x360\n");
    }

    /* Minimized frames advance the loader and draw nothing; the counter is the
     * only place that says so without reading pixels. The restored frame is only
     * asserted to return MR_OK, because the hidden Vulkan swapchain reports no
     * texture and a frame skipped for that reason is not this notification. */
    if (mr_notify_minimize(renderer, 1u) != MR_OK) {
        report("events: mr_notify_minimize(1) failed");
        failures += 1;
    }
    if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
        report("events: mr_begin_frame failed while minimized");
        failures += 1;
    }
    if (mr_scene_stats(renderer, &stats) != MR_OK || stats.frame_skipped != 1u) {
        printf("mr_interop_host: events: the minimized frame reported "
            "frame_skipped=%u\n", (unsigned)stats.frame_skipped);
        failures += 1;
    } else {
        printf("mr_interop_host: events: the minimized frame reported frame_skipped=1\n");
    }
    if (mr_notify_minimize(renderer, 0u) != MR_OK) {
        report("events: mr_notify_minimize(0) failed");
        failures += 1;
    }
    if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
        report("events: mr_begin_frame failed after the restore");
        failures += 1;
    }

    /* A key only moves the camera in fly mode, so the arm asks for fly first. */
    camera.mode = MR_CAMERA_FLY;
    if (mr_set_camera_params(renderer, &camera) != MR_OK) {
        report("events: mr_set_camera_params failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    for (frame = 0; frame < 2; ++frame) {
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("events: mr_begin_frame failed after the mode change");
            mr_destroy(renderer);
            return failures + 1;
        }
    }
    memset(&event, 0, sizeof(event));
    event.size = MR_EVENT_V0_SIZE;
    event.type = MR_EVENT_KEY_DOWN;
    event.key = MR_KEY_W;
    if (mr_push_event(renderer, &event) != MR_OK) {
        report("events: mr_push_event(KEY_DOWN W) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    for (index = 0; index < 12; ++index) {
        if (mr_begin_frame(renderer, 1.0f / 30.0f) != MR_OK) {
            report("events: mr_begin_frame failed while flying forward");
            mr_destroy(renderer);
            return failures + 1;
        }
    }
    event.type = MR_EVENT_KEY_UP;
    if (mr_push_event(renderer, &event) != MR_OK) {
        report("events: mr_push_event(KEY_UP W) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
        report("events: mr_begin_frame failed after the key-up");
        mr_destroy(renderer);
        return failures + 1;
    }
    derivePath(capture, "key", keyPath, sizeof(keyPath));
    if (mr_capture(renderer, keyPath) != MR_OK) {
        report("events: mr_capture(key) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!filesDiffer(capture, keyPath)) {
        printf("mr_interop_host: events: the pushed W did not change the frame\n");
        failures += 1;
    } else {
        printf("mr_interop_host: events: the pushed W moved the fly camera\n");
    }

    /* Back to orbit, where a left-button drag turns the view through the ordinary
     * handleEvent path -- no mouse capture, which a hidden window may refuse. */
    camera.mode = MR_CAMERA_ORBIT;
    if (mr_set_camera_params(renderer, &camera) != MR_OK) {
        report("events: mr_set_camera_params(orbit) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
        report("events: mr_begin_frame failed after returning to orbit");
        mr_destroy(renderer);
        return failures + 1;
    }
    memset(&event, 0, sizeof(event));
    event.size = MR_EVENT_V0_SIZE;
    event.type = MR_EVENT_MOUSE_DOWN;
    event.button = MR_MOUSE_LEFT;
    event.x = 320.0f;
    event.y = 180.0f;
    if (mr_push_event(renderer, &event) != MR_OK) {
        report("events: mr_push_event(MOUSE_DOWN) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    event.type = MR_EVENT_MOUSE_MOVE;
    event.x = 420.0f;
    event.xrel = 100.0f;
    if (mr_push_event(renderer, &event) != MR_OK) {
        report("events: mr_push_event(MOUSE_MOVE) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    event.type = MR_EVENT_MOUSE_UP;
    if (mr_push_event(renderer, &event) != MR_OK) {
        report("events: mr_push_event(MOUSE_UP) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
        report("events: mr_begin_frame failed after the drag");
        mr_destroy(renderer);
        return failures + 1;
    }
    derivePath(capture, "mouse", mousePath, sizeof(mousePath));
    if (mr_capture(renderer, mousePath) != MR_OK) {
        report("events: mr_capture(mouse) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!filesDiffer(keyPath, mousePath)) {
        printf("mr_interop_host: events: the pushed drag did not change the frame\n");
        failures += 1;
    } else {
        printf("mr_interop_host: events: the pushed drag turned the orbit camera\n");
    }

    /* mr_destroy releases the swapchain claim and nothing else, so the host's own
     * window is still alive for the convenience half below. */
    mr_destroy(renderer);
    renderer = NULL;

    /* The same four input entries against a renderer the library owns: the other
     * side of the split, checked with the window this host already has. */
    {
        MrDesc convenience = *desc;
        MrRenderer* plain;
        convenience.interop = NULL;
        plain = mr_create(&convenience);
        if (!plain) {
            report("events: convenience mr_create failed");
            failures += 1;
        } else {
            memset(&event, 0, sizeof(event));
            event.size = MR_EVENT_V0_SIZE;
            event.type = MR_EVENT_KEY_DOWN;
            event.key = MR_KEY_W;
            failures += expectAbiRefusal(
                "mr_push_event",
                mr_push_event(plain, &event),
                "mr_push_event: only an attached renderer takes host events.");
            failures += expectAbiRefusal(
                "mr_notify_resize",
                mr_notify_resize(plain, 640u, 360u),
                "mr_notify_resize: only an attached renderer takes a host window size.");
            failures += expectAbiRefusal(
                "mr_notify_focus",
                mr_notify_focus(plain, 0u),
                "mr_notify_focus: only an attached renderer takes host window "
                "notifications.");
            failures += expectAbiRefusal(
                "mr_notify_minimize",
                mr_notify_minimize(plain, 1u),
                "mr_notify_minimize: only an attached renderer takes host window "
                "notifications.");
            mr_destroy(plain);
        }
    }

    return failures;
}

int main(int argc, char** argv)
{
    MrDesc desc = MR_DESC_INIT;
    MrInteropDesc interop = MR_INTEROP_INIT;
    SDL_Window* window = NULL;
    SDL_GPUDevice* device = NULL;
    MrRenderer* renderer = NULL;
    const char* driver = "direct3d12";
    const char* capture = NULL;
    int arm = 0;
    int frames = 120;
    int frame = 0;
    int failures = 0;
    int index = 1;

    for (; index < argc; ++index) {
        const char* argument = argv[index];
        const char* value = index + 1 < argc ? argv[index + 1] : NULL;
        if (strcmp(argument, "--window") == 0) {
            arm = 1;
        } else if (strcmp(argument, "--device") == 0) {
            arm = 2;
        } else if (strcmp(argument, "--refuse") == 0) {
            arm = 3;
        } else if (strcmp(argument, "--span") == 0) {
            arm = 4;
        } else if (strcmp(argument, "--events") == 0) {
            arm = 5;
        } else if (strcmp(argument, "--model") == 0 && value) {
            desc.model_path = value;
            ++index;
        } else if (strcmp(argument, "--frames") == 0 && value) {
            if (!parse_int(value, &frames) || frames < 1) {
                fputs("mr_interop_host: --frames needs a positive whole number\n", stderr);
                return 2;
            }
            ++index;
        } else if (strcmp(argument, "--capture") == 0 && value) {
            capture = value;
            ++index;
        } else if (strcmp(argument, "--driver") == 0 && value) {
            driver = value;
            ++index;
        } else if (strcmp(argument, "--shader-dir") == 0 && value) {
            desc.shader_dir = value;
            ++index;
        } else {
            fputs(INTEROP_USAGE, stderr);
            return 2;
        }
    }

    if (arm == 0) {
        fputs(INTEROP_USAGE, stderr);
        return 2;
    }

#ifdef MR_HOST_ASSET_ROOT
    desc.asset_root = MR_HOST_ASSET_ROOT;
#endif
    /* Outside the ABI's own defaults: the span arm has to honour --driver too,
     * or the two pixel arms would not be rendering on the same backend. */
    desc.driver = driver;

    /* The refusal arm needs no window and no device: mr_create answers about
     * the descriptor before it creates anything, so this half of the contract is
     * reachable on a machine with no GPU at all. */
    if (arm == 3) {
        interop.sdl_gpu_device = (void*)&interop;
        interop.sdl_window = NULL;
        desc.interop = &interop;
        failures += expectRefusal(
            &desc,
            "mr_create: an adopted GPU device needs the window it presents to.");

        interop.sdl_window = (void*)&interop;
        interop.size = MR_INTEROP_V0_SIZE - 1u;
        failures += expectRefusal(
            &desc, "mr_create: MrInteropDesc.size is below the v0 layout size.");

        printf("mr_interop_host: refusal: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        printf("mr_interop_host: SDL_InitSubSystem failed: %s\n", SDL_GetError());
        return 1;
    }

    if (arm == 5) {
        /* The events arm needs a window but not a device of its own: adopting the
         * window alone is the form a host that shares the GPU device with the
         * library uses, and the getters are checked against what it passed in. */
        if (!capture) {
            fputs("mr_interop_host: --events needs --capture PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        window = SDL_CreateWindow(
            "mr_interop_host | host-owned events",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = NULL;
        desc.interop = &interop;
        printf("mr_interop_host: events: declare MrDesc %u of %u, interop %u of %u\n",
            (unsigned)desc.size,
            (unsigned)sizeof(MrDesc),
            (unsigned)interop.size,
            (unsigned)sizeof(MrInteropDesc));
        failures = runEventsArm(&desc, window, capture);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        printf("mr_interop_host: events: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (arm == 4) {
        /* The span arm is the one that can only be run by a host that owns the
         * memory: the descriptor declares S4's layout, so the interop slot past
         * that span has to exist and be poisoned for a read of it to be visible
         * rather than merely undefined. Nothing here names a window or a device,
         * so the library keeps its own convenience pair. */
        unsigned char block[72];
        MrDesc* old;
        memset(block, 0xDD, sizeof(block));
        memcpy(block, &desc, MR_DESC_SHADER_DIR_SIZE);
        old = (MrDesc*)block;
        old->size = MR_DESC_SHADER_DIR_SIZE;
        if (!old->interop) {
            printf("mr_interop_host: the poisoned span was not written\n");
            return 1;
        }
        printf("mr_interop_host: span: declaring %u of %u bytes, tail poisoned\n",
            (unsigned)MR_DESC_SHADER_DIR_SIZE,
            (unsigned)sizeof(MrDesc));
        renderer = mr_create(old);
    } else {
        window = SDL_CreateWindow(
            "mr_interop_host | host-owned",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        if (arm == 2) {
            char reason[256];
            reason[0] = '\0';
            device = createHostDevice(driver, reason, sizeof(reason));
            if (!device) {
                printf("mr_interop_host: the host device the header promises failed: %s\n",
                    reason);
                return 1;
            }
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = device;
        desc.interop = &interop;
        printf("mr_interop_host: %s: declare MrDesc %u of %u, interop %u of %u\n",
            device ? "device" : "window",
            (unsigned)desc.size,
            (unsigned)sizeof(MrDesc),
            (unsigned)interop.size,
            (unsigned)sizeof(MrInteropDesc));
        renderer = mr_create(&desc);
    }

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
        if (mr_capture(renderer, capture) != MR_OK) {
            report("mr_capture failed");
            mr_destroy(renderer);
            return 1;
        }
        printf("mr_interop_host: captured %s\n", capture);
    }

    /* mr_destroy releases the swapchain claim and nothing else, so the host's own
     * objects are still alive afterwards and only this host can free them. */
    mr_destroy(renderer);
    if (device) {
        SDL_DestroyGPUDevice(device);
    }
    if (window) {
        SDL_DestroyWindow(window);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);

    printf("mr_interop_host: %s: PASS\n", arm == 4 ? "span" : (device ? "device" : "window"));
    return 0;
}
