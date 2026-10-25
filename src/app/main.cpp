#include "core/log.h"
#include "gpu/device.h"
#include "platform/window.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace {

struct Options
{
    int width = 1280;
    int height = 720;
    bool vsync = true;
    bool hidden = false;
    int frames = 0;
    int sceneIndex = -1;
    float exposure = 1.1f;
    mr::CameraMode cameraMode = mr::CameraMode::Orbit;
    bool shadows = true;
    bool shadowDebug = false;
    bool shadowMapDebug = false;
    bool shadowFrustumDebug = false;
    int shadowMapSize = 2048;
    float shadowBias = 0.0015f;
    float shadowNormalOffset = 2.0f;
    float shadowPcfRadius = 1.0f;
    bool ibl = true;
    bool instancing = true;
    bool oit = true;
    int msaa = 4;
    bool gltfLights = true;
    float lightScale = 1.0f;
    std::optional<std::string> screenshotPath;
    std::string assetRoot;
    std::string modelPath;
    const char* driver = nullptr;
#ifdef NDEBUG
    bool gpuDebug = false;
#else
    bool gpuDebug = true;
#endif
};

void printUsage()
{
    std::printf(
        "mr - SDL3 GPU glTF PBR renderer\n"
        "\n"
        "Usage: mr [options]\n"
        "  --model FILE         glTF/GLB to load (default: assets/models/pbr_showcase.glb)\n"
        "  --scene N            scene index in the glTF file (default: the file's default scene)\n"
        "  --camera MODE        orbit or fly (default: orbit)\n"
        "  --exposure VALUE     tonemap exposure (default 1.1)\n"
        "  --no-shadows         disable directional shadows\n"
        "  --shadow-debug       output the shadow factor as grayscale\n"
        "  --shadow-map-debug   display the shadow map depth ramp instead of the scene\n"
        "  --shadow-frustum-debug    overlay the light frustum and scene bounds as wireframe\n"
        "  --shadow-map-size N  shadow map resolution, power of two 256-4096 (default 2048)\n"
        "  --shadow-bias V      shadow depth bias 0..0.1 (default 0.0015)\n"
        "  --shadow-normal-offset V  normal offset in shadow texels (default 2.0)\n"
        "  --shadow-pcf-radius V     PCF radius in shadow texels (default 1.0)\n"
        "  --no-ibl             use the hemispheric ambient approximation instead of IBL\n"
        "  --no-instancing      issue one draw per primitive instead of batching instances\n"
        "  --no-oit             blend transparent draws by object order instead of per fragment\n"
        "  --msaa N             offscreen MSAA samples: 1, 2, 4 or 8 (default 4)\n"
        "  --no-gltf-lights     ignore KHR_lights_punctual and keep the built-in sun\n"
        "  --light-scale V      scale imported light intensities (default 1.0)\n"
        "  --width N            window width in pixels (default 1280)\n"
        "  --height N           window height in pixels (default 720)\n"
        "  --novsync            disable vertical sync\n"
        "  --hidden             create the window hidden\n"
        "  --frames N           render N frames, then exit\n"
        "  --screenshot FILE    render one offscreen frame to a BMP file, then exit\n"
        "  --asset-root DIR     directory containing assets/ (default: executable directory)\n"
        "  --driver NAME        SDL_GPU driver, e.g. direct3d12 or vulkan\n"
        "  --gpu-debug          force the GPU debug/validation layer\n"
        "  --no-gpu-debug       disable the GPU debug/validation layer\n"
        "  --help               show this help\n"
        "\n"
        "Keys: Esc quit (or release the mouse), F11 fullscreen, F12 screenshot, C camera mode.\n"
        "Orbit: left-drag rotate, right/middle-drag pan, wheel zoom.\n"
        "Fly: right-drag capture the mouse, WASD move, Q/E down/up, Shift/Ctrl speed, wheel speed.\n");
}

bool parseInteger(const char* text, int& value, int minimum = 1)
{
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (!end || *end != '\0' || parsed < minimum || parsed > 100000) {
        return false;
    }
    value = static_cast<int>(parsed);
    return true;
}

bool parseFloat(const char* text, float& value, float minimum, float maximum)
{
    char* end = nullptr;
    const float parsed = std::strtof(text, &end);
    if (!end || *end != '\0' || !std::isfinite(parsed) ||
        parsed < minimum || parsed > maximum) {
        return false;
    }
    value = parsed;
    return true;
}

bool parseOptions(int argc, char** argv, Options& options)
{
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument(argv[index]);
        if (argument == "--help" || argument == "-h") {
            printUsage();
            return false;
        }

        if (argument == "--width" || argument == "--height" || argument == "--frames" ||
            argument == "--scene") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for %.*s", static_cast<int>(argument.size()), argument.data());
                return false;
            }
            int value = 0;
            const int minimum = argument == "--scene" ? -1 : 1;
            if (!parseInteger(argv[++index], value, minimum)) {
                mr::logError("Invalid integer for %.*s", static_cast<int>(argument.size()), argument.data());
                return false;
            }
            if (argument == "--width") {
                options.width = value;
            } else if (argument == "--height") {
                options.height = value;
            } else if (argument == "--scene") {
                options.sceneIndex = value;
            } else {
                options.frames = value;
            }
        } else if (argument == "--exposure") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --exposure");
                return false;
            }
            if (!parseFloat(argv[++index], options.exposure, 0.01f, 100.0f)) {
                mr::logError("Invalid exposure value.");
                return false;
            }
        } else if (argument == "--shadow-map-size") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --shadow-map-size");
                return false;
            }
            int value = 0;
            if (!parseInteger(argv[++index], value, 256) || value > 4096 ||
                (value & (value - 1)) != 0) {
                mr::logError("Shadow map size must be a power of two between 256 and 4096.");
                return false;
            }
            options.shadowMapSize = value;
        } else if (argument == "--shadow-bias") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --shadow-bias");
                return false;
            }
            if (!parseFloat(argv[++index], options.shadowBias, 0.0f, 0.1f)) {
                mr::logError("Shadow bias must be between 0 and 0.1.");
                return false;
            }
        } else if (argument == "--shadow-normal-offset") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --shadow-normal-offset");
                return false;
            }
            if (!parseFloat(argv[++index], options.shadowNormalOffset, 0.0f, 16.0f)) {
                mr::logError("Shadow normal offset must be between 0 and 16 texels.");
                return false;
            }
        } else if (argument == "--shadow-pcf-radius") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --shadow-pcf-radius");
                return false;
            }
            if (!parseFloat(argv[++index], options.shadowPcfRadius, 0.0f, 3.0f)) {
                mr::logError("Shadow PCF radius must be between 0 and 3 texels.");
                return false;
            }
        } else if (argument == "--no-ibl") {
            options.ibl = false;
        } else if (argument == "--no-instancing") {
            options.instancing = false;
        } else if (argument == "--no-oit") {
            options.oit = false;
        } else if (argument == "--msaa") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --msaa");
                return false;
            }
            int value = 0;
            if (!parseInteger(argv[++index], value) ||
                (value != 1 && value != 2 && value != 4 && value != 8)) {
                mr::logError("MSAA sample count must be 1, 2, 4 or 8.");
                return false;
            }
            options.msaa = value;
        } else if (argument == "--no-gltf-lights") {
            options.gltfLights = false;
        } else if (argument == "--light-scale") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --light-scale");
                return false;
            }
            if (!parseFloat(argv[++index], options.lightScale, 0.0f, 1000.0f)) {
                mr::logError("Light scale must be between 0 and 1000.");
                return false;
            }
        } else if (argument == "--no-shadows") {
            options.shadows = false;
        } else if (argument == "--shadow-debug") {
            options.shadows = true;
            options.shadowDebug = true;
        } else if (argument == "--shadow-map-debug") {
            options.shadows = true;
            options.shadowMapDebug = true;
        } else if (argument == "--shadow-frustum-debug") {
            options.shadows = true;
            options.shadowFrustumDebug = true;
        } else if (argument == "--camera") {
            if (index + 1 >= argc) {
                mr::logError("Missing mode for --camera");
                return false;
            }
            const std::string_view mode(argv[++index]);
            if (mode == "orbit") {
                options.cameraMode = mr::CameraMode::Orbit;
            } else if (mode == "fly") {
                options.cameraMode = mr::CameraMode::Fly;
            } else {
                mr::logError("Unknown camera mode: %.*s", static_cast<int>(mode.size()), mode.data());
                return false;
            }
        } else if (argument == "--screenshot") {
            if (index + 1 >= argc) {
                mr::logError("Missing path for --screenshot");
                return false;
            }
            options.screenshotPath = argv[++index];
        } else if (argument == "--asset-root") {
            if (index + 1 >= argc) {
                mr::logError("Missing path for --asset-root");
                return false;
            }
            options.assetRoot = argv[++index];
        } else if (argument == "--model") {
            if (index + 1 >= argc) {
                mr::logError("Missing path for --model");
                return false;
            }
            options.modelPath = argv[++index];
        } else if (argument == "--driver") {
            if (index + 1 >= argc) {
                mr::logError("Missing name for --driver");
                return false;
            }
            options.driver = argv[++index];
        } else if (argument == "--novsync") {
            options.vsync = false;
        } else if (argument == "--hidden") {
            options.hidden = true;
        } else if (argument == "--gpu-debug") {
            options.gpuDebug = true;
        } else if (argument == "--no-gpu-debug") {
            options.gpuDebug = false;
        } else {
            mr::logError("Unknown option: %s", argv[index]);
            printUsage();
            return false;
        }
    }
    return true;
}

}

int main(int argc, char** argv)
{
    Options options;
    if (!parseOptions(argc, argv, options)) {
        return argc > 1 && std::string_view(argv[1]) == "--help" ? 0 : 1;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        mr::logError("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    int exitCode = 0;
    {
        mr::logInfo("mr 0.1.0 | SDL %d.%d.%d (%s)",
            SDL_MAJOR_VERSION,
            SDL_MINOR_VERSION,
            SDL_MICRO_VERSION,
            SDL_GetRevision());

        mr::Window window;
        std::string error;
        mr::WindowConfig windowConfig;
        windowConfig.width = options.width;
        windowConfig.height = options.height;
        windowConfig.hidden = options.hidden;
        windowConfig.title = "mr | SDL3 GPU";
        if (!window.create(windowConfig, error)) {
            mr::logError("Window creation failed: %s", error.c_str());
            SDL_Quit();
            return 1;
        }

        mr::gpu::Device device;
        mr::gpu::DeviceConfig deviceConfig;
        deviceConfig.debug = options.gpuDebug;
        deviceConfig.vsync = options.vsync;
        deviceConfig.driver = options.driver;
        if (!device.create(window.handle(), deviceConfig, error)) {
            mr::logError("GPU initialization failed: %s", error.c_str());
            SDL_Quit();
            return 1;
        }

        const std::string basePath = mr::Window::basePath();
        if (basePath.empty()) {
            mr::logError("Could not determine the executable directory.");
            device.destroy();
            SDL_Quit();
            return 1;
        }

        const std::string assetRoot = options.assetRoot.empty() ? basePath : options.assetRoot;
        const std::string shaderDir = mr::joinPath(basePath, "shaders");
        const std::string modelPath = options.modelPath.empty()
            ? mr::joinPath(assetRoot, "assets/models/pbr_showcase.glb")
            : options.modelPath;
        mr::logInfo("Asset root: %s", assetRoot.c_str());
        mr::logInfo("Shader dir: %s", shaderDir.c_str());
        mr::logInfo("Model: %s", modelPath.c_str());

        mr::RendererConfig rendererConfig;
        rendererConfig.assetRoot = assetRoot;
        rendererConfig.shaderDir = shaderDir;
        rendererConfig.modelPath = modelPath;
        rendererConfig.sceneIndex = options.sceneIndex;
        rendererConfig.exposure = options.exposure;
        rendererConfig.cameraMode = options.cameraMode;
        rendererConfig.shadows = options.shadows;
        rendererConfig.shadowDebug = options.shadowDebug;
        rendererConfig.shadowMapDebug = options.shadowMapDebug;
        rendererConfig.shadowFrustumDebug = options.shadowFrustumDebug;
        rendererConfig.shadowMapSize = options.shadowMapSize;
        rendererConfig.shadowBias = options.shadowBias;
        rendererConfig.shadowNormalOffsetTexels = options.shadowNormalOffset;
        rendererConfig.shadowPcfRadius = options.shadowPcfRadius;
        rendererConfig.ibl = options.ibl;
        rendererConfig.instancing = options.instancing;
        rendererConfig.oit = options.oit;
        rendererConfig.msaa = options.msaa;
        rendererConfig.gltfLights = options.gltfLights;
        rendererConfig.lightScale = options.lightScale;

        mr::Renderer renderer;
        if (!renderer.initialize(device, window.handle(), rendererConfig, error)) {
            mr::logError("Renderer initialization failed: %s", error.c_str());
            device.destroy();
            SDL_Quit();
            return 1;
        }

        if (!options.hidden) {
            const std::string title = "mr | " + renderer.modelName();
            SDL_SetWindowTitle(window.handle(), title.c_str());
        }

        bool running = true;
        bool screenshotRequested = options.screenshotPath.has_value();
        std::string pendingScreenshot = options.screenshotPath.value_or(std::string{});
        int renderedFrames = 0;
        int fpsFrames = 0;
        std::uint64_t previousTicks = SDL_GetTicksNS();
        std::uint64_t fpsStartTicks = previousTicks;

        while (running) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                switch (event.type) {
                case SDL_EVENT_QUIT:
                    running = false;
                    break;
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    if (event.window.windowID == SDL_GetWindowID(window.handle())) {
                        running = false;
                    }
                    break;
                case SDL_EVENT_KEY_DOWN:
                    if (event.key.repeat) {
                        break;
                    }
                    if (event.key.key == SDLK_ESCAPE) {
                        if (renderer.camera().mouseCaptured()) {
                            renderer.camera().releaseMouse(window.handle());
                        } else {
                            running = false;
                        }
                    } else if (event.key.key == SDLK_F11) {
                        window.toggleFullscreen();
                    } else if (event.key.key == SDLK_F12) {
                        pendingScreenshot = mr::joinPath(basePath, "screenshot.bmp");
                        screenshotRequested = true;
                    } else if (event.key.key == SDLK_C) {
                        renderer.camera().toggleMode(window.handle());
                    }
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP:
                case SDL_EVENT_MOUSE_WHEEL:
                    renderer.camera().handleEvent(event, window.handle());
                    break;
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    mr::logInfo("Window pixel size changed: %dx%d",
                        event.window.data1,
                        event.window.data2);
                    break;
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    mr::logInfo("Window focus lost");
                    renderer.camera().releaseMouse(window.handle());
                    break;
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                    mr::logInfo("Window focus gained");
                    break;
                default:
                    break;
                }
            }

            if (!running) {
                break;
            }

            const std::uint64_t nowTicks = SDL_GetTicksNS();
            float deltaSeconds = static_cast<float>(nowTicks - previousTicks) / 1'000'000'000.0f;
            previousTicks = nowTicks;
            deltaSeconds = std::min(deltaSeconds, 0.1f);
            renderer.camera().update(deltaSeconds);

            bool frameFailed = false;
            if (screenshotRequested) {
                if (!renderer.captureScreenshot(pendingScreenshot, error)) {
                    mr::logError("Screenshot failed: %s", error.c_str());
                    exitCode = 1;
                    frameFailed = true;
                }
                screenshotRequested = false;
                if (options.screenshotPath) {
                    running = false;
                }
            } else if (!renderer.renderFrame(error)) {
                mr::logError("Frame failed: %s", error.c_str());
                exitCode = 1;
                frameFailed = true;
            }

            if (frameFailed) {
                break;
            }

            ++renderedFrames;
            ++fpsFrames;
            if (renderer.lastFrameSkipped()) {
                SDL_Delay(16);
            }

            if (nowTicks - fpsStartTicks >= 1'000'000'000) {
                const double seconds = static_cast<double>(nowTicks - fpsStartTicks) / 1'000'000'000.0;
                const double fps = static_cast<double>(fpsFrames) / seconds;
                mr::logInfo(
                    "FPS %.1f | draws %u | instances %u | batches %u | shadow draws %u | shadow instances %u | visible %u | culled %u | camera %s | frame %.2f ms%s",
                    fps,
                    renderer.lastDrawCalls(),
                    renderer.lastInstances(),
                    renderer.lastBatches(),
                    renderer.lastShadowDrawCalls(),
                    renderer.lastShadowInstances(),
                    renderer.lastVisiblePrimitives(),
                    renderer.lastCulledPrimitives(),
                    renderer.camera().modeName(),
                    seconds * 1000.0 / static_cast<double>(std::max(fpsFrames, 1)),
                    renderer.lastFrameSkipped() ? " | minimized" : "");

                if (!options.hidden) {
                    char title[160];
                    std::snprintf(
                        title,
                        sizeof(title),
                        "mr | %s | %.1f FPS | %u draws | %s%s",
                        renderer.modelName().c_str(),
                        fps,
                        renderer.lastDrawCalls(),
                        renderer.camera().modeName(),
                        renderer.camera().mouseCaptured() ? " (captured)" : "");
                    SDL_SetWindowTitle(window.handle(), title);
                }

                fpsFrames = 0;
                fpsStartTicks = nowTicks;
            }

            if (options.frames > 0 && renderedFrames >= options.frames) {
                break;
            }
        }

        renderer.camera().releaseMouse(window.handle());
    }

    SDL_Quit();
    return exitCode;
}
