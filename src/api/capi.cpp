#include <mr/mr.h>
#include <mr/mr_interop.h>

#include "core/failure.h"
#include "core/log.h"
#include "gpu/device.h"
#include "platform/window.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>

#include <cstdint>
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

// The guards the tier A group entries share (M8-01 E1). `size` is the first
// member of all nine structs, so the declared span reads through one view rather
// than nine copies of the same check, and the wording keeps mr_create's so a gate
// needle for a refused span is one pattern for the whole ABI.
bool beginHandle(const char* entry, MrRenderer* handle, Session*& session)
{
    g_lastError.clear();
    if (!handle) {
        remember(std::string(entry) + ": renderer is null.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    session = reinterpret_cast<Session*>(handle);
    return true;
}

bool beginGroup(
    const char* entry,
    MrRenderer* handle,
    const void* params,
    uint32_t v0Size,
    Session*& session)
{
    if (!beginHandle(entry, handle, session)) {
        return false;
    }
    if (!params) {
        remember(std::string(entry) + ": params is null.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    uint32_t declared = 0;
    std::memcpy(&declared, params, sizeof(declared));
    if (declared < v0Size) {
        remember(std::string(entry) + ": struct size is below the v0 layout size.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    return true;
}

// The read-only queries of M8-01 batch E2 report into one host-owned integer
// rather than a struct, so they share the handle guard and a null-output check
// with the same wording shape: one gate needle covers a refused guard across the
// whole ABI.
bool beginQuery(const char* entry, MrRenderer* handle, const void* out, Session*& session)
{
    if (!beginHandle(entry, handle, session)) {
        return false;
    }
    if (!out) {
        remember(std::string(entry) + ": out is null.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    return true;
}

// A knob write has no failure of its own, so the only way one of these entries
// stops short is a throw -- and the boundary must not unwind into a host frame.
template <typename Action>
MrResult applyKnob(const char* entry, const Action& action)
{
    try {
        action();
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string(entry) + ": " + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember(std::string(entry) + ": unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

// The C enumerators are the ABI and the C++ ones are the implementation. The
// published mode field only means what this library writes into it while the two
// orders agree, so the agreement is compiled in rather than remembered.
static_assert(
    static_cast<uint32_t>(mr::CameraMode::Orbit) == MR_CAMERA_ORBIT &&
        static_cast<uint32_t>(mr::CameraMode::Fly) == MR_CAMERA_FLY,
    "MrCameraMode has drifted from mr::CameraMode");

// The same rule for the overlay view: the published numbers are what a host
// writes into MrOverlayParams, and six names is the whole set, so the range the
// guard below checks is the agreement this assertion records.
static_assert(
    static_cast<uint32_t>(mr::DebugView::None) == MR_DEBUG_VIEW_NONE &&
        static_cast<uint32_t>(mr::DebugView::Aabb) == MR_DEBUG_VIEW_AABB &&
        static_cast<uint32_t>(mr::DebugView::Frustum) == MR_DEBUG_VIEW_FRUSTUM &&
        static_cast<uint32_t>(mr::DebugView::Normals) == MR_DEBUG_VIEW_NORMALS &&
        static_cast<uint32_t>(mr::DebugView::Material) == MR_DEBUG_VIEW_MATERIAL &&
        static_cast<uint32_t>(mr::DebugView::Ao) == MR_DEBUG_VIEW_AO,
    "MrDebugView has drifted from mr::DebugView");

// And for the shading family of the tier C group: the published numbers are what
// a host writes into MrPipelineParams.forward_plus, the guard in that entry
// refuses anything past the third one, and both hold only while the two orders
// agree.
static_assert(
    static_cast<uint32_t>(mr::cluster::ForwardPlusMode::Auto) == MR_FORWARD_PLUS_AUTO &&
        static_cast<uint32_t>(mr::cluster::ForwardPlusMode::On) == MR_FORWARD_PLUS_ON &&
        static_cast<uint32_t>(mr::cluster::ForwardPlusMode::Off) == MR_FORWARD_PLUS_OFF,
    "MrForwardPlusMode has drifted from mr::cluster::ForwardPlusMode");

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

    // The interop tail (M8-01 batch E6) is read only when the declared span
    // reaches it, and the struct behind the pointer declares its own span in
    // turn: a host built against an older mr.h never has this memory touched,
    // and a host built against a future MrInteropDesc has only the fields it
    // declared read. Both halves are required together, because the swapchain
    // is claimed for a window on a device the host may not have created.
    //
    // Answering here rather than after SDL_Init is what makes the two refusals
    // below testable on a machine with no GPU at all: they are verdicts about
    // the descriptor, so nothing the video subsystem owns has to exist first.
    void* hostWindow = nullptr;
    void* hostDevice = nullptr;
    if (desc->size >= MR_DESC_INTEROP_SIZE && desc->interop) {
        const MrInteropDesc* interop = static_cast<const MrInteropDesc*>(desc->interop);
        if (interop->size < MR_INTEROP_V0_SIZE) {
            return failCreate(
                nullptr, "mr_create: MrInteropDesc.size is below the v0 layout size.");
        }
        hostWindow = interop->sdl_window;
        hostDevice = interop->sdl_gpu_device;
        if (hostDevice && !hostWindow) {
            return failCreate(
                nullptr, "mr_create: an adopted GPU device needs the window it presents to.");
        }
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

        if (hostWindow) {
            session->window.adopt(static_cast<SDL_Window*>(hostWindow));
        } else if (!session->window.create(windowConfig, error)) {
            return failCreate(session, "Window creation failed: " + error);
        }

        mr::gpu::DeviceConfig deviceConfig;
        deviceConfig.driver = desc->driver;
        if (hostDevice) {
            if (!session->device.adopt(
                    static_cast<SDL_GPUDevice*>(hostDevice),
                    session->window.handle(),
                    deviceConfig,
                    error)) {
                return failCreate(session, "GPU initialization failed: " + error, error.c_str());
            }
        } else if (!session->device.create(
                       session->window.handle(), deviceConfig, error)) {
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
        // never handed over. E6 appends a slot after it, which is why the test is
        // against shader_dir's own span and not against MR_DESC_LATEST_SIZE --
        // with LATEST that check would have started refusing an S4 host's
        // shader_dir the moment a third generation existed.
        const bool shaderDirGiven =
            desc->size >= MR_DESC_SHADER_DIR_SIZE && desc->shader_dir && *desc->shader_dir;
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

// Tier A group entries (M8-01 E1). Each one is a guard plus a forwarding call
// per field: the clamping, the coupling between the shadow switches and the
// re-derivation the load tail performs all live in the renderer setters, so the
// ABI face and the CLI arm drive the same code and cannot drift apart.

MR_API MrResult mr_set_post_params(MrRenderer* renderer, const MrPostParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_post_params", renderer, params, MR_POST_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_post_params", [&] {
        session->renderer.setExposure(params->exposure);
        session->renderer.setBloomThreshold(params->bloom_threshold);
        session->renderer.setBloomIntensity(params->bloom_intensity);
    });
}

MR_API MrResult mr_get_post_params(MrRenderer* renderer, MrPostParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_post_params", renderer, params, MR_POST_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_post_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->exposure = value.exposure();
        params->bloom_threshold = value.bloomThreshold();
        params->bloom_intensity = value.bloomIntensity();
    });
}

MR_API MrResult mr_set_shadow_params(MrRenderer* renderer, const MrShadowParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_shadow_params", renderer, params, MR_SHADOW_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_shadow_params", [&] {
        session->renderer.setShadowsEnabled(params->shadows != 0u);
        session->renderer.setShadowDebug(params->shadow_debug != 0u);
        // Last of the three, because this one also recomputes the transmission
        // channel from the switches the two above just set.
        session->renderer.setShadowMapDebug(params->shadow_map_debug != 0u);
        session->renderer.setShadowBias(params->bias);
        session->renderer.setShadowNormalOffsetTexels(params->normal_offset_texels);
        session->renderer.setShadowPcfRadius(params->pcf_radius);
    });
}

MR_API MrResult mr_get_shadow_params(MrRenderer* renderer, MrShadowParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_shadow_params", renderer, params, MR_SHADOW_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_shadow_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->shadows = value.shadowsRequested() ? 1u : 0u;
        params->shadow_debug = value.shadowDebug() ? 1u : 0u;
        params->shadow_map_debug = value.shadowMapDebug() ? 1u : 0u;
        params->bias = value.shadowBias();
        params->normal_offset_texels = value.shadowNormalOffsetTexels();
        params->pcf_radius = value.shadowPcfRadius();
    });
}

MR_API MrResult mr_set_ao_params(MrRenderer* renderer, const MrAoParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_ao_params", renderer, params, MR_AO_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_ao_params", [&] {
        session->renderer.setAoIntensity(params->intensity);
        session->renderer.setAoRadius(params->radius);
    });
}

MR_API MrResult mr_get_ao_params(MrRenderer* renderer, MrAoParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_ao_params", renderer, params, MR_AO_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_ao_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->intensity = value.aoIntensity();
        params->radius = value.aoRadius();
    });
}

MR_API MrResult mr_set_lod_params(MrRenderer* renderer, const MrLodParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_lod_params", renderer, params, MR_LOD_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_lod_params", [&] {
        session->renderer.setLodEnabled(params->enabled != 0u);
        session->renderer.setLodMaxLevel(params->max_level);
    });
}

MR_API MrResult mr_get_lod_params(MrRenderer* renderer, MrLodParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_lod_params", renderer, params, MR_LOD_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_lod_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->enabled = value.lodEnabled() ? 1u : 0u;
        params->max_level = static_cast<int32_t>(value.lodMaxLevel());
    });
}

MR_API MrResult mr_set_playback_params(MrRenderer* renderer, const MrPlaybackParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_playback_params", renderer, params, MR_PLAYBACK_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_playback_params", [&] {
        mr::Renderer& value = session->renderer;
        value.setAnimationSpeed(params->speed);
        value.setAnimationLoop(params->loop != 0u);
        value.setAnimationPaused(params->paused != 0u);
        // The seek runs last so a clip resumed into a new position applies the
        // pose once, at the speed and loop mode the same call just stored.
        value.seekAnimation(params->time);
    });
}

MR_API MrResult mr_get_playback_params(MrRenderer* renderer, MrPlaybackParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_playback_params", renderer, params, MR_PLAYBACK_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_playback_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->paused = value.animationPaused() ? 1u : 0u;
        params->loop = value.animationLoop() ? 1u : 0u;
        params->time = value.animationTime();
        params->speed = value.animationSpeed();
    });
}

MR_API MrResult mr_reset_animation(MrRenderer* renderer)
{
    Session* session = nullptr;
    if (!beginHandle("mr_reset_animation", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_reset_animation", [&] { session->renderer.resetAnimation(); });
}

MR_API MrResult mr_set_camera_params(MrRenderer* renderer, const MrCameraParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_camera_params", renderer, params, MR_CAMERA_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    // The one field a wrong value would corrupt silently, because mr::CameraMode
    // has no enumerator that an out-of-range number maps onto usefully.
    if (params->mode > MR_CAMERA_FLY) {
        remember("mr_set_camera_params: mode is not an MrCameraMode value.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_camera_params", [&] {
        session->renderer.setCameraMode(static_cast<mr::CameraMode>(params->mode));
    });
}

MR_API MrResult mr_get_camera_params(MrRenderer* renderer, MrCameraParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_camera_params", renderer, params, MR_CAMERA_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_camera_params", [&] {
        params->mode = static_cast<uint32_t>(session->renderer.camera().mode());
    });
}

MR_API MrResult mr_mark_camera_user_adjusted(MrRenderer* renderer)
{
    Session* session = nullptr;
    if (!beginHandle("mr_mark_camera_user_adjusted", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_mark_camera_user_adjusted", [&] {
        session->renderer.markCameraUserAdjusted();
    });
}

MR_API MrResult mr_set_diagnostics_params(
    MrRenderer* renderer,
    const MrDiagnosticsParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_diagnostics_params",
            renderer,
            params,
            MR_DIAGNOSTICS_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_diagnostics_params", [&] {
        session->renderer.setPassTimingsEnabled(params->pass_timings != 0u);
    });
}

MR_API MrResult mr_get_diagnostics_params(MrRenderer* renderer, MrDiagnosticsParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_diagnostics_params",
            renderer,
            params,
            MR_DIAGNOSTICS_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_diagnostics_params", [&] {
        params->pass_timings = session->renderer.passTimingsEnabled() ? 1u : 0u;
    });
}

MR_API MrResult mr_set_batching_params(MrRenderer* renderer, const MrBatchingParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_batching_params", renderer, params, MR_BATCHING_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_batching_params", [&] {
        session->renderer.setInstancingEnabled(params->instancing != 0u);
    });
}

MR_API MrResult mr_get_batching_params(MrRenderer* renderer, MrBatchingParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_batching_params", renderer, params, MR_BATCHING_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_batching_params", [&] {
        params->instancing = session->renderer.instancingEnabled() ? 1u : 0u;
    });
}

MR_API MrResult mr_set_load_tuning_params(
    MrRenderer* renderer,
    const MrLoadTuningParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_load_tuning_params",
            renderer,
            params,
            MR_LOAD_TUNING_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_load_tuning_params", [&] {
        mr::Renderer& value = session->renderer;
        value.setLoadBudgetKib(params->budget_kib);
        value.setLoadTimeSliceMs(params->time_slice_ms);
    });
}

MR_API MrResult mr_get_load_tuning_params(MrRenderer* renderer, MrLoadTuningParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_load_tuning_params",
            renderer,
            params,
            MR_LOAD_TUNING_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_load_tuning_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->budget_kib = value.loadBudgetKib();
        params->time_slice_ms = value.loadTimeSliceMs();
    });
}

// The model swap and the read-only surface (M8-01 batch E2). Nothing is
// computed here: the renderer already answers these, and the CLI drives the same
// three queries with the same members for its own heartbeat and --capture-at.

MR_API MrResult mr_load_model(MrRenderer* renderer, const char* path, int32_t scene_index)
{
    Session* session = nullptr;
    if (!beginHandle("mr_load_model", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!path || *path == '\0') {
        remember("mr_load_model: path is null or empty.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    try {
        // One forwarding call, so the newest-wins cancellation and the resident
        // hit that skips the decode are the renderer's, not a second version of
        // them. The CLI's own wording names the only reason this can be refused:
        // a descriptor that turned background loading off leaves no loader to
        // queue with.
        if (!session->renderer.requestModelLoad(path, static_cast<int>(scene_index))) {
            remember("mr_load_model: could not queue '" + std::string(path) +
                "': background loading is off.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_ASSET;
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_load_model: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_load_model: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API MrResult mr_is_scene_ready(MrRenderer* renderer, uint32_t* out)
{
    Session* session = nullptr;
    if (!beginQuery("mr_is_scene_ready", renderer, out, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_is_scene_ready", [&] {
        *out = session->renderer.sceneReady() ? 1u : 0u;
    });
}

MR_API MrResult mr_is_pending_load(MrRenderer* renderer, uint32_t* out)
{
    Session* session = nullptr;
    if (!beginQuery("mr_is_pending_load", renderer, out, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_is_pending_load", [&] {
        *out = session->renderer.pendingLoad() ? 1u : 0u;
    });
}

MR_API MrResult mr_load_failed(MrRenderer* renderer, uint32_t* out)
{
    Session* session = nullptr;
    if (!beginQuery("mr_load_failed", renderer, out, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_load_failed", [&] {
        *out = session->renderer.loadFailed() ? 1u : 0u;
    });
}

MR_API MrResult mr_scene_stats(MrRenderer* renderer, MrSceneStats* stats)
{
    Session* session = nullptr;
    if (!beginGroup("mr_scene_stats", renderer, stats, MR_SCENE_STATS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_scene_stats", [&] {
        const mr::Renderer& value = session->renderer;
        stats->draw_calls = value.lastDrawCalls();
        stats->shadow_draw_calls = value.lastShadowDrawCalls();
        stats->instances = value.lastInstances();
        stats->shadow_instances = value.lastShadowInstances();
        stats->batches = value.lastBatches();
        stats->culled_primitives = value.lastCulledPrimitives();
        stats->visible_primitives = value.lastVisiblePrimitives();
        stats->shadow_casters = value.lastShadowCasters();
        stats->frame_skipped = value.lastFrameSkipped() ? 1u : 0u;
        // The renderer's own count is a container size, so a queue longer than
        // this field can hold saturates instead of wrapping back to a small
        // number a host watching for growth would read as a drain.
        const std::size_t retired = value.retiredTargetGroupCount();
        stats->retired_target_groups = retired > static_cast<std::size_t>(UINT32_MAX)
            ? UINT32_MAX
            : static_cast<uint32_t>(retired);
    });
}

// Tier B group entries (M8-01 batch E3). Like tier A these are a guard plus one
// forwarding call per field, and the reason the forwarding matters is sharper
// here: every one of these knobs has a coupling or a rebuild, and the renderer
// owns both. So the ABI never derives a state a setter would not have produced --
// a host writing the same values through this face and the CLI face gets the same
// frame, which is what lets the tier B arm reuse the CLI's own log lines.
// The gets report the request, not the frame: between a write and the channel
// that serves it the two differ on purpose.

MR_API MrResult mr_set_pass_toggle_params(
    MrRenderer* renderer,
    const MrPassToggleParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_pass_toggle_params",
            renderer,
            params,
            MR_PASS_TOGGLE_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_pass_toggle_params", [&] {
        // The target gate runs at the start of every frame and reads these four
        // members, so this group is served without a scene load -- unlike every
        // other tier B group below.
        session->renderer.setBloomEnabled(params->bloom != 0u);
        session->renderer.setFxaaEnabled(params->fxaa != 0u);
        session->renderer.setOitEnabled(params->oit != 0u);
        session->renderer.setTransmissionEnabled(params->transmission != 0u);
    });
}

MR_API MrResult mr_get_pass_toggle_params(MrRenderer* renderer, MrPassToggleParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_pass_toggle_params",
            renderer,
            params,
            MR_PASS_TOGGLE_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_pass_toggle_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->bloom = value.bloomRequested() ? 1u : 0u;
        params->fxaa = value.fxaaRequested() ? 1u : 0u;
        params->oit = value.oitRequested() ? 1u : 0u;
        params->transmission = value.transmissionRequested() ? 1u : 0u;
    });
}

MR_API MrResult mr_set_scene_resource_params(
    MrRenderer* renderer,
    const MrSceneResourceParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_scene_resource_params",
            renderer,
            params,
            MR_SCENE_RESOURCE_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_scene_resource_params", [&] {
        session->renderer.setSkinningEnabled(params->skinning != 0u);
        session->renderer.setMorphEnabled(params->morph != 0u);
        session->renderer.setIblEnabled(params->ibl != 0u);
        session->renderer.setShadowMapSize(params->shadow_map_size);
    });
}

MR_API MrResult mr_get_scene_resource_params(
    MrRenderer* renderer,
    MrSceneResourceParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_scene_resource_params",
            renderer,
            params,
            MR_SCENE_RESOURCE_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_scene_resource_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->skinning = value.skinningRequested() ? 1u : 0u;
        params->morph = value.morphRequested() ? 1u : 0u;
        params->ibl = value.iblRequested() ? 1u : 0u;
        // The request as written, clamp included: the bound is applied where the
        // texture is created, so a host that asked for 128 reads 128 back and sees
        // a 256 map on the device.
        params->shadow_map_size = value.shadowMapSizeRequested();
    });
}

MR_API MrResult mr_set_animation_params(MrRenderer* renderer, const MrAnimationParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_animation_params",
            renderer,
            params,
            MR_ANIMATION_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_animation_params", [&] {
        session->renderer.setAnimationEnabled(params->enabled != 0u);
    });
}

MR_API MrResult mr_get_animation_params(MrRenderer* renderer, MrAnimationParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_animation_params",
            renderer,
            params,
            MR_ANIMATION_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_animation_params", [&] {
        params->enabled = session->renderer.animationRequested() ? 1u : 0u;
    });
}

MR_API MrResult mr_select_animation(MrRenderer* renderer, const char* selection)
{
    Session* session = nullptr;
    if (!beginHandle("mr_select_animation", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!selection) {
        // Unlike mr_load_model, an empty string here is a value: it clears the
        // request and lets the next load take the scene's first clip again.
        remember("mr_select_animation: selection is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_select_animation", [&] {
        session->renderer.setAnimationSelection(std::string(selection));
    });
}

MR_API MrResult mr_get_animation_selection(MrRenderer* renderer, char* out, uint32_t capacity)
{
    Session* session = nullptr;
    if (!beginHandle("mr_get_animation_selection", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out || capacity == 0) {
        remember("mr_get_animation_selection: out is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // The request is a reference into the config and the copy is a memcpy, so this
    // entry has no throw to catch, exactly like mr_get_last_error. It does not
    // clear g_lastError either: a successful copy is not a failure to forget.
    const std::string& selection = session->renderer.animationSelectionRequested();
    const std::size_t textBytes = selection.size();
    if (textBytes + 1 > static_cast<std::size_t>(capacity)) {
        const std::size_t copyBytes = capacity - 1;
        std::memcpy(out, selection.data(), copyBytes);
        out[copyBytes] = '\0';
        return MR_ERR_OUT_OF_MEMORY;
    }
    std::memcpy(out, selection.c_str(), textBytes + 1);
    return MR_OK;
}

MR_API MrResult mr_set_overlay_params(MrRenderer* renderer, const MrOverlayParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_overlay_params", renderer, params, MR_OVERLAY_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->debug_view > MR_DEBUG_VIEW_AO) {
        // Refused rather than clamped: the six names are the whole set, and a
        // value past the last one is a host that misread the enum, not a host
        // that meant the closest view. Nothing in the struct is applied.
        remember("mr_set_overlay_params: debug_view is not one of the six published views.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_overlay_params", [&] {
        session->renderer.setLodDebug(params->lod_debug != 0u);
        session->renderer.setDebugView(static_cast<mr::DebugView>(params->debug_view));
        session->renderer.setShadowFrustumDebug(params->shadow_frustum_debug != 0u);
    });
}

MR_API MrResult mr_get_overlay_params(MrRenderer* renderer, MrOverlayParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_overlay_params", renderer, params, MR_OVERLAY_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_overlay_params", [&] {
        const mr::Renderer& value = session->renderer;
        params->lod_debug = value.lodDebugRequested() ? 1u : 0u;
        params->debug_view = static_cast<uint32_t>(value.debugView());
        params->shadow_frustum_debug = value.shadowFrustumDebugRequested() ? 1u : 0u;
    });
}

MR_API MrResult mr_set_light_tuning_params(
    MrRenderer* renderer,
    const MrLightTuningParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_light_tuning_params",
            renderer,
            params,
            MR_LIGHT_TUNING_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_light_tuning_params", [&] {
        session->renderer.setLightScale(params->scale);
    });
}

MR_API MrResult mr_get_light_tuning_params(MrRenderer* renderer, MrLightTuningParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_light_tuning_params",
            renderer,
            params,
            MR_LIGHT_TUNING_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_light_tuning_params", [&] {
        params->scale = session->renderer.lightScaleRequested();
    });
}

// The tier C group of M8-01 batch E4. Two gates belong to this entry alone: the
// load window, because these knobs decide which fragment stages and pipelines
// exist and only the tail of a load builds them before a frame draws with them;
// and the sample count, because the pipelines that bake it are created before
// the first frame and released only by mr_destroy. Both refuse the whole struct,
// so a rejected call never leaves a request waiting for some later tail.
MR_API MrResult mr_set_pipeline_params(MrRenderer* renderer, const MrPipelineParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_pipeline_params",
            renderer,
            params,
            MR_PIPELINE_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->forward_plus > MR_FORWARD_PLUS_OFF) {
        // Refused rather than clamped, the way the debug view is: three names is
        // the whole set, and a fourth value is a host that misread the enum.
        remember("mr_set_pipeline_params: forward_plus is not one of the three published modes.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->renderer.sceneReady() && !session->renderer.pendingLoad()) {
        // renderFrame pumps a pending swap before its target gate and before it
        // records a command buffer, so a request stored while a load is on its
        // way is consumed by that tail. With a scene displayed and nothing on its
        // way the next draw would select stages that were never created -- which
        // is the invariant the public header states as "never inside a frame".
        remember("mr_set_pipeline_params: no load window is open.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->msaa != static_cast<uint32_t>(session->renderer.msaaSamples())) {
        // The live count is what a host reads back, so this comparison is a
        // no-op test rather than a clamp: only the count already baked is
        // accepted, and a host that meant another one has to recreate the
        // renderer. Half-applying it would pair MSAA targets with pipelines that
        // declare a different sample count.
        remember("mr_set_pipeline_params: msaa is baked into the pipelines built at create.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_pipeline_params", [&] {
        session->renderer.setScreenAoEnabled(params->screen_ao != 0u);
        session->renderer.setMaterialTierEnabled(params->material_tier != 0u);
        session->renderer.setForwardPlusMode(
            static_cast<mr::cluster::ForwardPlusMode>(params->forward_plus));
        session->renderer.setGltfLightsEnabled(params->gltf_lights != 0u);
    });
}

// Reporting, not requesting: the window gate above guards a write, and a host is
// free to ask what the pipelines were built for and what the four stage knobs
// currently request at any point in the run.
MR_API MrResult mr_get_pipeline_params(MrRenderer* renderer, MrPipelineParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_pipeline_params",
            renderer,
            params,
            MR_PIPELINE_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_pipeline_params", [&] {
        const mr::Renderer& value = session->renderer;
        // The one field of the group that reports the device object rather than
        // the request; the other four answer with what was last written.
        params->msaa = static_cast<uint32_t>(value.msaaSamples());
        params->screen_ao = value.screenAoRequested() ? 1u : 0u;
        params->material_tier = value.materialTierRequested() ? 1u : 0u;
        params->forward_plus = static_cast<uint32_t>(value.forwardPlusRequested());
        params->gltf_lights = value.gltfLightsRequested() ? 1u : 0u;
    });
}

}
