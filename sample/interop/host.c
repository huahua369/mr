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
    "usage: mr_interop_host --window | --device | --refuse | --span\n" \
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
