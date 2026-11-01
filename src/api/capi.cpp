#include <mr/mr.h>

#include "core/failure.h"
#include "core/log.h"
#include "gpu/device.h"
#include "platform/window.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstring>
#include <exception>
#include <new>
#include <string>

namespace {

// The boundary is single-threaded, so one slot holds the last failure. The text
// stays inside the library and only ever crosses as a copy into host storage.
std::string g_lastError;

void remember(const std::string& message)
{
    g_lastError = message;
}

// The same verdict line the CLI writes: a gate must not need a second pattern
// to read a failure that came through the C ABI.
void logFailureVerdict(const std::string& message)
{
    char verdict[128];
    mr::formatFailureVerdict(
        verdict,
        sizeof(verdict),
        mr::classifyFailure(message),
        mr::detectStage(message));
    mr::logError("%s", verdict);
}

MrResult resultForFailure(const std::string& message)
{
    const mr::FailureClass value = mr::classifyFailure(message);
    if (value == mr::FailureClass::TerminalDevice) {
        return MR_ERR_DEVICE_LOST;
    }
    if (value == mr::FailureClass::Configuration) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_ERR_INTERNAL;
}

struct Session
{
    mr::Window window;
    mr::gpu::Device device;
    mr::Renderer renderer;
    bool videoOwned = false;
};

void releaseSession(Session& session)
{
    // Scene first, then the device, so the ledger line Device::destroy prints
    // counts leaks rather than the scene that was still on screen.
    session.renderer.shutdown();
    const int live = session.device.liveResourceCount();
    if (live != 0) {
#ifndef NDEBUG
        mr::logError(
            "GPU resource leak: %d live after shutdown (Debug exits with failure).", live);
#else
        mr::logWarn(
            "GPU resource leak: %d live after shutdown (Release keeps the exit code).", live);
#endif
    }
    session.device.destroy();
    session.window.destroy();
    if (session.videoOwned) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        session.videoOwned = false;
    }
}

// Every failure path leaves through here so the handle never survives a half
// built instance. The line order matches the CLI: the reason first, then the
// terminal verdict, and the verdict reads the raw driver message.
MrRenderer* failCreate(
    Session* session,
    const std::string& message,
    const char* verdictMessage = nullptr)
{
    remember(message);
    mr::logError("%s", message.c_str());
    if (verdictMessage) {
        logFailureVerdict(verdictMessage);
    }
    if (session) {
        releaseSession(*session);
        delete session;
    }
    return nullptr;
}

}

extern "C" {

MR_API MrRenderer* mr_create(const MrDesc* desc)
{
    g_lastError.clear();
    if (!desc) {
        return failCreate(nullptr, "mr_create: desc is null.");
    }
    if (desc->size < MR_DESC_V0_SIZE) {
        return failCreate(nullptr, "mr_create: MrDesc.size is below the v0 layout size.");
    }

    Session* session = new (std::nothrow) Session();
    if (!session) {
        return failCreate(nullptr, "mr_create: could not allocate a session.");
    }

    try {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            return failCreate(
                session, std::string("SDL_Init failed: ") + SDL_GetError());
        }
        session->videoOwned = true;

        mr::WindowConfig windowConfig;
        if (desc->width > 0) {
            windowConfig.width = static_cast<int>(desc->width);
        }
        if (desc->height > 0) {
            windowConfig.height = static_cast<int>(desc->height);
        }
        windowConfig.hidden = desc->hidden != 0;
        windowConfig.title = "mr | libmr C ABI";
        std::string error;
        if (!session->window.create(windowConfig, error)) {
            return failCreate(session, "Window creation failed: " + error);
        }

        mr::gpu::DeviceConfig deviceConfig;
        deviceConfig.driver = desc->driver;
        if (!session->device.create(session->window.handle(), deviceConfig, error)) {
            return failCreate(session, "GPU initialization failed: " + error, error.c_str());
        }

        const std::string basePath = mr::Window::basePath();
        if (basePath.empty()) {
            return failCreate(session, "Could not determine the executable directory.");
        }
        const bool rootGiven = desc->asset_root && *desc->asset_root;
        const std::string assetRoot = rootGiven ? desc->asset_root : basePath;

        mr::RendererConfig config;
        // The tail field is read only when the host declared the layout that
        // carries it: a v0-shaped descriptor (MR_DESC_V0_SIZE bytes) has no
        // shader_dir slot at all, so dereferencing it would read memory the host
        // never handed over.
        const bool shaderDirGiven = desc->size >= MR_DESC_LATEST_SIZE && desc->shader_dir
            && *desc->shader_dir;
        config.shaderDir =
            shaderDirGiven ? desc->shader_dir : mr::joinPath(basePath, "shaders");
        config.assetRoot = assetRoot;
        const bool modelGiven = desc->model_path && *desc->model_path;
        config.modelPath = modelGiven
            ? desc->model_path
            : mr::joinPath(assetRoot, "assets/models/pbr_showcase.glb");
        config.sceneIndex = desc->scene_index;
        if (desc->msaa > 0) {
            config.msaa = static_cast<int>(desc->msaa);
        }

        if (!session->renderer.initialize(
                session->device, session->window.handle(), config, error)) {
            return failCreate(session, "Renderer initialization failed: " + error, error.c_str());
        }

        return reinterpret_cast<MrRenderer*>(session);
    } catch (const std::exception& exception) {
        return failCreate(session, std::string("mr_create: ") + exception.what());
    } catch (...) {
        return failCreate(session, "mr_create: unknown exception at the ABI boundary.");
    }
}

MR_API MrResult mr_begin_frame(MrRenderer* handle, float dt_seconds)
{
    g_lastError.clear();
    if (!handle) {
        remember("mr_begin_frame: renderer is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    Session* session = reinterpret_cast<Session*>(handle);
    try {
        // The convenience window still has to move through SDL so a resize
        // reaches the swapchain; handing events to the host is the attached
        // path's job and is not part of this spike.
        SDL_PumpEvents();

        float delta = dt_seconds < 0.0f ? 0.0f : dt_seconds;
        if (delta > 0.1f) {
            delta = 0.1f;
        }
        session->renderer.camera().update(delta);
        session->renderer.advanceAnimation(delta);

        std::string error;
        if (!session->renderer.renderFrame(error)) {
            remember("Frame failed: " + error);
            mr::logError("%s", g_lastError.c_str());
            logFailureVerdict(error);
            return resultForFailure(error);
        }
        if (session->renderer.loadFailed() && !session->renderer.sceneReady()) {
            remember("Load failed: nothing to draw.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_ASSET;
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_begin_frame: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_begin_frame: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API void mr_destroy(MrRenderer* handle)
{
    if (!handle) {
        return;
    }
    Session* session = reinterpret_cast<Session*>(handle);
    try {
        releaseSession(*session);
    } catch (...) {
        // Nothing a host can do with a failure here, and the boundary must not
        // throw: the session leaks instead of unwinding into host frames.
        return;
    }
    delete session;
}

MR_API MrResult mr_get_last_error(char* out, uint32_t capacity)
{
    if (!out || capacity == 0) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    const std::size_t messageBytes = g_lastError.size();
    if (messageBytes + 1 > static_cast<std::size_t>(capacity)) {
        const std::size_t copyBytes = capacity - 1;
        std::memcpy(out, g_lastError.data(), copyBytes);
        out[copyBytes] = '\0';
        return MR_ERR_OUT_OF_MEMORY;
    }
    std::memcpy(out, g_lastError.c_str(), messageBytes + 1);
    return MR_OK;
}

MR_API MrResult mr_capture(MrRenderer* handle, const char* path)
{
    g_lastError.clear();
    if (!handle) {
        remember("mr_capture: renderer is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!path || *path == '\0') {
        remember("mr_capture: path is null or empty.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    Session* session = reinterpret_cast<Session*>(handle);
    try {
        // One forwarding call and nothing else: the readback, the layout of the
        // targets and the row order are the renderer's existing behaviour, and
        // the failure keeps the wording --help and the CLI arms already print.
        std::string error;
        if (!session->renderer.captureScreenshot(path, error)) {
            remember("Screenshot failed: " + error);
            mr::logError("%s", g_lastError.c_str());
            logFailureVerdict(error);
            return resultForFailure(error);
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_capture: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_capture: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

}
