#include <mr/mr.h>
#include <mr/mr_interop.h>

#include "core/failure.h"
#include "core/log.h"
#include "asset/merge.h"
#include "gpu/device.h"
#include "platform/window.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <cstddef>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace {

// The boundary is single-threaded, so one slot holds the last failure. The text
// stays inside the library and only ever crosses as a copy into host storage.
std::string g_lastError;
char g_packExceptionError[512]{};

void clearLastError() noexcept
{
    g_lastError.clear();
    g_packExceptionError[0] = '\0';
}

void remember(const std::string& message)
{
    g_lastError = message;
    g_packExceptionError[0] = '\0';
}

// Called only from a package entry's catch handler. Do not allocate or log:
// allocating the diagnostic may be why the entry threw in the first place.
MrResult packException(const char* entry) noexcept
{
    const auto describe = [entry](const char* message) {
        (void)std::snprintf(g_packExceptionError, sizeof(g_packExceptionError),
            "%s: %s", entry, message);
    };
    try {
        throw;
    } catch (const std::bad_alloc&) {
        describe("out of memory.");
        return MR_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& exception) {
        describe(exception.what());
    } catch (...) {
        describe("unknown exception at the ABI boundary.");
    }
    return MR_ERR_INTERNAL;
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

// M17-01: the structural-edit entries let the renderer own the capacity and
// content refusals, then map its sentence to the public result code. Only the
// device/fence failures are classified; every other sentence is an argument or
// state refusal the edit itself names.
MrResult structureFailure(const char* entry, const std::string& error)
{
    remember(std::string(entry) + ": " + error);
    mr::logError("%s", g_lastError.c_str());
    if (error.rfind("SDL_", 0) == 0) {
        return resultForFailure(error);
    }
    if (error == "there is no imported scene." || error == "a load is pending." ||
        error == "source subtree has a morphed primitive." ||
        error.find("table is full") != std::string::npos) {
        return MR_ERR_UNAVAILABLE;
    }
    return MR_ERR_INVALID_ARGUMENT;
}

struct Session
{
    mr::Window window;
    mr::gpu::Device device;
    mr::Renderer renderer;
    bool videoOwned = false;
    // True when the host handed in its window through MrDesc.interop (M8-01
    // batch E7). The attached form owns its input and window geometry at the
    // host: this flag gates the five input and notification entries and turns
    // off the library's own event pump.
    bool attached = false;
    // Set by the first mr_begin_frame that returned MR_OK (M11-01 E1). The
    // present mode may only change on the near side of that line.
    bool frameBegun = false;
    // Fixed-step ticks (M9-01). The parameters, the system table, the
    // accumulator and the counter are session state, not scene state: a load
    // replaces the scene and leaves all four alone. A pending operation is one
    // a step requested; it lands when the frame's tick loop ends, so the table
    // a loop started with never changes while that loop runs.
    struct SystemEntry
    {
        uint32_t id;
        MrSystemDesc desc;
    };
    struct PendingSystemOp
    {
        bool isRegister;
        uint32_t id;
        MrSystemDesc desc;
    };
    MrTickParams tickParams = MR_TICK_PARAMS_INIT;
    std::vector<SystemEntry> systems;
    std::vector<PendingSystemOp> pendingSystemOps;
    double tickAccumulator = 0.0;
    uint64_t tickCount = 0;
    uint32_t nextSystemId = 1;
    bool ticking = false;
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
    clearLastError();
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

// The fixed-step acceptance rule (M9-01). Zero is the documented "keep the
// per-frame path" value; anything else has to be a step the accumulator can
// divide into, and the cap stays inside 1..64. Written so a NaN step fails the
// range test rather than slipping through as "not zero".
bool tickParamsValid(const MrTickParams& params)
{
    const float step = params.fixed_dt_seconds;
    if (step != 0.0f && !(step >= 0.001f && step <= 0.1f)) {
        return false;
    }
    return params.max_ticks_per_frame >= 1u && params.max_ticks_per_frame <= 64u;
}

// The table as the pending operations would leave it: replaying them in request
// order is what makes a register-then-unregister inside one tick count as gone
// and an unregister-then-register of a new id count as present.
std::size_t liveSystemCount(const Session& session)
{
    std::size_t live = session.systems.size();
    for (const Session::PendingSystemOp& op : session.pendingSystemOps) {
        if (op.isRegister) {
            ++live;
        } else {
            --live;
        }
    }
    return live;
}

bool systemIsLive(const Session& session, uint32_t id)
{
    bool live = false;
    for (const Session::SystemEntry& entry : session.systems) {
        if (entry.id == id) {
            live = true;
            break;
        }
    }
    for (const Session::PendingSystemOp& op : session.pendingSystemOps) {
        if (op.id == id) {
            live = op.isRegister;
        }
    }
    return live;
}

void eraseSystem(Session& session, uint32_t id)
{
    for (std::size_t index = 0; index < session.systems.size(); ++index) {
        if (session.systems[index].id == id) {
            session.systems.erase(session.systems.begin() +
                static_cast<std::ptrdiff_t>(index));
            break;
        }
    }
}

void applyPendingSystemOps(Session& session)
{
    for (const Session::PendingSystemOp& op : session.pendingSystemOps) {
        if (op.isRegister) {
            session.systems.push_back(Session::SystemEntry{op.id, op.desc});
            continue;
        }
        eraseSystem(session, op.id);
    }
    session.pendingSystemOps.clear();
}

// One frame's fixed-step loop (M9-01): systems in registration order, then the
// animation clock, then the fly camera, then the fold that publishes the pose
// and light writes the steps asked for. The incoming delta is already clamped;
// the accumulator is a double so a float step does not drift over a long run.
// Time beyond the frame's cap is dropped rather than carried: a stall must not
// become a burst the next frame pays for as well.
void runFixedTicks(Session& session, float delta)
{
    const double step = static_cast<double>(session.tickParams.fixed_dt_seconds);
    session.tickAccumulator += static_cast<double>(delta);
    session.ticking = true;

    uint32_t executed = 0;
    while (session.tickAccumulator >= step &&
        executed < session.tickParams.max_ticks_per_frame) {
        MrTickContext context;
        context.size = static_cast<uint32_t>(sizeof(MrTickContext));
        context.world_generation =
            static_cast<uint32_t>(session.renderer.worldGeneration());
        context.tick_index = session.tickCount;
        context.seed = session.tickParams.seed;
        context.fixed_dt_seconds = session.tickParams.fixed_dt_seconds;
        for (const Session::SystemEntry& entry : session.systems) {
            entry.desc.step(entry.desc.user, &context);
        }
        session.renderer.advanceParticles(
            session.tickParams.fixed_dt_seconds, context.seed, context.tick_index);
        session.renderer.advanceAnimation(session.tickParams.fixed_dt_seconds);
        session.renderer.camera().update(session.tickParams.fixed_dt_seconds);
        session.renderer.flushRuntimeWrites();
        session.tickAccumulator -= step;
        ++session.tickCount;
        ++executed;
    }

    session.ticking = false;
    if (session.tickAccumulator >= step) {
        session.tickAccumulator = 0.0;
    }
    if (!session.pendingSystemOps.empty()) {
        applyPendingSystemOps(session);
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

// The present-mode pair is the ABI too (M11-01 E1): mr_set_present_mode
// publishes one of these two numbers and mr_get_present_mode writes one back.
static_assert(
    static_cast<uint32_t>(mr::PresentMode::Library) == MR_PRESENT_LIBRARY &&
        static_cast<uint32_t>(mr::PresentMode::Host) == MR_PRESENT_HOST,
    "MrPresentMode has drifted from mr::PresentMode");

// The three viewport layouts are published sizes, not incidental padding: the
// ABI probe writes each byte, so a member added without re-pinning shows up
// here before it shows up in a host.
static_assert(sizeof(MrViewportDesc) == 12, "MrViewportDesc drifted from 12 B");
static_assert(sizeof(MrViewParams) == 60, "MrViewParams drifted from 60 B");
static_assert(sizeof(MrViewportTexture) == 24, "MrViewportTexture drifted from 24 B");
static_assert(
    offsetof(MrViewParams, up) == 48,
    "MrViewParams.up drifted from offset 48");
static_assert(
    offsetof(MrViewportTexture, texture) == 16,
    "MrViewportTexture.texture drifted from offset 16");

// The host line vertex of M11-05 batch E5 is two float4s the ABI probe writes a
// byte into, and the renderer keeps the same 32 B layout so the copy below is a
// component walk rather than a stride surprise. The ceiling is published twice
// -- once for the host to size its array against, once for the renderer to
// refuse against -- and only means something while the two agree.
static_assert(sizeof(MrLineVertex) == 32, "MrLineVertex drifted from 32 B");
static_assert(
    sizeof(MrFogParams) == 44 &&
        offsetof(MrFogParams, mode) == 4 &&
        offsetof(MrFogParams, color) == 28 &&
        offsetof(MrFogParams, sun_scatter) == 40,
    "MrFogParams drifted from its published layout");
static_assert(
    sizeof(MrWeatherParams) == 28 &&
        offsetof(MrWeatherParams, wind_x) == 4 &&
        offsetof(MrWeatherParams, snow) == 24,
    "MrWeatherParams drifted from its published layout");
static_assert(
    sizeof(MrParticleEmitterDesc) == 144 &&
        offsetof(MrParticleEmitterDesc, max_particles) == 8 &&
        offsetof(MrParticleEmitterDesc, position) == 20 &&
        offsetof(MrParticleEmitterDesc, direction) == 32 &&
        offsetof(MrParticleEmitterDesc, color_start) == 100 &&
        offsetof(MrParticleEmitterDesc, reserved) == 132 &&
        offsetof(MrParticleEmitterDesc, texture_path) == 136,
    "MrParticleEmitterDesc drifted from its published layout");
static_assert(
    sizeof(MrParticleStats) == 24 &&
        offsetof(MrParticleStats, emitters) == 4 &&
        offsetof(MrParticleStats, dropped_spawns) == 16,
    "MrParticleStats drifted from its published layout");
static_assert(
    sizeof(mr::LineVertex) == sizeof(MrLineVertex),
    "mr::LineVertex drifted from the published MrLineVertex layout");
static_assert(
    MR_OVERLAY_MAX_VERTICES == mr::Renderer::kMaxHostLineVertices,
    "MR_OVERLAY_MAX_VERTICES drifted from Renderer::kMaxHostLineVertices");

// The sprite instance is an array element like MrLineVertex, so it has no
// size preamble; the published stride, the renderer mirror and the ceiling are
// all pinned here rather than remembered.
static_assert(sizeof(MrSpriteInstance) == 56, "MrSpriteInstance drifted from 56 B");
static_assert(
    offsetof(MrSpriteInstance, uv_rect) == 40,
    "MrSpriteInstance.uv_rect drifted from offset 40");
static_assert(
    sizeof(mr::SpriteInstance) == sizeof(MrSpriteInstance),
    "mr::SpriteInstance drifted from the published MrSpriteInstance layout");
static_assert(
    MR_SPRITE_INSTANCE_STRIDE == sizeof(MrSpriteInstance),
    "MR_SPRITE_INSTANCE_STRIDE drifted from sizeof(MrSpriteInstance)");
static_assert(
    MR_SPRITE_MAX_INSTANCES == mr::Renderer::kMaxSpriteInstances,
    "MR_SPRITE_MAX_INSTANCES drifted from Renderer::kMaxSpriteInstances");

// And for the shading family of the tier C group: the published numbers are what
// a host writes into MrPipelineParams.forward_plus, the guard in that entry
// refuses anything past the third one, and both hold only while the two orders
// agree.
static_assert(
    static_cast<uint32_t>(mr::cluster::ForwardPlusMode::Auto) == MR_FORWARD_PLUS_AUTO &&
        static_cast<uint32_t>(mr::cluster::ForwardPlusMode::On) == MR_FORWARD_PLUS_ON &&
        static_cast<uint32_t>(mr::cluster::ForwardPlusMode::Off) == MR_FORWARD_PLUS_OFF,
    "MrForwardPlusMode has drifted from mr::cluster::ForwardPlusMode");

// The three published button numbers are what a host writes into
// MrEvent.button, and the facade hands them to Camera::handleEvent through a
// synthesized SDL event, so the agreement is compiled in rather than assumed.
static_assert(
    MR_MOUSE_LEFT == SDL_BUTTON_LEFT && MR_MOUSE_MIDDLE == SDL_BUTTON_MIDDLE &&
        MR_MOUSE_RIGHT == SDL_BUTTON_RIGHT,
    "MrMouseButton has drifted from SDL's button numbers");

// The ten published keys are exactly the scancodes Camera::update reads, and
// nothing else is consumed: Esc, the function keys and every UI shortcut belong
// to the host (M8-01 batch E7). SDL_SCANCODE_UNKNOWN is the "not consumed" reply,
// which keeps an unknown MrKey a successful no-op at the entry below.
SDL_Scancode scancodeFor(uint32_t key)
{
    switch (key) {
    case MR_KEY_W:
        return SDL_SCANCODE_W;
    case MR_KEY_A:
        return SDL_SCANCODE_A;
    case MR_KEY_S:
        return SDL_SCANCODE_S;
    case MR_KEY_D:
        return SDL_SCANCODE_D;
    case MR_KEY_Q:
        return SDL_SCANCODE_Q;
    case MR_KEY_E:
        return SDL_SCANCODE_E;
    case MR_KEY_LEFT_SHIFT:
        return SDL_SCANCODE_LSHIFT;
    case MR_KEY_RIGHT_SHIFT:
        return SDL_SCANCODE_RSHIFT;
    case MR_KEY_LEFT_CONTROL:
        return SDL_SCANCODE_LCTRL;
    case MR_KEY_RIGHT_CONTROL:
        return SDL_SCANCODE_RCTRL;
    default:
        return SDL_SCANCODE_UNKNOWN;
    }
}

// The six keys that move the fly camera. sample/app marks the viewpoint
// adjusted on those alone, and the facade mirrors the decision so a scene swap
// cannot re-frame a camera the host has flown.
bool movementKey(uint32_t key)
{
    switch (key) {
    case MR_KEY_W:
    case MR_KEY_A:
    case MR_KEY_S:
    case MR_KEY_D:
    case MR_KEY_Q:
    case MR_KEY_E:
        return true;
    default:
        return false;
    }
}

// Zero means "not a button this library consumes"; Camera::handleEvent ignores
// an event carrying it, which is the same no-op an unknown MrKey gets.
uint8_t buttonFor(uint32_t button)
{
    switch (button) {
    case MR_MOUSE_LEFT:
        return SDL_BUTTON_LEFT;
    case MR_MOUSE_MIDDLE:
        return SDL_BUTTON_MIDDLE;
    case MR_MOUSE_RIGHT:
        return SDL_BUTTON_RIGHT;
    default:
        return 0;
    }
}

}

extern "C" {

MR_API MrRenderer* mr_create(const MrDesc* desc)
{
    clearLastError();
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
        // Diagnostic opt-in for C ABI hosts: enables the SDL GPU validation
        // layer without changing the published MrDesc layout or default path.
        const char* gpuDebug = std::getenv("MR_GPU_DEBUG");
        deviceConfig.debug = gpuDebug && *gpuDebug && std::strcmp(gpuDebug, "0") != 0;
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
        // E4's tail field follows the same rule as shader_dir above: read only
        // when the declared span reaches it, so an older host's shorter descriptor
        // keeps its untouched memory untouched and defaults to no retention.
        config.retainGeometry =
            desc->size >= MR_DESC_RETAIN_GEOMETRY_SIZE && desc->retain_geometry != 0u;
        if (desc->msaa > 0) {
            config.msaa = static_cast<int>(desc->msaa);
        }

        if (!session->renderer.initialize(
                session->device, session->window.handle(), config, error)) {
            return failCreate(session, "Renderer initialization failed: " + error, error.c_str());
        }

        session->attached = hostWindow != nullptr;
        if (session->attached) {
            // The host owns the window from here on (M8-01 batch E7): the
            // renderer is told the pixel size instead of asking SDL, and the
            // camera reads the key state the event entries write. Both switches
            // are one-way; the convenience form never touches them.
            int pixelWidth = 0;
            int pixelHeight = 0;
            session->window.pixelSize(pixelWidth, pixelHeight);
            session->renderer.setExternalWindowSize(pixelWidth, pixelHeight);
            session->renderer.camera().setExternalInput(true);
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
    clearLastError();
    if (!handle) {
        remember("mr_begin_frame: renderer is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    Session* session = reinterpret_cast<Session*>(handle);
    try {
        // The convenience window still has to move through SDL so a resize
        // reaches the swapchain. In the attached form (M8-01 batch E7) the host
        // owns the event queue and reports through the notification entries, so
        // pumping here would take its events out from under it.
        if (!session->attached) {
            SDL_PumpEvents();
        }

        float delta = dt_seconds < 0.0f ? 0.0f : dt_seconds;
        if (delta > 0.1f) {
            delta = 0.1f;
        }
        // M9-01: a positive fixed step takes the whole clock over, so the frame
        // advance happens inside the tick loop instead of here. Zero is the
        // per-frame path every earlier batch had, byte for byte.
        if (session->tickParams.fixed_dt_seconds > 0.0f) {
            runFixedTicks(*session, delta);
        } else {
            session->renderer.camera().update(delta);
            session->renderer.advanceParticles(
                delta, session->tickParams.seed, session->tickCount);
            ++session->tickCount;
            session->renderer.advanceAnimation(delta);
        }

        std::string error;
        // HOST mode (M11-01 E1) keeps the swapchain out of this entry: the
        // frame boundary still advances the clock and the loader, and each
        // mr_viewport_render draws the picture instead.
        const bool host = session->renderer.presentMode() == mr::PresentMode::Host;
        const bool begun = host
            ? session->renderer.beginHostFrame(error)
            : session->renderer.renderFrame(error);
        if (!begun) {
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
        session->frameBegun = true;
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
    const std::string_view message = g_packExceptionError[0]
        ? std::string_view(g_packExceptionError) : std::string_view(g_lastError);
    const std::size_t messageBytes = message.size();
    if (messageBytes + 1 > static_cast<std::size_t>(capacity)) {
        const std::size_t copyBytes = capacity - 1;
        std::memcpy(out, message.data(), copyBytes);
        out[copyBytes] = '\0';
        return MR_ERR_OUT_OF_MEMORY;
    }
    std::memcpy(out, message.data(), messageBytes);
    out[messageBytes] = '\0';
    return MR_OK;
}

MR_API MrResult mr_capture(MrRenderer* handle, const char* path)
{
    clearLastError();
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
        // The M21-00 tail applies only when the caller's span reaches it; a v0
        // host leaves the three cascade tunables at whatever they already are.
        if (params->size >= MR_SHADOW_PARAMS_CASCADE_SIZE) {
            session->renderer.setShadowCascadeLambda(params->cascade_lambda);
            session->renderer.setShadowCascadeMaxDistance(params->cascade_max_distance);
            session->renderer.setShadowCascadeBlend(params->cascade_blend);
        }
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
        if (params->size >= MR_SHADOW_PARAMS_CASCADE_SIZE) {
            params->cascade_lambda = value.shadowCascadeLambda();
            params->cascade_max_distance = value.shadowCascadeMaxDistance();
            params->cascade_blend = value.shadowCascadeBlend();
        }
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
    // M16-05: TAA reprojects through the single-sample depth buffer, so a
    // renderer whose pipelines were baked at 2/4/8 samples can never resolve
    // it. The whole group is refused rather than applying the other four and
    // leaving the requested pass unable to draw.
    if (params->size >= MR_PASS_TOGGLE_PARAMS_TAA_SIZE && params->taa != 0u &&
        session->renderer.msaaSamples() != 1) {
        remember("mr_set_pass_toggle_params: taa requires MrDesc.msaa 1.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string cullError;
    const MrResult result = applyKnob("mr_set_pass_toggle_params", [&] {
        // The target gate runs at the start of every frame and reads these five
        // members, so this group is served without a scene load -- unlike every
        // other tier B group below.
        session->renderer.setBloomEnabled(params->bloom != 0u);
        session->renderer.setFxaaEnabled(params->fxaa != 0u);
        session->renderer.setOitEnabled(params->oit != 0u);
        session->renderer.setTransmissionEnabled(params->transmission != 0u);
        if (params->size >= MR_PASS_TOGGLE_PARAMS_TAA_SIZE) {
            session->renderer.setTaaEnabled(params->taa != 0u);
        }
        if (params->size >= MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE) {
            if (!session->renderer.setOcclusionCulling(
                    params->occlusion_culling != 0u, cullError)) {
                remember(std::string("mr_set_pass_toggle_params: ") + cullError);
                mr::logError("%s", g_lastError.c_str());
            }
        }
        if (params->size >= MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE) {
            std::string cpuCullError;
            if (!session->renderer.setOcclusionCullingCpu(
                    params->occlusion_culling_cpu != 0u, cpuCullError)) {
                cullError = cpuCullError;
                remember(std::string("mr_set_pass_toggle_params: ") + cpuCullError);
                mr::logError("%s", g_lastError.c_str());
            }
        }
    });
    if (result == MR_OK && !cullError.empty()) {
        return MR_ERR_UNAVAILABLE;
    }
    return result;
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
        // The tail is written only when the caller declared the span that
        // carries it: a v0 host's struct ends at transmission.
        if (params->size >= MR_PASS_TOGGLE_PARAMS_TAA_SIZE) {
            params->taa = value.taaRequested() ? 1u : 0u;
        }
        if (params->size >= MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE) {
            params->occlusion_culling = value.occlusionCullingRequested() ? 1u : 0u;
        }
        if (params->size >= MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE) {
            params->occlusion_culling_cpu =
                value.occlusionCullingCpuRequested() ? 1u : 0u;
        }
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
        if (params->size >= MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE) {
            session->renderer.setShadowCascades(params->shadow_cascades);
        }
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
        if (params->size >= MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE) {
            params->shadow_cascades = value.shadowCascadesRequested();
        }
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
        params->debug_view = std::min(
            static_cast<uint32_t>(value.debugView()),
            static_cast<uint32_t>(MR_DEBUG_VIEW_AO));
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

// The outbound half of the interop contract (M8-01 batch E7). The five input
// and window entries below only mean anything when the host handed in its
// window through MrDesc.interop: in the convenience form this library owns the
// window, the input queue and the event loop, so a call there is a host that
// misread the ownership split rather than one whose request can be honoured.
// The two getters are the mirror image and work in both forms, returning
// borrowed pointers the host must not destroy.
MR_API MrResult mr_push_event(MrRenderer* renderer, const MrEvent* event)
{
    Session* session = nullptr;
    if (!beginHandle("mr_push_event", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!event) {
        remember("mr_push_event: event is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (event->size < MR_EVENT_V0_SIZE) {
        remember("mr_push_event: struct size is below the v0 layout size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->attached) {
        remember("mr_push_event: only an attached renderer takes host events.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_push_event", [&] {
        mr::Camera& camera = session->renderer.camera();
        SDL_Window* window = session->window.handle();
        switch (event->type) {
        case MR_EVENT_KEY_DOWN:
        case MR_EVENT_KEY_UP: {
            const bool down = event->type == MR_EVENT_KEY_DOWN;
            const SDL_Scancode scancode = scancodeFor(event->key);
            if (scancode == SDL_SCANCODE_UNKNOWN) {
                return;
            }
            camera.setExternalKey(scancode, down);
            if (down && movementKey(event->key) && camera.mode() == mr::CameraMode::Fly) {
                // sample/app's rule, kept here because fly movement never
                // reaches Camera::handleEvent: a scene swap must not steal a
                // pose the user has flown.
                session->renderer.markCameraUserAdjusted();
            }
            break;
        }
        case MR_EVENT_MOUSE_DOWN:
        case MR_EVENT_MOUSE_UP: {
            const uint8_t button = buttonFor(event->button);
            if (button == 0) {
                return;
            }
            // The camera consumes the three mouse kinds through
            // handleEvent, so the facade synthesizes the SDL shape instead of
            // reimplementing capture, orbit and fly rules.
            SDL_Event synthesized{};
            synthesized.type = event->type == MR_EVENT_MOUSE_DOWN
                ? SDL_EVENT_MOUSE_BUTTON_DOWN
                : SDL_EVENT_MOUSE_BUTTON_UP;
            synthesized.button.button = button;
            synthesized.button.x = event->x;
            synthesized.button.y = event->y;
            camera.handleEvent(synthesized, window);
            if (event->type == MR_EVENT_MOUSE_DOWN) {
                session->renderer.markCameraUserAdjusted();
            }
            break;
        }
        case MR_EVENT_MOUSE_MOVE: {
            SDL_Event synthesized{};
            synthesized.type = SDL_EVENT_MOUSE_MOTION;
            synthesized.motion.x = event->x;
            synthesized.motion.y = event->y;
            synthesized.motion.xrel = event->xrel;
            synthesized.motion.yrel = event->yrel;
            camera.handleEvent(synthesized, window);
            break;
        }
        case MR_EVENT_MOUSE_WHEEL: {
            SDL_Event synthesized{};
            synthesized.type = SDL_EVENT_MOUSE_WHEEL;
            synthesized.wheel.x = event->wheel_x;
            synthesized.wheel.y = event->wheel_y;
            camera.handleEvent(synthesized, window);
            session->renderer.markCameraUserAdjusted();
            break;
        }
        default:
            // Unknown event kinds are successful no-ops, so a host may forward
            // its whole stream and the library takes only what it consumes.
            break;
        }
    });
}

MR_API MrResult mr_notify_resize(MrRenderer* renderer, uint32_t width, uint32_t height)
{
    Session* session = nullptr;
    if (!beginHandle("mr_notify_resize", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->attached) {
        remember("mr_notify_resize: only an attached renderer takes a host window size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // A zero on either side is stored as given and skips frames the same way a
    // minimized window does, because that is what a host reports for a window
    // with no drawable area.
    return applyKnob("mr_notify_resize", [&] {
        session->renderer.setExternalWindowSize(
            static_cast<int>(width), static_cast<int>(height));
    });
}

MR_API MrResult mr_notify_focus(MrRenderer* renderer, uint32_t focused)
{
    Session* session = nullptr;
    if (!beginHandle("mr_notify_focus", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->attached) {
        remember("mr_notify_focus: only an attached renderer takes host window notifications.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_notify_focus", [&] {
        if (focused != 0u) {
            mr::logInfo("Window focus gained");
        } else {
            // The same release sample/app performs on FOCUS_LOST: rotation,
            // panning and relative-mouse capture all end with the focus.
            mr::logInfo("Window focus lost");
            session->renderer.camera().releaseMouse(session->window.handle());
        }
    });
}

MR_API MrResult mr_notify_minimize(MrRenderer* renderer, uint32_t minimized)
{
    Session* session = nullptr;
    if (!beginHandle("mr_notify_minimize", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->attached) {
        remember("mr_notify_minimize: only an attached renderer takes host window notifications.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_notify_minimize", [&] {
        session->renderer.setWindowMinimized(minimized != 0u);
    });
}

MR_API MrResult mr_get_native_window(MrRenderer* renderer, void** out_window)
{
    Session* session = nullptr;
    if (!beginQuery("mr_get_native_window", renderer, out_window, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    // Borrowed, never transferred: valid until mr_destroy and owned by this
    // library in the convenience form and by the host in the attached form.
    *out_window = session->window.handle();
    return MR_OK;
}

MR_API MrResult mr_get_native_device(MrRenderer* renderer, void** out_device)
{
    Session* session = nullptr;
    if (!beginQuery("mr_get_native_device", renderer, out_device, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_device = session->device.handle();
    return MR_OK;
}

// The runtime entity surface (M7-03). Unlike the parameter groups above, a
// write here is a frame-path change and needs no load window: the next drawn
// frame folds it into the pose. The three entries share one addressing rule --
// the count is the node table's size, and a slot the selected scene does not
// reach is refused by both the read and the write -- so the range gate below
// is checked before the renderer is asked, which is what tells "past the table"
// apart from "in the table, not in the scene".
MR_API MrResult mr_entity_count(MrRenderer* renderer, uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_entity_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_entity_count", [&] {
        *out_count = static_cast<uint32_t>(session->renderer.entityCount());
    });
}

MR_API MrResult mr_entity_get_transform(
    MrRenderer* renderer,
    uint32_t entity,
    MrEntityTransform* out_transform)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_entity_get_transform",
            renderer,
            out_transform,
            MR_ENTITY_TRANSFORM_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (entity >= session->renderer.entityCount()) {
        remember("mr_entity_get_transform: entity is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::EntityTransform transform;
    if (!session->renderer.entityTransform(entity, transform)) {
        remember("mr_entity_get_transform: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_entity_get_transform", [&] {
        out_transform->has_matrix = transform.hasMatrix ? 1u : 0u;
        out_transform->translation[0] = transform.translation.x;
        out_transform->translation[1] = transform.translation.y;
        out_transform->translation[2] = transform.translation.z;
        // glm::quat's storage order is w, x, y, z; the published order is x, y,
        // z, w, the one glTF uses.
        out_transform->rotation[0] = transform.rotation.x;
        out_transform->rotation[1] = transform.rotation.y;
        out_transform->rotation[2] = transform.rotation.z;
        out_transform->rotation[3] = transform.rotation.w;
        out_transform->scale[0] = transform.scale.x;
        out_transform->scale[1] = transform.scale.y;
        out_transform->scale[2] = transform.scale.z;
    });
}

MR_API MrResult mr_entity_set_transform(
    MrRenderer* renderer,
    uint32_t entity,
    const MrEntityTransform* transform)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_entity_set_transform",
            renderer,
            transform,
            MR_ENTITY_TRANSFORM_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (entity >= session->renderer.entityCount()) {
        remember("mr_entity_set_transform: entity is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // A refused write stores nothing and leaves no pending flush: the checks
    // run before the renderer is touched, so the read-back a host does after a
    // refusal is the value that was there before the call.
    const float rotationLengthSquared =
        transform->rotation[0] * transform->rotation[0] +
        transform->rotation[1] * transform->rotation[1] +
        transform->rotation[2] * transform->rotation[2] +
        transform->rotation[3] * transform->rotation[3];
    if (!std::isfinite(rotationLengthSquared) || rotationLengthSquared <= 1.0e-12f) {
        remember("mr_entity_set_transform: rotation has zero length.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    for (int index = 0; index < 3; ++index) {
        if (!std::isfinite(transform->translation[index]) ||
            !std::isfinite(transform->scale[index])) {
            remember("mr_entity_set_transform: transform has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    for (int index = 0; index < 4; ++index) {
        if (!std::isfinite(transform->rotation[index])) {
            remember("mr_entity_set_transform: transform has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    mr::EntityTransform value;
    value.translation = glm::vec3(
        transform->translation[0],
        transform->translation[1],
        transform->translation[2]);
    value.rotation = glm::quat(
        transform->rotation[3],
        transform->rotation[0],
        transform->rotation[1],
        transform->rotation[2]);
    value.scale = glm::vec3(
        transform->scale[0],
        transform->scale[1],
        transform->scale[2]);
    if (!session->renderer.setEntityTransform(entity, value)) {
        remember("mr_entity_set_transform: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

// ---------------------------------------------------------------------------
// Scene-editor backend, batch E1 (M11-01). Three refusals read MR_ERR_UNAVAILABLE
// rather than MR_ERR_INVALID_ARGUMENT because they describe a path the current
// state does not have: a HOST request from the convenience form, a mode switch
// after the first successful frame, and any viewport call made outside HOST
// mode (or the fifth create). What remains are ordinary argument failures.
// ---------------------------------------------------------------------------

bool requireHostMode(const char* entry, Session* session)
{
    if (session->renderer.presentMode() != mr::PresentMode::Host) {
        remember(std::string(entry) + ": HOST present mode is not active.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    return true;
}

// The handle came back from mr_viewport_create, so anything the renderer does
// not own is a host bug rather than UB we have to survive: refusing it keeps
// the error defined even though the contract calls it undefined behaviour.
bool requireOwnedViewport(const char* entry, Session* session, MrViewport* viewport)
{
    if (!viewport) {
        remember(std::string(entry) + ": viewport is null.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    if (!session->renderer.ownsViewport(
            reinterpret_cast<const mr::Viewport*>(viewport))) {
        remember(std::string(entry) + ": viewport does not belong to this renderer.");
        mr::logError("%s", g_lastError.c_str());
        return false;
    }
    return true;
}

MR_API MrResult mr_set_present_mode(MrRenderer* renderer, MrPresentMode mode)
{
    Session* session = nullptr;
    if (!beginHandle("mr_set_present_mode", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (mode != MR_PRESENT_LIBRARY && mode != MR_PRESENT_HOST) {
        remember("mr_set_present_mode: mode is not a MrPresentMode value.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->frameBegun) {
        remember("mr_set_present_mode: the present mode is fixed after the first successful frame.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    // The convenience form owns a window whose swapchain has no consumer once
    // presenting moves to the host, and its create path has no host device to
    // draw into.
    if (mode == MR_PRESENT_HOST && !session->attached) {
        remember("mr_set_present_mode: MR_PRESENT_HOST requires the attached form.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    return applyKnob("mr_set_present_mode", [&] {
        session->renderer.setPresentMode(
            mode == MR_PRESENT_HOST ? mr::PresentMode::Host
                                    : mr::PresentMode::Library);
    });
}

MR_API MrResult mr_get_present_mode(MrRenderer* renderer, MrPresentMode* out_mode)
{
    Session* session = nullptr;
    if (!beginQuery("mr_get_present_mode", renderer, out_mode, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_present_mode", [&] {
        *out_mode = session->renderer.presentMode() == mr::PresentMode::Host
            ? MR_PRESENT_HOST
            : MR_PRESENT_LIBRARY;
    });
}

MR_API MrResult mr_viewport_create(
    MrRenderer* renderer,
    const MrViewportDesc* desc,
    MrViewport** out_viewport)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_viewport_create",
            renderer,
            desc,
            MR_VIEWPORT_DESC_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_viewport) {
        remember("mr_viewport_create: out_viewport is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireHostMode("mr_viewport_create", session)) {
        return MR_ERR_UNAVAILABLE;
    }
    if (session->renderer.viewportCount() >= mr::Renderer::kMaxViewportCount) {
        remember("mr_viewport_create: at most four viewports exist at once.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (desc->width > static_cast<uint32_t>(INT_MAX) ||
        desc->height > static_cast<uint32_t>(INT_MAX)) {
        remember("mr_viewport_create: width or height does not fit an int.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    try {
        std::string error;
        mr::Viewport* viewport = session->renderer.createViewport(
            static_cast<int>(desc->width),
            static_cast<int>(desc->height),
            error);
        if (!viewport) {
            remember("mr_viewport_create: " + error);
            mr::logError("%s", g_lastError.c_str());
            return resultForFailure(error);
        }
        *out_viewport = reinterpret_cast<MrViewport*>(viewport);
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_viewport_create: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_viewport_create: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API MrResult mr_viewport_destroy(MrRenderer* renderer, MrViewport* viewport)
{
    Session* session = nullptr;
    if (!beginHandle("mr_viewport_destroy", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_destroy", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    try {
        std::string error;
        if (!session->renderer.destroyViewport(
                reinterpret_cast<mr::Viewport*>(viewport), error)) {
            remember("mr_viewport_destroy: " + error);
            mr::logError("%s", g_lastError.c_str());
            return resultForFailure(error);
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_viewport_destroy: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_viewport_destroy: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API MrResult mr_viewport_resize(
    MrRenderer* renderer,
    MrViewport* viewport,
    uint32_t width,
    uint32_t height)
{
    Session* session = nullptr;
    if (!beginHandle("mr_viewport_resize", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_resize", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (width == 0 || height == 0 ||
        width > static_cast<uint32_t>(INT_MAX) ||
        height > static_cast<uint32_t>(INT_MAX)) {
        remember("mr_viewport_resize: width and height must be non-zero.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.resizeViewport(
            *reinterpret_cast<mr::Viewport*>(viewport),
            static_cast<int>(width),
            static_cast<int>(height))) {
        remember("mr_viewport_resize: the size was refused.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_viewport_set_view(
    MrRenderer* renderer,
    MrViewport* viewport,
    const MrViewParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_viewport_set_view",
            renderer,
            params,
            MR_VIEW_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_set_view", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::ViewportView view;
    view.projection = params->projection;
    view.fovY = params->fov_y_radians;
    view.nearPlane = params->near_plane;
    view.farPlane = params->far_plane;
    view.orthoHeight = params->ortho_height;
    view.position = glm::vec3(
        params->position[0], params->position[1], params->position[2]);
    view.target = glm::vec3(
        params->target[0], params->target[1], params->target[2]);
    view.up = glm::vec3(params->up[0], params->up[1], params->up[2]);
    try {
        std::string error;
        if (!session->renderer.setViewportView(
                *reinterpret_cast<mr::Viewport*>(viewport), view, error)) {
            remember("mr_viewport_set_view: " + error);
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_viewport_set_view: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_viewport_set_view: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API MrResult mr_viewport_render(MrRenderer* renderer, MrViewport* viewport)
{
    Session* session = nullptr;
    if (!beginHandle("mr_viewport_render", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_render", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireHostMode("mr_viewport_render", session)) {
        return MR_ERR_UNAVAILABLE;
    }
    try {
        std::string error;
        if (!session->renderer.renderViewport(
                *reinterpret_cast<mr::Viewport*>(viewport), error)) {
            remember("Viewport frame failed: " + error);
            mr::logError("%s", g_lastError.c_str());
            logFailureVerdict(error);
            return resultForFailure(error);
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_viewport_render: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_viewport_render: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API MrResult mr_viewport_get_color_texture(
    MrRenderer* renderer,
    MrViewport* viewport,
    MrViewportTexture* out_texture)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_viewport_get_color_texture",
            renderer,
            out_texture,
            MR_VIEWPORT_TEXTURE_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_get_color_texture", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::Viewport& owned = *reinterpret_cast<const mr::Viewport*>(viewport);
    if (!owned.color || owned.targetWidth <= 0 || owned.targetHeight <= 0) {
        remember("mr_viewport_get_color_texture: the viewport has no colour target.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    return applyKnob("mr_viewport_get_color_texture", [&] {
        out_texture->format = MR_VIEWPORT_FORMAT_RGBA8_UNORM;
        out_texture->width = static_cast<uint32_t>(owned.targetWidth);
        out_texture->height = static_cast<uint32_t>(owned.targetHeight);
        out_texture->texture = owned.color.get();
    });
}

MR_API MrResult mr_viewport_get_depth_texture(
    MrRenderer* renderer,
    MrViewport* viewport,
    MrViewportTexture* out_texture)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_viewport_get_depth_texture",
            renderer,
            out_texture,
            MR_VIEWPORT_TEXTURE_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_get_depth_texture", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::Viewport& owned = *reinterpret_cast<const mr::Viewport*>(viewport);
    if (!owned.depth || owned.targetWidth <= 0 || owned.targetHeight <= 0) {
        remember("mr_viewport_get_depth_texture: the viewport has no depth target.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    return applyKnob("mr_viewport_get_depth_texture", [&] {
        out_texture->format = MR_VIEWPORT_FORMAT_D32_FLOAT;
        out_texture->width = static_cast<uint32_t>(owned.targetWidth);
        out_texture->height = static_cast<uint32_t>(owned.targetHeight);
        out_texture->texture = owned.depth.get();
    });
}

MR_API MrResult mr_viewport_wait(MrRenderer* renderer, MrViewport* viewport)
{
    Session* session = nullptr;
    if (!beginHandle("mr_viewport_wait", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!requireOwnedViewport("mr_viewport_wait", session, viewport)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    try {
        std::string error;
        if (!session->renderer.waitViewport(error)) {
            remember("mr_viewport_wait: " + error);
            mr::logError("%s", g_lastError.c_str());
            logFailureVerdict(error);
            return resultForFailure(error);
        }
        return MR_OK;
    } catch (const std::exception& exception) {
        remember(std::string("mr_viewport_wait: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_viewport_wait: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

// ---------------------------------------------------------------------------
// Scene-editor backend, batch E2 (M11-02). Read-only views of the installed
// scene: identity, names, and the material data the importer parsed. Nothing
// here writes renderer state, so no entry is a knob and none prints the
// `Knob:` line the write families emit.
// ---------------------------------------------------------------------------

// The published spans are the frozen layout; a field added to any of the three
// has to go past its anchor with a new span name rather than grow the v0 one.
// MrPrimitiveInfo's v0 span is 60 bytes and the struct itself 64: the 64-bit
// id forces an 8-byte alignment, so four bytes of tail padding follow the last
// published field. That padding is never read or written, and beginGroup accepts
// a host that declares the 60-byte span alone.
static_assert(
    sizeof(MrNodeInfo) == 152 && MR_NODE_INFO_V0_SIZE == 152,
    "MrNodeInfo has drifted from its frozen layout");
static_assert(
    MR_PRIMITIVE_INFO_V0_SIZE == 60 && sizeof(MrPrimitiveInfo) == 64,
    "MrPrimitiveInfo has drifted from its frozen layout");
static_assert(
    sizeof(MrMaterialInfo) == 184 && MR_MATERIAL_INFO_V0_SIZE == 184,
    "MrMaterialInfo has drifted from its frozen layout");
static_assert(
    static_cast<uint32_t>(mr::asset::AlphaMode::Opaque) == 0 &&
        static_cast<uint32_t>(mr::asset::AlphaMode::Mask) == 1 &&
        static_cast<uint32_t>(mr::asset::AlphaMode::Blend) == 2,
    "MrMaterialInfo.alpha_mode has drifted from mr::asset::AlphaMode");

// The v1 identity: source code in the high half, node index in the low half.
// A single installed source keeps the high half zero, so this is the node index
// in every single-source scene. A merged scene reports the source whose node
// range holds the index; the ranges partition the node table, so the first
// match is the only one.
MrEntityId entityIdOf(const mr::asset::Scene& scene, std::size_t node)
{
    for (std::size_t source = 0; source < scene.sources.size(); ++source) {
        const mr::asset::SceneSource& range = scene.sources[source];
        if (node >= range.firstNode && node - range.firstNode < range.nodeCount) {
            return (static_cast<MrEntityId>(range.id) << 32) |
                static_cast<MrEntityId>(node);
        }
    }
    return static_cast<MrEntityId>(node);
}

// The name rule is mr_get_last_error's: a short buffer keeps the bytes that
// fit (capacity - 1) plus a terminator and reports the truncation instead of
// overrunning. A successful copy, like that entry, does not forget the last
// error text.
MrResult copyName(
    const char* entry,
    const std::string& text,
    char* out,
    uint32_t capacity)
{
    if (!out || capacity == 0) {
        remember(std::string(entry) + ": out is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const std::size_t textBytes = text.size();
    if (textBytes + 1 > static_cast<std::size_t>(capacity)) {
        const std::size_t copyBytes = capacity - 1;
        std::memcpy(out, text.data(), copyBytes);
        out[copyBytes] = '\0';
        return MR_ERR_OUT_OF_MEMORY;
    }
    std::memcpy(out, text.c_str(), textBytes + 1);
    return MR_OK;
}

MR_API MrResult mr_world_generation(MrRenderer* renderer, uint64_t* out_generation)
{
    Session* session = nullptr;
    if (!beginQuery("mr_world_generation", renderer, out_generation, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_world_generation", [&] {
        *out_generation = session->renderer.worldGeneration();
    });
}

MR_API MrResult mr_scene_node_count(MrRenderer* renderer, uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_scene_node_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_scene_node_count", [&] {
        *out_count = static_cast<uint32_t>(session->renderer.entityCount());
    });
}

MR_API MrResult mr_scene_node_info(
    MrRenderer* renderer,
    uint32_t node,
    MrNodeInfo* out_info)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_scene_node_info",
            renderer,
            out_info,
            MR_NODE_INFO_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (node >= session->renderer.entityCount()) {
        remember("mr_scene_node_info: node is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::NodeSnapshot snapshot;
    if (!session->renderer.nodeSnapshot(node, snapshot)) {
        remember("mr_scene_node_info: node is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::asset::SceneNode& entry = session->renderer.scene().nodes[node];
    const mr::asset::Scene& scene = session->renderer.scene();
    const std::int64_t parent = entry.parent;
    return applyKnob("mr_scene_node_info", [&] {
        out_info->flags = (entry.inScene ? 1u : 0u) | (entry.hasMatrix ? 2u : 0u);
        out_info->id = entityIdOf(scene, node);
        out_info->parent = parent < 0
            ? MR_ENTITY_ID_NONE
            : entityIdOf(scene, static_cast<std::size_t>(parent));
        out_info->translation[0] = snapshot.translation.x;
        out_info->translation[1] = snapshot.translation.y;
        out_info->translation[2] = snapshot.translation.z;
        // glm::quat's storage order is w, x, y, z; the published order is x, y,
        // z, w, the one glTF uses.
        out_info->rotation[0] = snapshot.rotation.x;
        out_info->rotation[1] = snapshot.rotation.y;
        out_info->rotation[2] = snapshot.rotation.z;
        out_info->rotation[3] = snapshot.rotation.w;
        out_info->scale[0] = snapshot.scale.x;
        out_info->scale[1] = snapshot.scale.y;
        out_info->scale[2] = snapshot.scale.z;
        // glm::mat4 stores columns contiguously, which is the published order.
        const float* matrix = &snapshot.world[0][0];
        for (int index = 0; index < 16; ++index) {
            out_info->world_matrix[index] = matrix[index];
        }
        out_info->world_aabb_min[0] = snapshot.boundsMin.x;
        out_info->world_aabb_min[1] = snapshot.boundsMin.y;
        out_info->world_aabb_min[2] = snapshot.boundsMin.z;
        out_info->world_aabb_max[0] = snapshot.boundsMax.x;
        out_info->world_aabb_max[1] = snapshot.boundsMax.y;
        out_info->world_aabb_max[2] = snapshot.boundsMax.z;
    });
}

MR_API MrResult mr_scene_node_name(
    MrRenderer* renderer,
    uint32_t node,
    char* out,
    uint32_t capacity)
{
    Session* session = nullptr;
    if (!beginHandle("mr_scene_node_name", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (node >= session->renderer.entityCount()) {
        remember("mr_scene_node_name: node is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return copyName(
        "mr_scene_node_name",
        session->renderer.scene().nodes[node].name,
        out,
        capacity);
}

MR_API MrResult mr_scene_primitive_count(MrRenderer* renderer, uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_scene_primitive_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_scene_primitive_count", [&] {
        *out_count = static_cast<uint32_t>(session->renderer.scene().primitives.size());
    });
}

MR_API MrResult mr_scene_primitive_info(
    MrRenderer* renderer,
    uint32_t primitive,
    MrPrimitiveInfo* out_info)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_scene_primitive_info",
            renderer,
            out_info,
            MR_PRIMITIVE_INFO_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (primitive >= session->renderer.scene().primitives.size()) {
        remember("mr_scene_primitive_info: primitive is at or past the primitive table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::asset::Primitive& entry =
        session->renderer.scene().primitives[primitive];
    const int node = entry.node;
    return applyKnob("mr_scene_primitive_info", [&] {
        out_info->flags = (entry.skin >= 0 ? 1u : 0u) | (entry.morph >= 0 ? 2u : 0u) |
            (session->renderer.primitiveMaterialOverridden(primitive)
                ? MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE
                : 0u) |
            (entry.enabled ? 0u : MR_PRIMITIVE_INFO_DISABLED);
        out_info->node_id = node < 0
            ? MR_ENTITY_ID_NONE
            : entityIdOf(session->renderer.scene(), static_cast<std::size_t>(node));
        out_info->node_index = node < 0 ? UINT32_MAX : static_cast<uint32_t>(node);
        out_info->material = entry.material;
        out_info->first_index = entry.firstIndex;
        out_info->index_count = entry.indexCount;
        out_info->vertex_count = entry.vertexCount;
        out_info->world_aabb_min[0] = entry.boundsMin.x;
        out_info->world_aabb_min[1] = entry.boundsMin.y;
        out_info->world_aabb_min[2] = entry.boundsMin.z;
        out_info->world_aabb_max[0] = entry.boundsMax.x;
        out_info->world_aabb_max[1] = entry.boundsMax.y;
        out_info->world_aabb_max[2] = entry.boundsMax.z;
    });
}

MR_API MrResult mr_scene_primitive_set_material(
    MrRenderer* renderer,
    uint32_t primitive,
    uint32_t material)
{
    Session* session = nullptr;
    if (!beginHandle("mr_scene_primitive_set_material", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (primitive >= session->renderer.scene().primitives.size()) {
        remember("mr_scene_primitive_set_material: primitive is at or past the primitive table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (material >= session->renderer.scene().materials.size()) {
        remember("mr_scene_primitive_set_material: material is at or past the material table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->renderer.primitiveMaterialNeedsMissingTransmission(material)) {
        remember("mr_scene_primitive_set_material: the target material needs the transmission pass this load did not create.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    // Every refusal above runs before the renderer is touched, so a rejected
    // call leaves the primitive's material, alpha mode and sidedness exactly
    // where they were.
    return session->renderer.setPrimitiveMaterial(primitive, material)
        ? MR_OK
        : MR_ERR_INTERNAL;
}

MR_API MrResult mr_scene_primitive_reset_material(
    MrRenderer* renderer,
    uint32_t primitive)
{
    Session* session = nullptr;
    if (!beginHandle("mr_scene_primitive_reset_material", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (primitive >= session->renderer.scene().primitives.size()) {
        remember("mr_scene_primitive_reset_material: primitive is at or past the primitive table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return session->renderer.resetPrimitiveMaterial(primitive)
        ? MR_OK
        : MR_ERR_INTERNAL;
}

// Runtime light add (M7-05). The refusals run in their frozen order before the
// renderer is touched: scene, glTF-lights switch, node identity, type, the nine
// value checks, the table cap, and finally the node's collapsed -Z axis.
MR_API MrResult mr_light_add(
    MrRenderer* renderer,
    const MrLightParams* params,
    uint32_t* out_light)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_light_add",
            renderer,
            params,
            MR_LIGHT_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (out_light == nullptr) {
        remember("mr_light_add: out_light is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady()) {
        remember("mr_light_add: there is no imported scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (!session->renderer.gltfLightsRequested()) {
        remember("mr_light_add: glTF punctual lights are disabled for this session.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    const mr::asset::Scene& scene = session->renderer.scene();
    if (params->node_index < 0 ||
        static_cast<std::size_t>(params->node_index) >= scene.nodes.size()) {
        remember("mr_light_add: node_index is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const std::size_t node = static_cast<std::size_t>(params->node_index);
    if (!scene.nodes[node].inScene) {
        remember("mr_light_add: node is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->type > 2u) {
        remember("mr_light_add: type is not a light type.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    for (int index = 0; index < 3; ++index) {
        if (!std::isfinite(params->color[index])) {
            remember("mr_light_add: color has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    for (int index = 0; index < 3; ++index) {
        if (params->color[index] < 0.0f) {
            remember("mr_light_add: color has a negative component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    if (!std::isfinite(params->intensity)) {
        remember("mr_light_add: intensity has a non-finite component.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->intensity < 0.0f) {
        remember("mr_light_add: intensity is negative.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!std::isfinite(params->range)) {
        remember("mr_light_add: range has a non-finite component.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->range < 0.0f) {
        remember("mr_light_add: range is negative.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!(params->outer_cone_cos >= 0.0f && params->outer_cone_cos <= 1.0f)) {
        remember("mr_light_add: outer_cone_cos is outside [0, 1].");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!(params->inner_cone_cos >= 0.0f && params->inner_cone_cos <= 1.0f)) {
        remember("mr_light_add: inner_cone_cos is outside [0, 1].");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->inner_cone_cos < params->outer_cone_cos) {
        remember("mr_light_add: inner_cone_cos is below outer_cone_cos.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->renderer.lightCount() >= mr::Renderer::kMaxLightTable) {
        remember("mr_light_add: the light table is full (1024 entries).");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::LightValues values;
    values.color = glm::vec3(
        params->color[0],
        params->color[1],
        params->color[2]);
    values.intensity = params->intensity;
    values.range = params->range;
    values.innerConeCos = params->inner_cone_cos;
    values.outerConeCos = params->outer_cone_cos;
    if (!session->renderer.addLight(
            node,
            static_cast<mr::asset::LightType>(params->type),
            values)) {
        remember("mr_light_add: the node transform collapses the -Z light axis.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_light = static_cast<uint32_t>(session->renderer.lightCount() - 1);
    return MR_OK;
}

// Runtime light remove (M7-05). The imported prefix is read-only, so the key
// light, its shadow map and the environment can never lose their owner.
MR_API MrResult mr_light_remove(MrRenderer* renderer, uint32_t light)
{
    Session* session = nullptr;
    if (!beginHandle("mr_light_remove", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.gltfLightsRequested()) {
        remember("mr_light_remove: glTF punctual lights are disabled for this session.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (light >= session->renderer.lightCount()) {
        remember("mr_light_remove: light is at or past the light table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (light < session->renderer.importedLightCount()) {
        remember("mr_light_remove: light was imported by the load and cannot be removed.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return session->renderer.removeLight(light) ? MR_OK : MR_ERR_INTERNAL;
}

MR_API MrResult mr_world_load_add(
    MrRenderer* renderer,
    const char* path,
    uint32_t* out_source_id)
{
    Session* session = nullptr;
    if (!beginHandle("mr_world_load_add", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_source_id) {
        remember("mr_world_load_add: out_source_id is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!path || path[0] == '\0') {
        remember("mr_world_load_add: path is null or empty.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady() || session->renderer.worldRequestPending()) {
        remember("mr_world_load_add: the scene is not ready or a load is pending.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (!session->renderer.asyncLoadEnabled()) {
        remember("mr_world_load_add: the synchronous load path has no merge worker.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (session->renderer.worldSourceCount() >= mr::asset::kMaxMergedSources) {
        remember("mr_world_load_add: the world already holds the maximum of 64 sources.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    uint32_t sourceId = 0;
    if (!session->renderer.addWorldSource(path, sourceId)) {
        remember("mr_world_load_add: the request was not accepted.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
    *out_source_id = sourceId;
    return MR_OK;
}

MR_API MrResult mr_world_load_remove(MrRenderer* renderer, uint32_t source_id)
{
    Session* session = nullptr;
    if (!beginHandle("mr_world_load_remove", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady() || session->renderer.worldRequestPending()) {
        remember("mr_world_load_remove: the scene is not ready or a load is pending.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (!session->renderer.asyncLoadEnabled()) {
        remember("mr_world_load_remove: the synchronous load path has no merge worker.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (session->renderer.worldSourceCount() <= 1) {
        remember("mr_world_load_remove: the last source cannot be removed.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.removeWorldSource(source_id)) {
        remember("mr_world_load_remove: source is not in the world.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_world_source_count(MrRenderer* renderer, uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_world_source_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady()) {
        remember("mr_world_source_count: the scene is not ready.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    *out_count = static_cast<uint32_t>(session->renderer.worldSourceCount());
    return MR_OK;
}

MR_API MrResult mr_world_source_info(
    MrRenderer* renderer,
    uint32_t source_id,
    MrWorldSourceInfo* out_info)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_world_source_info",
            renderer,
            out_info,
            MR_WORLD_SOURCE_INFO_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady()) {
        remember("mr_world_source_info: the scene is not ready.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    uint32_t firstNode = 0;
    uint32_t nodeCount = 0;
    if (!session->renderer.worldSourceInfo(source_id, firstNode, nodeCount)) {
        remember("mr_world_source_info: source is not in the world.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    out_info->id = source_id;
    out_info->first_node = firstNode;
    out_info->node_count = nodeCount;
    return MR_OK;
}

MR_API MrResult mr_material_count(MrRenderer* renderer, uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_material_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_material_count", [&] {
        *out_count = static_cast<uint32_t>(session->renderer.scene().materials.size());
    });
}

MR_API MrResult mr_material_info(
    MrRenderer* renderer,
    uint32_t material,
    MrMaterialInfo* out_info)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_material_info",
            renderer,
            out_info,
            MR_MATERIAL_INFO_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (material >= session->renderer.scene().materials.size()) {
        remember("mr_material_info: material is at or past the material table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::asset::Material& entry = session->renderer.scene().materials[material];
    return applyKnob("mr_material_info", [&] {
        out_info->alpha_mode = static_cast<uint32_t>(entry.alphaMode);
        out_info->flags = (entry.doubleSided ? 1u << 0 : 0u) |
            (entry.unlit ? 1u << 1 : 0u) |
            (entry.hasIor ? 1u << 2 : 0u) |
            (entry.hasSpecular ? 1u << 3 : 0u) |
            (entry.hasClearcoat ? 1u << 4 : 0u) |
            (entry.hasSheen ? 1u << 5 : 0u) |
            (entry.hasAnisotropy ? 1u << 6 : 0u) |
            (entry.hasIridescence ? 1u << 7 : 0u) |
            (entry.hasTransmission ? 1u << 8 : 0u) |
            (entry.hasVolume ? 1u << 9 : 0u) |
            (entry.hasDiffuseTransmission ? 1u << 10 : 0u) |
            (entry.hasDispersion ? 1u << 11 : 0u);
        // The parsed-result mask, one bit per TextureRef in declaration order.
        // A set bit says the glTF named an image, not that the renderer binds
        // it: four maps have no sampler slot and three fall back to factors.
        uint32_t mask = 0;
        const mr::asset::TextureRef* refs[19] = {
            &entry.baseColorTexture,
            &entry.metallicRoughnessTexture,
            &entry.normalTexture,
            &entry.occlusionTexture,
            &entry.emissiveTexture,
            &entry.specularTexture,
            &entry.specularColorTexture,
            &entry.clearcoatTexture,
            &entry.clearcoatRoughnessTexture,
            &entry.clearcoatNormalTexture,
            &entry.sheenColorTexture,
            &entry.sheenRoughnessTexture,
            &entry.anisotropyTexture,
            &entry.iridescenceTexture,
            &entry.iridescenceThicknessTexture,
            &entry.transmissionTexture,
            &entry.thicknessTexture,
            &entry.diffuseTransmissionTexture,
            &entry.diffuseTransmissionColorTexture,
        };
        for (uint32_t bit = 0; bit < 19; ++bit) {
            if (*refs[bit]) {
                mask |= 1u << bit;
            }
        }
        out_info->texture_mask = mask;
        out_info->base_color_factor[0] = entry.baseColorFactor.x;
        out_info->base_color_factor[1] = entry.baseColorFactor.y;
        out_info->base_color_factor[2] = entry.baseColorFactor.z;
        out_info->base_color_factor[3] = entry.baseColorFactor.w;
        out_info->emissive_factor[0] = entry.emissiveFactor.x;
        out_info->emissive_factor[1] = entry.emissiveFactor.y;
        out_info->emissive_factor[2] = entry.emissiveFactor.z;
        out_info->emissive_strength = entry.emissiveStrength;
        out_info->metallic_factor = entry.metallicFactor;
        out_info->roughness_factor = entry.roughnessFactor;
        out_info->alpha_cutoff = entry.alphaCutoff;
        out_info->normal_scale = entry.normalScale;
        out_info->occlusion_strength = entry.occlusionStrength;
        out_info->ior = entry.ior;
        out_info->specular_factor = entry.specularFactor;
        out_info->specular_color_factor[0] = entry.specularColorFactor.x;
        out_info->specular_color_factor[1] = entry.specularColorFactor.y;
        out_info->specular_color_factor[2] = entry.specularColorFactor.z;
        out_info->clearcoat_factor = entry.clearcoatFactor;
        out_info->clearcoat_roughness_factor = entry.clearcoatRoughnessFactor;
        out_info->clearcoat_normal_scale = entry.clearcoatNormalScale;
        out_info->sheen_color_factor[0] = entry.sheenColorFactor.x;
        out_info->sheen_color_factor[1] = entry.sheenColorFactor.y;
        out_info->sheen_color_factor[2] = entry.sheenColorFactor.z;
        out_info->sheen_roughness_factor = entry.sheenRoughnessFactor;
        out_info->anisotropy_strength = entry.anisotropyStrength;
        out_info->anisotropy_rotation = entry.anisotropyRotation;
        out_info->iridescence_factor = entry.iridescenceFactor;
        out_info->iridescence_ior = entry.iridescenceIor;
        out_info->iridescence_thickness_minimum = entry.iridescenceThicknessMinimum;
        out_info->iridescence_thickness_maximum = entry.iridescenceThicknessMaximum;
        out_info->transmission_factor = entry.transmissionFactor;
        out_info->thickness_factor = entry.thicknessFactor;
        out_info->attenuation_distance = entry.attenuationDistance;
        out_info->attenuation_color[0] = entry.attenuationColor.x;
        out_info->attenuation_color[1] = entry.attenuationColor.y;
        out_info->attenuation_color[2] = entry.attenuationColor.z;
        out_info->diffuse_transmission_factor = entry.diffuseTransmissionFactor;
        out_info->diffuse_transmission_color_factor[0] = entry.diffuseTransmissionColorFactor.x;
        out_info->diffuse_transmission_color_factor[1] = entry.diffuseTransmissionColorFactor.y;
        out_info->diffuse_transmission_color_factor[2] = entry.diffuseTransmissionColorFactor.z;
        out_info->dispersion = entry.dispersion;
    });
}

MR_API MrResult mr_material_name(
    MrRenderer* renderer,
    uint32_t material,
    char* out,
    uint32_t capacity)
{
    Session* session = nullptr;
    if (!beginHandle("mr_material_name", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (material >= session->renderer.scene().materials.size()) {
        remember("mr_material_name: material is at or past the material table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return copyName(
        "mr_material_name",
        session->renderer.scene().materials[material].name,
        out,
        capacity);
}

// ---------------------------------------------------------------------------
// Scene-editor backend, batch E3 (M11-03). The writable half of a material:
// factors only. A write stores into the installed scene and leaves the next
// draw to consume it, so nothing here creates a pipeline, a variant or a GPU
// object, and nothing survives a reload. The getter is a knob-channel read in
// the shape of mr_material_info; the setter stores and returns.
// ---------------------------------------------------------------------------

static_assert(
    sizeof(MrMaterialParams) == 172 && MR_MATERIAL_PARAMS_V0_SIZE == 172,
    "MrMaterialParams has drifted from its frozen layout");

// The getter packs and the setter stores the same field list, so one pair of
// helpers keeps the two directions from drifting apart. size is the host's
// declaration and beginGroup already read it; neither helper touches it.
void packMaterialParams(const mr::asset::Material& entry, MrMaterialParams& out)
{
    out.base_color_factor[0] = entry.baseColorFactor.x;
    out.base_color_factor[1] = entry.baseColorFactor.y;
    out.base_color_factor[2] = entry.baseColorFactor.z;
    out.base_color_factor[3] = entry.baseColorFactor.w;
    out.emissive_factor[0] = entry.emissiveFactor.x;
    out.emissive_factor[1] = entry.emissiveFactor.y;
    out.emissive_factor[2] = entry.emissiveFactor.z;
    out.emissive_strength = entry.emissiveStrength;
    out.metallic_factor = entry.metallicFactor;
    out.roughness_factor = entry.roughnessFactor;
    out.alpha_cutoff = entry.alphaCutoff;
    out.normal_scale = entry.normalScale;
    out.occlusion_strength = entry.occlusionStrength;
    out.ior = entry.ior;
    out.specular_factor = entry.specularFactor;
    out.specular_color_factor[0] = entry.specularColorFactor.x;
    out.specular_color_factor[1] = entry.specularColorFactor.y;
    out.specular_color_factor[2] = entry.specularColorFactor.z;
    out.clearcoat_factor = entry.clearcoatFactor;
    out.clearcoat_roughness_factor = entry.clearcoatRoughnessFactor;
    out.clearcoat_normal_scale = entry.clearcoatNormalScale;
    out.sheen_color_factor[0] = entry.sheenColorFactor.x;
    out.sheen_color_factor[1] = entry.sheenColorFactor.y;
    out.sheen_color_factor[2] = entry.sheenColorFactor.z;
    out.sheen_roughness_factor = entry.sheenRoughnessFactor;
    out.anisotropy_strength = entry.anisotropyStrength;
    out.anisotropy_rotation = entry.anisotropyRotation;
    out.iridescence_factor = entry.iridescenceFactor;
    out.iridescence_ior = entry.iridescenceIor;
    out.iridescence_thickness_minimum = entry.iridescenceThicknessMinimum;
    out.iridescence_thickness_maximum = entry.iridescenceThicknessMaximum;
    out.transmission_factor = entry.transmissionFactor;
    out.thickness_factor = entry.thicknessFactor;
    out.attenuation_distance = entry.attenuationDistance;
    out.attenuation_color[0] = entry.attenuationColor.x;
    out.attenuation_color[1] = entry.attenuationColor.y;
    out.attenuation_color[2] = entry.attenuationColor.z;
    out.diffuse_transmission_factor = entry.diffuseTransmissionFactor;
    out.diffuse_transmission_color_factor[0] = entry.diffuseTransmissionColorFactor.x;
    out.diffuse_transmission_color_factor[1] = entry.diffuseTransmissionColorFactor.y;
    out.diffuse_transmission_color_factor[2] = entry.diffuseTransmissionColorFactor.z;
    out.dispersion = entry.dispersion;
}

void storeMaterialParams(const MrMaterialParams& params, mr::asset::Material& entry)
{
    entry.baseColorFactor = glm::vec4(
        params.base_color_factor[0],
        params.base_color_factor[1],
        params.base_color_factor[2],
        params.base_color_factor[3]);
    entry.emissiveFactor = glm::vec3(
        params.emissive_factor[0], params.emissive_factor[1], params.emissive_factor[2]);
    entry.emissiveStrength = params.emissive_strength;
    entry.metallicFactor = params.metallic_factor;
    entry.roughnessFactor = params.roughness_factor;
    entry.alphaCutoff = params.alpha_cutoff;
    entry.normalScale = params.normal_scale;
    entry.occlusionStrength = params.occlusion_strength;
    entry.ior = params.ior;
    entry.specularFactor = params.specular_factor;
    entry.specularColorFactor = glm::vec3(
        params.specular_color_factor[0],
        params.specular_color_factor[1],
        params.specular_color_factor[2]);
    entry.clearcoatFactor = params.clearcoat_factor;
    entry.clearcoatRoughnessFactor = params.clearcoat_roughness_factor;
    entry.clearcoatNormalScale = params.clearcoat_normal_scale;
    entry.sheenColorFactor = glm::vec3(
        params.sheen_color_factor[0],
        params.sheen_color_factor[1],
        params.sheen_color_factor[2]);
    entry.sheenRoughnessFactor = params.sheen_roughness_factor;
    entry.anisotropyStrength = params.anisotropy_strength;
    entry.anisotropyRotation = params.anisotropy_rotation;
    entry.iridescenceFactor = params.iridescence_factor;
    entry.iridescenceIor = params.iridescence_ior;
    entry.iridescenceThicknessMinimum = params.iridescence_thickness_minimum;
    entry.iridescenceThicknessMaximum = params.iridescence_thickness_maximum;
    entry.transmissionFactor = params.transmission_factor;
    entry.thicknessFactor = params.thickness_factor;
    entry.attenuationDistance = params.attenuation_distance;
    entry.attenuationColor = glm::vec3(
        params.attenuation_color[0],
        params.attenuation_color[1],
        params.attenuation_color[2]);
    entry.diffuseTransmissionFactor = params.diffuse_transmission_factor;
    entry.diffuseTransmissionColorFactor = glm::vec3(
        params.diffuse_transmission_color_factor[0],
        params.diffuse_transmission_color_factor[1],
        params.diffuse_transmission_color_factor[2]);
    entry.dispersion = params.dispersion;
}

MR_API MrResult mr_material_get_params(
    MrRenderer* renderer,
    uint32_t material,
    MrMaterialParams* out_params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_material_get_params",
            renderer,
            out_params,
            MR_MATERIAL_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (material >= session->renderer.scene().materials.size()) {
        remember("mr_material_get_params: material is at or past the material table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::asset::Material& entry = session->renderer.scene().materials[material];
    return applyKnob("mr_material_get_params", [&] { packMaterialParams(entry, *out_params); });
}

MR_API MrResult mr_material_set_params(
    MrRenderer* renderer,
    uint32_t material,
    const MrMaterialParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_material_set_params",
            renderer,
            params,
            MR_MATERIAL_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::asset::Material* entry = session->renderer.materialForWrite(material);
    if (entry == nullptr) {
        remember("mr_material_set_params: material is at or past the material table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // A refused write stores nothing: every check above runs before this line,
    // so the read-back after a refusal is the value that was there before.
    storeMaterialParams(*params, *entry);
    return MR_OK;
}

// Scene-editor geometry queries (M11-04 batch E4). Both read what the renderer
// kept, so neither allocates, uploads or waits on a fence: a host may call them
// between two draws, on the frame thread, as often as it likes.
MR_API MrResult mr_query_ray(
    MrRenderer* renderer,
    const MrRay* ray,
    MrRayHit* out_hit)
{
    Session* session = nullptr;
    // Both structs are guarded with the same helper, so one null or short-span
    // verdict covers either half of the call.
    if (!beginGroup("mr_query_ray", renderer, ray, MR_RAY_V0_SIZE, session) ||
        !beginGroup("mr_query_ray", renderer, out_hit, MR_RAY_HIT_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }

    // The copy the load releases is what the hierarchy is built over, so without
    // retain_geometry this path does not exist in the session at all -- a
    // different answer from "your arguments are wrong", and the answer given
    // before the arguments are read.
    if (!session->renderer.geometryRetained()) {
        remember("mr_query_ray: MrDesc.retain_geometry was zero, so no geometry is retained.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }

    const glm::vec3 origin(ray->origin[0], ray->origin[1], ray->origin[2]);
    const glm::vec3 direction(ray->direction[0], ray->direction[1], ray->direction[2]);
    // Invented answers are refused, not searched for: a zero-length direction has
    // no forward along which a surface could be the nearest one, and a
    // non-finite component would make every comparison below meaningless.
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
        !std::isfinite(direction.x) || !std::isfinite(direction.y) ||
        !std::isfinite(direction.z) || glm::dot(direction, direction) <= 0.0f) {
        remember("mr_query_ray: the ray needs finite components and a non-zero direction.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    mr::RayHit hit;
    const bool found = session->renderer.queryRay(origin, direction, hit);
    const mr::asset::Scene& scene = session->renderer.scene();
    return applyKnob("mr_query_ray", [&] {
        // Every field is written on both answers, so a host that reuses one
        // record across clicks cannot read the previous hit. The identity pair
        // goes to the sentinels that name no entity, because zero is a slot the
        // scene can actually have.
        out_hit->hit = found ? 1u : 0u;
        out_hit->entity_id = found ? entityIdOf(scene, hit.node) : MR_ENTITY_ID_NONE;
        out_hit->entity_index = found ? static_cast<uint32_t>(hit.node) : UINT32_MAX;
        out_hit->primitive = found ? hit.primitive : 0u;
        out_hit->triangle = found ? hit.triangle : 0u;
        out_hit->t = found ? hit.t : 0.0f;
        out_hit->barycentric[0] = found ? hit.barycentric.x : 0.0f;
        out_hit->barycentric[1] = found ? hit.barycentric.y : 0.0f;
        out_hit->position[0] = found ? hit.position.x : 0.0f;
        out_hit->position[1] = found ? hit.position.y : 0.0f;
        out_hit->position[2] = found ? hit.position.z : 0.0f;
        out_hit->normal[0] = found ? hit.normal.x : 0.0f;
        out_hit->normal[1] = found ? hit.normal.y : 0.0f;
        out_hit->normal[2] = found ? hit.normal.z : 0.0f;
        out_hit->uv[0] = found ? hit.uv.x : 0.0f;
        out_hit->uv[1] = found ? hit.uv.y : 0.0f;
    });
}

MR_API MrResult mr_query_box(
    MrRenderer* renderer,
    const MrBox* box,
    MrEntityList* io_entities)
{
    Session* session = nullptr;
    if (!beginGroup("mr_query_box", renderer, box, MR_BOX_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!io_entities) {
        remember("mr_query_box: io_entities is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (io_entities->size < MR_ENTITY_LIST_V0_SIZE) {
        remember("mr_query_box: struct size is below the v0 layout size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // A capacity of zero asks the question "how many?" and needs no array; any
    // other capacity does.
    if (io_entities->capacity > 0u && io_entities->entities == nullptr) {
        remember("mr_query_box: capacity is non-zero but entities is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    const glm::vec3 center(box->center[0], box->center[1], box->center[2]);
    const glm::vec3 halfExtent(box->half_extent[0], box->half_extent[1], box->half_extent[2]);
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
        !std::isfinite(halfExtent.x) || !std::isfinite(halfExtent.y) ||
        !std::isfinite(halfExtent.z)) {
        remember("mr_query_box: the box needs finite components.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    std::vector<std::size_t> nodes;
    const std::size_t matched = session->renderer.queryBox(
        center,
        halfExtent,
        io_entities->capacity,
        nodes);
    const MrResult written = applyKnob("mr_query_box", [&] {
        const mr::asset::Scene& scene = session->renderer.scene();
        for (std::size_t index = 0; index < nodes.size(); ++index) {
            io_entities->entities[index] = entityIdOf(scene, nodes[index]);
        }
        io_entities->count = static_cast<uint32_t>(matched);
    });
    if (written != MR_OK) {
        return written;
    }
    // The ids written are the ones that would have been there anyway, so a short
    // array costs nothing beyond the report of the size actually needed.
    return matched > static_cast<std::size_t>(io_entities->capacity)
        ? MR_ERR_OUT_OF_MEMORY
        : MR_OK;
}

// Host overlay line list (M11-05 batch E5). Neither entry touches the GPU: the
// copy is stored and the upload happens on the frame thread in the draw path,
// so a host may push a gizmo from its own UI code between two frames.
MR_API MrResult mr_overlay_set_lines(
    MrRenderer* renderer,
    const MrLineVertex* vertices,
    uint32_t count)
{
    Session* session = nullptr;
    // The guard is the handle one: this entry takes a plain array, not a struct
    // with a declared span, so there is no v0 size to read. Order is guard,
    // then parameter value, and nothing in between -- there is no availability
    // step because a line list does not depend on what the load kept.
    if (!beginHandle("mr_overlay_set_lines", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    // Checked before the pointer: a list over the ceiling is refused on its
    // length alone, whether or not the array is there, so a host that sized its
    // gizmo wrong gets the same answer either way.
    if (count > MR_OVERLAY_MAX_VERTICES) {
        remember(
            "mr_overlay_set_lines: count exceeds MR_OVERLAY_MAX_VERTICES.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // null with a non-zero count names no vertex to read. Treating it as the
    // empty list would silently throw away whatever the host meant to draw, so
    // it is a parameter error; null with zero is the documented clear.
    if (vertices == nullptr && count > 0u) {
        remember("mr_overlay_set_lines: vertices is null but count is non-zero.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    return applyKnob("mr_overlay_set_lines", [&] {
        // The component walk is the copy the published contract promises: the
        // host array is read here and not referenced after the return, so the
        // caller may build it on the stack, reuse it next frame or free it.
        // Doing the work inside the knob block is what turns an allocation
        // failure into MR_ERR_INTERNAL instead of an unwind into the host.
        std::vector<mr::LineVertex> lines(count);
        for (uint32_t index = 0; index < count; ++index) {
            for (int component = 0; component < 4; ++component) {
                lines[index].position[component] = vertices[index].position[component];
                lines[index].color[component] = vertices[index].color[component];
            }
        }
        session->renderer.setHostLines(lines.data(), count);
    });
}

MR_API MrResult mr_overlay_clear(MrRenderer* renderer)
{
    Session* session = nullptr;
    if (!beginHandle("mr_overlay_clear", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_overlay_clear", [&] { session->renderer.clearHostLines(); });
}

MR_API MrResult mr_set_camera_view(MrRenderer* renderer, const MrCameraView* view)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_camera_view", renderer, view,
            MR_CAMERA_VIEW_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    for (int index = 0; index < 3; ++index) {
        if (!std::isfinite(view->position[index])) {
            remember("mr_set_camera_view: position has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    for (int index = 0; index < 3; ++index) {
        if (!std::isfinite(view->target[index])) {
            remember("mr_set_camera_view: target has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    for (int index = 0; index < 3; ++index) {
        if (!std::isfinite(view->up[index])) {
            remember("mr_set_camera_view: up has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    const glm::vec3 position(
        view->position[0], view->position[1], view->position[2]);
    const glm::vec3 target(view->target[0], view->target[1], view->target[2]);
    const glm::vec3 up(view->up[0], view->up[1], view->up[2]);
    const glm::vec3 direction = target - position;
    const float directionLength = glm::length(direction);
    const float upLength = glm::length(up);
    if (!(directionLength > 1.0e-6f)) {
        remember("mr_set_camera_view: target coincides with position.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!(upLength > 1.0e-6f)) {
        remember("mr_set_camera_view: up has zero length.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (glm::length(glm::cross(direction, up)) <= 1.0e-6f * directionLength * upLength) {
        remember("mr_set_camera_view: up is parallel to the view direction.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_camera_view", [&] {
        session->renderer.setCameraView(position, target, glm::normalize(up));
        return MR_OK;
    });
}

MR_API MrResult mr_get_camera_view(MrRenderer* renderer, MrCameraView* out_view)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_camera_view", renderer, out_view,
            MR_CAMERA_VIEW_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_camera_view", [&] {
        glm::vec3 position(0.0f);
        glm::vec3 target(0.0f);
        glm::vec3 up(0.0f, 1.0f, 0.0f);
        session->renderer.cameraView(position, target, up);
        out_view->position[0] = position.x;
        out_view->position[1] = position.y;
        out_view->position[2] = position.z;
        out_view->target[0] = target.x;
        out_view->target[1] = target.y;
        out_view->target[2] = target.z;
        out_view->up[0] = up.x;
        out_view->up[1] = up.y;
        out_view->up[2] = up.z;
        return MR_OK;
    });
}

MR_API MrResult mr_reset_camera_view(MrRenderer* renderer)
{
    Session* session = nullptr;
    if (!beginHandle("mr_reset_camera_view", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_reset_camera_view", [&] {
        session->renderer.resetCameraView();
        return MR_OK;
    });
}

MR_API MrResult mr_entity_set_visible(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t visible)
{
    Session* session = nullptr;
    if (!beginHandle("mr_entity_set_visible", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (entity >= session->renderer.entityCount()) {
        remember("mr_entity_set_visible: entity is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // A data write, not a Knob: the renderer's answer is the entry's answer, so
    // it cannot sit inside applyKnob, whose lambda result is always MR_OK.
    if (!session->renderer.setEntityVisible(
            static_cast<std::size_t>(entity), visible != 0u)) {
        remember("mr_entity_set_visible: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_entity_get_visible(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t* out_visible)
{
    Session* session = nullptr;
    if (!beginQuery("mr_entity_get_visible", renderer, out_visible, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (entity >= session->renderer.entityCount()) {
        remember("mr_entity_get_visible: entity is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    bool effective = true;
    if (!session->renderer.entityVisible(
            static_cast<std::size_t>(entity), effective)) {
        remember("mr_entity_get_visible: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_visible = effective ? 1u : 0u;
    return MR_OK;
}

MR_API MrResult mr_light_count(MrRenderer* renderer, uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_light_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_light_count", [&] {
        *out_count = static_cast<uint32_t>(session->renderer.lightCount());
    });
}

MR_API MrResult mr_light_get_params(
    MrRenderer* renderer,
    uint32_t light,
    MrLightParams* out_params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_light_get_params",
            renderer,
            out_params,
            MR_LIGHT_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (light >= session->renderer.lightCount()) {
        remember("mr_light_get_params: light is at or past the light table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_light_get_params", [&] {
        const mr::asset::PunctualLight& source =
            session->renderer.scene().lights[light];
        out_params->type = static_cast<uint32_t>(source.type);
        out_params->node_index = source.node;
        out_params->color[0] = source.color.x;
        out_params->color[1] = source.color.y;
        out_params->color[2] = source.color.z;
        out_params->intensity = source.intensity;
        out_params->range = source.range;
        out_params->inner_cone_cos = source.innerConeCos;
        out_params->outer_cone_cos = source.outerConeCos;
    });
}

MR_API MrResult mr_light_set_params(
    MrRenderer* renderer,
    uint32_t light,
    const MrLightParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_light_set_params",
            renderer,
            params,
            MR_LIGHT_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (light >= session->renderer.lightCount()) {
        remember("mr_light_set_params: light is at or past the light table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const mr::asset::PunctualLight& source =
        session->renderer.scene().lights[light];
    // Identity first: type decides the shading math and the key-light identity,
    // and the node owns position and direction, so neither is a value write.
    if (params->type != static_cast<uint32_t>(source.type)) {
        remember("mr_light_set_params: type does not match the imported light.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->node_index != source.node) {
        remember("mr_light_set_params: node_index does not match the imported light.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    for (int index = 0; index < 3; ++index) {
        if (!std::isfinite(params->color[index])) {
            remember("mr_light_set_params: color has a non-finite component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    for (int index = 0; index < 3; ++index) {
        if (params->color[index] < 0.0f) {
            remember("mr_light_set_params: color has a negative component.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
    }
    if (!std::isfinite(params->intensity)) {
        remember("mr_light_set_params: intensity has a non-finite component.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->intensity < 0.0f) {
        remember("mr_light_set_params: intensity is negative.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!std::isfinite(params->range)) {
        remember("mr_light_set_params: range has a non-finite component.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->range < 0.0f) {
        remember("mr_light_set_params: range is negative.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // The two cosines are the spot cone in cosine space: outer first, then the
    // pair order, so a NaN fails the range test it belongs to.
    if (!(params->outer_cone_cos >= 0.0f && params->outer_cone_cos <= 1.0f)) {
        remember("mr_light_set_params: outer_cone_cos is outside [0, 1].");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!(params->inner_cone_cos >= 0.0f && params->inner_cone_cos <= 1.0f)) {
        remember("mr_light_set_params: inner_cone_cos is outside [0, 1].");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->inner_cone_cos < params->outer_cone_cos) {
        remember("mr_light_set_params: inner_cone_cos is below outer_cone_cos.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::LightValues values;
    values.color = glm::vec3(
        params->color[0],
        params->color[1],
        params->color[2]);
    values.intensity = params->intensity;
    values.range = params->range;
    values.innerConeCos = params->inner_cone_cos;
    values.outerConeCos = params->outer_cone_cos;
    return applyKnob("mr_light_set_params", [&] {
        session->renderer.setLightParams(static_cast<std::size_t>(light), values);
    });
}

// Sprite batch (M13-01 E1). The path entry copies a string and the instance
// entry copies an array; neither touches the GPU, because the decode and the
// upload both belong to the next drawn frame. The instance entry validates the
// whole array before it copies anything, so a rejected call leaves the
// previous batch exactly as it was.
MR_API MrResult mr_sprite_set_texture(MrRenderer* renderer, const char* path)
{
    Session* session = nullptr;
    if (!beginHandle("mr_sprite_set_texture", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (path == nullptr || path[0] == '\0') {
        remember("mr_sprite_set_texture: path is null or empty.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_sprite_set_texture", [&] {
        session->renderer.setSpriteTexture(path);
    });
}

MR_API MrResult mr_sprite_set_instances(
    MrRenderer* renderer,
    const MrSpriteInstance* instances,
    uint32_t count)
{
    Session* session = nullptr;
    if (!beginHandle("mr_sprite_set_instances", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (count > MR_SPRITE_MAX_INSTANCES) {
        remember("mr_sprite_set_instances: count exceeds MR_SPRITE_MAX_INSTANCES.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (instances == nullptr && count > 0u) {
        remember("mr_sprite_set_instances: instances is null but count is non-zero.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    for (uint32_t index = 0; index < count; ++index) {
        const MrSpriteInstance& instance = instances[index];
        for (int component = 0; component < 3; ++component) {
            if (!std::isfinite(instance.position[component])) {
                remember("mr_sprite_set_instances: instance " +
                    std::to_string(index) + " position is not finite.");
                mr::logError("%s", g_lastError.c_str());
                return MR_ERR_INVALID_ARGUMENT;
            }
        }
        for (int component = 0; component < 2; ++component) {
            if (!std::isfinite(instance.size[component])) {
                remember("mr_sprite_set_instances: instance " +
                    std::to_string(index) + " size is not finite.");
                mr::logError("%s", g_lastError.c_str());
                return MR_ERR_INVALID_ARGUMENT;
            }
        }
        if (!std::isfinite(instance.rotation)) {
            remember("mr_sprite_set_instances: instance " +
                std::to_string(index) + " rotation is not finite.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INVALID_ARGUMENT;
        }
        for (int component = 0; component < 4; ++component) {
            if (!std::isfinite(instance.color[component])) {
                remember("mr_sprite_set_instances: instance " +
                    std::to_string(index) + " color is not finite.");
                mr::logError("%s", g_lastError.c_str());
                return MR_ERR_INVALID_ARGUMENT;
            }
        }
        for (int component = 0; component < 4; ++component) {
            if (!std::isfinite(instance.uv_rect[component])) {
                remember("mr_sprite_set_instances: instance " +
                    std::to_string(index) + " uv_rect is not finite.");
                mr::logError("%s", g_lastError.c_str());
                return MR_ERR_INVALID_ARGUMENT;
            }
        }
    }

    return applyKnob("mr_sprite_set_instances", [&] {
        std::vector<mr::SpriteInstance> batch(count);
        for (uint32_t index = 0; index < count; ++index) {
            const MrSpriteInstance& source = instances[index];
            batch[index].position = glm::vec3(
                source.position[0],
                source.position[1],
                source.position[2]);
            batch[index].size = glm::vec2(source.size[0], source.size[1]);
            batch[index].rotation = source.rotation;
            batch[index].color = glm::vec4(
                source.color[0],
                source.color[1],
                source.color[2],
                source.color[3]);
            batch[index].uvRect = glm::vec4(
                source.uv_rect[0],
                source.uv_rect[1],
                source.uv_rect[2],
                source.uv_rect[3]);
        }
        session->renderer.setSpriteInstances(batch.data(), count);
    });
}

MR_API MrResult mr_sprite_clear(MrRenderer* renderer)
{
    Session* session = nullptr;
    if (!beginHandle("mr_sprite_clear", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_sprite_clear", [&] { session->renderer.clearSprites(); });
}

MR_API MrResult mr_set_tick_params(MrRenderer* renderer, const MrTickParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_tick_params",
            renderer,
            params,
            MR_TICK_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!tickParamsValid(*params)) {
        remember("mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
                 "and max_ticks_per_frame within 1..64.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_set_tick_params", [&] {
        // A different step length starts from an empty accumulator: time
        // gathered under the old one must not be spent under the new one.
        if (session->tickParams.fixed_dt_seconds != params->fixed_dt_seconds) {
            session->tickAccumulator = 0.0;
        }
        session->tickParams.fixed_dt_seconds = params->fixed_dt_seconds;
        session->tickParams.max_ticks_per_frame = params->max_ticks_per_frame;
        session->tickParams.reserved = params->reserved;
        session->tickParams.seed = params->seed;
        if (params->fixed_dt_seconds > 0.0f) {
            mr::logInfo("Tick: fixed step %.6f s, at most %u tick(s) per frame, seed 0x%016llx",
                params->fixed_dt_seconds,
                params->max_ticks_per_frame,
                static_cast<unsigned long long>(params->seed));
        } else {
            mr::logInfo("Tick: per-frame path (fixed_dt_seconds 0)");
        }
    });
}

MR_API MrResult mr_get_tick_params(MrRenderer* renderer, MrTickParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_tick_params",
            renderer,
            params,
            MR_TICK_PARAMS_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    params->fixed_dt_seconds = session->tickParams.fixed_dt_seconds;
    params->max_ticks_per_frame = session->tickParams.max_ticks_per_frame;
    params->reserved = session->tickParams.reserved;
    params->seed = session->tickParams.seed;
    return MR_OK;
}

MR_API MrResult mr_system_register(
    MrRenderer* renderer,
    const MrSystemDesc* desc,
    uint32_t* out_id)
{
    Session* session = nullptr;
    // The out word is the host-owned result, so this entry takes the query
    // guard; the descriptor span is checked here rather than through a second
    // guard because register is one call with one refusal family.
    if (!beginQuery("mr_system_register", renderer, out_id, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!desc) {
        remember("mr_system_register: params is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    uint32_t declared = 0;
    std::memcpy(&declared, desc, sizeof(declared));
    if (declared < MR_SYSTEM_DESC_V0_SIZE) {
        remember("mr_system_register: struct size is below the v0 layout size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!desc->step) {
        remember("mr_system_register: step is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (liveSystemCount(*session) >= 64u) {
        remember("mr_system_register: the system table already holds the maximum of 64 systems.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->nextSystemId == 0u) {
        remember("mr_system_register: the session has no system id left.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // The id is the call's answer even when the entry lands later: a step that
    // registers must be able to unregister what it just asked for.
    const uint32_t id = session->nextSystemId++;
    *out_id = id;
    if (session->ticking) {
        session->pendingSystemOps.push_back(Session::PendingSystemOp{true, id, *desc});
        return MR_OK;
    }
    session->systems.push_back(Session::SystemEntry{id, *desc});
    return MR_OK;
}

MR_API MrResult mr_system_unregister(MrRenderer* renderer, uint32_t system)
{
    Session* session = nullptr;
    if (!beginHandle("mr_system_unregister", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!systemIsLive(*session, system)) {
        remember("mr_system_unregister: system is not registered.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->ticking) {
        MrSystemDesc empty = MR_SYSTEM_DESC_INIT;
        session->pendingSystemOps.push_back(Session::PendingSystemOp{false, system, empty});
        return MR_OK;
    }
    eraseSystem(*session, system);
    return MR_OK;
}

MR_API MrResult mr_tick_count(MrRenderer* renderer, uint64_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_tick_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_count = session->tickCount;
    return MR_OK;
}

MR_API MrResult mr_entity_add(
    MrRenderer* renderer,
    uint32_t parent,
    uint32_t* out_entity)
{
    Session* session = nullptr;
    if (!beginQuery("mr_entity_add", renderer, out_entity, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (parent != MR_ENTITY_INDEX_NONE && parent > 0x7fffffffu) {
        remember("mr_entity_add: parent is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const int parentIndex =
        parent == MR_ENTITY_INDEX_NONE ? -1 : static_cast<int>(parent);
    uint32_t index = 0;
    std::string error;
    if (!session->renderer.addEntityNode(parentIndex, index, error)) {
        return structureFailure("mr_entity_add", error);
    }
    *out_entity = index;
    return MR_OK;
}

MR_API MrResult mr_entity_duplicate(
    MrRenderer* renderer,
    uint32_t source,
    uint32_t* out_entity)
{
    Session* session = nullptr;
    if (!beginQuery("mr_entity_duplicate", renderer, out_entity, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    uint32_t index = 0;
    std::string error;
    if (!session->renderer.duplicateEntityNode(source, index, error)) {
        return structureFailure("mr_entity_duplicate", error);
    }
    *out_entity = index;
    return MR_OK;
}

MR_API MrResult mr_entity_remove(MrRenderer* renderer, uint32_t entity)
{
    Session* session = nullptr;
    if (!beginHandle("mr_entity_remove", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.removeEntityNode(entity, error)) {
        return structureFailure("mr_entity_remove", error);
    }
    return MR_OK;
}

MR_API MrResult mr_entity_reparent(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t new_parent)
{
    Session* session = nullptr;
    if (!beginHandle("mr_entity_reparent", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (new_parent != MR_ENTITY_INDEX_NONE && new_parent > 0x7fffffffu) {
        remember("mr_entity_reparent: new_parent is at or past the node table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const int parent = new_parent == MR_ENTITY_INDEX_NONE
        ? -1
        : static_cast<int>(new_parent);
    std::string error;
    if (!session->renderer.reparentEntityNode(entity, parent, error)) {
        return structureFailure("mr_entity_reparent", error);
    }
    return MR_OK;
}

// Per-entity animation bindings (batch M18-01). A binding owns the bound
// node's subtree; the four entries below are the facade's slot surface with
// the same load-pending and range guards the structure batch uses.

MR_API MrResult mr_entity_clip_info(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t capacity,
    MrEntityClipInfo* out_clips,
    uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_entity_clip_info", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_count = 0;
    if (entity >= session->renderer.entityCount()
        || !session->renderer.scene().nodes[entity].inScene) {
        remember("mr_entity_clip_info: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const std::vector<std::size_t> clips =
        session->renderer.entityTouchingClips(entity);
    *out_count = static_cast<uint32_t>(clips.size());
    if (out_clips == nullptr) {
        return MR_OK; // capacity probe
    }
    const uint32_t written = std::min<uint32_t>(capacity, *out_count);
    for (uint32_t index = 0; index < written; ++index) {
        out_clips[index].size = static_cast<uint32_t>(sizeof(MrEntityClipInfo));
        out_clips[index].clip_index = static_cast<uint32_t>(clips[index]);
        out_clips[index].duration =
            session->renderer.scene().animations[clips[index]].duration;
    }
    return MR_OK;
}

MR_API MrResult mr_entity_clip_bind(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t clip_index)
{
    Session* session = nullptr;
    if (!beginHandle("mr_entity_clip_bind", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.hasAnimation()) {
        remember("mr_entity_clip_bind: the scene has no animation clips.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (session->renderer.worldRequestPending() || session->renderer.pendingLoad()) {
        remember("mr_entity_clip_bind: a load is pending.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (entity >= session->renderer.entityCount()
        || !session->renderer.scene().nodes[entity].inScene) {
        remember("mr_entity_clip_bind: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (clip_index >= session->renderer.scene().animations.size()) {
        remember("mr_entity_clip_bind: clip_index is at or past the animation table size.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.bindEntityClip(entity, clip_index)) {
        return structureFailure("mr_entity_clip_bind", "bind refused.");
    }
    return MR_OK;
}

MR_API MrResult mr_entity_clip_set_playback(
    MrRenderer* renderer,
    uint32_t entity,
    const MrPlaybackParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_entity_clip_set_playback", renderer, params,
            MR_PLAYBACK_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (entity >= session->renderer.entityCount()
        || !session->renderer.scene().nodes[entity].inScene) {
        remember("mr_entity_clip_set_playback: entity is not part of the scene.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->renderer.hasEntityClipLayers(entity)) {
        remember("mr_entity_clip_set_playback: layer table is active; use mr_entity_clip_layer_set.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    const float speed = std::clamp(params->speed, 0.0f, 10.0f);
    const bool loop = params->loop != 0u;
    const bool paused = params->paused != 0u;
    if (!session->renderer.setEntityClipPlayback(entity, speed, paused, loop)) {
        remember("mr_entity_clip_set_playback: entity has no clip binding (mr_entity_clip_bind first).");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    // The seek runs last, exactly like mr_set_playback_params, so the binding
    // resumes into its new position with the state this call just stored.
    if (!session->renderer.seekEntityClip(entity, params->time)) {
        remember("mr_entity_clip_set_playback: seek refused.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_entity_clip_unbind(
    MrRenderer* renderer,
    uint32_t entity)
{
    Session* session = nullptr;
    if (!beginHandle("mr_entity_clip_unbind", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.unbindEntityClip(entity)) {
        remember("mr_entity_clip_unbind: entity has no clip binding.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

// ---- M20-03: .mrpkg resource packages -------------------------------------

MR_API MrResult mr_pack_mount(
    MrRenderer* renderer,
    const char* path,
    uint32_t* out_pack_id) try
{
    Session* session = nullptr;
    if (!beginHandle("mr_pack_mount", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_pack_id) {
        remember(std::string("mr_pack_mount: out_pack_id is null."));
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!path || path[0] == '\0') {
        remember(std::string("mr_pack_mount: path is null or empty."));
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.mountPack(path, *out_pack_id, error)) {
        remember("mr_pack_mount: " + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}
catch (...) {
    return packException("mr_pack_mount");
}

MR_API MrResult mr_pack_unmount(
    MrRenderer* renderer,
    uint32_t pack_id) try
{
    Session* session = nullptr;
    if (!beginHandle("mr_pack_unmount", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.unmountPack(pack_id, error)) {
        remember("mr_pack_unmount: " + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}
catch (...) {
    return packException("mr_pack_unmount");
}

MR_API MrResult mr_pack_entry_count(
    MrRenderer* renderer,
    uint32_t pack_id,
    uint32_t* out_count) try
{
    Session* session = nullptr;
    if (!beginQuery("mr_pack_entry_count", renderer, out_count, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.packEntryCount(pack_id, *out_count, error)) {
        remember("mr_pack_entry_count: " + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}
catch (...) {
    return packException("mr_pack_entry_count");
}

MR_API MrResult mr_pack_entry_info(
    MrRenderer* renderer,
    uint32_t pack_id,
    uint32_t index,
    MrPackEntryInfo* out_info) try
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_pack_entry_info",
            renderer,
            out_info,
            MR_PACK_ENTRY_INFO_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string name;
    std::string error;
    uint32_t type = 0;
    uint64_t sizeBytes = 0;
    uint64_t hash = 0;
    if (!session->renderer.packEntryInfo(
            pack_id, index, name, type, sizeBytes, hash, error)) {
        remember("mr_pack_entry_info: " + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    out_info->type = type;
    out_info->size_bytes = sizeBytes;
    out_info->hash = hash;
    std::memset(out_info->name, 0, sizeof(out_info->name));
    std::memcpy(out_info->name, name.c_str(), name.size() + 1);
    return MR_OK;
}
catch (...) {
    return packException("mr_pack_entry_info");
}

MR_API MrResult mr_pack_source_add(
    MrRenderer* renderer,
    uint32_t pack_id,
    const char* entry_name,
    uint32_t* out_source_id) try
{
    Session* session = nullptr;
    if (!beginHandle("mr_pack_source_add", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_source_id) {
        remember(std::string("mr_pack_source_add: out_source_id is null."));
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!entry_name || entry_name[0] == '\0') {
        remember(std::string("mr_pack_source_add: entry_name is null or empty."));
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady() || session->renderer.worldRequestPending()) {
        remember("mr_pack_source_add: the scene is not ready or a load is pending.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    if (!session->renderer.asyncLoadEnabled()) {
        remember("mr_pack_source_add: the synchronous load path has no merge worker.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    std::string error;
    if (!session->renderer.packSourceAdd(
            pack_id, entry_name, *out_source_id, error)) {
        remember("mr_pack_source_add: " + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}
catch (...) {
    return packException("mr_pack_source_add");
}


// M22 terrain entries. The descriptor is copied into renderer-owned storage
// before this call returns; the renderer keeps the CPU height copy and hands
// the GPU upload to its frame path, so every entry below stays on the caller's
// thread.
MR_API MrResult mr_terrain_create(
    MrRenderer* renderer,
    const MrTerrainDesc* desc,
    uint32_t* out_terrain)
{
    Session* session = nullptr;
    if (!beginGroup("mr_terrain_create", renderer, desc, MR_TERRAIN_DESC_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_terrain) {
        remember("mr_terrain_create: out_terrain is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const auto reject = [](const char* message) {
        remember(std::string("mr_terrain_create: ") + message);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    };
    const bool packSource = desc->size >= MR_TERRAIN_DESC_PACK_SIZE &&
        desc->pack_entry != NULL && desc->pack_entry[0] != '\0';
    if (desc->reserved != 0u) {
        return reject("reserved must be zero.");
    }
    if (packSource) {
        if (desc->pack_reserved != 0u) {
            return reject("pack_reserved must be zero.");
        }
        if (desc->pack_id == 0u) {
            return reject("pack_id must be a mounted package id.");
        }
        try {
            std::array<std::string, MR_TERRAIN_MAX_LAYERS> albedo;
            std::array<std::string, MR_TERRAIN_MAX_LAYERS> normal;
            for (uint32_t layer = 0; layer < MR_TERRAIN_MAX_LAYERS; ++layer) {
                if (desc->layer_albedo[layer] != NULL) {
                    albedo[layer] = desc->layer_albedo[layer];
                }
                if (desc->layer_normal[layer] != NULL) {
                    normal[layer] = desc->layer_normal[layer];
                }
            }
            uint32_t created = 0;
            std::string error;
            if (!session->renderer.createTerrainFromPack(desc->pack_id, desc->pack_entry,
                    albedo, normal, created, error)) {
                remember("mr_terrain_create: " + error);
                mr::logError("%s", g_lastError.c_str());
                return error.rfind("SDL_", 0) == 0
                    ? resultForFailure(error)
                    : MR_ERR_INVALID_ARGUMENT;
            }
            *out_terrain = created;
            return MR_OK;
        } catch (const std::bad_alloc&) {
            remember("mr_terrain_create: out of memory.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_OUT_OF_MEMORY;
        } catch (const std::exception& exception) {
            remember(std::string("mr_terrain_create: ") + exception.what());
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INTERNAL;
        } catch (...) {
            remember("mr_terrain_create: unknown exception at the ABI boundary.");
            mr::logError("%s", g_lastError.c_str());
            return MR_ERR_INTERNAL;
        }
    }
    if (desc->height_width < 2u || desc->height_width > MR_TERRAIN_MAX_HEIGHT ||
        desc->height_height < 2u || desc->height_height > MR_TERRAIN_MAX_HEIGHT ||
        static_cast<uint64_t>(desc->height_width) * desc->height_height >
            static_cast<uint64_t>(MR_TERRAIN_MAX_HEIGHT) * MR_TERRAIN_MAX_HEIGHT) {
        return reject("height dimensions must be 2..2048 with at most 2048*2048 samples.");
    }
    if (desc->splat_width < 1u || desc->splat_width > MR_TERRAIN_MAX_SPLAT ||
        desc->splat_height < 1u || desc->splat_height > MR_TERRAIN_MAX_SPLAT) {
        return reject("splat dimensions must be 1..1024.");
    }
    if (desc->layer_count < 1u || desc->layer_count > MR_TERRAIN_MAX_LAYERS) {
        return reject("layer_count must be 1..4.");
    }
    if (!std::isfinite(desc->spacing) || desc->spacing <= 0.0f) {
        return reject("spacing must be finite and positive.");
    }
    if (!std::isfinite(desc->origin_x) || !std::isfinite(desc->origin_z)) {
        return reject("origin_x/origin_z must be finite.");
    }
    if (!desc->heights) {
        return reject("heights is null.");
    }
    if (!desc->splat_rgba) {
        return reject("splat_rgba is null.");
    }
    for (uint32_t layer = 0; layer < desc->layer_count; ++layer) {
        if (!desc->layer_albedo[layer] || desc->layer_albedo[layer][0] == '\0') {
            return reject("layer_albedo entries for active layers must be non-empty.");
        }
    }
    for (uint32_t layer = 0; layer < MR_TERRAIN_MAX_LAYERS; ++layer) {
        if (!std::isfinite(desc->layer_tiling[layer]) || desc->layer_tiling[layer] <= 0.0f) {
            return reject("layer_tiling must be finite and positive.");
        }
        if (!std::isfinite(desc->layer_roughness[layer])) {
            return reject("layer_roughness must be finite.");
        }
    }

    try {
        mr::terrain::Desc terrain;
        terrain.heightWidth = desc->height_width;
        terrain.heightHeight = desc->height_height;
        terrain.splatWidth = desc->splat_width;
        terrain.splatHeight = desc->splat_height;
        terrain.layerCount = desc->layer_count;
        terrain.spacing = desc->spacing;
        terrain.originX = desc->origin_x;
        terrain.originZ = desc->origin_z;
        const std::size_t heightSamples =
            static_cast<std::size_t>(desc->height_width) * desc->height_height;
        terrain.heights.assign(desc->heights, desc->heights + heightSamples);
        const std::size_t splatBytes =
            static_cast<std::size_t>(desc->splat_width) * desc->splat_height * 4u;
        terrain.splat.assign(desc->splat_rgba, desc->splat_rgba + splatBytes);
        for (uint32_t layer = 0; layer < MR_TERRAIN_MAX_LAYERS; ++layer) {
            terrain.tiling[layer] = desc->layer_tiling[layer];
            terrain.roughness[layer] = desc->layer_roughness[layer];
            if (layer < desc->layer_count) {
                if (desc->layer_albedo[layer]) {
                    terrain.albedoPaths[layer] = desc->layer_albedo[layer];
                }
                if (desc->layer_normal[layer]) {
                    terrain.normalPaths[layer] = desc->layer_normal[layer];
                }
            }
        }
        uint32_t created = 0;
        std::string error;
        if (!session->renderer.createTerrain(terrain, created, error)) {
            remember("mr_terrain_create: " + error);
            mr::logError("%s", g_lastError.c_str());
            return error.rfind("SDL_", 0) == 0
                ? resultForFailure(error)
                : MR_ERR_INVALID_ARGUMENT;
        }
        *out_terrain = created;
        return MR_OK;
    } catch (const std::bad_alloc&) {
        remember("mr_terrain_create: out of memory.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& exception) {
        remember(std::string("mr_terrain_create: ") + exception.what());
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    } catch (...) {
        remember("mr_terrain_create: unknown exception at the ABI boundary.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INTERNAL;
    }
}

MR_API MrResult mr_terrain_destroy(MrRenderer* renderer, uint32_t terrain)
{
    Session* session = nullptr;
    if (!beginHandle("mr_terrain_destroy", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    bool destroyed = false;
    const MrResult result = applyKnob("mr_terrain_destroy", [&] {
        destroyed = session->renderer.destroyTerrain(terrain);
    });
    if (result != MR_OK) {
        return result;
    }
    if (!destroyed) {
        remember("mr_terrain_destroy: unknown terrain id.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_terrain_set_params(
    MrRenderer* renderer,
    uint32_t terrain,
    const MrTerrainParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_terrain_set_params", renderer, params, MR_TERRAIN_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!std::isfinite(params->lod_bias)) {
        remember("mr_terrain_set_params: lod_bias must be finite.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    bool applied = false;
    std::string error;
    const MrResult result = applyKnob("mr_terrain_set_params", [&] {
        applied = session->renderer.terrainSetParams(
            terrain, params->visible, params->cast_shadows, params->lod_bias, error);
    });
    if (result != MR_OK) {
        return result;
    }
    if (!applied) {
        remember("mr_terrain_set_params: " + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_terrain_get_params(
    MrRenderer* renderer,
    uint32_t terrain,
    MrTerrainParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_terrain_get_params", renderer, params, MR_TERRAIN_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    uint32_t visible = 0;
    uint32_t castShadows = 0;
    float lodBias = 0.0f;
    if (!session->renderer.terrainGetParams(terrain, visible, castShadows, lodBias)) {
        remember("mr_terrain_get_params: unknown terrain id.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    params->visible = visible;
    params->cast_shadows = castShadows;
    params->lod_bias = lodBias;
    return MR_OK;
}

MR_API MrResult mr_terrain_sample_height(
    MrRenderer* renderer,
    uint32_t terrain,
    float x,
    float z,
    float* out_height)
{
    Session* session = nullptr;
    if (!beginHandle("mr_terrain_sample_height", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_height) {
        remember("mr_terrain_sample_height: out_height is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    float height = 0.0f;
    if (!session->renderer.terrainSampleHeight(terrain, x, z, height)) {
        remember("mr_terrain_sample_height: unknown terrain id or the sample is outside the terrain extent.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_height = height;
    return MR_OK;
}

MR_API MrResult mr_terrain_raycast(
    MrRenderer* renderer,
    uint32_t terrain,
    const MrRay* ray,
    MrRayHit* out_hit)
{
    Session* session = nullptr;
    if (!beginGroup("mr_terrain_raycast", renderer, ray, MR_RAY_V0_SIZE, session) ||
        !beginGroup("mr_terrain_raycast", renderer, out_hit, MR_RAY_HIT_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    const glm::vec3 origin(ray->origin[0], ray->origin[1], ray->origin[2]);
    const glm::vec3 direction(ray->direction[0], ray->direction[1], ray->direction[2]);
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
        !std::isfinite(direction.x) || !std::isfinite(direction.y) ||
        !std::isfinite(direction.z) || glm::dot(direction, direction) <= 0.0f) {
        remember("mr_terrain_raycast: the ray needs finite components and a non-zero direction.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.terrainExists(terrain)) {
        remember("mr_terrain_raycast: unknown terrain id.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    mr::terrain::Result hit;
    bool found = false;
    const MrResult result = applyKnob("mr_terrain_raycast", [&] {
        found = session->renderer.terrainRaycast(terrain, origin, direction, hit);
    });
    if (result != MR_OK) {
        return result;
    }
    return applyKnob("mr_terrain_raycast", [&] {
        out_hit->hit = found ? 1u : 0u;
        out_hit->entity_id = MR_ENTITY_ID_NONE;
        out_hit->entity_index = UINT32_MAX;
        out_hit->primitive = found ? UINT32_MAX : 0u;
        out_hit->triangle = found ? UINT32_MAX : 0u;
        out_hit->t = found ? hit.t : 0.0f;
        out_hit->barycentric[0] = 0.0f;
        out_hit->barycentric[1] = 0.0f;
        out_hit->position[0] = found ? hit.position.x : 0.0f;
        out_hit->position[1] = found ? hit.position.y : 0.0f;
        out_hit->position[2] = found ? hit.position.z : 0.0f;
        out_hit->normal[0] = found ? hit.normal.x : 0.0f;
        out_hit->normal[1] = found ? hit.normal.y : 0.0f;
        out_hit->normal[2] = found ? hit.normal.z : 0.0f;
        out_hit->uv[0] = found ? hit.uv.x : 0.0f;
        out_hit->uv[1] = found ? hit.uv.y : 0.0f;
    });
}

// ---------------------------------------------------------------------------
// M23 fog, weather, particles and precipitation (9 entries). Every struct is
// read through its published v0 span, all fields are validated atomically, and
// the two global knobs stay across a scene adopt while emitters are cleared.
// ---------------------------------------------------------------------------

namespace {

MrResult m23Reject(const char* entry, const std::string& message)
{
    remember(std::string(entry) + ": " + message);
    mr::logError("%s", g_lastError.c_str());
    return MR_ERR_INVALID_ARGUMENT;
}

bool finiteVec3(const float values[3])
{
    return std::isfinite(values[0]) && std::isfinite(values[1]) && std::isfinite(values[2]);
}

bool finiteVec4(const float values[4])
{
    return std::isfinite(values[0]) && std::isfinite(values[1]) &&
        std::isfinite(values[2]) && std::isfinite(values[3]);
}

float clampNonNegative(float value)
{
    return value < 0.0f ? 0.0f : value;
}

float clampUnit(float value)
{
    return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
}

bool parseEmitterDesc(
    const char* entry,
    const MrParticleEmitterDesc* desc,
    mr::particle::EmitterDesc& out,
    std::string& reason)
{
    constexpr uint32_t kKnownFlags = MR_PARTICLE_FLAG_ADDITIVE |
        MR_PARTICLE_FLAG_LIT | MR_PARTICLE_FLAG_STRETCH | MR_PARTICLE_FLAG_SOFT |
        MR_PARTICLE_FLAG_DISABLED;
    if ((desc->flags & ~kKnownFlags) != 0u) {
        reason = "flags contains an unknown bit.";
        return false;
    }
    if (desc->max_particles < 1u || desc->max_particles > MR_PARTICLE_MAX_PER_EMITTER) {
        reason = "max_particles is outside 1..16384.";
        return false;
    }
    if (desc->atlas_columns < 1u || desc->atlas_columns > 16u ||
        desc->atlas_rows < 1u || desc->atlas_rows > 16u) {
        reason = "atlas_columns and atlas_rows must each be in 1..16.";
        return false;
    }
    if (!finiteVec3(desc->position) || !finiteVec3(desc->direction) ||
        !finiteVec3(desc->gravity) || !finiteVec4(desc->color_start) ||
        !finiteVec4(desc->color_end)) {
        reason = "vector fields must be finite.";
        return false;
    }
    const glm::vec3 direction(desc->direction[0], desc->direction[1], desc->direction[2]);
    if (glm::dot(direction, direction) <= 1.0e-8f) {
        reason = "direction needs a length greater than 1e-4.";
        return false;
    }
    const float scalars[] = {
        desc->spread, desc->rate, desc->lifetime_min, desc->lifetime_max,
        desc->size_start, desc->size_end, desc->velocity_min, desc->velocity_max,
        desc->drag, desc->rotation_min, desc->rotation_max,
    };
    for (float value : scalars) {
        if (!std::isfinite(value)) {
            reason = "scalar fields must be finite.";
            return false;
        }
    }
    if (desc->lifetime_min <= 0.0f || desc->lifetime_max <= 0.0f ||
        desc->lifetime_min > desc->lifetime_max) {
        reason = "lifetime_min and lifetime_max must be positive with min <= max.";
        return false;
    }
    if (desc->velocity_min > desc->velocity_max || desc->rotation_min > desc->rotation_max) {
        reason = "min must not exceed max for velocity and rotation.";
        return false;
    }
    if (desc->reserved != 0u) {
        reason = "reserved must be zero.";
        return false;
    }
    if (!desc->texture_path || desc->texture_path[0] == '\0') {
        reason = "texture_path is required.";
        return false;
    }

    out = mr::particle::EmitterDesc{};
    out.flags = desc->flags;
    out.maxParticles = desc->max_particles;
    out.atlasColumns = desc->atlas_columns;
    out.atlasRows = desc->atlas_rows;
    out.position = glm::vec3(desc->position[0], desc->position[1], desc->position[2]);
    out.direction = glm::normalize(direction);
    out.spread = std::clamp(desc->spread, 0.0f, glm::pi<float>());
    out.rate = clampNonNegative(desc->rate);
    out.lifetimeMin = desc->lifetime_min;
    out.lifetimeMax = desc->lifetime_max;
    out.sizeStart = clampNonNegative(desc->size_start);
    out.sizeEnd = clampNonNegative(desc->size_end);
    out.velocityMin = clampNonNegative(desc->velocity_min);
    out.velocityMax = clampNonNegative(desc->velocity_max);
    out.gravity = glm::vec3(desc->gravity[0], desc->gravity[1], desc->gravity[2]);
    out.drag = clampNonNegative(desc->drag);
    out.rotationMin = desc->rotation_min;
    out.rotationMax = desc->rotation_max;
    for (int index = 0; index < 4; ++index) {
        out.colorStart[index] = clampNonNegative(desc->color_start[index]);
        out.colorEnd[index] = clampNonNegative(desc->color_end[index]);
    }
    out.texturePath = desc->texture_path;
    (void)entry;
    return true;
}

} // namespace

MR_API MrResult mr_set_fog_params(MrRenderer* renderer, const MrFogParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_fog_params", renderer, params, MR_FOG_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->mode > MR_FOG_MODE_HEIGHT ||
        !std::isfinite(params->density) ||
        !std::isfinite(params->height_falloff) ||
        !std::isfinite(params->base_height) ||
        !std::isfinite(params->start_distance) ||
        !std::isfinite(params->max_opacity) ||
        !std::isfinite(params->color[0]) ||
        !std::isfinite(params->color[1]) ||
        !std::isfinite(params->color[2]) ||
        !std::isfinite(params->sun_scatter)) {
        return m23Reject("mr_set_fog_params", "mode or a float component is invalid.");
    }
    return applyKnob("mr_set_fog_params", [&] {
        mr::Renderer::FogParams value;
        value.mode = params->mode;
        value.density = clampNonNegative(params->density);
        value.heightFalloff = clampNonNegative(params->height_falloff);
        value.baseHeight = params->base_height;
        value.startDistance = clampNonNegative(params->start_distance);
        value.maxOpacity = clampUnit(params->max_opacity);
        value.color = glm::vec3(
            clampNonNegative(params->color[0]),
            clampNonNegative(params->color[1]),
            clampNonNegative(params->color[2]));
        value.sunScatter = clampUnit(params->sun_scatter);
        session->renderer.setFogParams(value);
    });
}

MR_API MrResult mr_get_fog_params(MrRenderer* renderer, MrFogParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_fog_params", renderer, params, MR_FOG_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_fog_params", [&] {
        const mr::Renderer::FogParams& value = session->renderer.fogParams();
        params->mode = value.mode;
        params->density = value.density;
        params->height_falloff = value.heightFalloff;
        params->base_height = value.baseHeight;
        params->start_distance = value.startDistance;
        params->max_opacity = value.maxOpacity;
        params->color[0] = value.color.x;
        params->color[1] = value.color.y;
        params->color[2] = value.color.z;
        params->sun_scatter = value.sunScatter;
    });
}

MR_API MrResult mr_set_weather_params(MrRenderer* renderer, const MrWeatherParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_weather_params", renderer, params, MR_WEATHER_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!std::isfinite(params->wind_x) || !std::isfinite(params->wind_z) ||
        !std::isfinite(params->wetness) || !std::isfinite(params->snow_cover) ||
        !std::isfinite(params->rain) || !std::isfinite(params->snow)) {
        return m23Reject("mr_set_weather_params", "a float component is not finite.");
    }
    return applyKnob("mr_set_weather_params", [&] {
        mr::Renderer::WeatherParams value;
        value.windX = params->wind_x;
        value.windZ = params->wind_z;
        value.wetness = clampUnit(params->wetness);
        value.snowCover = clampUnit(params->snow_cover);
        value.rain = clampUnit(params->rain);
        value.snow = clampUnit(params->snow);
        session->renderer.setWeatherParams(value);
    });
}

MR_API MrResult mr_get_weather_params(MrRenderer* renderer, MrWeatherParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_weather_params", renderer, params, MR_WEATHER_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_weather_params", [&] {
        const mr::Renderer::WeatherParams& value = session->renderer.weatherParams();
        params->wind_x = value.windX;
        params->wind_z = value.windZ;
        params->wetness = value.wetness;
        params->snow_cover = value.snowCover;
        params->rain = value.rain;
        params->snow = value.snow;
    });
}

MR_API MrResult mr_particle_emitter_create(
    MrRenderer* renderer,
    const MrParticleEmitterDesc* desc,
    uint32_t* out_emitter)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_particle_emitter_create",
            renderer,
            desc,
            MR_PARTICLE_EMITTER_DESC_V0_SIZE,
            session) ||
        !beginQuery("mr_particle_emitter_create", renderer, out_emitter, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady() || session->renderer.pendingLoad()) {
        remember("mr_particle_emitter_create: no ready scene without a pending load.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    mr::particle::EmitterDesc parsed;
    std::string reason;
    if (!parseEmitterDesc("mr_particle_emitter_create", desc, parsed, reason)) {
        return m23Reject("mr_particle_emitter_create", reason);
    }
    uint32_t id = 0;
    std::string error;
    const bool created = session->renderer.createParticleEmitter(parsed, id, error);
    if (!created) {
        return m23Reject("mr_particle_emitter_create", error);
    }
    *out_emitter = id;
    return MR_OK;
}

MR_API MrResult mr_particle_emitter_set_params(
    MrRenderer* renderer,
    uint32_t emitter,
    const MrParticleEmitterDesc* desc)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_particle_emitter_set_params",
            renderer,
            desc,
            MR_PARTICLE_EMITTER_DESC_V0_SIZE,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::particle::EmitterDesc parsed;
    std::string reason;
    if (!parseEmitterDesc("mr_particle_emitter_set_params", desc, parsed, reason)) {
        return m23Reject("mr_particle_emitter_set_params", reason);
    }
    std::string error;
    if (!session->renderer.setParticleEmitterParams(emitter, parsed, error)) {
        return m23Reject("mr_particle_emitter_set_params", error);
    }
    return MR_OK;
}

MR_API MrResult mr_particle_emitter_destroy(MrRenderer* renderer, uint32_t emitter)
{
    Session* session = nullptr;
    if (!beginHandle("mr_particle_emitter_destroy", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.destroyParticleEmitter(emitter, error)) {
        return m23Reject("mr_particle_emitter_destroy", error);
    }
    return MR_OK;
}

MR_API MrResult mr_particle_emit(MrRenderer* renderer, uint32_t emitter, uint32_t count)
{
    Session* session = nullptr;
    if (!beginHandle("mr_particle_emit", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (count < 1u || count > MR_PARTICLE_MAX_TOTAL) {
        return m23Reject("mr_particle_emit", "count must be in 1..65536.");
    }
    std::string error;
    if (!session->renderer.emitParticles(emitter, count, error)) {
        return m23Reject("mr_particle_emit", error);
    }
    return MR_OK;
}

MR_API MrResult mr_particle_stats(MrRenderer* renderer, MrParticleStats* stats)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_particle_stats", renderer, stats, MR_PARTICLE_STATS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_particle_stats", [&] {
        const mr::particle::Stats value = session->renderer.particleStats();
        stats->emitters = value.emitters;
        stats->active_particles = value.activeParticles;
        stats->max_particles = value.maxParticles;
        stats->dropped_spawns = value.droppedSpawns;
    });
}

// ---------------------------------------------------------------------------
// M26: runtime sky parameters and amortised environment rebake.
// ---------------------------------------------------------------------------

static_assert(
    sizeof(MrSkyParams) == 68 &&
        MR_SKY_PARAMS_V0_SIZE == 68 &&
        offsetof(MrSkyParams, mode) == 4 &&
        offsetof(MrSkyParams, sun_direction) == 8 &&
        offsetof(MrSkyParams, sun_color) == 20 &&
        offsetof(MrSkyParams, zenith_color) == 32 &&
        offsetof(MrSkyParams, horizon_color) == 44 &&
        offsetof(MrSkyParams, ground_color) == 56,
    "MrSkyParams has drifted from its frozen 68-byte layout");
static_assert(
    sizeof(MrSkyStatus) == 20 &&
        MR_SKY_STATUS_V0_SIZE == 20 &&
        offsetof(MrSkyStatus, pending) == 4 &&
        offsetof(MrSkyStatus, generation) == 8 &&
        offsetof(MrSkyStatus, baked_generation) == 12 &&
        offsetof(MrSkyStatus, last_bake_ms) == 16,
    "MrSkyStatus has drifted from its frozen 20-byte layout");
static_assert(
    MR_SKY_MODE_LEGACY == 0 && MR_SKY_MODE_RUNTIME == 1 &&
        MR_SKY_BAKE_QUICK == 0 && MR_SKY_BAKE_FULL == 1,
    "MrSky mode constants drifted");

bool skyColoursFinite(const float* values, std::size_t count)
{
    for (std::size_t index = 0; index < count; ++index) {
        if (!std::isfinite(values[index])) {
            return false;
        }
    }
    return true;
}

MR_API MrResult mr_set_sky_params(MrRenderer* renderer, const MrSkyParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_set_sky_params", renderer, params, MR_SKY_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (params->mode != MR_SKY_MODE_LEGACY && params->mode != MR_SKY_MODE_RUNTIME) {
        remember("mr_set_sky_params: mode must be 0 (legacy) or 1 (runtime).");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!skyColoursFinite(params->sun_direction, 3) ||
        !skyColoursFinite(params->sun_color, 3) ||
        !skyColoursFinite(params->zenith_color, 3) ||
        !skyColoursFinite(params->horizon_color, 3) ||
        !skyColoursFinite(params->ground_color, 3)) {
        remember("mr_set_sky_params: a parameter is not finite.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    const float lengthSquared = params->sun_direction[0] * params->sun_direction[0] +
        params->sun_direction[1] * params->sun_direction[1] +
        params->sun_direction[2] * params->sun_direction[2];
    if (lengthSquared <= 1.0e-8f) {
        remember("mr_set_sky_params: sun_direction length must exceed 1e-4.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }

    mr::Renderer::SkyParams value;
    value.mode = static_cast<mr::Renderer::SkyMode>(params->mode);
    value.sunDirection = glm::normalize(glm::vec3(
        params->sun_direction[0], params->sun_direction[1], params->sun_direction[2]));
    const auto clampColour = [](const float* in) {
        return glm::vec3(
            std::max(0.0f, in[0]),
            std::max(0.0f, in[1]),
            std::max(0.0f, in[2]));
    };
    value.sunColor = clampColour(params->sun_color);
    value.zenithColor = clampColour(params->zenith_color);
    value.horizonColor = clampColour(params->horizon_color);
    value.groundColor = clampColour(params->ground_color);

    std::string error;
    return applyKnob("mr_set_sky_params", [&] {
        if (!session->renderer.setSkyParams(value, error)) {
            throw std::runtime_error(error.empty() ? "sky bake could not start" : error);
        }
    });
}

MR_API MrResult mr_get_sky_params(MrRenderer* renderer, MrSkyParams* params)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_get_sky_params", renderer, params, MR_SKY_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_get_sky_params", [&] {
        const mr::Renderer::SkyParams value = session->renderer.skyParams();
        params->mode = static_cast<uint32_t>(value.mode);
        params->sun_direction[0] = value.sunDirection.x;
        params->sun_direction[1] = value.sunDirection.y;
        params->sun_direction[2] = value.sunDirection.z;
        params->sun_color[0] = value.sunColor.x;
        params->sun_color[1] = value.sunColor.y;
        params->sun_color[2] = value.sunColor.z;
        params->zenith_color[0] = value.zenithColor.x;
        params->zenith_color[1] = value.zenithColor.y;
        params->zenith_color[2] = value.zenithColor.z;
        params->horizon_color[0] = value.horizonColor.x;
        params->horizon_color[1] = value.horizonColor.y;
        params->horizon_color[2] = value.horizonColor.z;
        params->ground_color[0] = value.groundColor.x;
        params->ground_color[1] = value.groundColor.y;
        params->ground_color[2] = value.groundColor.z;
    });
}

MR_API MrResult mr_sky_bake(MrRenderer* renderer, uint32_t mode)
{
    Session* session = nullptr;
    if (!beginHandle("mr_sky_bake", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (mode != MR_SKY_BAKE_QUICK && mode != MR_SKY_BAKE_FULL) {
        remember("mr_sky_bake: mode must be 0 (quick) or 1 (full).");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (session->renderer.skyParams().mode != mr::Renderer::SkyMode::Runtime) {
        remember("mr_sky_bake: explicit bake requires MR_SKY_MODE_RUNTIME.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    std::string error;
    return applyKnob("mr_sky_bake", [&] {
        if (!session->renderer.skyBake(
                mode == MR_SKY_BAKE_FULL
                    ? mr::Renderer::SkyBakeMode::Full
                    : mr::Renderer::SkyBakeMode::Quick,
                error)) {
            throw std::runtime_error(error.empty() ? "sky bake could not start" : error);
        }
    });
}

MR_API MrResult mr_sky_status(MrRenderer* renderer, MrSkyStatus* status)
{
    Session* session = nullptr;
    if (!beginGroup(
            "mr_sky_status", renderer, status, MR_SKY_STATUS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    return applyKnob("mr_sky_status", [&] {
        const mr::Renderer::SkyStatus value = session->renderer.skyStatus();
        status->pending = value.pending;
        status->generation = value.generation;
        status->baked_generation = value.bakedGeneration;
        status->last_bake_ms = value.lastBakeMs;
    });
}

// ---------------------------------------------------------------------------
// M27: water bodies and synchronous CPU sampling.
// ---------------------------------------------------------------------------

static_assert(
    sizeof(MrWaterDesc) == 100 &&
        MR_WATER_DESC_V0_SIZE == 100 &&
        offsetof(MrWaterDesc, flags) == 4 &&
        offsetof(MrWaterDesc, min_x) == 8 &&
        offsetof(MrWaterDesc, min_z) == 12 &&
        offsetof(MrWaterDesc, max_x) == 16 &&
        offsetof(MrWaterDesc, max_z) == 20 &&
        offsetof(MrWaterDesc, level) == 24 &&
        offsetof(MrWaterDesc, bed_height) == 28 &&
        offsetof(MrWaterDesc, flow_x) == 32 &&
        offsetof(MrWaterDesc, flow_z) == 36 &&
        offsetof(MrWaterDesc, wave_height) == 40 &&
        offsetof(MrWaterDesc, wave_length) == 44 &&
        offsetof(MrWaterDesc, wave_speed) == 48 &&
        offsetof(MrWaterDesc, shallow_color) == 52 &&
        offsetof(MrWaterDesc, deep_color) == 64 &&
        offsetof(MrWaterDesc, absorption) == 76 &&
        offsetof(MrWaterDesc, roughness) == 80 &&
        offsetof(MrWaterDesc, refraction) == 84 &&
        offsetof(MrWaterDesc, foam_width) == 88 &&
        offsetof(MrWaterDesc, foam_intensity) == 92 &&
        offsetof(MrWaterDesc, reserved) == 96,
    "MrWaterDesc has drifted from its frozen 100-byte layout");
static_assert(
    sizeof(MrWaterParams) == 36 &&
        MR_WATER_PARAMS_V0_SIZE == 36 &&
        offsetof(MrWaterParams, visible) == 4 &&
        offsetof(MrWaterParams, level) == 8 &&
        offsetof(MrWaterParams, flow_x) == 12 &&
        offsetof(MrWaterParams, flow_z) == 16 &&
        offsetof(MrWaterParams, wave_height) == 20 &&
        offsetof(MrWaterParams, wave_speed) == 24 &&
        offsetof(MrWaterParams, foam_intensity) == 28 &&
        offsetof(MrWaterParams, roughness) == 32,
    "MrWaterParams has drifted from its frozen 36-byte layout");
static_assert(
    sizeof(MrWaterSample) == 28 &&
        MR_WATER_SAMPLE_V0_SIZE == 28 &&
        offsetof(MrWaterSample, inside) == 4 &&
        offsetof(MrWaterSample, surface_y) == 8 &&
        offsetof(MrWaterSample, depth) == 12 &&
        offsetof(MrWaterSample, normal) == 16,
    "MrWaterSample has drifted from its frozen 28-byte layout");
static_assert(
    MR_WATER_MAX_BODIES == 8u &&
        MR_WATER_MAX_WAVE_HEIGHT == 4.0f &&
        MR_WATER_MAX_FLOW == 50.0f &&
        MR_WATER_MAX_ABSORPTION == 20.0f &&
        MR_WATER_FLAG_WAVES == (1u << 0) &&
        MR_WATER_FLAG_FLOW == (1u << 1) &&
        MR_WATER_FLAG_FOAM == (1u << 2) &&
        MR_WATER_FLAG_REFRACTION == (1u << 3) &&
        MR_WATER_FLAG_REFLECTION == (1u << 4) &&
        MR_WATER_FLAG_RECEIVE_SHADOWS == (1u << 5),
    "MrWater constants drifted");

MR_API MrResult mr_water_create(
    MrRenderer* renderer,
    const MrWaterDesc* desc,
    uint32_t* out_water)
{
    Session* session = nullptr;
    if (!beginGroup("mr_water_create", renderer, desc,
            MR_WATER_DESC_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_water) {
        remember("mr_water_create: out_water is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.sceneReady() || session->renderer.pendingLoad()) {
        remember("mr_water_create: requires a ready scene with no pending load.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    const auto reject = [](const char* message) {
        remember(std::string("mr_water_create: ") + message);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    };
    if (desc->reserved != 0u) {
        return reject("reserved must be zero.");
    }
    if ((desc->flags & ~mr::water::kAllFlags) != 0u) {
        return reject("unknown water flags.");
    }
    const float bounds[4] = { desc->min_x, desc->min_z, desc->max_x, desc->max_z };
    for (float value : bounds) {
        if (!std::isfinite(value)) {
            return reject("XZ bounds must be finite.");
        }
    }
    if (!std::isfinite(desc->level) || !std::isfinite(desc->bed_height) ||
        !std::isfinite(desc->flow_x) || !std::isfinite(desc->flow_z) ||
        !std::isfinite(desc->wave_height) || !std::isfinite(desc->wave_length) ||
        !std::isfinite(desc->wave_speed) || !std::isfinite(desc->absorption) ||
        !std::isfinite(desc->roughness) || !std::isfinite(desc->refraction) ||
        !std::isfinite(desc->foam_width) || !std::isfinite(desc->foam_intensity) ||
        !skyColoursFinite(desc->shallow_color, 3) ||
        !skyColoursFinite(desc->deep_color, 3)) {
        return reject("water descriptor scalars and colours must be finite.");
    }
    if (desc->wave_length < 0.5f || desc->wave_length > 1000.0f) {
        return reject("wave_length must be within [0.5, 1000].");
    }
    if (session->renderer.waterBodyCount() >= mr::water::kMaxBodies) {
        return reject("at most 8 water bodies may exist at once.");
    }
    mr::water::Desc body;
    body.flags = desc->flags;
    body.minX = desc->min_x;
    body.minZ = desc->min_z;
    body.maxX = desc->max_x;
    body.maxZ = desc->max_z;
    body.level = desc->level;
    body.bedHeight = desc->bed_height;
    body.flowX = desc->flow_x;
    body.flowZ = desc->flow_z;
    body.waveHeight = desc->wave_height;
    body.waveLength = desc->wave_length;
    body.waveSpeed = desc->wave_speed;
    body.shallowColor = glm::vec3(
        desc->shallow_color[0], desc->shallow_color[1], desc->shallow_color[2]);
    body.deepColor = glm::vec3(
        desc->deep_color[0], desc->deep_color[1], desc->deep_color[2]);
    body.absorption = desc->absorption;
    body.roughness = desc->roughness;
    body.refraction = desc->refraction;
    body.foamWidth = desc->foam_width;
    body.foamIntensity = desc->foam_intensity;
    body.reserved = desc->reserved;
    std::string error;
    if (!mr::water::validateDesc(body, error)) {
        return reject(error.c_str());
    }
    return applyKnob("mr_water_create", [&] {
        uint32_t created = 0;
        if (!session->renderer.createWater(body, created, error)) {
            throw std::runtime_error(error.empty() ? "water create failed" : error);
        }
        *out_water = created;
    });
}

MR_API MrResult mr_water_destroy(MrRenderer* renderer, uint32_t water)
{
    Session* session = nullptr;
    if (!beginHandle("mr_water_destroy", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!session->renderer.destroyWater(water)) {
        remember("mr_water_destroy: unknown water id.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_water_set_params(
    MrRenderer* renderer,
    uint32_t water,
    const MrWaterParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_water_set_params", renderer, params,
            MR_WATER_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::water::Params body;
    body.visible = params->visible;
    body.level = params->level;
    body.flowX = params->flow_x;
    body.flowZ = params->flow_z;
    body.waveHeight = params->wave_height;
    body.waveSpeed = params->wave_speed;
    body.foamIntensity = params->foam_intensity;
    body.roughness = params->roughness;
    if (!session->renderer.waterSetParams(water, body)) {
        remember("mr_water_set_params: unknown water id or non-finite parameter.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_water_get_params(
    MrRenderer* renderer,
    uint32_t water,
    MrWaterParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_water_get_params", renderer, params,
            MR_WATER_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::water::Params body;
    if (!session->renderer.waterGetParams(water, body)) {
        remember("mr_water_get_params: unknown water id.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    params->visible = body.visible;
    params->level = body.level;
    params->flow_x = body.flowX;
    params->flow_z = body.flowZ;
    params->wave_height = body.waveHeight;
    params->wave_speed = body.waveSpeed;
    params->foam_intensity = body.foamIntensity;
    params->roughness = body.roughness;
    return MR_OK;
}

MR_API MrResult mr_water_sample(
    MrRenderer* renderer,
    uint32_t water,
    float x,
    float z,
    MrWaterSample* sample)
{
    Session* session = nullptr;
    if (!beginGroup("mr_water_sample", renderer, sample,
            MR_WATER_SAMPLE_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!std::isfinite(x) || !std::isfinite(z)) {
        remember("mr_water_sample: x and z must be finite.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::water::Sample value;
    if (!session->renderer.waterSample(water, x, z, value)) {
        remember("mr_water_sample: unknown water id.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    sample->inside = value.inside;
    sample->surface_y = value.surfaceY;
    sample->depth = value.depth;
    sample->normal[0] = value.normal.x;
    sample->normal[1] = value.normal.y;
    sample->normal[2] = value.normal.z;
    return MR_OK;
}

// ---- M24: TAA motion vectors, animation layers and clip events -----------

MR_API MrResult mr_set_taa_params(
    MrRenderer* renderer,
    const MrTaaParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_set_taa_params", renderer, params,
            MR_TAA_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.setTaaParams(
            params->history_weight, params->sharpening, error)) {
        const bool unavailable = error.find("require TAA") != std::string::npos;
        remember(std::string("mr_set_taa_params: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return unavailable ? MR_ERR_UNAVAILABLE : MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_get_taa_params(
    MrRenderer* renderer,
    MrTaaParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_get_taa_params", renderer, params,
            MR_TAA_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    float historyWeight = 0.0f;
    float sharpening = 0.0f;
    if (!session->renderer.getTaaParams(historyWeight, sharpening)) {
        remember("mr_get_taa_params: TAA is not enabled.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_UNAVAILABLE;
    }
    params->history_weight = historyWeight;
    params->sharpening = sharpening;
    return MR_OK;
}

MR_API MrResult mr_entity_clip_layer_set(
    MrRenderer* renderer,
    uint32_t entity,
    const MrEntityClipLayerParams* params)
{
    Session* session = nullptr;
    if (!beginGroup("mr_entity_clip_layer_set", renderer, params,
            MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::animation::LayerParams body;
    body.layer = params->layer;
    body.clip = params->clip_index;
    body.flags = params->flags;
    body.time = params->time;
    body.speed = params->speed;
    body.weight = params->weight;
    std::string error;
    if (!session->renderer.setEntityClipLayer(entity, body, error)) {
        remember(std::string("mr_entity_clip_layer_set: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_entity_clip_layer_clear(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t layer)
{
    Session* session = nullptr;
    if (!beginHandle("mr_entity_clip_layer_clear", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.clearEntityClipLayer(entity, layer, error)) {
        remember(std::string("mr_entity_clip_layer_clear: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_entity_clip_crossfade(
    MrRenderer* renderer,
    uint32_t entity,
    uint32_t clip_index,
    const MrPlaybackParams* playback,
    float duration_seconds)
{
    Session* session = nullptr;
    if (!beginGroup("mr_entity_clip_crossfade", renderer, playback,
            MR_PLAYBACK_PARAMS_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::uint32_t flags = playback->loop ? mr::animation::kFlagLoop : 0u;
    if (playback->paused) {
        flags |= mr::animation::kFlagPaused;
    }
    std::string error;
    if (!session->renderer.crossfadeEntityClip(entity, clip_index, flags,
            playback->time, playback->speed, duration_seconds, error)) {
        remember(std::string("mr_entity_clip_crossfade: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_clip_event_add(
    MrRenderer* renderer,
    const MrClipEventDesc* desc,
    uint32_t* out_event)
{
    Session* session = nullptr;
    if (!beginGroup("mr_clip_event_add", renderer, desc,
            MR_CLIP_EVENT_DESC_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_event) {
        remember("mr_clip_event_add: out_event is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::animation::EventDesc body;
    body.clip = desc->clip_index;
    body.event_id = desc->event_id;
    body.time = desc->time_seconds;
    std::string error;
    if (!session->renderer.addClipEvent(body, error)) {
        remember(std::string("mr_clip_event_add: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    *out_event = static_cast<std::uint32_t>(session->renderer.clipEventCount() - 1u);
    return MR_OK;
}

MR_API MrResult mr_entity_clip_poll_events(
    MrRenderer* renderer,
    uint32_t entity,
    MrClipEventTrigger* out_events,
    uint32_t capacity,
    uint32_t* out_count)
{
    Session* session = nullptr;
    if (!beginQuery("mr_entity_clip_poll_events", renderer, out_count,
            session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (capacity > 0u && !out_events) {
        remember("mr_entity_clip_poll_events: out_events is null with non-zero capacity.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::vector<mr::animation::EventTrigger> body(capacity);
    std::uint32_t count = 0;
    session->renderer.pollClipEvents(entity,
        capacity > 0u ? body.data() : nullptr, capacity, count);
    for (std::uint32_t index = 0; index < count; ++index) {
        out_events[index].size = static_cast<std::uint32_t>(sizeof(MrClipEventTrigger));
        out_events[index].clip_index = body[index].clip;
        out_events[index].event_id = body[index].event_id;
        out_events[index].layer = body[index].layer;
        out_events[index].clip_time = body[index].clip_time;
    }
    *out_count = count;
    return MR_OK;
}

// ---- M25: instance groups, HZB culling, structural edits -----------------

MR_API MrResult mr_instance_group_create(
    MrRenderer* renderer,
    const MrInstanceGroupDesc* desc,
    uint32_t* out_group)
{
    Session* session = nullptr;
    if (!beginGroup("mr_instance_group_create", renderer, desc,
            MR_INSTANCE_GROUP_DESC_V0_SIZE, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    if (!out_group) {
        remember("mr_instance_group_create: out_group is null.");
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    mr::instances::GroupDesc body;
    body.prototype = desc->prototype_entity;
    body.maxInstances = desc->max_instances;
    body.flags = desc->flags;
    std::string error;
    if (!session->renderer.createInstanceGroup(body, *out_group, error)) {
        const bool unavailable = error.find("no own static primitives") !=
            std::string::npos;
        remember(std::string("mr_instance_group_create: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return unavailable ? MR_ERR_UNAVAILABLE : MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_instance_group_destroy(
    MrRenderer* renderer,
    uint32_t group)
{
    Session* session = nullptr;
    if (!beginHandle("mr_instance_group_destroy", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.destroyInstanceGroup(group, error)) {
        remember(std::string("mr_instance_group_destroy: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_instance_group_set_transforms(
    MrRenderer* renderer,
    uint32_t group,
    const MrInstanceTransform* instances,
    uint32_t count)
{
    Session* session = nullptr;
    if (!beginHandle("mr_instance_group_set_transforms", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::vector<mr::instances::Transform> body;
    body.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        const MrInstanceTransform& item = instances[index];
        mr::instances::Transform value;
        value.translation = glm::vec3(
            item.translation[0], item.translation[1], item.translation[2]);
        value.rotation = glm::quat(
            item.rotation[3], item.rotation[0], item.rotation[1], item.rotation[2]);
        value.scale = glm::vec3(item.scale[0], item.scale[1], item.scale[2]);
        value.color = glm::vec4(
            item.color[0], item.color[1], item.color[2], item.color[3]);
        body.push_back(value);
    }
    std::string error;
    if (!session->renderer.setInstanceGroupTransforms(group,
            count > 0u ? body.data() : nullptr, count, error)) {
        remember(std::string("mr_instance_group_set_transforms: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_instance_group_update_transforms(
    MrRenderer* renderer,
    uint32_t group,
    uint32_t first,
    const MrInstanceTransform* instances,
    uint32_t count)
{
    Session* session = nullptr;
    if (!beginHandle("mr_instance_group_update_transforms", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::vector<mr::instances::Transform> body;
    body.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        const MrInstanceTransform& item = instances[index];
        mr::instances::Transform value;
        value.translation = glm::vec3(
            item.translation[0], item.translation[1], item.translation[2]);
        value.rotation = glm::quat(
            item.rotation[3], item.rotation[0], item.rotation[1], item.rotation[2]);
        value.scale = glm::vec3(item.scale[0], item.scale[1], item.scale[2]);
        value.color = glm::vec4(
            item.color[0], item.color[1], item.color[2], item.color[3]);
        body.push_back(value);
    }
    std::string error;
    if (!session->renderer.updateInstanceGroupTransforms(group, first,
            count > 0u ? body.data() : nullptr, count, error)) {
        remember(std::string("mr_instance_group_update_transforms: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

MR_API MrResult mr_instance_group_set_visible(
    MrRenderer* renderer,
    uint32_t group,
    uint32_t visible)
{
    Session* session = nullptr;
    if (!beginHandle("mr_instance_group_set_visible", renderer, session)) {
        return MR_ERR_INVALID_ARGUMENT;
    }
    std::string error;
    if (!session->renderer.setInstanceGroupVisible(group, visible != 0u, error)) {
        remember(std::string("mr_instance_group_set_visible: ") + error);
        mr::logError("%s", g_lastError.c_str());
        return MR_ERR_INVALID_ARGUMENT;
    }
    return MR_OK;
}

}
