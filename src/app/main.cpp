#include "core/log.h"
#include "gpu/device.h"
#include "platform/window.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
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
    std::optional<std::string> screenshotPath;
    std::string assetRoot;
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
        "mr - SDL3 GPU renderer\n"
        "\n"
        "Usage: mr [options]\n"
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
        "Keys: Esc quit, F11 toggle fullscreen, F12 save screenshot.bmp next to the executable.\n");
}

bool parseInteger(const char* text, int& value)
{
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (!end || *end != '\0' || parsed <= 0 || parsed > 100000) {
        return false;
    }
    value = static_cast<int>(parsed);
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

        if (argument == "--width" || argument == "--height" || argument == "--frames") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for %.*s", static_cast<int>(argument.size()), argument.data());
                return false;
            }
            int value = 0;
            if (!parseInteger(argv[++index], value)) {
                mr::logError("Invalid integer for %.*s", static_cast<int>(argument.size()), argument.data());
                return false;
            }
            if (argument == "--width") {
                options.width = value;
            } else if (argument == "--height") {
                options.height = value;
            } else {
                options.frames = value;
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
        mr::logInfo("Asset root: %s", assetRoot.c_str());
        mr::logInfo("Shader dir: %s", shaderDir.c_str());

        mr::RendererConfig rendererConfig;
        rendererConfig.assetRoot = assetRoot;
        rendererConfig.shaderDir = shaderDir;

        mr::Renderer renderer;
        if (!renderer.initialize(device, window.handle(), rendererConfig, error)) {
            mr::logError("Renderer initialization failed: %s", error.c_str());
            device.destroy();
            SDL_Quit();
            return 1;
        }

        bool running = true;
        bool screenshotRequested = options.screenshotPath.has_value();
        std::string pendingScreenshot = options.screenshotPath.value_or(std::string{});
        int renderedFrames = 0;
        int fpsFrames = 0;
        std::uint64_t previousTicks = SDL_GetTicksNS();
        const std::uint64_t startTicks = previousTicks;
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
                        running = false;
                    } else if (event.key.key == SDLK_F11) {
                        window.toggleFullscreen();
                    } else if (event.key.key == SDLK_F12) {
                        pendingScreenshot = mr::joinPath(basePath, "screenshot.bmp");
                        screenshotRequested = true;
                    }
                    break;
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    mr::logInfo("Window pixel size changed: %dx%d",
                        event.window.data1,
                        event.window.data2);
                    break;
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    mr::logInfo("Window focus lost");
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
            const float elapsedSeconds = static_cast<float>(nowTicks - startTicks) / 1'000'000'000.0f;

            bool frameFailed = false;
            if (screenshotRequested) {
                if (!renderer.captureScreenshot(pendingScreenshot, elapsedSeconds, error)) {
                    mr::logError("Screenshot failed: %s", error.c_str());
                    exitCode = 1;
                    frameFailed = true;
                }
                screenshotRequested = false;
                if (options.screenshotPath) {
                    running = false;
                }
            } else if (!renderer.renderFrame(elapsedSeconds, error)) {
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
                mr::logInfo("FPS %.1f | draws %u | frame %.2f ms%s",
                    fps,
                    renderer.lastDrawCalls(),
                    seconds * 1000.0 / static_cast<double>(std::max(fpsFrames, 1)),
                    renderer.lastFrameSkipped() ? " | minimized" : "");

                if (!options.hidden) {
                    char title[128];
                    std::snprintf(title, sizeof(title), "mr | %.1f FPS | %u draws", fps, renderer.lastDrawCalls());
                    SDL_SetWindowTitle(window.handle(), title);
                }

                fpsFrames = 0;
                fpsStartTicks = nowTicks;
            }

            if (options.frames > 0 && renderedFrames >= options.frames) {
                break;
            }
        }
    }

    SDL_Quit();
    return exitCode;
}
