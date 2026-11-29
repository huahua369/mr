/* Interop host for the libmr C ABI (M8-01 batch E6).

   Where sample/api/host.c proves that a host needs nothing but mr.h and the
   import library, this one proves the other half of the contract: a host that
   owns its window and, on the full arm, its own GPU device, and hands them in
   through include/mr/mr_interop.h. That needs the two sides to share one SDL
   runtime. The static form puts the library in the host image next to one
   static SDL; the dynamic form has both sides import the same SDL3.dll
   (M15-02). Either way a second, separately linked SDL copy would break it.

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
    "usage: mr_interop_host --window | --device | --refuse | --span\n" \
    "                     --events | --viewport | --lines\n" \
    "                     --multi | --editor | --pack PATH | --add-source PATH\n" \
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

/* A create the state does not allow answers MR_ERR_UNAVAILABLE, not an argument
 * error, so the events helper above cannot be reused: the code and the frozen
 * text are both part of the contract. */
static int expectViewportRefusal(
    MrRenderer* renderer,
    uint32_t width,
    uint32_t height,
    const char* want)
{
    MrViewportDesc desc = MR_VIEWPORT_DESC_INIT;
    MrViewport* viewport = NULL;
    char text[256];
    MrResult result;

    desc.width = width;
    desc.height = height;
    result = mr_viewport_create(renderer, &desc, &viewport);
    if (result != MR_ERR_UNAVAILABLE || viewport) {
        printf("mr_interop_host: viewport: mr_viewport_create answered %d, wanted %d\n",
            (int)result, (int)MR_ERR_UNAVAILABLE);
        return 1;
    }
    if (mr_get_last_error(text, (uint32_t)sizeof(text)) != MR_OK || strcmp(text, want) != 0) {
        printf("mr_interop_host: viewport: create refusal text is \"%s\", wanted \"%s\"\n",
            text, want);
        return 1;
    }
    printf("mr_interop_host: viewport: refused as expected: %s\n", text);
    return 0;
}

/* Reads one lent viewport target back to a BMP. The library lends the texture
 * and nothing else: the copy pass, the wait and the map below are the host's
 * own work on the device it adopted, which is what makes the comparison with
 * mr_capture meaningful rather than two reads of the same library side effect. */
static int saveTextureBmp(
    SDL_GPUDevice* device,
    SDL_GPUTexture* texture,
    int width,
    int height,
    const char* path,
    size_t* nonzeroBytes)
{
    SDL_GPUTransferBufferCreateInfo transferInfo;
    SDL_GPUTransferBuffer* transfer = NULL;
    SDL_GPUCommandBuffer* command = NULL;
    SDL_GPUTextureRegion source;
    SDL_GPUTextureTransferInfo destination;
    SDL_GPUFence* fence = NULL;
    void* mapped = NULL;
    SDL_Surface* surface = NULL;
    size_t byteCount;
    size_t index;
    int saved = 0;

    if (width <= 0 || height <= 0) {
        return 0;
    }
    byteCount = (size_t)width * (size_t)height * 4u;
    memset(&transferInfo, 0, sizeof(transferInfo));
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = (Uint32)byteCount;
    transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
    if (!transfer) {
        printf("mr_interop_host: viewport: SDL_CreateGPUTransferBuffer failed: %s\n",
            SDL_GetError());
        goto done;
    }
    command = SDL_AcquireGPUCommandBuffer(device);
    if (!command) {
        printf("mr_interop_host: viewport: SDL_AcquireGPUCommandBuffer failed: %s\n",
            SDL_GetError());
        goto done;
    }
    {
        SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
        if (!copyPass) {
            printf("mr_interop_host: viewport: SDL_BeginGPUCopyPass failed: %s\n",
                SDL_GetError());
            goto done;
        }
        memset(&source, 0, sizeof(source));
        source.texture = texture;
        source.w = (Uint32)width;
        source.h = (Uint32)height;
        source.d = 1;
        memset(&destination, 0, sizeof(destination));
        destination.transfer_buffer = transfer;
        destination.pixels_per_row = (Uint32)width;
        destination.rows_per_layer = (Uint32)height;
        SDL_DownloadFromGPUTexture(copyPass, &source, &destination);
        SDL_EndGPUCopyPass(copyPass);
    }
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    command = NULL;
    if (!fence) {
        printf("mr_interop_host: viewport: the submit failed: %s\n", SDL_GetError());
        goto done;
    }
    if (!SDL_WaitForGPUFences(device, true, &fence, 1)) {
        printf("mr_interop_host: viewport: SDL_WaitForGPUFences failed: %s\n", SDL_GetError());
        goto done;
    }
    SDL_ReleaseGPUFence(device, fence);
    fence = NULL;
    mapped = SDL_MapGPUTransferBuffer(device, transfer, false);    if (!mapped) {
        printf("mr_interop_host: viewport: SDL_MapGPUTransferBuffer failed: %s\n",
            SDL_GetError());
        goto done;
    }
    if (nonzeroBytes) {
        const unsigned char* bytes = (const unsigned char*)mapped;
        size_t nonzero = 0;
        for (index = 0; index < byteCount; ++index) {
            if (bytes[index] != 0) {
                ++nonzero;
            }
        }
        *nonzeroBytes = nonzero;
    }
    surface = SDL_CreateSurfaceFrom(
        width, height, SDL_PIXELFORMAT_RGBA32, mapped, width * 4);
    if (!surface) {
        printf("mr_interop_host: viewport: SDL_CreateSurfaceFrom failed: %s\n",
            SDL_GetError());
        goto done;
    }
    if (!SDL_SaveBMP(surface, path)) {
        printf("mr_interop_host: viewport: SDL_SaveBMP failed: %s\n", SDL_GetError());
        goto done;
    }
    saved = 1;
done:
    if (surface) {
        SDL_DestroySurface(surface);
    }
    if (mapped) {
        SDL_UnmapGPUTransferBuffer(device, transfer);
    }
    if (fence) {
        SDL_ReleaseGPUFence(device, fence);
    }
    if (command) {
        SDL_CancelGPUCommandBuffer(command);
    }
    if (transfer) {
        SDL_ReleaseGPUTransferBuffer(device, transfer);
    }
    return saved;
}

/* The two ortho captures share a pose and differ only in projection, so the
 * differing byte count is a coverage statement rather than a mere inequality. */
static long countDifferingBytes(const char* first, const char* second)
{
    unsigned char leftBytes[4096];
    unsigned char rightBytes[4096];
    FILE* left = fopen(first, "rb");
    FILE* right = fopen(second, "rb");
    long differing = 0;

    if (!left || !right) {
        if (left) {
            fclose(left);
        }
        if (right) {
            fclose(right);
        }
        return -1;
    }
    for (;;) {
        const size_t leftCount = fread(leftBytes, 1, sizeof(leftBytes), left);
        const size_t rightCount = fread(rightBytes, 1, sizeof(rightBytes), right);
        size_t index;
        if (leftCount != rightCount) {
            differing = -1;
            break;
        }
        for (index = 0; index < leftCount; ++index) {
            if (leftBytes[index] != rightBytes[index]) {
                ++differing;
            }
        }
        if (leftCount == 0) {
            break;
        }
    }
    fclose(left);
    fclose(right);
    return differing;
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

/* Render, wait, take the lent colour target back and write the host's own
 * readback. Three states of one viewport get compared below and the pattern is
 * the viewport arm's, so only the path differs between the six calls. */
static int renderReadback(
    MrRenderer* renderer,
    MrViewport* viewport,
    SDL_GPUDevice* device,
    int width,
    int height,
    const char* path,
    size_t* nonzero)
{
    MrViewportTexture color = MR_VIEWPORT_TEXTURE_INIT;
    if (mr_viewport_render(renderer, viewport) != MR_OK ||
        mr_viewport_wait(renderer, viewport) != MR_OK ||
        mr_viewport_get_color_texture(renderer, viewport, &color) != MR_OK) {
        report("lines: the viewport render failed");
        return 0;
    }
    return saveTextureBmp(
        device, (SDL_GPUTexture*)color.texture, width, height, path, nonzero);
}

/* The multi-viewport arm needs the submit and the wait of one viewport as
 * separate steps, which renderReadback above cannot express: it waits the
 * viewport it just rendered, and the whole point of E6 is that one host frame
 * carries two submits behind one fence. */
static int submitViewport(MrRenderer* renderer, MrViewport* viewport)
{
    if (mr_viewport_render(renderer, viewport) != MR_OK) {
        report("multi: mr_viewport_render failed");
        return 0;
    }
    return 1;
}

static int waitSubmitted(MrRenderer* renderer, MrViewport* viewport)
{
    if (mr_viewport_wait(renderer, viewport) != MR_OK) {
        report("multi: mr_viewport_wait failed");
        return 0;
    }
    return 1;
}

/* Reads one viewport's colour target back after the frame's last submit landed.
 * The size is an argument, not something the helper picks up from the window,
 * because two viewports of one arm deliberately differ in it. */
static int readViewport(
    MrRenderer* renderer,
    MrViewport* viewport,
    SDL_GPUDevice* device,
    int width,
    int height,
    const char* path,
    size_t* nonzero)
{
    MrViewportTexture color = MR_VIEWPORT_TEXTURE_INIT;
    if (mr_viewport_get_color_texture(renderer, viewport, &color) != MR_OK ||
        (int)color.width != width || (int)color.height != height || !color.texture) {
        printf("mr_interop_host: multi: the colour target is %ux%u, wanted %dx%d\n",
            (unsigned)color.width, (unsigned)color.height, width, height);
        return 0;
    }
    return saveTextureBmp(device, (SDL_GPUTexture*)color.texture, width, height, path,
        nonzero);
}

/* The view one viewport draws with. Every pose is framed on the same fixture
 * and the same distance, so the only difference between two pictures is the
 * direction they are looked at from; orthographic swaps the projection only. */
static int poseViewport(
    MrRenderer* renderer,
    MrViewport* viewport,
    int orthographic,
    const float* position,
    const float* target)
{
    MrViewParams view = MR_VIEW_PARAMS_INIT;

    view.size = MR_VIEW_PARAMS_V0_SIZE;
    view.projection = orthographic
        ? MR_PROJECTION_ORTHOGRAPHIC
        : MR_PROJECTION_PERSPECTIVE;
    view.fov_y_radians = 1.0471976f;
    view.near_plane = 0.05f;
    view.far_plane = 100.0f;
    view.ortho_height = 2.0f;
    view.position[0] = position[0];
    view.position[1] = position[1];
    view.position[2] = position[2];
    view.target[0] = target[0];
    view.target[1] = target[1];
    view.target[2] = target[2];
    view.up[0] = 0.0f;
    view.up[1] = 1.0f;
    view.up[2] = 0.0f;
    if (mr_viewport_set_view(renderer, viewport, &view) != MR_OK) {
        report("multi: mr_viewport_set_view failed");
        return 0;
    }
    return 1;
}

/* The multi-viewport arm (M11-06 batch E6). E1 registered that a frame may
 * carry only one viewport, that the size is per viewport, and that the fence is
 * shared, and every one of those claims was made with a second viewport never
 * existing. This arm puts four of them in front of the path and decides each
 * claim in bytes: the pictures are BMPs the host read back off the textures the
 * library lent, so what is compared is the frame an editor would show, not a
 * return code. The four legs are the four ways two viewports can be wrong
 * together -- one pose bleeding into the other's picture, the shared
 * intermediates keeping the size of whoever drew last, the wait landing before
 * the submit it names, and the counters of a frame naming the wrong viewport. */
static int runMultiViewportArm(
    MrDesc* desc,
    SDL_GPUDevice* device,
    const char* capture)
{
    static const float frontPosition[3] = { 2.0f, 1.6f, 2.0f };
    static const float leftPosition[3] = { -2.0f, 1.6f, 2.0f };
    static const float highPosition[3] = { 0.0f, 1.5f, 4.0f };
    static const float originTarget[3] = { 0.0f, 0.0f, 0.0f };
    static const float awayTarget[3] = { 0.0f, 1.5f, 8.0f };
    MrRenderer* renderer = NULL;
    MrViewportDesc sized = MR_VIEWPORT_DESC_INIT;
    MrViewport* first = NULL;
    MrViewport* second = NULL;
    MrViewport* third = NULL;
    MrViewport* fourth = NULL;
    MrViewport* spare = NULL;
    MrSceneStats statsFirst = MR_SCENE_STATS_INIT;
    MrSceneStats statsSecond = MR_SCENE_STATS_INIT;
    MrSceneStats statsPair = MR_SCENE_STATS_INIT;
    char firstSolo[512];
    char secondSolo[512];
    char firstPair[512];
    char secondPair[512];
    char secondOver[512];
    char thirdSized[512];
    char firstAfter[512];
    char text[256];
    int failure = 0;
    int failures = 0;
    int frame = 0;
    int ready = 0;
    size_t nonzero = 0;

    renderer = mr_create(desc);
    if (!renderer) {
        report("multi: mr_create failed");
        return 1;
    }
    if (mr_set_present_mode(renderer, MR_PRESENT_HOST) != MR_OK) {
        report("multi: mr_set_present_mode(MR_PRESENT_HOST) failed");
        mr_destroy(renderer);
        return 1;
    }
    for (frame = 0; frame < 600 && !ready; ++frame) {
        uint32_t isReady = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("multi: mr_begin_frame failed while waiting for the scene");
            mr_destroy(renderer);
            return 1;
        }
        if (mr_is_scene_ready(renderer, &isReady) == MR_OK && isReady) {
            ready = 1;
        }
    }
    if (!ready) {
        printf("mr_interop_host: multi: the scene never became ready\n");
        mr_destroy(renderer);
        return 1;
    }

    derivePath(capture, "multi-a-solo", firstSolo, sizeof(firstSolo));
    derivePath(capture, "multi-b-solo", secondSolo, sizeof(secondSolo));
    derivePath(capture, "multi-a-pair", firstPair, sizeof(firstPair));
    derivePath(capture, "multi-b-pair", secondPair, sizeof(secondPair));
    derivePath(capture, "multi-b-overwait", secondOver, sizeof(secondOver));
    derivePath(capture, "multi-c-size", thirdSized, sizeof(thirdSized));
    derivePath(capture, "multi-a-after-c", firstAfter, sizeof(firstAfter));

    /* The two 640x360 viewports differ only in which way they look, and both
     * solo pictures have to be worth reading before the pair means anything. */
    sized.width = 640u;
    sized.height = 360u;
    if (mr_viewport_create(renderer, &sized, &first) != MR_OK ||
        mr_viewport_create(renderer, &sized, &second) != MR_OK || !first || !second) {
        report("multi: the two solo viewports were not created");
        mr_destroy(renderer);
        return 1;
    }
    if (!poseViewport(renderer, first, 0, frontPosition, originTarget) ||
        !poseViewport(renderer, second, 0, leftPosition, originTarget)) {
        printf("mr_interop_host: multi: a solo pose was not accepted\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!submitViewport(renderer, first) || !waitSubmitted(renderer, first) ||
        !readViewport(renderer, first, device, 640, 360, firstSolo, &nonzero) ||
        nonzero == 0) {
        printf("mr_interop_host: multi: the first solo picture is not there\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!submitViewport(renderer, second) || !waitSubmitted(renderer, second) ||
        !readViewport(renderer, second, device, 640, 360, secondSolo, &nonzero) ||
        nonzero == 0) {
        printf("mr_interop_host: multi: the second solo picture is not there\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    {
        const long differing = countDifferingBytes(firstSolo, secondSolo);
        if (differing <= 0) {
            printf("mr_interop_host: multi: the two solo poses do not differ "
                "(%ld bytes)\n", differing);
            failures += 1;
        } else {
            printf("mr_interop_host: multi: the two solo poses differ by %ld bytes\n",
                differing);
        }
    }

    /* One host frame, two submits and no wait between them. Each picture must
     * still be its own, and each must be the picture the same viewport drew
     * alone: that is the whole of 「一帧两个视口、同一场景两个视角」 judged by
     * bytes rather than by exit codes. */
    if (!submitViewport(renderer, first) || !submitViewport(renderer, second) ||
        !waitSubmitted(renderer, second) ||
        !readViewport(renderer, first, device, 640, 360, firstPair, NULL) ||
        !readViewport(renderer, second, device, 640, 360, secondPair, NULL)) {
        printf("mr_interop_host: multi: the paired frame did not read back\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!filesDiffer(firstPair, secondPair)) {
        printf("mr_interop_host: multi: the two viewports of one frame are the "
            "same picture\n");
        failures += 1;
    } else {
        printf("mr_interop_host: multi: one frame holds two different pictures\n");
    }
    if (!filesDiffer(firstPair, firstSolo) && !filesDiffer(secondPair, secondSolo)) {
        printf("mr_interop_host: multi: both paired pictures match their solo draws\n");
    } else {
        printf("mr_interop_host: multi: a paired picture differs from its solo draw\n");
        failures += 1;
    }

    /* The over-wait the shared fence allows: waiting for the viewport that was
     * not submitted last still drains the frame, so the second viewport's
     * picture has to be complete. Reading it after that wait is the only way to
     * tell an over-wait from an under-wait. */
    if (!submitViewport(renderer, first) || !submitViewport(renderer, second) ||
        !waitSubmitted(renderer, first) ||
        !readViewport(renderer, second, device, 640, 360, secondOver, NULL)) {
        printf("mr_interop_host: multi: the over-wait leg did not read back\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (filesDiffer(secondOver, secondSolo)) {
        printf("mr_interop_host: multi: waiting for the first viewport left the "
            "second one short\n");
        failures += 1;
    } else {
        printf("mr_interop_host: multi: one fence covers every submit of the frame\n");
    }

    /* The third viewport deliberately differs in size, and the orthographic
     * projection is what makes the 960x540 frame comparable to the 640x360 one
     * in its own right: the shared intermediates take the size of whoever drew
     * last, so the first viewport's picture has to survive coming back after a
     * larger neighbour used them. */
    sized.width = 960u;
    sized.height = 540u;
    if (mr_viewport_create(renderer, &sized, &third) != MR_OK || !third) {
        report("multi: the 960x540 viewport was not created");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!poseViewport(renderer, third, 1, highPosition, originTarget)) {
        printf("mr_interop_host: multi: the orthographic pose was not accepted\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!submitViewport(renderer, first) || !submitViewport(renderer, third) ||
        !waitSubmitted(renderer, third) ||
        !readViewport(renderer, third, device, 960, 540, thirdSized, &nonzero) ||
        nonzero == 0 ||
        !readViewport(renderer, first, device, 640, 360, firstAfter, NULL)) {
        printf("mr_interop_host: multi: the mixed-size frame did not read back\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (filesDiffer(firstAfter, firstSolo)) {
        printf("mr_interop_host: multi: a larger viewport in the same frame changed "
            "the smaller one's picture\n");
        failures += 1;
    } else {
        printf("mr_interop_host: multi: 960x540 and 640x360 hold their own sizes\n");
    }

    /* The counters of a multi-viewport frame name the viewport that drew last,
     * and a pose that sees nothing is what makes the two readable states. */
    if (!poseViewport(renderer, second, 0, highPosition, awayTarget)) {
        printf("mr_interop_host: multi: the away pose was not accepted\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!submitViewport(renderer, first) || !waitSubmitted(renderer, first) ||
        mr_scene_stats(renderer, &statsFirst) != MR_OK ||
        !submitViewport(renderer, second) || !waitSubmitted(renderer, second) ||
        mr_scene_stats(renderer, &statsSecond) != MR_OK) {
        printf("mr_interop_host: multi: a stats readback after a viewport draw failed\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (memcmp(&statsFirst, &statsSecond, MR_SCENE_STATS_V0_SIZE) == 0) {
        printf("mr_interop_host: multi: seeing the scene and seeing nothing counted "
            "the same\n");
        failures += 1;
    } else {
        printf("mr_interop_host: multi: the last draw counted %u calls, %u visible, "
            "%u culled\n", statsSecond.draw_calls, statsSecond.visible_primitives,
            statsSecond.culled_primitives);
    }
    if (!submitViewport(renderer, first) || !submitViewport(renderer, second) ||
        !waitSubmitted(renderer, second) ||
        mr_scene_stats(renderer, &statsPair) != MR_OK) {
        printf("mr_interop_host: multi: the paired frame has no stats\n");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (memcmp(&statsPair, &statsSecond, MR_SCENE_STATS_V0_SIZE) != 0) {
        printf("mr_interop_host: multi: the counters of a two-viewport frame name "
            "the wrong viewport\n");
        failures += 1;
    } else {
        printf("mr_interop_host: multi: the counters name the viewport drawn last\n");
    }

    /* Four alive is the cap, so one small create fills it and the next is the
     * state refusal E1 froze; giving one back has to open the slot again. The
     * refusal text is printed rather than repeated here, because the string
     * belongs to the ABI and one host file must not pin it twice. */
    sized.width = 64u;
    sized.height = 64u;
    if (mr_viewport_create(renderer, &sized, &fourth) != MR_OK || !fourth) {
        report("multi: the fourth viewport was not created");
        mr_destroy(renderer);
        return failures + 1;
    }
    {
        MrViewportDesc over = MR_VIEWPORT_DESC_INIT;
        over.width = 64u;
        over.height = 64u;
        failure = mr_viewport_create(renderer, &over, &spare) != MR_ERR_UNAVAILABLE
            || spare != NULL;
        if (failure) {
            printf("mr_interop_host: multi: the fifth create answered %d\n",
                (int)MR_ERR_UNAVAILABLE);
            failures += 1;
        } else if (mr_get_last_error(text, (uint32_t)sizeof(text)) != MR_OK) {
            report("multi: the fifth create left no text");
            failures += 1;
        } else {
            printf("mr_interop_host: multi: the fifth create refused: %s\n", text);
        }
    }
    if (mr_viewport_destroy(renderer, third) != MR_OK) {
        report("multi: the 960x540 viewport was not destroyed");
        failures += 1;
    }
    third = NULL;
    if (mr_viewport_create(renderer, &sized, &spare) != MR_OK || !spare) {
        report("multi: the slot a destroy opened was not reusable");
        failures += 1;
    }
    if (mr_viewport_destroy(renderer, spare) != MR_OK ||
        mr_viewport_destroy(renderer, first) != MR_OK ||
        mr_viewport_destroy(renderer, second) != MR_OK ||
        mr_viewport_destroy(renderer, fourth) != MR_OK) {
        report("multi: a viewport was not destroyed");
        failures += 1;
    }

    /* Every target this arm created was a viewport's own, so the ledger the
     * library prints as it goes down has nothing left to release. */
    mr_destroy(renderer);
    return failures;
}

/* M20-03: the package arm. Two injection modes over one body so a byte
 * comparison stays meaningful: --pack mounts a package and feeds its scene
 * entry through mr_pack_source_add, --add-source feeds the same content
 * through the plain mr_world_load_add path (the gate pairs the two runs and
 * compares the captures by bytes). */
static int waitPackSourceEdit(MrRenderer* renderer, uint32_t expectedSources)
{
    /* Waiting for pending_load to clear cannot distinguish success from
     * failure. Use the committed source count here. */
    for (int frame = 0; frame < 600; ++frame) {
        uint32_t sources = 0;
        uint32_t failed = 0;
        if (mr_world_source_count(renderer, &sources) != MR_OK ||
            mr_load_failed(renderer, &failed) != MR_OK || failed)
            return 0;
        if (sources == expectedSources)
            return 1;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK)
            return 0;
        SDL_Delay(1);
    }
    return 0;
}

/* Keep the actual C result and its diagnostic on the same line as the API
 * that returned it. A library log alone cannot prove the refusal stage. */
static void reportPackFailure(const char* entry, MrResult result)
{
    char text[1024] = "";
    (void)mr_get_last_error(text, (uint32_t)sizeof(text));
    printf("mr_interop_host: pack: %s failed (result=%d): %s\n", entry, (int)result, text);
}

static int runPackArm(MrDesc* desc, const char* capture, const char* packPath,
    const char* addSourcePath)
{
    MrRenderer* renderer = mr_create(desc);
    int failed = 1;
    int frame = 0;
    int ready = 0;
    uint32_t originalSources = 0;
    uint32_t sourceId = 0;
    MrWorldSourceInfo source = MR_WORLD_SOURCE_INFO_INIT;

    if (!renderer) {
        report("pack: mr_create failed");
        return 1;
    }
    for (frame = 0; frame < 600 && !ready; ++frame) {
        uint32_t isReady = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("pack: mr_begin_frame failed while waiting for the scene");
            goto done;
        }
        if (mr_is_scene_ready(renderer, &isReady) == MR_OK && isReady) {
            ready = 1;
        }
    }
    if (!ready || mr_world_source_count(renderer, &originalSources) != MR_OK) {
        report("pack: the bootstrap scene never became ready");
        goto done;
    }
    if (mr_notify_resize(renderer, 640u, 360u) != MR_OK) {
        report("pack: mr_notify_resize failed");
        goto done;
    }
    for (frame = 0; frame < 3; ++frame) {
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("pack: mr_begin_frame failed after the resize");
            goto done;
        }
    }

    if (packPath) {
        uint32_t packId = 0;
        uint32_t entryCount = 0;
        MrPackEntryInfo sceneEntry = MR_PACK_ENTRY_INFO_INIT;
        MrResult result = mr_pack_mount(renderer, packPath, &packId);
        if (result != MR_OK) {
            reportPackFailure("mr_pack_mount", result);
            goto done;
        }
        printf("mr_interop_host: pack: mounted id %u\n", (unsigned)packId);
        if (mr_pack_entry_count(renderer, packId, &entryCount) != MR_OK) {
            report("pack: mr_pack_entry_count failed");
            goto done;
        }
        for (uint32_t i = 0; i < entryCount; ++i) {
            MrPackEntryInfo info = MR_PACK_ENTRY_INFO_INIT;
            if (mr_pack_entry_info(renderer, packId, i, &info) != MR_OK) {
                report("pack: mr_pack_entry_info failed");
                goto done;
            }
            printf("mr_interop_host: pack: entry[%u] %s type=%u size=%llu\n",
                (unsigned)i, info.name, (unsigned)info.type,
                (unsigned long long)info.size_bytes);
            if (info.type == 3u) {
                if (sceneEntry.name[0]) {
                    report("pack: more than one entry is marked as the scene");
                    goto done;
                }
                sceneEntry = info;
            }
        }
        if (!sceneEntry.name[0]) {
            report("pack: no entry is marked as the scene");
            goto done;
        }
        {
            MrPackEntryInfo shortInfo = MR_PACK_ENTRY_INFO_INIT;
            MrPackEntryInfo pastEnd = MR_PACK_ENTRY_INFO_INIT;
            shortInfo.size = MR_PACK_ENTRY_INFO_V0_SIZE - 1u;
            if (mr_pack_entry_info(renderer, packId, 0, &shortInfo) != MR_ERR_INVALID_ARGUMENT ||
                mr_pack_entry_info(renderer, packId, entryCount, &pastEnd) != MR_ERR_INVALID_ARGUMENT) {
                report("pack: invalid entry query was accepted");
                goto done;
            }
        }
        result = mr_pack_source_add(renderer, packId, sceneEntry.name, &sourceId);
        if (result != MR_OK) {
            reportPackFailure("mr_pack_source_add", result);
            goto done;
        }
        if (mr_pack_unmount(renderer, packId) != MR_OK ||
            mr_pack_entry_count(renderer, packId, &entryCount) != MR_ERR_INVALID_ARGUMENT) {
            report("pack: unmount did not invalidate the pack id");
            goto done;
        }
    } else {
        if (mr_world_load_add(renderer, addSourcePath, &sourceId) != MR_OK) {
            report("pack: mr_world_load_add failed");
            goto done;
        }
    }

    if (!waitPackSourceEdit(renderer, originalSources + 1u) ||
        mr_world_source_info(renderer, sourceId, &source) != MR_OK ||
        source.node_count == 0) {
        report("pack: queued scene did not install");
        goto done;
    }
    printf("mr_interop_host: pack: source %u installed (%u nodes)\n",
        (unsigned)sourceId, (unsigned)source.node_count);
    /* Capture at an explicit animation time rather than at a frame number
     * dependent on how quickly the worker imported and uploaded the scene. */
    {
        MrPlaybackParams playback = MR_PLAYBACK_PARAMS_INIT;
        playback.paused = 1u;
        if (mr_set_playback_params(renderer, &playback) != MR_OK) {
            report("pack: mr_set_playback_params failed");
            goto done;
        }
    }
    if (mr_capture(renderer, capture) != MR_OK) {
        report("pack: mr_capture failed");
        goto done;
    }
    printf("mr_interop_host: pack: captured %s\n", capture);
    if (mr_world_load_remove(renderer, sourceId) != MR_OK ||
        !waitPackSourceEdit(renderer, originalSources)) {
        report("pack: installed source could not be removed");
        goto done;
    }
    failed = 0;
done:
    mr_destroy(renderer);
    return failed;
}

/* The editor arm (M11-07 batch E7): one source, one scene, and E1-E6 in front
 * of the host together -- two viewports, introspection, a material factor write
 * and its restore, a retained-geometry ray and box query, and a host line list.
 * The fixture is minimal_cube.glb because every number is small enough to pin:
 * one node, one primitive, one material, 24 vertices, 36 indices, 12 triangles.
 * The line leg also closes the combination E6 left unread: a host line list
 * drawn in two viewports of one frame and cleared back to the two solo pictures. */
static int runEditorArm(MrDesc* desc, SDL_GPUDevice* device, const char* capture)
{
    static const float eye[3] = { 2.0f, 1.6f, 2.0f };
    static const float origin[3] = { 0.0f, 0.0f, 0.0f };
    static const MrLineVertex gizmo[10] = {
        { { -1.2f, -1.2f, 0.0f, 1.0f }, { 2.0f, 0.0f, 0.0f, 1.0f } },
        { {  1.2f, -1.2f, 0.0f, 1.0f }, { 2.0f, 0.0f, 0.0f, 1.0f } },
        { {  1.2f, -1.2f, 0.0f, 1.0f }, { 2.0f, 1.0f, 0.0f, 1.0f } },
        { {  1.2f,  1.2f, 0.0f, 1.0f }, { 2.0f, 1.0f, 0.0f, 1.0f } },
        { {  1.2f,  1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.2f,  1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.2f,  1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.2f, -1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.9f,  0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } },
        { {  1.9f,  0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } }
    };
    MrRenderer* renderer = NULL;
    MrViewportDesc sized = MR_VIEWPORT_DESC_INIT;
    MrViewport* perspective = NULL;
    MrViewport* orthographic = NULL;
    MrNodeInfo node = MR_NODE_INFO_INIT;
    MrPrimitiveInfo primitive = MR_PRIMITIVE_INFO_INIT;
    MrMaterialParams original = MR_MATERIAL_PARAMS_INIT;
    MrMaterialParams changed = MR_MATERIAL_PARAMS_INIT;
    MrRay ray = MR_RAY_INIT;
    MrRayHit hit = MR_RAY_HIT_INIT;
    MrBox box = { (uint32_t)sizeof(MrBox), { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f } };
    MrEntityId entities[4] = { 0u, 0u, 0u, 0u };
    MrEntityList list = { (uint32_t)sizeof(MrEntityList), 4u, 0u, entities };
    char perspectiveSolo[512];
    char orthoSolo[512];
    char perspectivePair[512];
    char orthoPair[512];
    char materialBlue[512];
    char materialRestored[512];
    char linesPerspective[512];
    char linesOrtho[512];
    char clearedPerspective[512];
    char clearedOrtho[512];
    char nodeName[128];
    char materialName[128];
    uint64_t generation = 0;
    uint32_t nodes = 0;
    uint32_t primitives = 0;
    uint32_t materials = 0;
    size_t nonzero = 0;
    int frame = 0;
    int ready = 0;
    int failures = 0;
    long differing = 0;

    renderer = mr_create(desc);
    if (!renderer) {
        report("editor: mr_create failed");
        return 1;
    }
    if (mr_set_present_mode(renderer, MR_PRESENT_HOST) != MR_OK) {
        report("editor: mr_set_present_mode(MR_PRESENT_HOST) failed");
        mr_destroy(renderer);
        return 1;
    }
    for (frame = 0; frame < 600 && !ready; ++frame) {
        uint32_t isReady = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("editor: mr_begin_frame failed while waiting for the scene");
            mr_destroy(renderer);
            return 1;
        }
        if (mr_is_scene_ready(renderer, &isReady) == MR_OK && isReady) {
            ready = 1;
        }
    }
    if (!ready) {
        printf("mr_interop_host: editor: the scene never became ready\n");
        mr_destroy(renderer);
        return 1;
    }

    /* Introspection: the smallest fixture pins every count and both names. */
    if (mr_world_generation(renderer, &generation) != MR_OK || generation == 0u) {
        failures += 1;
    }
    if (mr_scene_node_count(renderer, &nodes) != MR_OK || nodes != 1u) {
        failures += 1;
    }
    if (mr_scene_node_info(renderer, 0u, &node) != MR_OK ||
        (node.flags & 1u) == 0u || node.parent != MR_ENTITY_ID_NONE ||
        node.id != 0u) {
        failures += 1;
    }
    nodeName[0] = '\0';
    if (mr_scene_node_name(renderer, 0u, nodeName, (uint32_t)sizeof(nodeName)) != MR_OK) {
        failures += 1;
    }
    if (mr_scene_primitive_count(renderer, &primitives) != MR_OK || primitives != 1u) {
        failures += 1;
    }
    if (mr_scene_primitive_info(renderer, 0u, &primitive) != MR_OK ||
        primitive.node_index != 0u || primitive.material != 0u ||
        primitive.index_count != 36u || primitive.vertex_count != 24u) {
        failures += 1;
    }
    if (mr_material_count(renderer, &materials) != MR_OK || materials != 1u) {
        failures += 1;
    }
    materialName[0] = '\0';
    if (mr_material_name(renderer, 0u, materialName, (uint32_t)sizeof(materialName)) !=
            MR_OK ||
        strcmp(materialName, "Orange") != 0) {
        failures += 1;
    }
    printf("mr_interop_host: editor: generation %llu, nodes %u, primitives %u, "
        "materials %u, node \"%s\", material \"%s\"\n",
        (unsigned long long)generation, (unsigned)nodes, (unsigned)primitives,
        (unsigned)materials, nodeName, materialName);

    sized.width = 640u;
    sized.height = 360u;
    if (mr_viewport_create(renderer, &sized, &perspective) != MR_OK ||
        mr_viewport_create(renderer, &sized, &orthographic) != MR_OK ||
        !perspective || !orthographic) {
        report("editor: the two viewports were not created");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!poseViewport(renderer, perspective, 0, eye, origin) ||
        !poseViewport(renderer, orthographic, 1, eye, origin)) {
        printf("mr_interop_host: editor: a view was not accepted\n");
        mr_viewport_destroy(renderer, perspective);
        mr_viewport_destroy(renderer, orthographic);
        mr_destroy(renderer);
        return failures + 1;
    }

    derivePath(capture, "persp", perspectiveSolo, sizeof(perspectiveSolo));
    derivePath(capture, "ortho", orthoSolo, sizeof(orthoSolo));
    derivePath(capture, "persp-pair", perspectivePair, sizeof(perspectivePair));
    derivePath(capture, "ortho-pair", orthoPair, sizeof(orthoPair));
    derivePath(capture, "material-blue", materialBlue, sizeof(materialBlue));
    derivePath(capture, "material-restored", materialRestored,
        sizeof(materialRestored));
    derivePath(capture, "lines-persp", linesPerspective, sizeof(linesPerspective));
    derivePath(capture, "lines-ortho", linesOrtho, sizeof(linesOrtho));
    derivePath(capture, "clear-persp", clearedPerspective,
        sizeof(clearedPerspective));
    derivePath(capture, "clear-ortho", clearedOrtho, sizeof(clearedOrtho));

    /* Two solo pictures first: the perspective and the orthographic views must
     * not be the same picture before the pair below can mean anything. */
    if (!renderReadback(renderer, perspective, device, 640, 360, perspectiveSolo,
            &nonzero) ||
        nonzero == 0) {
        printf("mr_interop_host: editor: the perspective solo picture is not there\n");
        failures += 1;
    }
    if (!renderReadback(renderer, orthographic, device, 640, 360, orthoSolo,
            &nonzero) ||
        nonzero == 0) {
        printf("mr_interop_host: editor: the orthographic solo picture is not there\n");
        failures += 1;
    }
    differing = countDifferingBytes(perspectiveSolo, orthoSolo);
    if (differing <= 0) {
        printf("mr_interop_host: editor: the two views are the same picture\n");
        failures += 1;
    }

    /* One host frame, two submits: each picture must be the one that viewport
     * drew alone. */
    if (!submitViewport(renderer, perspective) ||
        !submitViewport(renderer, orthographic) ||
        !waitSubmitted(renderer, orthographic) ||
        !readViewport(renderer, perspective, device, 640, 360, perspectivePair, NULL) ||
        !readViewport(renderer, orthographic, device, 640, 360, orthoPair, NULL)) {
        printf("mr_interop_host: editor: the paired frame did not read back\n");
        failures += 1;
    } else if (filesDiffer(perspectivePair, perspectiveSolo) ||
        filesDiffer(orthoPair, orthoSolo)) {
        printf("mr_interop_host: editor: a paired picture is not its solo\n");
        failures += 1;
    } else {
        printf("mr_interop_host: editor: the two views differ by %ld bytes and "
            "each pair picture equals its solo\n", differing);
    }

    /* The material write and its restore, judged by bytes: the write must move
     * the picture, the restore must put it back exactly. */
    if (mr_material_get_params(renderer, 0u, &original) != MR_OK) {
        report("editor: mr_material_get_params failed");
        failures += 1;
    } else {
        changed = original;
        changed.base_color_factor[0] = 0.10f;
        changed.base_color_factor[1] = 0.20f;
        changed.base_color_factor[2] = 0.90f;
        changed.base_color_factor[3] = 1.0f;
        if (mr_material_set_params(renderer, 0u, &changed) != MR_OK) {
            report("editor: mr_material_set_params failed");
            failures += 1;
        } else if (!renderReadback(renderer, perspective, device, 640, 360,
                       materialBlue, &nonzero) ||
            nonzero == 0) {
            printf("mr_interop_host: editor: the written material did not draw\n");
            failures += 1;
        } else {
            differing = countDifferingBytes(perspectiveSolo, materialBlue);
            if (differing <= 0) {
                printf("mr_interop_host: editor: the material write did not change "
                    "the picture\n");
                failures += 1;
            }
        }
        if (mr_material_set_params(renderer, 0u, &original) != MR_OK) {
            report("editor: the material restore failed");
            failures += 1;
        } else if (!renderReadback(renderer, perspective, device, 640, 360,
                       materialRestored, &nonzero) ||
            nonzero == 0) {
            printf("mr_interop_host: editor: the restored material did not draw\n");
            failures += 1;
        } else if (filesDiffer(materialRestored, perspectiveSolo)) {
            printf("mr_interop_host: editor: the restored picture is not the solo\n");
            failures += 1;
        } else {
            printf("mr_interop_host: editor: material write moved %ld bytes, "
                "restore equals the solo\n", differing);
        }
    }

    /* Retained geometry: the ray through the centre and the box around it. */
    ray.size = MR_RAY_V0_SIZE;
    ray.origin[0] = 0.0f;
    ray.origin[1] = 0.0f;
    ray.origin[2] = 3.0f;
    ray.direction[0] = 0.0f;
    ray.direction[1] = 0.0f;
    ray.direction[2] = -1.0f;
    if (mr_query_ray(renderer, &ray, &hit) != MR_OK || hit.hit != 1u ||
        hit.entity_index != 0u || hit.primitive != 0u || hit.triangle >= 12u ||
        hit.t < 2.25f - 0.001f || hit.t > 2.25f + 0.001f) {
        printf("mr_interop_host: editor: the centre ray did not hit the cube\n");
        failures += 1;
    }
    if (mr_query_box(renderer, &box, &list) != MR_OK || list.count != 1u ||
        list.entities == NULL || list.entities[0] != 0u) {
        printf("mr_interop_host: editor: the box query did not return the node\n");
        failures += 1;
    }
    printf("mr_interop_host: editor: ray hits node %u primitive %u triangle %u at "
        "t %.6f; box returns %u\n",
        (unsigned)hit.entity_index, (unsigned)hit.primitive, (unsigned)hit.triangle,
        (double)hit.t, (unsigned)list.count);

    /* Host lines in both viewports of one frame, then cleared back to the two
     * solo pictures: the E5 x E6 combination E6 registered as unproven. */
    if (mr_overlay_set_lines(renderer, gizmo, 10u) != MR_OK) {
        report("editor: mr_overlay_set_lines failed");
        failures += 1;
    } else if (!submitViewport(renderer, perspective) ||
        !submitViewport(renderer, orthographic) ||
        !waitSubmitted(renderer, orthographic) ||
        !readViewport(renderer, perspective, device, 640, 360, linesPerspective, NULL) ||
        !readViewport(renderer, orthographic, device, 640, 360, linesOrtho, NULL)) {
        printf("mr_interop_host: editor: the line frame did not read back\n");
        failures += 1;
    } else {
        const long first = countDifferingBytes(perspectiveSolo, linesPerspective);
        const long second = countDifferingBytes(orthoSolo, linesOrtho);
        if (first <= 0 || second <= 0) {
            printf("mr_interop_host: editor: the line list is not in both views\n");
            failures += 1;
        }
        printf("mr_interop_host: editor: lines change both viewports by %ld / %ld "
            "bytes\n", first, second);
    }
    if (mr_overlay_clear(renderer) != MR_OK) {
        report("editor: mr_overlay_clear failed");
        failures += 1;
    } else if (!submitViewport(renderer, perspective) ||
        !submitViewport(renderer, orthographic) ||
        !waitSubmitted(renderer, orthographic) ||
        !readViewport(renderer, perspective, device, 640, 360, clearedPerspective,
            NULL) ||
        !readViewport(renderer, orthographic, device, 640, 360, clearedOrtho, NULL)) {
        printf("mr_interop_host: editor: the cleared frame did not read back\n");
        failures += 1;
    } else if (filesDiffer(clearedPerspective, perspectiveSolo) ||
        filesDiffer(clearedOrtho, orthoSolo)) {
        printf("mr_interop_host: editor: clearing the lines did not restore the "
            "solos\n");
        failures += 1;
    } else {
        printf("mr_interop_host: editor: clearing the lines returns both solos\n");
    }

    mr_viewport_destroy(renderer, perspective);
    mr_viewport_destroy(renderer, orthographic);
    mr_destroy(renderer);
    return failures == 0 ? 0 : 1;
}

/* The host line-list arm (M11-05 batch E5). The library-side arm already proves
 * the guards and the overlay itself; what only an attached host can prove is
 * that the lines land in the target the library *lent* -- read back here by the
 * host, not by a capture the library made for it -- and that a frame with no
 * scene in it still draws them, which is the 「画，与场景无关」 the freeze
 * recorded. The second half is why the no-scene leg runs before the loader is
 * pumped: with HOST mode set and no mr_begin_frame yet, the frame carries no
 * vertex, index or instance buffer, so the picture is the sky and the gizmo
 * only. The first half ends with the byte-for-byte match between that readback
 * and mr_capture of the same line list, which puts the same pixels in front of
 * both consumers of the contract. */
static int runLinesArm(
    MrDesc* desc,
    SDL_Window* window,
    SDL_GPUDevice* device,
    const char* capture)
{
    /* The gizmo sample/api/host.c --lines draws: a +/- 1.2 square and a +/- 1.9
     * line through the middle, sized against the framing the library picks for
     * this fixture (radius 1.30, distance 2.78). The colours go over 1.0 on
     * purpose -- the overlay lands before tone mapping, and the published
     * contract passes the values through untouched. The no-scene leg frames the
     * same coordinates with its own view parameters instead. */
    static const MrLineVertex gizmo[10] = {
        { { -1.2f, -1.2f, 0.0f, 1.0f }, { 2.0f, 0.0f, 0.0f, 1.0f } },
        { {  1.2f, -1.2f, 0.0f, 1.0f }, { 2.0f, 0.0f, 0.0f, 1.0f } },
        { {  1.2f, -1.2f, 0.0f, 1.0f }, { 2.0f, 1.0f, 0.0f, 1.0f } },
        { {  1.2f,  1.2f, 0.0f, 1.0f }, { 2.0f, 1.0f, 0.0f, 1.0f } },
        { {  1.2f,  1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.2f,  1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.2f,  1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.2f, -1.2f, 0.0f, 1.0f }, { 0.0f, 2.0f, 1.0f, 1.0f } },
        { { -1.9f,  0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } },
        { {  1.9f,  0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } }
    };
    MrRenderer* renderer = NULL;
    MrViewport* viewport = NULL;
    MrViewportDesc viewportDesc = MR_VIEWPORT_DESC_INIT;
    MrViewParams view = MR_VIEW_PARAMS_INIT;
    char noScenePath[512];
    char noSceneEmptyPath[512];
    char plainPath[512];
    char linesPath[512];
    char clearPath[512];
    char libraryPath[512];
    uint32_t sceneReady = 1;
    size_t nonzero = 0;
    int windowWidth = 0;
    int windowHeight = 0;
    int failures = 0;
    int frame = 0;
    int ready = 0;
    long differing = 0;

    renderer = mr_create(desc);
    if (!renderer) {
        report("lines: mr_create failed");
        return 1;
    }
    if (!SDL_GetWindowSizeInPixels(window, &windowWidth, &windowHeight)) {
        printf("mr_interop_host: lines: SDL_GetWindowSizeInPixels failed: %s\n",
            SDL_GetError());
        mr_destroy(renderer);
        return 1;
    }

    /* The library's own word that nothing has loaded, read before the first
     * frame: the leg below is only evidence about an empty scene if the scene
     * really is empty at that point. */
    if (mr_is_scene_ready(renderer, &sceneReady) != MR_OK || sceneReady != 0u) {
        printf("mr_interop_host: lines: the scene read ready=%u before the first frame\n",
            (unsigned)sceneReady);
        failures += 1;
    } else {
        printf("mr_interop_host: lines: no scene exists before the first frame\n");
    }

    if (mr_set_present_mode(renderer, MR_PRESENT_HOST) != MR_OK) {
        report("lines: mr_set_present_mode(MR_PRESENT_HOST) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_viewport_create(renderer, &viewportDesc, &viewport) != MR_OK || !viewport) {
        report("lines: mr_viewport_create failed");
        mr_destroy(renderer);
        return failures + 1;
    }

    /* A pose of the host's own, because the library camera has not framed a
     * scene that does not exist yet: distance 4.27 at 60 degrees puts about 2.4
     * world units between the centre and the top of the frame, so the square
     * that legs below use stays whole here too. */
    memset(&view, 0, sizeof(view));
    view.size = MR_VIEW_PARAMS_V0_SIZE;
    view.projection = MR_PROJECTION_PERSPECTIVE;
    view.fov_y_radians = 1.0471976f;
    view.near_plane = 0.05f;
    view.far_plane = 100.0f;
    view.position[0] = 0.0f;
    view.position[1] = 1.5f;
    view.position[2] = 4.0f;
    view.target[0] = 0.0f;
    view.target[1] = 0.0f;
    view.target[2] = 0.0f;
    view.up[0] = 0.0f;
    view.up[1] = 1.0f;
    view.up[2] = 0.0f;
    if (mr_viewport_set_view(renderer, viewport, &view) != MR_OK) {
        report("lines: mr_viewport_set_view failed");
        mr_destroy(renderer);
        return failures + 1;
    }

    derivePath(capture, "noscene", noScenePath, sizeof(noScenePath));
    derivePath(capture, "noscene-clear", noSceneEmptyPath, sizeof(noSceneEmptyPath));
    if (mr_overlay_set_lines(renderer, gizmo, 10u) != MR_OK) {
        report("lines: mr_overlay_set_lines failed");
        failures += 1;
    }
    if (!renderReadback(
            renderer, viewport, device, windowWidth, windowHeight, noScenePath, &nonzero)) {
        failures += 1;
    } else if (nonzero == 0) {
        printf("mr_interop_host: lines: the no-scene readback is all zero\n");
        failures += 1;
    } else {
        printf("mr_interop_host: lines: the no-scene readback is non-zero\n");
    }
    if (mr_overlay_clear(renderer) != MR_OK) {
        report("lines: mr_overlay_clear failed");
        failures += 1;
    }
    if (!renderReadback(
            renderer, viewport, device, windowWidth, windowHeight, noSceneEmptyPath, NULL)) {
        failures += 1;
    }
    differing = countDifferingBytes(noScenePath, noSceneEmptyPath);
    if (differing <= 0) {
        printf("mr_interop_host: lines: a sceneless frame does not change with the gizmo\n");
        failures += 1;
    } else {
        printf("mr_interop_host: lines: a sceneless frame changes by %ld bytes\n", differing);
    }

    /* The parameterised viewport goes back: the scene leg wants the unparameterised
     * one, whose picture is the library camera and therefore comparable with
     * mr_capture byte for byte. */
    if (mr_viewport_destroy(renderer, viewport) != MR_OK) {
        report("lines: mr_viewport_destroy failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    viewport = NULL;

    /* HOST frames advance the loader and the clock without a swapchain, and the
     * first swap frames the camera on the fixture. */
    for (frame = 0; frame < 600 && !ready; ++frame) {
        uint32_t isReady = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("lines: mr_begin_frame failed while waiting for the scene");
            mr_destroy(renderer);
            return failures + 1;
        }
        if (mr_is_scene_ready(renderer, &isReady) == MR_OK && isReady) {
            ready = 1;
        }
    }
    if (!ready) {
        printf("mr_interop_host: lines: the scene never became ready\n");
        mr_destroy(renderer);
        return failures + 1;
    }

    derivePath(capture, "plain", plainPath, sizeof(plainPath));
    derivePath(capture, "scene", linesPath, sizeof(linesPath));
    derivePath(capture, "scene-clear", clearPath, sizeof(clearPath));
    derivePath(capture, "library", libraryPath, sizeof(libraryPath));

    if (mr_viewport_create(renderer, &viewportDesc, &viewport) != MR_OK || !viewport) {
        report("lines: the scene leg viewport create failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!renderReadback(
            renderer, viewport, device, windowWidth, windowHeight, plainPath, NULL)) {
        failures += 1;
    }
    if (mr_overlay_set_lines(renderer, gizmo, 10u) != MR_OK) {
        report("lines: the scene leg set failed");
        failures += 1;
    }
    if (!renderReadback(
            renderer, viewport, device, windowWidth, windowHeight, linesPath, NULL)) {
        failures += 1;
    }
    differing = countDifferingBytes(plainPath, linesPath);
    if (differing <= 0) {
        printf("mr_interop_host: lines: the viewport does not change with the gizmo\n");
        failures += 1;
    } else {
        printf("mr_interop_host: lines: the viewport changes by %ld bytes\n", differing);
    }

    /* The same line list through the library's own capture of the same frame:
     * byte-identical means the overlay reached both consumers, which is what
     * 「线在库呈现与视口里都可见」 asks for. */
    if (mr_capture(renderer, libraryPath) != MR_OK) {
        report("lines: mr_capture failed");
        failures += 1;
    } else if (filesDiffer(libraryPath, linesPath)) {
        printf("mr_interop_host: lines: the viewport BMP and mr_capture differ\n");
        failures += 1;
    } else {
        printf("mr_interop_host: lines: the viewport BMP matches the line-bearing "
            "mr_capture byte for byte\n");
    }

    /* clear returns the frame to the state it was in before the gizmo, which is
     * the one reading of 「画，与场景无关」 that can be checked byte for byte. */
    if (mr_overlay_clear(renderer) != MR_OK) {
        report("lines: the scene leg clear failed");
        failures += 1;
    }
    if (!renderReadback(
            renderer, viewport, device, windowWidth, windowHeight, clearPath, NULL)) {
        failures += 1;
    } else if (filesDiffer(plainPath, clearPath)) {
        printf("mr_interop_host: lines: the frame after mr_overlay_clear is not the "
            "line-free one\n");
        failures += 1;
    } else {
        printf("mr_interop_host: lines: mr_overlay_clear returns the viewport to the "
            "line-free frame\n");
    }

    if (mr_viewport_destroy(renderer, viewport) != MR_OK) {
        report("lines: the scene leg viewport destroy failed");
        failures += 1;
    }
    mr_destroy(renderer);
    return failures;
}

/* The editor-backend arm (M11-01 batch E1). The library owns no window of its
 * own here: presenting moves to the host, the scene is drawn into a lent
 * offscreen target, and this host reads that target back itself. The two hard
 * numbers are the byte-for-byte match between an unparameterised viewport and
 * mr_capture of the same frame, and the orthographic view differing from the
 * perspective one at a shared pose while repeating identically. */
static int runViewportArm(
    MrDesc* desc,
    SDL_Window* window,
    SDL_GPUDevice* device,
    const char* capture)
{
    MrRenderer* renderer = NULL;
    MrViewport* viewport = NULL;
    MrViewport* extra[4] = { NULL, NULL, NULL, NULL };
    MrViewportDesc viewportDesc = MR_VIEWPORT_DESC_INIT;
    MrViewportTexture color = MR_VIEWPORT_TEXTURE_INIT;
    MrViewportTexture depth = MR_VIEWPORT_TEXTURE_INIT;
    MrViewParams view = MR_VIEW_PARAMS_INIT;
    MrPresentMode mode = (MrPresentMode)7;
    char viewportPath[512];
    char orthoFirst[512];
    char orthoSecond[512];
    char perspectivePath[512];
    char resizedPath[512];
    char text[256];
    int windowWidth = 0;
    int windowHeight = 0;
    int failure = 0;
    int failures = 0;
    int frame = 0;
    int index = 0;
    int ready = 0;
    size_t nonzero = 0;

    renderer = mr_create(desc);
    if (!renderer) {
        report("viewport: mr_create failed");
        return 1;
    }

    /* The default, and the refusal a library-mode viewport call earns: the
     * host switches presenting only when it asks to. */
    if (mr_get_present_mode(renderer, &mode) != MR_OK || mode != MR_PRESENT_LIBRARY) {
        printf("mr_interop_host: viewport: the present mode is %d, wanted MR_PRESENT_LIBRARY\n",
            (int)mode);
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: present mode is MR_PRESENT_LIBRARY by default\n");
    }
    failures += expectViewportRefusal(
        renderer, 0u, 0u,
        "mr_viewport_create: HOST present mode is not active.");

    if (mr_set_present_mode(renderer, MR_PRESENT_HOST) != MR_OK) {
        report("viewport: mr_set_present_mode(MR_PRESENT_HOST) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_get_present_mode(renderer, &mode) != MR_OK || mode != MR_PRESENT_HOST) {
        printf("mr_interop_host: viewport: the mode read back as %d after the set\n", (int)mode);
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: present mode is MR_PRESENT_HOST after the set\n");
    }

    /* HOST frames advance the loader and the clock without a swapchain. */
    for (frame = 0; frame < 600 && !ready; ++frame) {
        uint32_t isReady = 0;
        if (mr_begin_frame(renderer, 1.0f / 60.0f) != MR_OK) {
            report("viewport: mr_begin_frame failed while waiting for the scene");
            mr_destroy(renderer);
            return failures + 1;
        }
        if (mr_is_scene_ready(renderer, &isReady) == MR_OK && isReady) {
            ready = 1;
        }
    }
    if (!ready) {
        printf("mr_interop_host: viewport: the scene never became ready\n");
        mr_destroy(renderer);
        return failures + 1;
    }

    /* The mode is fixed on the far side of the first successful frame. */
    text[0] = '\0';
    failure = mr_set_present_mode(renderer, MR_PRESENT_LIBRARY) != MR_ERR_UNAVAILABLE
        || mr_get_last_error(text, (uint32_t)sizeof(text)) != MR_OK
        || strcmp(text,
               "mr_set_present_mode: the present mode is fixed after the first "
               "successful frame.") != 0;
    if (failure) {
        printf("mr_interop_host: viewport: the post-frame mode switch said \"%s\"\n", text);
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: the present mode is fixed after the first "
            "successful frame\n");
    }

    /* A zero-sized viewport takes the window's pixel size, and the pair it lends
     * the host is sized in those same pixels. */
    if (mr_viewport_create(renderer, &viewportDesc, &viewport) != MR_OK || !viewport) {
        report("viewport: mr_viewport_create failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!SDL_GetWindowSizeInPixels(window, &windowWidth, &windowHeight)) {
        printf("mr_interop_host: viewport: SDL_GetWindowSizeInPixels failed: %s\n",
            SDL_GetError());
        mr_destroy(renderer);
        return failures + 1;
    }
    failure = 0;
    if (mr_viewport_get_color_texture(renderer, viewport, &color) != MR_OK) {
        report("viewport: mr_viewport_get_color_texture failed");
        failure = 1;
    } else if (color.format != MR_VIEWPORT_FORMAT_RGBA8_UNORM ||
        color.width != (uint32_t)windowWidth || color.height != (uint32_t)windowHeight ||
        !color.texture) {
        printf("mr_interop_host: viewport: the colour target is %ux%u format %u, "
            "wanted %dx%d RGBA8\n",
            (unsigned)color.width, (unsigned)color.height, (unsigned)color.format,
            windowWidth, windowHeight);
        failure = 1;
    } else {
        printf("mr_interop_host: viewport: colour target is %dx%d RGBA8_UNORM\n",
            windowWidth, windowHeight);
    }
    if (mr_viewport_get_depth_texture(renderer, viewport, &depth) != MR_OK) {
        report("viewport: mr_viewport_get_depth_texture failed");
        failure = 1;
    } else if (depth.format != MR_VIEWPORT_FORMAT_D32_FLOAT ||
        depth.width != color.width || depth.height != color.height || !depth.texture) {
        printf("mr_interop_host: viewport: the depth target is %ux%u format %u\n",
            (unsigned)depth.width, (unsigned)depth.height, (unsigned)depth.format);
        failure = 1;
    } else {
        printf("mr_interop_host: viewport: depth target is %dx%d D32_FLOAT\n",
            (int)depth.width, (int)depth.height);
    }
    failures += failure;

    /* One viewport frame, then the host's own readback: the wait is what makes
     * the read defined, and a non-zero count proves the wait actually gated. */
    if (mr_viewport_render(renderer, viewport) != MR_OK) {
        report("viewport: mr_viewport_render failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_viewport_wait(renderer, viewport) != MR_OK) {
        report("viewport: mr_viewport_wait failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    derivePath(capture, "viewport", viewportPath, sizeof(viewportPath));
    if (!saveTextureBmp(device, (SDL_GPUTexture*)color.texture,
            windowWidth, windowHeight, viewportPath, &nonzero)) {
        failures += 1;
    } else if (nonzero == 0) {
        printf("mr_interop_host: viewport: the readback is all zero\n");
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: host readback after mr_viewport_wait is "
            "non-zero\n");
    }

    /* The unparameterised viewport follows the library camera, so the capture of
     * the same frame is the same picture by the same code path. */
    if (mr_capture(renderer, capture) != MR_OK) {
        report("viewport: mr_capture failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (nonzero == 0 || filesDiffer(capture, viewportPath)) {
        printf("mr_interop_host: viewport: the viewport BMP and mr_capture differ\n");
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: the viewport BMP matches mr_capture byte for "
            "byte\n");
    }

    /* Orthographic: same pose twice, then the perspective projection of the same
     * pose. The first pair must be identical and the second must differ. */
    memset(&view, 0, sizeof(view));
    view.size = MR_VIEW_PARAMS_V0_SIZE;
    view.projection = MR_PROJECTION_ORTHOGRAPHIC;
    view.fov_y_radians = 1.0471976f;
    view.near_plane = 0.05f;
    view.far_plane = 100.0f;
    view.ortho_height = 2.0f;
    view.position[0] = 0.0f;
    view.position[1] = 1.5f;
    view.position[2] = 4.0f;
    view.target[0] = 0.0f;
    view.target[1] = 0.0f;
    view.target[2] = 0.0f;
    view.up[0] = 0.0f;
    view.up[1] = 1.0f;
    view.up[2] = 0.0f;
    if (mr_viewport_set_view(renderer, viewport, &view) != MR_OK) {
        report("viewport: mr_viewport_set_view(orthographic) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    derivePath(capture, "ortho", orthoFirst, sizeof(orthoFirst));
    derivePath(capture, "ortho-repeat", orthoSecond, sizeof(orthoSecond));
    derivePath(capture, "perspective", perspectivePath, sizeof(perspectivePath));
    for (index = 0; index < 2; ++index) {
        if (mr_viewport_render(renderer, viewport) != MR_OK ||
            mr_viewport_wait(renderer, viewport) != MR_OK) {
            report("viewport: the orthographic render failed");
            mr_destroy(renderer);
            return failures + 1;
        }
        if (!saveTextureBmp(device, (SDL_GPUTexture*)color.texture,
                windowWidth, windowHeight, index == 0 ? orthoFirst : orthoSecond, NULL)) {
            failures += 1;
        }
    }
    if (filesDiffer(orthoFirst, orthoSecond)) {
        printf("mr_interop_host: viewport: two orthographic renders differ\n");
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: two orthographic renders are identical\n");
    }
    view.projection = MR_PROJECTION_PERSPECTIVE;
    if (mr_viewport_set_view(renderer, viewport, &view) != MR_OK) {
        report("viewport: mr_viewport_set_view(perspective) failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_viewport_render(renderer, viewport) != MR_OK ||
        mr_viewport_wait(renderer, viewport) != MR_OK) {
        report("viewport: the perspective render failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (!saveTextureBmp(device, (SDL_GPUTexture*)color.texture,
            windowWidth, windowHeight, perspectivePath, NULL)) {
        failures += 1;
    }
    {
        const long differing = countDifferingBytes(orthoFirst, perspectivePath);
        if (differing <= 0) {
            printf("mr_interop_host: viewport: the orthographic and perspective views "
                "do not differ\n");
            failures += 1;
        } else {
            printf("mr_interop_host: viewport: orthographic and perspective coverage "
                "differ by %ld bytes\n", differing);
        }
    }

    /* The resize is visible through the lent texture only after the next render,
     * which is the contract the header states. */
    if (mr_viewport_resize(renderer, viewport, 640u, 360u) != MR_OK) {
        report("viewport: mr_viewport_resize failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    if (mr_viewport_render(renderer, viewport) != MR_OK ||
        mr_viewport_wait(renderer, viewport) != MR_OK ||
        mr_viewport_get_color_texture(renderer, viewport, &color) != MR_OK) {
        report("viewport: the resized render failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    derivePath(capture, "resized", resizedPath, sizeof(resizedPath));
    if (color.width != 640u || color.height != 360u ||
        !saveTextureBmp(device, (SDL_GPUTexture*)color.texture, 640, 360, resizedPath, NULL) ||
        !readBmpSize(resizedPath, &windowWidth, &windowHeight) ||
        windowWidth != 640 || windowHeight != 360) {
        printf("mr_interop_host: viewport: the resized target is %ux%u, wanted 640x360\n",
            (unsigned)color.width, (unsigned)color.height);
        failures += 1;
    } else {
        printf("mr_interop_host: viewport: resize to 640x360 is honoured\n");
    }

    if (mr_viewport_destroy(renderer, viewport) != MR_OK) {
        report("viewport: mr_viewport_destroy failed");
        mr_destroy(renderer);
        return failures + 1;
    }
    viewport = NULL;

    /* Four are the cap; the fifth create is a state refusal, not an argument one.
     * The small targets keep the arm cheap and prove sizes are per viewport. */
    for (index = 0; index < 4; ++index) {
        MrViewportDesc small = MR_VIEWPORT_DESC_INIT;
        small.width = 64u;
        small.height = 64u;
        if (mr_viewport_create(renderer, &small, &extra[index]) != MR_OK) {
            report("viewport: creating one of the four viewports failed");
            failures += 1;
            break;
        }
    }
    failures += expectViewportRefusal(
        renderer, 64u, 64u,
        "mr_viewport_create: at most four viewports exist at once.");
    for (index = 0; index < 4; ++index) {
        if (extra[index]) {
            if (mr_viewport_destroy(renderer, extra[index]) != MR_OK) {
                report("viewport: destroying one of the four viewports failed");
                failures += 1;
            }
            extra[index] = NULL;
        }
    }

    /* The convenience form owns its window's swapchain, so presenting to the
     * host has no consumer there and the switch is refused. */
    memset(text, 0, sizeof(text));
    {
        MrDesc convenience = *desc;
        MrRenderer* plain = NULL;
        convenience.interop = NULL;
        convenience.hidden = 1;
        plain = mr_create(&convenience);
        if (!plain) {
            report("viewport: convenience mr_create failed");
            failures += 1;
        } else {
            failure = mr_set_present_mode(plain, MR_PRESENT_HOST) != MR_ERR_UNAVAILABLE
                || mr_get_last_error(text, (uint32_t)sizeof(text)) != MR_OK
                || strcmp(text,
                       "mr_set_present_mode: MR_PRESENT_HOST requires the attached "
                       "form.") != 0;
            if (failure) {
                printf("mr_interop_host: viewport: the convenience form said \"%s\"\n",
                    text);
                failures += 1;
            } else {
                printf("mr_interop_host: viewport: the convenience form refused HOST "
                    "with the frozen text\n");
            }
            mr_destroy(plain);
        }
    }

    /* The ledger line on shutdown is the gate's evidence that every viewport
     * target was retired; this host only has to give the renderer back. */
    mr_destroy(renderer);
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
    const char* packPath = NULL;
    const char* addSourcePath = NULL;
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
        } else if (strcmp(argument, "--viewport") == 0) {
            arm = 6;
        } else if (strcmp(argument, "--lines") == 0) {
            arm = 7;
        } else if (strcmp(argument, "--multi") == 0) {
            arm = 8;
        } else if (strcmp(argument, "--editor") == 0) {
            arm = 9;
        } else if (strcmp(argument, "--pack") == 0 && value) {
            packPath = value;
            arm = 10;
            ++index;
        } else if (strcmp(argument, "--add-source") == 0 && value) {
            addSourcePath = value;
            arm = 10;
            ++index;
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

    if (arm == 6) {
        /* The viewport arm adopts both halves: HOST presenting exists only for
         * the attached form, and reading the lent target back is the host's own
         * copy pass on the device it created. */
        if (!capture) {
            fputs("mr_interop_host: --viewport needs --capture PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        window = SDL_CreateWindow(
            "mr_interop_host | host-owned viewports",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        {
            char reason[256];
            reason[0] = '\0';
            device = createHostDevice(driver, reason, sizeof(reason));
            if (!device) {
                printf("mr_interop_host: the host device the header promises failed: %s\n",
                    reason);
                SDL_DestroyWindow(window);
                return 1;
            }
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = device;
        desc.interop = &interop;
        printf("mr_interop_host: viewport: declare MrDesc %u of %u, interop %u of %u\n",
            (unsigned)desc.size,
            (unsigned)sizeof(MrDesc),
            (unsigned)interop.size,
            (unsigned)sizeof(MrInteropDesc));
        failures = runViewportArm(&desc, window, device, capture);
        SDL_DestroyGPUDevice(device);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        printf("mr_interop_host: viewport: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (arm == 7) {
        /* The line arm adopts both halves like the viewport arm, and needs the
         * fixture by name: the gizmo coordinates are calibrated against the
         * framing this model gets, so a default model would put them somewhere
         * else in the frame and the byte comparisons would say nothing. */
        if (!capture) {
            fputs("mr_interop_host: --lines needs --capture PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        if (!desc.model_path) {
            fputs("mr_interop_host: --lines needs --model PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        window = SDL_CreateWindow(
            "mr_interop_host | host-owned lines",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        {
            char reason[256];
            reason[0] = '\0';
            device = createHostDevice(driver, reason, sizeof(reason));
            if (!device) {
                printf("mr_interop_host: the host device the header promises failed: %s\n",
                    reason);
                SDL_DestroyWindow(window);
                return 1;
            }
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = device;
        desc.interop = &interop;
        printf("mr_interop_host: lines: declare MrDesc %u of %u, interop %u of %u\n",
            (unsigned)desc.size,
            (unsigned)sizeof(MrDesc),
            (unsigned)interop.size,
            (unsigned)sizeof(MrInteropDesc));
        failures = runLinesArm(&desc, window, device, capture);
        SDL_DestroyGPUDevice(device);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        printf("mr_interop_host: lines: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (arm == 8) {
        /* The multi-viewport arm adopts both halves like the viewport arm and
         * needs the fixture by name: the poses are framed on the scene this
         * model loads, so a default model would put something else in front of
         * the two cameras and the byte comparisons would say nothing. */
        if (!capture) {
            fputs("mr_interop_host: --multi needs --capture PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        if (!desc.model_path) {
            fputs("mr_interop_host: --multi needs --model PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        window = SDL_CreateWindow(
            "mr_interop_host | host-owned viewports",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        {
            char reason[256];
            reason[0] = '\0';
            device = createHostDevice(driver, reason, sizeof(reason));
            if (!device) {
                printf("mr_interop_host: the host device the header promises failed: %s\n",
                    reason);
                SDL_DestroyWindow(window);
                return 1;
            }
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = device;
        desc.interop = &interop;
        printf("mr_interop_host: multi: declare MrDesc %u of %u, interop %u of %u\n",
            (unsigned)desc.size,
            (unsigned)sizeof(MrDesc),
            (unsigned)interop.size,
            (unsigned)sizeof(MrInteropDesc));
        failures = runMultiViewportArm(&desc, device, capture);
        SDL_DestroyGPUDevice(device);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        printf("mr_interop_host: multi: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (arm == 9) {
        /* The editor arm needs both halves attached and the CPU geometry
         * retained: the ray and box queries read the copy the library releases
         * at the end of an opted-out load. */
        if (!capture) {
            fputs("mr_interop_host: --editor needs --capture PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        if (!desc.model_path) {
            fputs("mr_interop_host: --editor needs --model PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        window = SDL_CreateWindow(
            "mr_interop_host | editor backend",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        {
            char reason[256];
            reason[0] = '\0';
            device = createHostDevice(driver, reason, sizeof(reason));
            if (!device) {
                printf("mr_interop_host: the host device the header promises failed: %s\n",
                    reason);
                SDL_DestroyWindow(window);
                return 1;
            }
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = device;
        desc.interop = &interop;
        desc.retain_geometry = 1u;
        printf("mr_interop_host: editor: declare MrDesc %u of %u, interop %u of %u, "
            "retain_geometry 1\n",
            (unsigned)desc.size,
            (unsigned)sizeof(MrDesc),
            (unsigned)interop.size,
            (unsigned)sizeof(MrInteropDesc));
        failures = runEditorArm(&desc, device, capture);
        SDL_DestroyGPUDevice(device);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        printf("mr_interop_host: editor: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (arm == 10) {
        /* The package arm (M20-03). Exactly one of --pack / --add-source:
         * the gate pairs a --pack run against an --add-source run over the
         * same content and compares the captures by bytes, which is the
         * whole of 「包内条目与解包目录装载等价」 judged by pixels rather
         * than by exit codes. */
        const int injections = (packPath ? 1 : 0) + (addSourcePath ? 1 : 0);
        if (injections != 1) {
            fputs("mr_interop_host: exactly one of --pack / --add-source "
                "is required\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        if (!capture) {
            fputs("mr_interop_host: --pack needs --capture PATH\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        if (!desc.model_path) {
            fputs("mr_interop_host: --pack needs --model PATH (the "
                "bootstrap world the source merges onto)\n", stderr);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 2;
        }
        window = SDL_CreateWindow(
            "mr_interop_host | packages",
            1280,
            720,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!window) {
            printf("mr_interop_host: SDL_CreateWindow failed: %s\n", SDL_GetError());
            return 1;
        }
        {
            char reason[256];
            reason[0] = '\0';
            device = createHostDevice(driver, reason, sizeof(reason));
            if (!device) {
                printf("mr_interop_host: the host device the header promises failed: %s\n",
                    reason);
                SDL_DestroyWindow(window);
                return 1;
            }
        }
        interop.sdl_window = window;
        interop.sdl_gpu_device = device;
        desc.interop = &interop;
        failures = runPackArm(&desc, capture, packPath, addSourcePath);
        SDL_DestroyGPUDevice(device);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        printf("mr_interop_host: pack: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    if (arm == 4) {
        /* The span arm is the one that can only be run by a host that owns the
         * memory: the descriptor declares S4's layout, so the interop slot past
         * that span has to exist and be poisoned for a read of it to be visible
         * rather than merely undefined. Nothing here names a window or a device,
         * so the library keeps its own convenience pair. */
        unsigned char block[sizeof(MrDesc)];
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
