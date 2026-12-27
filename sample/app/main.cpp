#include "core/failure.h"
#include "core/incident.h"
#include "core/log.h"
#include "asset/merge.h"
#include "gpu/device.h"
#include "gpu/ledger.h"
#include "gpu/upload_probe.h"
#include "platform/window.h"
#include "render/cluster.h"
#include "render/cull.h"
#include "render/mip.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
    int shadowCascades = 1;
    float cascadeLambda = 0.5f;
    float cascadeDistance = 0.0f;
    float cascadeBlend = 0.0f;
    bool ibl = true;
    bool instancing = true;
    bool oit = true;
    bool materialTier = false;
    bool screenAo = false;
    float aoIntensity = 1.0f;
    float aoRadius = 0.5f;
    bool transmission = true;
    bool skinning = true;
    bool morph = true;
    int msaa = 4;
    bool gltfLights = true;
    float lightScale = 1.0f;
    bool animation = true;
    std::string animationSelection;
    float animationTime = 0.0f;
    float animationSpeed = 1.0f;
    bool animationPaused = false;
    bool animationLoop = true;
    bool asyncLoad = true;
    bool gpuMip = true;
    bool ktx2 = true;
    bool draco = true;
    std::string variant;
    bool registry = true;
    int registryCapacity = 3;
    int registryGpuMib = 256;
    bool bloom = true;
    float bloomThreshold = 1.0f;
    float bloomIntensity = 0.10f;
    bool fxaa = true;
    // M16-01: opt-in temporal anti-aliasing. Requires --msaa 1; refused below.
    bool taa = false;
    float taaHistory = 0.9f;
    float taaSharpen = 0.0f;
    bool occlusionCulling = false;
    bool lod = true;
    int lodMaxLevel = 3;
    bool lodDebug = false;
    mr::DebugView debugView = mr::DebugView::None;
    // M23 fog, weather and precipitation knobs. All zero by default so the
    // historical frames stay byte-identical.
    bool fog = false;
    uint32_t fogMode = 0;
    float fogDensity = 0.0f;
    float fogHeightFalloff = 0.0f;
    float fogBaseHeight = 0.0f;
    float fogStart = 0.0f;
    float fogMaxOpacity = 0.0f;
    float fogSunScatter = 0.0f;
    float weatherWindX = 0.0f;
    float weatherWindZ = 0.0f;
    float weatherWetness = 0.0f;
    float weatherSnowCover = 0.0f;
    float weatherRain = 0.0f;
    float weatherSnow = 0.0f;
    // M27 water knobs. Off by default so the historical frames stay untouched.
    bool water = false;
    float waterLevel = 0.0f;
    float waterFlowX = 0.0f;
    float waterFlowZ = 1.0f;
    float waterWaveHeight = 0.25f;
    bool cullProbe = false;
    bool clusterProbe = false;
    mr::cluster::ForwardPlusMode forwardPlus = mr::cluster::ForwardPlusMode::Auto;
    int loadBudgetKib = 8192;
    int loadTimeSliceMs = 4;
    bool mipProbe = false;
    bool leakProbe = false;
    bool uploadProbe = false;
    bool passTimings = false;
    // Presented-frame index paired with the model to queue at that point, as
    // written by --load-during; kept in command-line order.
    std::vector<std::pair<int, std::string>> loadDuring;
    // Presented-frame index paired with the BMP to write at that point, as
    // written by --capture-at. Unlike --screenshot the run keeps going, and a
    // capture waits until the scene has settled, so a swap can be photographed.
    std::vector<std::pair<int, std::string>> captureAt;
    std::optional<std::string> screenshotPath;
    // Log mirror for the stability gate and for field reports: every line also
    // goes to this file with a timestamp and a level tag. stderr keeps its
    // existing shape, and an empty path installs nothing at all.
    std::string logFile;
    // Fault injection for the stability gate: replaces the message of an
    // existing detection point with synthetic text of the same shape, so each
    // failure class can be walked without a real driver fault. Empty = off.
    std::string injectFailure;
    // Deliberately dies so the gate reads the incident block a real crash
    // leaves. "none" installs nothing.
    std::string incidentArm = "none";
    std::string assetRoot;
    // Repeatable --model: every entry is one merge source, decoded in request
    // order. Empty keeps the built-in showcase default.
    std::vector<std::string> modelPaths;
    bool benchmark = false;
    int benchmarkPoses = 1;
    // Soak heartbeat: every N presented frames log the retirement queue, the
    // draw census and the resident ledger. 0 disables it.
    int heartbeatFrames = 0;
    bool cameraOverride = false;
    float cameraYaw = 35.0f;
    float cameraPitch = -22.0f;
    float cameraZoom = 1.0f;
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
        "  --model FILE         glTF/GLB to load; repeat to merge sources (default: assets/models/pbr_showcase.glb)\n"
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
        "  --shadow-cascades N  directional shadow cascades, 1-4 (default 1 = single map)\n"
        "  --cascade-lambda V   cascade split mix, 0 = uniform, 1 = logarithmic (default 0.5)\n"
        "  --cascade-distance V farthest cascade endpoint in world units, 0 = camera far (default 0)\n"
        "  --cascade-blend V    transition band between cascades, 0-0.5 of the slice span (default 0)\n"
        "  --no-ibl             use the hemispheric ambient approximation instead of IBL\n"
        "  --no-instancing      issue one draw per primitive instead of batching instances\n"
        "  --no-oit             blend transparent draws by object order instead of per fragment\n"
        "  --material-tier      draw map-free and baseColor-only materials on narrow fragment stages\n"
        "  --ssao               shade ambient occlusion from a depth-normal prepass\n"
        "  --no-ssao            skip the prepass and both AO compute stages (default)\n"
        "  --ssao-intensity V   blurred AO lerp weight, 0-1 (default 1)\n"
        "  --ssao-radius V      AO occlusion reach in view units, 0.01-10 (default 0.5)\n"
        "  --no-transmission    draw transmissive and diffuse-transmissive primitives as opaque\n"
        "  --no-skinning        render skinned meshes in bind pose through node transforms\n"
        "  --no-morph           ignore morph targets and draw the base geometry\n"
        "  --msaa N             offscreen MSAA samples: 1, 2, 4 or 8 (default 4)\n"
        "  --no-async-load      decode and upload the model in one blocking step\n"
        "  --no-gpu-mip         filter asset mip levels on the CPU instead of the GPU\n"
        "  --no-ktx2            decode KTX2 textures to RGBA8 instead of BC7\n"
        "  --no-draco           reject KHR_draco_mesh_compression instead of decoding it\n"
        "  --variant NAME|N     select a KHR_materials_variants variant by name or index\n"
        "  --no-asset-registry  drop every loaded scene and re-upload on each request\n"
        "  --registry-capacity N  scenes the registry retains, displayed one included, 1-64 (default 3)\n"
        "  --registry-gpu-mib N   device megabytes all retained scenes may occupy together (default 256)\n"
        "  --no-bloom           disable the bloom pyramid (default on)\n"
        "  --bloom-threshold V  bloom soft-knee threshold on exposure-scaled HDR, 0-100 (default 1.0)\n"
        "  --bloom-intensity V  bloom contribution scale in the composite, 0-10 (default 0.10)\n"
        "  --no-fxaa            skip the FXAA pass and write the tonemap result directly\n"
        "  --taa                resolve with 8-phase temporal AA and motion vectors (requires --msaa 1)\n"
        "  --taa-history V      TAA history weight 0-0.98 (default 0.9)\n"
        "  --taa-sharpen V      TAA unsharp strength 0-1 (default 0)\n"
        "  --occlusion-culling V  enable HZB occlusion culling 0-1 (default 0)\n"
        "  --no-lod             draw every MSFT_lod chain at level 0 instead of by coverage\n"
        "  --lod-max-level N    highest LOD level allowed to be chosen, 0-3 (default 3)\n"
        "  --lod-debug          overlay the selected LOD level's bounds as wireframes\n"
        "  --debug-view MODE    startup debug view: none, aabb, frustum, normals, material, ao, fog, water\n"
        "  --fog               enable exponential fog\n"
        "  --fog-density F     fog extinction density (clamped >= 0)\n"
        "  --fog-height-falloff F  height fog falloff (clamped >= 0)\n"
        "  --fog-base-height F     height fog base height\n"
        "  --fog-start F       fog start distance (clamped >= 0)\n"
        "  --fog-max-opacity F fog maximum opacity (0..1)\n"
        "  --fog-sun-scatter F fog sun scatter strength (0..1)\n"
        "  --weather-wind-x F  wind X in m/s\n"
        "  --weather-wind-z F  wind Z in m/s\n"
        "  --weather-wetness F surface wetness (0..1)\n"
        "  --weather-snow-cover F  surface snow cover (0..1)\n"
        "  --weather-rain F    rain intensity (0..1)\n"
        "  --weather-snow F    snow intensity (0..1)\n"
        "  --water             add a runtime water plane over the scene bounds\n"
        "  --water-level F     world Y water level\n"
        "  --water-flow-x F    water flow X in m/s\n"
        "  --water-flow-z F    water flow Z in m/s\n"
        "  --water-wave-height F  wave amplitude in metres (0..4)\n"
        "  --cull-probe         check the GPU cull evaluator against the CPU draw list, then exit\n"
        "  --cluster-probe      build the Forward+ tile lists on the GPU and check them, then exit\n"
        "  --forward-plus       force Forward+ 2D light clustering on\n"
        "  --no-forward-plus    force the pre-M6-01 global 8-light loop\n"
        "  --mip-probe          compare GPU mip generation with the CPU reference, then exit\n"
        "  --leak-probe         drop one 4 KiB buffer on purpose to exercise the resource ledger, then exit\n"
        "  --upload-probe       submit a batch of buffer/texture uploads, verify them byte-for-byte, then exit\n"
        "  --load-budget KiB    background upload budget per frame, 64-100000 (default 8192)\n"
        "  --load-slice MS      CPU time one frame may spend preparing uploads, 1-500 (default 4)\n"
        "  --load-during FRAME=MODEL  queue MODEL after FRAME presented frames; empty MODEL re-queues every --model (repeatable)\n"
        "  --capture-at FRAME=FILE    write a BMP after FRAME presented frames, keep running (repeatable)\n"
        "  --no-gltf-lights     ignore KHR_lights_punctual and keep the built-in sun\n"
        "  --light-scale V      scale imported light intensities (default 1.0)\n"
        "  --no-animation       ignore glTF animations and keep the static default pose\n"
        "  --animation NAME|N   select an animation clip by name or index (default: 0)\n"
        "  --animation-time S   initial animation time in seconds (default 0)\n"
        "  --animation-speed K  playback speed, 0-10 (default 1; 0 behaves like pause)\n"
        "  --animation-paused   start paused at the initial time\n"
        "  --no-animation-loop  stop at the end instead of wrapping\n"
        "  --width N            window width in pixels (default 1280)\n"
        "  --height N           window height in pixels (default 720)\n"
        "  --novsync            disable vertical sync\n"
        "  --hidden             create the window hidden\n"
        "  --frames N           render N frames, then exit (0 = unlimited)\n"
        "  --benchmark          measure CPU/GPU frame time and draw stats (600 frames)\n"
        "  --benchmark-poses N  sweep N deterministic orbit poses in one process (default 1)\n"
        "  --pass-timings       sample per-pass CPU time and print mean/median/max at exit\n"
        "  --heartbeat N        log a soak heartbeat every N presented frames\n"
        "  --camera-yaw DEG     override the orbit yaw applied by automatic framing\n"
        "  --camera-pitch DEG   override the orbit pitch (default -22)\n"
        "  --camera-zoom K      scale the framed orbit distance, 0.1-10 (default 1)\n"
        "  --screenshot FILE    render one offscreen frame to a BMP file, then exit\n"
        "  --log-file FILE      mirror every log line into FILE (append, timestamped)\n"
        "  --inject-failure STAGE  fail STAGE once on the frame after the first: acquire, submit, fence, swapchain, nulltexture\n"
        "  --incident-arm KIND  write an incident block and abort: terminate, access (default none)\n"
        "  --asset-root DIR     directory containing assets/ (default: executable directory)\n"
        "  --driver NAME        SDL_GPU driver, e.g. direct3d12 or vulkan\n"
        "  --gpu-debug          force the GPU debug/validation layer\n"
        "  --no-gpu-debug       disable the GPU debug/validation layer\n"
        "  --help               show this help\n"
        "\n"
        "Keys: Esc quit (or release the mouse), F11 fullscreen, F12 screenshot, F3 reload, C camera mode.\n"
        "Exposure: [ / ] divide/multiply by 1.1 (clamped 0.01-100).\n"
        "Animation: Space pause/resume, Left/Right seek 0.5 s, R restart, L toggle loop.\n"
        "Orbit: left-drag rotate, right/middle-drag pan, wheel zoom.\n"
        "Fly: right-drag capture the mouse, WASD move, Q/E down/up, Shift/Ctrl speed, wheel speed.\n");
}

bool parseInteger(const char* text, int& value, int minimum = 1, int maximum = 100000)
{
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (!end || *end != '\0' || parsed < minimum || parsed > maximum) {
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
            argument == "--scene" || argument == "--benchmark-poses" ||
            argument == "--heartbeat") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for %.*s", static_cast<int>(argument.size()), argument.data());
                return false;
            }
            int value = 0;
            const int minimum = argument == "--scene" ? -1
                : (argument == "--frames" ? 0 : 1);
            // The 10-minute soak runs longer than 100k frames at ~256 FPS; every
            // other integer option keeps the original bound.
            const int maximum = argument == "--frames" ? 10000000 : 100000;
            if (!parseInteger(argv[++index], value, minimum, maximum)) {
                mr::logError("Invalid integer for %.*s", static_cast<int>(argument.size()), argument.data());
                return false;
            }
            if (argument == "--width") {
                options.width = value;
            } else if (argument == "--height") {
                options.height = value;
            } else if (argument == "--scene") {
                options.sceneIndex = value;
            } else if (argument == "--benchmark-poses") {
                options.benchmarkPoses = value;
            } else if (argument == "--heartbeat") {
                options.heartbeatFrames = value;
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
        } else if (argument == "--shadow-cascades") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --shadow-cascades");
                return false;
            }
            int value = 0;
            if (!parseInteger(argv[++index], value, 1, 4)) {
                mr::logError("Shadow cascade count must be between 1 and 4.");
                return false;
            }
            options.shadowCascades = value;
        } else if (argument == "--cascade-lambda") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --cascade-lambda");
                return false;
            }
            if (!parseFloat(argv[++index], options.cascadeLambda, 0.0f, 1.0f)) {
                mr::logError("Cascade lambda must be between 0 and 1.");
                return false;
            }
        } else if (argument == "--cascade-distance") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --cascade-distance");
                return false;
            }
            if (!parseFloat(argv[++index], options.cascadeDistance, 0.0f, 100000.0f)) {
                mr::logError("Cascade max distance must be between 0 and 100000.");
                return false;
            }
        } else if (argument == "--cascade-blend") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --cascade-blend");
                return false;
            }
            if (!parseFloat(argv[++index], options.cascadeBlend, 0.0f, 0.5f)) {
                mr::logError("Cascade blend must be between 0 and 0.5.");
                return false;
            }
        } else if (argument == "--no-ibl") {
            options.ibl = false;
        } else if (argument == "--no-instancing") {
            options.instancing = false;
        } else if (argument == "--no-oit") {
            options.oit = false;
        } else if (argument == "--material-tier") {
            options.materialTier = true;
        } else if (argument == "--ssao") {
            options.screenAo = true;
        } else if (argument == "--no-ssao") {
            options.screenAo = false;
        } else if (argument == "--ssao-intensity") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --ssao-intensity");
                return false;
            }
            if (!parseFloat(argv[++index], options.aoIntensity, 0.0f, 1.0f)) {
                mr::logError("AO intensity must be between 0 and 1.");
                return false;
            }
        } else if (argument == "--ssao-radius") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --ssao-radius");
                return false;
            }
            if (!parseFloat(argv[++index], options.aoRadius, 0.01f, 10.0f)) {
                mr::logError("AO radius must be between 0.01 and 10.");
                return false;
            }
        } else if (argument == "--no-transmission") {
            options.transmission = false;
        } else if (argument == "--no-skinning") {
            options.skinning = false;
        } else if (argument == "--no-morph") {
            options.morph = false;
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
        } else if (argument == "--no-animation") {
            options.animation = false;
        } else if (argument == "--animation") {
            if (index + 1 >= argc) {
                mr::logError("Missing name or index for --animation");
                return false;
            }
            options.animationSelection = argv[++index];
        } else if (argument == "--animation-time") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --animation-time");
                return false;
            }
            if (!parseFloat(argv[++index], options.animationTime, 0.0f, 100000.0f)) {
                mr::logError("Animation time must be between 0 and 100000 seconds.");
                return false;
            }
        } else if (argument == "--animation-speed") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --animation-speed");
                return false;
            }
            if (!parseFloat(argv[++index], options.animationSpeed, 0.0f, 10.0f)) {
                mr::logError("Animation speed must be between 0 and 10.");
                return false;
            }
        } else if (argument == "--animation-paused") {
            options.animationPaused = true;
        } else if (argument == "--no-animation-loop") {
            options.animationLoop = false;
        } else if (argument == "--no-async-load") {
            options.asyncLoad = false;
        } else if (argument == "--no-gpu-mip") {
            options.gpuMip = false;
        } else if (argument == "--no-ktx2") {
            options.ktx2 = false;
        } else if (argument == "--no-draco") {
            options.draco = false;
        } else if (argument == "--variant") {
            if (index + 1 >= argc) {
                mr::logError("Missing name or index for --variant");
                return false;
            }
            options.variant = argv[++index];
        } else if (argument == "--no-asset-registry") {
            options.registry = false;
        } else if (argument == "--registry-capacity") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --registry-capacity");
                return false;
            }
            if (!parseInteger(argv[++index], options.registryCapacity, 1, 64)) {
                mr::logError("Registry capacity must be 1-64.");
                return false;
            }
        } else if (argument == "--registry-gpu-mib") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --registry-gpu-mib");
                return false;
            }
            if (!parseInteger(argv[++index], options.registryGpuMib, 0, 65536)) {
                mr::logError("Registry GPU budget must be 0-65536 MiB.");
                return false;
            }
        } else if (argument == "--no-bloom") {
            options.bloom = false;
        } else if (argument == "--no-fxaa") {
            options.fxaa = false;
        } else if (argument == "--taa") {
            options.taa = true;
        } else if (argument == "--taa-history" || argument == "--taa-sharpen" ||
            argument == "--occlusion-culling") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for %s", argument);
                return false;
            }
            float value = 0.0f;
            float low = 0.0f;
            float high = 1.0f;
            if (argument == "--taa-history") {
                high = 0.98f;
            } else if (argument == "--occlusion-culling") {
                high = 1.0f;
            }
            if (!parseFloat(argv[++index], value, low, high)) {
                mr::logError("Value for %s is outside %.3f..%.3f.", argument, low, high);
                return false;
            }
            if (argument == "--taa-history") {
                options.taaHistory = value;
                options.taa = true;
            } else if (argument == "--taa-sharpen") {
                options.taaSharpen = value;
                options.taa = true;
            } else {
                options.occlusionCulling = value > 0.5f;
            }
        } else if (argument == "--no-lod") {
            options.lod = false;
        } else if (argument == "--lod-max-level") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --lod-max-level");
                return false;
            }
            if (!parseInteger(argv[++index], options.lodMaxLevel, 0)) {
                mr::logError("LOD max level must be an integer.");
                return false;
            }
            if (options.lodMaxLevel > 3) {
                mr::logError("LOD max level must be 0-3; the level cap is 4.");
                return false;
            }
        } else if (argument == "--lod-debug") {
            options.lodDebug = true;
        } else if (argument == "--debug-view") {
            if (index + 1 >= argc) {
                mr::logError("Missing mode for --debug-view");
                return false;
            }
            if (!mr::parseDebugView(argv[++index], options.debugView)) {
                mr::logError(
                    "Debug view must be one of none, aabb, frustum, normals, material, ao, fog, water.");
                return false;
            }
        } else if (argument == "--fog") {
            options.fog = true;
        } else if (argument == "--fog-density" ||
            argument == "--fog-height-falloff" || argument == "--fog-base-height" ||
            argument == "--fog-start" || argument == "--fog-max-opacity" ||
            argument == "--fog-sun-scatter" || argument == "--weather-wind-x" ||
            argument == "--weather-wind-z" || argument == "--weather-wetness" ||
            argument == "--weather-snow-cover" || argument == "--weather-rain" ||
            argument == "--weather-snow") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for %s", argument);
                return false;
            }
            float value = 0.0f;
            float low = 0.0f;
            float high = 1000.0f;
            if (argument == "--fog-base-height") {
                low = -10000.0f;
            } else if (argument == "--fog-start") {
                high = 100000.0f;
            } else if (argument == "--fog-max-opacity" ||
                argument == "--fog-sun-scatter" || argument == "--weather-wetness" ||
                argument == "--weather-snow-cover" || argument == "--weather-rain" ||
                argument == "--weather-snow") {
                high = 1.0f;
            } else if (argument == "--weather-wind-x" || argument == "--weather-wind-z") {
                low = -1000.0f;
                high = 1000.0f;
            }
            if (!parseFloat(argv[++index], value, low, high)) {
                mr::logError("Value for %s is outside %.3f..%.3f.", argument, low, high);
                return false;
            }
            if (argument == "--fog-density") {
                options.fogDensity = value;
                options.fog = true;
            } else if (argument == "--fog-height-falloff") {
                options.fogHeightFalloff = value;
                options.fog = true;
            } else if (argument == "--fog-base-height") {
                options.fogBaseHeight = value;
                options.fog = true;
            } else if (argument == "--fog-start") {
                options.fogStart = value;
                options.fog = true;
            } else if (argument == "--fog-max-opacity") {
                options.fogMaxOpacity = value;
                options.fog = true;
            } else if (argument == "--fog-sun-scatter") {
                options.fogSunScatter = value;
                options.fog = true;
            } else if (argument == "--weather-wind-x") {
                options.weatherWindX = value;
            } else if (argument == "--weather-wind-z") {
                options.weatherWindZ = value;
            } else if (argument == "--weather-wetness") {
                options.weatherWetness = value;
            } else if (argument == "--weather-snow-cover") {
                options.weatherSnowCover = value;
            } else if (argument == "--weather-rain") {
                options.weatherRain = value;
            } else {
                options.weatherSnow = value;
            }
        } else if (argument == "--water") {
            options.water = true;
        } else if (argument == "--water-level" || argument == "--water-flow-x" ||
            argument == "--water-flow-z" || argument == "--water-wave-height") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for %s", argument);
                return false;
            }
            float value = 0.0f;
            float low = -1000.0f;
            float high = 1000.0f;
            if (argument == "--water-wave-height") {
                low = 0.0f;
                high = 4.0f;
            }
            if (!parseFloat(argv[++index], value, low, high)) {
                mr::logError("Value for %s is outside %.3f..%.3f.", argument, low, high);
                return false;
            }
            if (argument == "--water-level") {
                options.waterLevel = value;
            } else if (argument == "--water-flow-x") {
                options.waterFlowX = value;
            } else if (argument == "--water-flow-z") {
                options.waterFlowZ = value;
            } else {
                options.waterWaveHeight = value;
            }
            options.water = true;
        } else if (argument == "--cull-probe") {
            options.cullProbe = true;
        } else if (argument == "--cluster-probe") {
            options.clusterProbe = true;
        } else if (argument == "--forward-plus") {
            options.forwardPlus = mr::cluster::ForwardPlusMode::On;
        } else if (argument == "--no-forward-plus") {
            options.forwardPlus = mr::cluster::ForwardPlusMode::Off;
        } else if (argument == "--bloom-threshold") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --bloom-threshold");
                return false;
            }
            if (!parseFloat(argv[++index], options.bloomThreshold, 0.0f, 100.0f)) {
                mr::logError("Bloom threshold must be between 0 and 100.");
                return false;
            }
        } else if (argument == "--bloom-intensity") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --bloom-intensity");
                return false;
            }
            if (!parseFloat(argv[++index], options.bloomIntensity, 0.0f, 10.0f)) {
                mr::logError("Bloom intensity must be between 0 and 10.");
                return false;
            }
        } else if (argument == "--mip-probe") {
            options.mipProbe = true;
        } else if (argument == "--leak-probe") {
            options.leakProbe = true;
        } else if (argument == "--upload-probe") {
            options.uploadProbe = true;
        } else if (argument == "--load-budget") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --load-budget");
                return false;
            }
            if (!parseInteger(argv[++index], options.loadBudgetKib, 64)) {
                mr::logError("Load budget must be between 64 and 100000 KiB.");
                return false;
            }
        } else if (argument == "--load-slice") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --load-slice");
                return false;
            }
            if (!parseInteger(argv[++index], options.loadTimeSliceMs, 1) ||
                options.loadTimeSliceMs > 500) {
                mr::logError("Load slice must be between 1 and 500 ms.");
                return false;
            }
        } else if (argument == "--load-during") {
            if (index + 1 >= argc) {
                mr::logError("Missing FRAME=MODEL for --load-during");
                return false;
            }
            const std::string_view spec(argv[++index]);
            const std::size_t separator = spec.find('=');
            int frame = 0;
            if (separator == std::string_view::npos ||
                !parseInteger(
                    std::string(spec.substr(0, separator)).c_str(),
                    frame,
                    1)) {
                mr::logError(
                    "Expected FRAME=MODEL for --load-during, got %.*s",
                    static_cast<int>(spec.size()),
                    spec.data());
                return false;
            }
            options.loadDuring.emplace_back(frame, std::string(spec.substr(separator + 1)));
        } else if (argument == "--capture-at") {
            if (index + 1 >= argc) {
                mr::logError("Missing FRAME=FILE for --capture-at");
                return false;
            }
            const std::string_view spec(argv[++index]);
            const std::size_t separator = spec.find('=');
            int frame = 0;
            if (separator == std::string_view::npos ||
                separator + 1 >= spec.size() ||
                !parseInteger(
                    std::string(spec.substr(0, separator)).c_str(),
                    frame,
                    1)) {
                mr::logError(
                    "Expected FRAME=FILE for --capture-at, got %.*s",
                    static_cast<int>(spec.size()),
                    spec.data());
                return false;
            }
            options.captureAt.emplace_back(frame, std::string(spec.substr(separator + 1)));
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
        } else if (argument == "--camera-yaw") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --camera-yaw");
                return false;
            }
            if (!parseFloat(argv[++index], options.cameraYaw, -360.0f, 360.0f)) {
                mr::logError("Camera yaw must be between -360 and 360 degrees.");
                return false;
            }
            options.cameraOverride = true;
        } else if (argument == "--camera-pitch") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --camera-pitch");
                return false;
            }
            if (!parseFloat(argv[++index], options.cameraPitch, -89.0f, 89.0f)) {
                mr::logError("Camera pitch must be between -89 and 89 degrees.");
                return false;
            }
            options.cameraOverride = true;
        } else if (argument == "--camera-zoom") {
            if (index + 1 >= argc) {
                mr::logError("Missing value for --camera-zoom");
                return false;
            }
            if (!parseFloat(argv[++index], options.cameraZoom, 0.1f, 10.0f)) {
                mr::logError("Camera zoom must be between 0.1 and 10.");
                return false;
            }
            options.cameraOverride = true;
        } else if (argument == "--benchmark") {
            options.benchmark = true;
        } else if (argument == "--pass-timings") {
            options.passTimings = true;
        } else if (argument == "--screenshot") {
            if (index + 1 >= argc) {
                mr::logError("Missing path for --screenshot");
                return false;
            }
            options.screenshotPath = argv[++index];
        } else if (argument == "--log-file") {
            if (index + 1 >= argc) {
                mr::logError("Missing path for --log-file");
                return false;
            }
            options.logFile = argv[++index];
        } else if (argument == "--inject-failure") {
            if (index + 1 >= argc) {
                mr::logError("Missing stage for --inject-failure");
                return false;
            }
            options.injectFailure = argv[++index];
        } else if (argument == "--incident-arm") {
            if (index + 1 >= argc) {
                mr::logError("Missing kind for --incident-arm");
                return false;
            }
            options.incidentArm = argv[++index];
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
            options.modelPaths.push_back(argv[++index]);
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

    if (options.fog) {
        // --fog is the exponential mode switch; any --fog-* parameter enables
        // fog with a visible default cap unless one was given explicitly.
        if (options.fogMode == 0u) {
            options.fogMode = 1u;
        }
        if (options.fogMaxOpacity == 0.0f && options.fogDensity > 0.0f) {
            options.fogMaxOpacity = 1.0f;
        }
    }
    if (!options.animation && !options.animationSelection.empty()) {
        mr::logError("--animation cannot be combined with --no-animation.");
        return false;
    }
    if (!options.asyncLoad && options.modelPaths.size() > 1) {
        // The synchronous path decodes one file inline; merging lives in the
        // loader worker, so this combination is refused before a device exists.
        mr::logError("--no-async-load cannot be combined with more than one --model.");
        return false;
    }
    if (options.taa && options.msaa > 1) {
        // The resolve reprojects through the depth buffer; MSAA has no
        // single-sample depth to sample. Refused up front instead of silently
        // turning one of the two off.
        mr::logError("--taa requires --msaa 1: the resolve reprojects through the "
            "single-sample depth buffer.");
        return false;
    }
    if (!options.asyncLoad && !options.loadDuring.empty()) {
        mr::logWarn("--load-during is ignored with --no-async-load.");
        options.loadDuring.clear();
    }
    if (options.screenshotPath && !options.loadDuring.empty()) {
        // A capture has to describe one deterministic scene, and a scheduled
        // swap would make the file depend on frame timing instead.
        mr::logWarn("--load-during is ignored with --screenshot.");
        options.loadDuring.clear();
    }
    if (options.screenshotPath) {
        // Offscreen captures default to the initial pose so repeated runs match.
        options.animationPaused = true;
    }
    if (options.screenshotPath && !options.captureAt.empty()) {
        // --screenshot stops the run at the first ready frame, so a scheduled
        // capture would never be reached.
        mr::logWarn("--capture-at is ignored with --screenshot.");
        options.captureAt.clear();
    }
    if (!options.captureAt.empty()) {
        // Captures fire in the order listed, so sort them by frame instead of
        // letting an out-of-order spec snap back onto an earlier frame.
        std::stable_sort(
            options.captureAt.begin(),
            options.captureAt.end(),
            [](const std::pair<int, std::string>& left,
                const std::pair<int, std::string>& right) {
                return left.first < right.first;
            });
    }

    if (!options.injectFailure.empty()) {
        const bool known = std::any_of(
            std::begin(mr::kInjectedFailures),
            std::end(mr::kInjectedFailures),
            [&options](const mr::InjectedFailureInfo& injected) {
                return options.injectFailure == injected.stage;
            });
        if (!known) {
            mr::logError(
                "Unknown --inject-failure stage: %s (expected acquire, submit, fence, swapchain or nulltexture).",
                options.injectFailure.c_str());
            return false;
        }
    }
    if (options.incidentArm != "none" && options.incidentArm != "terminate"
        && options.incidentArm != "access") {
        mr::logError(
            "Unknown --incident-arm kind: %s (expected none, terminate or access).",
            options.incidentArm.c_str());
        return false;
    }

    if (options.shadowMapDebug && options.debugView != mr::DebugView::None) {
        mr::logWarn("--debug-view %s is ignored with --shadow-map-debug.",
            mr::debugViewName(options.debugView));
        options.debugView = mr::DebugView::None;
    }
    if (options.shadowDebug && mr::debugShading(options.debugView)) {
        mr::logWarn("--shadow-debug is ignored with --debug-view %s.",
            mr::debugViewName(options.debugView));
        options.shadowDebug = false;
    }
    // The AO view is an override inside the AO twin stages: without --ssao the
    // bound fragment stage never reads the visibility buffer, so the view would
    // silently fall back to the base colour. Reset instead of misleading.
    if (options.debugView == mr::DebugView::Ao && !options.screenAo) {
        mr::logWarn("--debug-view ao is ignored without --ssao.");
        options.debugView = mr::DebugView::None;
    }
    // Narrow tiers have no AO twin; the renderer pins every opaque batch back to
    // the twelve-map stage while the pass is on.
    if (options.screenAo && options.materialTier) {
        mr::logWarn("--material-tier is ignored with --ssao; "
            "the AO fragment stages exist only for the twelve-map tier.");
        options.materialTier = false;
    }

    if (options.benchmark) {
        if (options.screenshotPath) {
            mr::logWarn("--benchmark is ignored with --screenshot.");
            options.benchmark = false;
        } else {
            if (options.frames == 0) {
                options.frames = 600;
            }
            if (options.vsync) {
                mr::logWarn("Benchmark with vsync enabled measures present throttling; use --novsync.");
            }
        }
    }
    return true;
}

struct TimingSummary
{
    double mean = 0.0;
    double median = 0.0;
    double p95 = 0.0;
    double max = 0.0;
};

TimingSummary summarizeTiming(std::vector<double> samples)
{
    TimingSummary summary;
    if (samples.empty()) {
        return summary;
    }
    std::sort(samples.begin(), samples.end());
    double total = 0.0;
    for (double value : samples) {
        total += value;
    }
    summary.mean = total / static_cast<double>(samples.size());
    summary.median = samples[samples.size() / 2];
    const std::size_t p95Index = std::min(
        samples.size() - 1,
        static_cast<std::size_t>(static_cast<double>(samples.size()) * 0.95));
    summary.p95 = samples[p95Index];
    summary.max = samples.back();
    return summary;
}

// One grep-able line for every GPU or driver failure the run records. The class
// comes from the error text we already collect, so no call site needs a new
// probe; the policy name is what the run does next, which for every terminal
// class here is the same thing it did before M4-07: stop and exit 1.
// The incident block that follows a terminal verdict is written by the caller,
// because only a caller knows whether a device and a frame loop exist yet.
void logFailureVerdict(const std::string& message)
{
    char verdict[128];
    const mr::FailureClass value = mr::classifyFailure(message);
    mr::formatFailureVerdict(
        verdict,
        sizeof(verdict),
        value,
        mr::detectStage(message));
    mr::logError("%s", verdict);
}

// The incident block only carries a gpu/ledger pair once a device exists, so
// the startup failures above stop at the verdict line and the two in-loop sites
// use this one.
void writeTerminalIncident(
    const std::string& message,
    int presentedFrames,
    int skippedFrames)
{
    if (mr::isTerminalFailure(mr::classifyFailure(message))) {
        mr::writeGpuFailureIncident(message.c_str(), presentedFrames, skippedFrames);
    }
}

// The ledger line the incident block asks for. Kept as a free function with a
// file-scope device pointer because a handler cannot capture anything.
mr::gpu::Device* gIncidentDevice = nullptr;

bool writeIncidentLedgerLine(char* buffer, std::size_t capacity)
{
    return gIncidentDevice
        && mr::gpu::tryFormatResourceLedgerLine(
            gIncidentDevice->handle(),
            buffer,
            capacity);
}

// Driver name plus the four device property strings, cached once the device
// exists: a handler that asked SDL for them would take its locks.
void publishIncidentGpuText(const mr::gpu::Device& device)
{
    const SDL_PropertiesID properties = SDL_GetGPUDeviceProperties(device.handle());
    const char* fallback = "unavailable";
    const char* driver = SDL_GetGPUDeviceDriver(device.handle());
    char text[448] = {};
    (void)std::snprintf(
        text,
        sizeof(text),
        "%s | %s | %s | %s | %s",
        driver ? driver : fallback,
        properties ? SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_NAME_STRING, fallback) : fallback,
        properties ? SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, fallback) : fallback,
        properties ? SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, fallback) : fallback,
        properties ? SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING, fallback) : fallback);
    mr::setIncidentGpuText(text);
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

    // Arming the handlers is the first thing after SDL owns the file layer: a
    // failure in window or device creation has to leave the same block a real
    // crash would. Test binaries never call this, so their stderr is unchanged.
    mr::installIncidentHandlers(argc, argv);

    // Opened only once SDL owns the file layer, and before the first banner
    // line, so a session log always starts with the configuration it ran.
    if (!options.logFile.empty()) {
        std::string logError;
        if (!mr::openLogFile(options.logFile.c_str(), argc, argv, logError)) {
            mr::logError("%s", logError.c_str());
            SDL_Quit();
            return 1;
        }
    }

    int exitCode = 0;
    {
        mr::logInfo("mr " MR_VERSION_STRING " | SDL %d.%d.%d (%s)",
            SDL_MAJOR_VERSION,
            SDL_MINOR_VERSION,
            SDL_MICRO_VERSION,
            SDL_GetRevision());
#ifdef NDEBUG
        mr::logInfo("Runtime: Release | assertions off");
#else
        mr::logInfo("Runtime: Debug | assertions on");
#endif

        mr::Window window;
        std::string error;
        mr::WindowConfig windowConfig;
        windowConfig.width = options.width;
        windowConfig.height = options.height;
        windowConfig.hidden = options.hidden;
        windowConfig.title = "mr | SDL3 GPU";
        if (!window.create(windowConfig, error)) {
            mr::logError("Window creation failed: %s", error.c_str());
            mr::closeLogFile(1);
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
            logFailureVerdict(error);
            mr::closeLogFile(1);
            SDL_Quit();
            return 1;
        }
        gIncidentDevice = &device;
        mr::setIncidentLedgerFormatter(writeIncidentLedgerLine);
        publishIncidentGpuText(device);

        const std::string basePath = mr::Window::basePath();
        if (basePath.empty()) {
            mr::logError("Could not determine the executable directory.");
            device.destroy();
            mr::closeLogFile(1);
            SDL_Quit();
            return 1;
        }

        const std::string assetRoot = options.assetRoot.empty() ? basePath : options.assetRoot;
        const std::string shaderDir = mr::joinPath(basePath, "shaders");
        const std::vector<std::string> modelPaths = options.modelPaths.empty()
            ? std::vector<std::string>{ mr::joinPath(
                  assetRoot, "assets/models/pbr_showcase.glb") }
            : options.modelPaths;
        const std::string modelLabel = mr::asset::joinSourcePaths(modelPaths);
        mr::logInfo("Asset root: %s", assetRoot.c_str());
        mr::logInfo("Shader dir: %s", shaderDir.c_str());
        mr::logInfo("Model: %s", modelLabel.c_str());

        if (options.mipProbe) {
            // The probe runs before any scene exists: it only needs the device
            // and the compute shader, and it exits with the comparison result.
            const std::string mipShader = mr::joinPath(
                shaderDir,
                "mip_filter.compute." + std::string(device.shaderExtension()));
            const bool passed = mr::runMipProbe(device, mipShader, error);
            if (!passed) {
                mr::logError("Mip probe failed: %s", error.c_str());
            }
            device.destroy();
            mr::closeLogFile(passed ? 0 : 1);
            SDL_Quit();
            return passed ? 0 : 1;
        }

        if (options.leakProbe) {
            // The wrapper registers with the ledger and is then abandoned on
            // purpose, so the shutdown report must show exactly one live
            // resource. Debug treats that as a failure; Release only warns.
            auto leaked = std::make_unique<mr::gpu::Buffer>();
            if (!device.createBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, 4096, *leaked, error)) {
                mr::logError("Leak probe failed: %s", error.c_str());
                device.destroy();
                mr::closeLogFile(1);
                SDL_Quit();
                return 1;
            }
            [[maybe_unused]] mr::gpu::Buffer* neverReleased = leaked.release();
            const int live = device.liveResourceCount();
            mr::logInfo(
                "Leak probe: dropped the owner of a 4 KiB buffer (%d live before shutdown).", live);
            // Debug treats the deliberately dropped resource as a failure;
            // Release only warns, so the banner has to carry the same code the
            // process returns.
            device.destroy();
#ifdef NDEBUG
            mr::closeLogFile(0);
#else
            mr::closeLogFile(1);
#endif
            SDL_Quit();
#ifndef NDEBUG
            return 1;
#else
            return 0;
#endif
        }

        if (options.uploadProbe) {
            const bool passed = mr::gpu::runUploadProbe(device, error);
            if (!passed) {
                mr::logError("Upload probe failed: %s", error.c_str());
            }
            device.destroy();
            mr::closeLogFile(passed ? 0 : 1);
            SDL_Quit();
            return passed ? 0 : 1;
        }

        mr::RendererConfig rendererConfig;
        rendererConfig.assetRoot = assetRoot;
        rendererConfig.shaderDir = shaderDir;
        rendererConfig.modelPath = modelPaths.front();
        rendererConfig.modelPaths = modelPaths.size() > 1
            ? modelPaths
            : std::vector<std::string>{};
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
        rendererConfig.shadowCascadeLambda = options.cascadeLambda;
        rendererConfig.shadowCascadeMaxDistance = options.cascadeDistance;
        rendererConfig.shadowCascadeBlend = options.cascadeBlend;
        rendererConfig.shadowCascades = static_cast<std::uint32_t>(options.shadowCascades);
        rendererConfig.ibl = options.ibl;
        rendererConfig.instancing = options.instancing;
        rendererConfig.oit = options.oit;
        rendererConfig.materialTier = options.materialTier;
        rendererConfig.screenAo = options.screenAo;
        rendererConfig.aoIntensity = options.aoIntensity;
        rendererConfig.aoRadius = options.aoRadius;
        rendererConfig.transmission = options.transmission;
        rendererConfig.skinning = options.skinning;
        rendererConfig.morph = options.morph;
        rendererConfig.msaa = options.msaa;
        rendererConfig.gltfLights = options.gltfLights;
        rendererConfig.lightScale = options.lightScale;
        rendererConfig.forwardPlus = options.forwardPlus;
        rendererConfig.animation = options.animation;
        rendererConfig.animationSelection = options.animationSelection;
        rendererConfig.animationTime = options.animationTime;
        rendererConfig.animationSpeed = options.animationSpeed;
        rendererConfig.animationPaused = options.animationPaused;
        rendererConfig.animationLoop = options.animationLoop;
        rendererConfig.asyncLoad = options.asyncLoad;
        rendererConfig.gpuMip = options.gpuMip;
        // A device without BC formats (Apple Silicon) must decode KTX2 to RGBA8
        // even when the user did not pass --no-ktx2 (M4-03).
        rendererConfig.ktx2 = options.ktx2 && device.supportsBc7();
        rendererConfig.draco = options.draco;
        rendererConfig.variant = options.variant;
        rendererConfig.bloom = options.bloom;
        rendererConfig.bloomThreshold = options.bloomThreshold;
        rendererConfig.bloomIntensity = options.bloomIntensity;
        rendererConfig.fxaa = options.fxaa;
        rendererConfig.taa = options.taa;
        rendererConfig.lod = options.lod;
        rendererConfig.lodMaxLevel = options.lodMaxLevel;
        rendererConfig.lodDebug = options.lodDebug;
        rendererConfig.debugView = options.debugView;
        rendererConfig.passTimings = options.passTimings;
        rendererConfig.loadBudgetKib = static_cast<std::uint32_t>(options.loadBudgetKib);
        rendererConfig.loadTimeSliceMs = static_cast<std::uint32_t>(options.loadTimeSliceMs);
        rendererConfig.registry = options.registry;
        rendererConfig.registryCapacity = options.registryCapacity;
        rendererConfig.registryGpuMib = options.registryGpuMib;
        rendererConfig.injectFailure = options.injectFailure;

        mr::Renderer renderer;
        if (!renderer.initialize(device, window.handle(), rendererConfig, error)) {
            mr::logError("Renderer initialization failed: %s", error.c_str());
            logFailureVerdict(error);
            device.destroy();
            mr::closeLogFile(1);
            SDL_Quit();
            return 1;
        }

        // M23: the two global knobs are applied after initialization and
        // survive every scene adopt; zero values leave the default identity.
        if (options.fogMode != 0u) {
            mr::Renderer::FogParams value;
            value.mode = options.fogMode;
            value.density = options.fogDensity;
            value.heightFalloff = options.fogHeightFalloff;
            value.baseHeight = options.fogBaseHeight;
            value.startDistance = options.fogStart;
            value.maxOpacity = options.fogMaxOpacity;
            value.color = glm::vec3(0.55f, 0.62f, 0.72f);
            value.sunScatter = options.fogSunScatter;
            renderer.setFogParams(value);
        }
        if (options.weatherWindX != 0.0f || options.weatherWindZ != 0.0f ||
            options.weatherWetness != 0.0f || options.weatherSnowCover != 0.0f ||
            options.weatherRain != 0.0f || options.weatherSnow != 0.0f) {
            mr::Renderer::WeatherParams value;
            value.windX = options.weatherWindX;
            value.windZ = options.weatherWindZ;
            value.wetness = options.weatherWetness;
            value.snowCover = options.weatherSnowCover;
            value.rain = options.weatherRain;
            value.snow = options.weatherSnow;
            renderer.setWeatherParams(value);
        }
        if (options.taa) {
            std::string taaError;
            renderer.setTaaParams(options.taaHistory, options.taaSharpen, taaError);
        }
        if (options.occlusionCulling) {
            std::string cullError;
            renderer.setOcclusionCulling(true, cullError);
        }

        // Automatic framing needs the real bounds, so an explicit --camera-*
        // override waits for the first scene to land and the loop applies it.
        const bool orbitOverride = options.cameraOverride &&
            renderer.camera().mode() == mr::CameraMode::Orbit;
        if (options.cameraOverride && !orbitOverride) {
            mr::logWarn(
                "--camera-yaw/--camera-pitch/--camera-zoom apply to orbit mode only; ignored for fly.");
        }
        bool applyCameraOverride = orbitOverride;
        bool applyWater = options.water;

        if (!options.hidden) {
            const std::string model =
                renderer.modelName().empty() ? std::string("loading") : renderer.modelName();
            SDL_SetWindowTitle(window.handle(), ("mr | " + model).c_str());
        }

        const bool benchmark = options.benchmark;
        const int benchmarkWarmup = benchmark
            ? (options.frames > 120 ? 120 : std::max(1, options.frames / 5))
            : 0;
        std::vector<double> benchmarkCpuMs;
        std::vector<double> benchmarkRecordMs;
        std::vector<double> benchmarkGpuMs;
        std::vector<double> benchmarkWallMs;
        // Sky-only frames: they are what the async worker's decode and the
        // amortized upload happen behind, so they need their own spike numbers.
        std::vector<double> benchmarkLoadingCpuMs;
        std::vector<double> benchmarkLoadingWallMs;
        if (benchmark) {
            benchmarkCpuMs.reserve(static_cast<std::size_t>(options.frames));
            benchmarkRecordMs.reserve(static_cast<std::size_t>(options.frames));
            benchmarkGpuMs.reserve(static_cast<std::size_t>(options.frames));
            benchmarkWallMs.reserve(static_cast<std::size_t>(options.frames));
            benchmarkLoadingCpuMs.reserve(1024);
            benchmarkLoadingWallMs.reserve(1024);
            mr::logInfo(
                "Benchmark: %d frames, %d warmup, %dx%d requested, MSAA %dx requested | "
                "CPU = renderFrame (record + submit), record = command encoding + tonemap, "
                "GPU = serialized submit-to-fence span",
                options.frames,
                benchmarkWarmup,
                options.width,
                options.height,
                options.msaa);
        }

        // Multi-pose sweep: N deterministic orbit poses in one process. Each
        // pose gets a fresh warmup and frames/N samples; --benchmark-poses 1 is
        // the legacy single-pose run, byte for byte.
        const int poseCount = benchmark ? std::max(1, options.benchmarkPoses) : 1;
        const std::vector<mr::BenchmarkPose> poses =
            mr::benchmarkPoses(static_cast<std::size_t>(poseCount));
        const bool multiPose = benchmark && poseCount > 1;
        if (multiPose && options.cameraOverride) {
            mr::logWarn(
                "--camera-* is ignored with --benchmark-poses > 1; the sweep sets every pose.");
        }
        const int perPoseFrames = multiPose ? std::max(1, options.frames / poseCount) : options.frames;
        // The single-pose warmup rule applied to each pose's share, so a pose
        // never spends its whole budget warming up.
        const int poseWarmup = multiPose
            ? (perPoseFrames > 120 ? 120 : std::max(1, perPoseFrames / 5))
            : benchmarkWarmup;
        int poseIndex = 0;
        int poseWarm = 0;
        int poseSampled = 0;
        bool poseApplied = false;
        bool benchmarkDone = false;
        struct PoseSummary
        {
            double cpuMedian = 0.0;
            double recordMedian = 0.0;
            double gpuMedian = 0.0;
            double gpuMax = 0.0;
            double wallMedian = 0.0;
            std::uint32_t draws = 0;
            std::uint32_t batches = 0;
            std::uint32_t instances = 0;
            std::uint32_t visible = 0;
            std::uint32_t culled = 0;
            std::uint64_t triangles = 0;
            std::uint64_t trianglesLod0 = 0;
        };
        std::vector<PoseSummary> poseSummaries;
        const auto applyPose = [&](int index) {
            const mr::asset::Scene& scene = renderer.scene();
            const float aspect = static_cast<float>(renderer.targetWidth()) /
                static_cast<float>(std::max(1, renderer.targetHeight()));
            // Re-frame first: setOrbitView scales the current distance, so
            // without a reset the poses would compound and stop being
            // reproducible (same discipline as the M3-09 cull probe).
            renderer.camera().frame(
                scene.boundsMin, scene.boundsMax, mr::CameraMode::Orbit, aspect);
            renderer.camera().setOrbitView(
                poses[static_cast<std::size_t>(index)].yawDegrees,
                poses[static_cast<std::size_t>(index)].pitchDegrees,
                poses[static_cast<std::size_t>(index)].zoom);
            renderer.markCameraUserAdjusted();
            mr::logInfo("Benchmark pose %d/%d: yaw %.1f, pitch %.1f, zoom %.2f",
                index + 1,
                poseCount,
                poses[static_cast<std::size_t>(index)].yawDegrees,
                poses[static_cast<std::size_t>(index)].pitchDegrees,
                poses[static_cast<std::size_t>(index)].zoom);
            poseApplied = true;
        };
        const auto flushPose = [&](int index) {
            if (benchmarkCpuMs.empty()) {
                return;
            }
            const TimingSummary cpu = summarizeTiming(benchmarkCpuMs);
            const TimingSummary record = summarizeTiming(benchmarkRecordMs);
            const TimingSummary gpu = summarizeTiming(benchmarkGpuMs);
            const TimingSummary wall = summarizeTiming(benchmarkWallMs);
            PoseSummary summary;
            summary.cpuMedian = cpu.median;
            summary.recordMedian = record.median;
            summary.gpuMedian = gpu.median;
            summary.gpuMax = gpu.max;
            summary.wallMedian = wall.median;
            summary.draws = renderer.lastDrawCalls();
            summary.batches = renderer.lastBatches();
            summary.instances = renderer.lastInstances();
            summary.visible = renderer.lastVisiblePrimitives();
            summary.culled = renderer.lastCulledPrimitives();
            summary.triangles = renderer.lastTrianglesDrawn();
            summary.trianglesLod0 = renderer.lastTrianglesAtLod0();
            poseSummaries.push_back(summary);
            const std::uint32_t tested = summary.visible + summary.culled;
            const double culledPercent = tested != 0
                ? 100.0 * static_cast<double>(summary.culled) / static_cast<double>(tested)
                : 0.0;
            mr::logInfo(
                "Benchmark pose %d/%d result: CPU median %.2f | record median %.2f | "
                "GPU median %.2f max %.2f ms | wall median %.2f ms | draws %u | "
                "batches %u | instances %u | visible %u | culled %u (%.1f%%) | "
                "tris %llu of %llu",
                index + 1,
                poseCount,
                cpu.median,
                record.median,
                gpu.median,
                gpu.max,
                wall.median,
                summary.draws,
                summary.batches,
                summary.instances,
                summary.visible,
                summary.culled,
                culledPercent,
                static_cast<unsigned long long>(summary.triangles),
                static_cast<unsigned long long>(summary.trianglesLod0));
            benchmarkCpuMs.clear();
            benchmarkRecordMs.clear();
            benchmarkGpuMs.clear();
            benchmarkWallMs.clear();
        };

        bool running = true;
        bool screenshotRequested = options.screenshotPath.has_value();
        bool cullProbeRequested = options.cullProbe;
        bool clusterProbeRequested = options.clusterProbe;
        std::string pendingScreenshot = options.screenshotPath.value_or(std::string{});
        int renderedFrames = 0;
        int presentedFrames = 0;
        int skippedFrames = 0;
        std::size_t loadDuringIndex = 0;
        std::size_t captureIndex = 0;
        int fpsFrames = 0;
        std::uint64_t previousTicks = SDL_GetTicksNS();
        std::uint64_t fpsStartTicks = previousTicks;
        const std::uint64_t soakStartTicks = previousTicks;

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
                    switch (event.key.scancode) {
                    case SDL_SCANCODE_W:
                    case SDL_SCANCODE_A:
                    case SDL_SCANCODE_S:
                    case SDL_SCANCODE_D:
                    case SDL_SCANCODE_E:
                    case SDL_SCANCODE_Q:
                        // Fly movement never reaches handleEvent, so a scene
                        // swap must not steal a camera the user has flown.
                        if (renderer.camera().mode() == mr::CameraMode::Fly) {
                            renderer.markCameraUserAdjusted();
                        }
                        break;
                    default:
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
                    } else if (event.key.key == SDLK_F3) {
                        if (renderer.requestModelLoad(modelPaths, rendererConfig.sceneIndex)) {
                            mr::logInfo("Reload queued: %s", modelLabel.c_str());
                        } else {
                            mr::logWarn(
                                "Cannot reload '%s': background loading is off.",
                                modelLabel.c_str());
                        }
                    } else if (event.key.key == SDLK_C) {
                        renderer.camera().toggleMode(window.handle());
                        renderer.markCameraUserAdjusted();
                    } else if (event.key.key == SDLK_SPACE) {
                        renderer.toggleAnimationPaused();
                    } else if (event.key.key == SDLK_LEFT) {
                        renderer.seekAnimation(renderer.animationTime() - 0.5f);
                    } else if (event.key.key == SDLK_RIGHT) {
                        renderer.seekAnimation(renderer.animationTime() + 0.5f);
                    } else if (event.key.key == SDLK_R) {
                        renderer.resetAnimation();
                    } else if (event.key.key == SDLK_L) {
                        renderer.toggleAnimationLoop();
                    } else if (event.key.key == SDLK_LEFTBRACKET) {
                        renderer.setExposure(std::clamp(renderer.exposure() / 1.1f, 0.01f, 100.0f));
                        mr::logInfo("Exposure: %.3f", static_cast<double>(renderer.exposure()));
                    } else if (event.key.key == SDLK_RIGHTBRACKET) {
                        renderer.setExposure(std::clamp(renderer.exposure() * 1.1f, 0.01f, 100.0f));
                        mr::logInfo("Exposure: %.3f", static_cast<double>(renderer.exposure()));
                    }
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP:
                case SDL_EVENT_MOUSE_WHEEL:
                    renderer.camera().handleEvent(event, window.handle());
                    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                        event.type == SDL_EVENT_MOUSE_WHEEL) {
                        renderer.markCameraUserAdjusted();
                    }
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
                // Defensive: SDL spells this event for the 2D renderer
                // subsystem and this build creates no SDL_Renderer, so it is
                // never observed here (measured: 0 occurrences). Fed through
                // the classifier so a backend that does emit it stops instead
                // of continuing to draw on a lost device.
                case SDL_EVENT_RENDER_DEVICE_LOST:
                    mr::logError("Render device lost event: %s", SDL_GetError());
                    logFailureVerdict("device lost");
                    exitCode = 1;
                    running = false;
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
            renderer.advanceAnimation(deltaSeconds);

            if (!multiPose && applyCameraOverride && renderer.sceneReady()) {
                renderer.camera().setOrbitView(
                    options.cameraYaw, options.cameraPitch, options.cameraZoom);
                renderer.markCameraUserAdjusted();
                applyCameraOverride = false;
            }
            // The first pose waits for the scene because it frames from the
            // real bounds; later poses are applied the frame after the flush.
            if (multiPose && renderer.sceneReady() && !poseApplied) {
                applyPose(poseIndex);
            }
            if (applyWater && renderer.sceneReady() && !renderer.pendingLoad()) {
                applyWater = false;
                mr::water::Desc desc;
                const glm::vec3 lo = renderer.sceneBounds().first;
                const glm::vec3 hi = renderer.sceneBounds().second;
                desc.minX = lo.x - 10.0f;
                desc.minZ = lo.z - 10.0f;
                desc.maxX = hi.x + 10.0f;
                desc.maxZ = hi.z + 10.0f;
                desc.level = options.waterLevel;
                desc.bedHeight = lo.y - 2.0f;
                desc.flowX = options.waterFlowX;
                desc.flowZ = options.waterFlowZ;
                desc.waveHeight = options.waterWaveHeight;
                desc.waveLength = 8.0f;
                desc.waveSpeed = 2.0f;
                desc.absorption = 0.35f;
                desc.roughness = 0.12f;
                desc.refraction = 0.35f;
                desc.foamWidth = 1.2f;
                desc.foamIntensity = 0.6f;
                desc.flags = mr::water::kFlagWaves | mr::water::kFlagFlow |
                    mr::water::kFlagFoam | mr::water::kFlagRefraction |
                    mr::water::kFlagReflection | mr::water::kFlagReceiveShadows;
                std::string waterError;
                std::uint32_t waterId = 0;
                if (!renderer.createWater(desc, waterId, waterError)) {
                    mr::logWarn("--water was refused: %s", waterError.c_str());
                }
            }

            while (loadDuringIndex < options.loadDuring.size() &&
                presentedFrames + 1 >= options.loadDuring[loadDuringIndex].first) {
                const int frameNumber = options.loadDuring[loadDuringIndex].first;
                const std::string& path = options.loadDuring[loadDuringIndex].second;
                ++loadDuringIndex;
                // An empty MODEL re-queues the startup request itself, which is
                // the only way a gate can repeat a merged request without F3.
                const bool requeue = path.empty();
                const std::string& label = requeue ? modelLabel : path;
                const bool queued = requeue
                    ? renderer.requestModelLoad(modelPaths, rendererConfig.sceneIndex)
                    : renderer.requestModelLoad(path, rendererConfig.sceneIndex);
                if (queued) {
                    mr::logInfo("Load queued at frame %d: %s", frameNumber, label.c_str());
                } else {
                    mr::logWarn("Could not queue '%s' at frame %d.", label.c_str(), frameNumber);
                }
            }

            bool frameFailed = false;
            const std::uint64_t frameStartTicks = SDL_GetTicksNS();
            const std::uint64_t cpuStartTicks = frameStartTicks;
            const bool captureFrame = screenshotRequested && renderer.sceneReady();
            const bool probeFrame = cullProbeRequested && renderer.sceneReady();
            const bool clusterProbeFrame = clusterProbeRequested && renderer.sceneReady();
            if (captureFrame) {
                if (!renderer.captureScreenshot(pendingScreenshot, error)) {
                    mr::logError("Screenshot failed: %s", error.c_str());
                    exitCode = 1;
                    frameFailed = true;
                }
                screenshotRequested = false;
                if (options.screenshotPath) {
                    running = false;
                }
            } else if (captureIndex < options.captureAt.size() &&
                presentedFrames + 1 >= options.captureAt[captureIndex].first &&
                renderer.sceneReady() && !renderer.pendingLoad()) {
                // Like --screenshot this replaces the frame it fires on. It waits
                // for the swap to settle, so the file always shows the scene its
                // frame number was meant to describe.
                const std::string& file = options.captureAt[captureIndex].second;
                ++captureIndex;
                if (renderer.captureScreenshot(file, error)) {
                    mr::logInfo("Captured at frame %d: %s", presentedFrames + 1, file.c_str());
                } else {
                    mr::logError(
                        "Capture at frame %d failed: %s",
                        presentedFrames + 1,
                        error.c_str());
                    exitCode = 1;
                    frameFailed = true;
                }
            } else if (probeFrame) {
                // The probe walks its own fixed poses, so it needs a scene and
                // nothing else; it replaces the frame it would have drawn.
                cullProbeRequested = false;
                const std::string cullShader = mr::joinPath(
                    shaderDir,
                    "cull.compute." + std::string(device.shaderExtension()));
                if (!mr::cull::runCullProbe(device, renderer, cullShader, error)) {
                    mr::logError("Cull probe failed: %s", error.c_str());
                    exitCode = 1;
                }
                running = false;
            } else if (clusterProbeFrame) {
                clusterProbeRequested = false;
                const std::string clusterShader = mr::joinPath(
                    shaderDir,
                    "cluster_build.compute." + std::string(device.shaderExtension()));
                if (!mr::cluster::runClusterProbe(device, renderer, clusterShader, error)) {
                    mr::logError("Cluster probe failed: %s", error.c_str());
                    exitCode = 1;
                }
                running = false;
            } else if (!renderer.renderFrame(error)) {
                mr::logError("Frame failed: %s", error.c_str());
                logFailureVerdict(error);
                writeTerminalIncident(error, presentedFrames, skippedFrames);
                exitCode = 1;
                frameFailed = true;
            }
            const std::uint64_t cpuEndTicks = SDL_GetTicksNS();
            const bool frameSkipped = renderer.lastFrameSkipped();
            if (!frameFailed && benchmark && !frameSkipped) {
                if (!renderer.waitForLastFrame(error)) {
                    mr::logError("GPU wait failed: %s", error.c_str());
                    logFailureVerdict(error);
                    writeTerminalIncident(error, presentedFrames, skippedFrames);
                    exitCode = 1;
                    frameFailed = true;
                }
            }
            const std::uint64_t frameEndTicks = SDL_GetTicksNS();

            if (frameFailed) {
                break;
            }
            if (renderer.loadFailed() && !renderer.sceneReady()) {
                mr::logError("Load failed: nothing to draw.");
                exitCode = 1;
                break;
            }

            // The frames before the first scene lands only draw the sky, so they
            // count towards neither the --frames budget nor the samples.
            const bool counting = renderer.sceneReady();
            const auto pushSample = [&]() {
                benchmarkCpuMs.push_back(
                    static_cast<double>(cpuEndTicks - cpuStartTicks) / 1'000'000.0);
                benchmarkRecordMs.push_back(renderer.lastRecordMilliseconds());
                benchmarkGpuMs.push_back(
                    static_cast<double>(frameEndTicks - cpuEndTicks) / 1'000'000.0);
                benchmarkWallMs.push_back(
                    static_cast<double>(frameEndTicks - frameStartTicks) / 1'000'000.0);
            };
            if (counting && benchmark && !frameSkipped) {
                if (multiPose) {
                    if (poseWarm < poseWarmup) {
                        ++poseWarm;
                    } else if (poseSampled < perPoseFrames) {
                        pushSample();
                        ++poseSampled;
                    }
                } else if (renderedFrames >= benchmarkWarmup) {
                    pushSample();
                }
            } else if (!counting && benchmark && !frameSkipped) {
                benchmarkLoadingCpuMs.push_back(
                    static_cast<double>(cpuEndTicks - cpuStartTicks) / 1'000'000.0);
                benchmarkLoadingWallMs.push_back(
                    static_cast<double>(frameEndTicks - frameStartTicks) / 1'000'000.0);
            }

            if (multiPose && poseSampled >= perPoseFrames) {
                // The last sampled frame's counters are the pose's counters, so
                // the summary is flushed before the next pose moves the camera.
                flushPose(poseIndex);
                ++poseIndex;
                poseWarm = 0;
                poseSampled = 0;
                poseApplied = false;
                benchmarkDone = poseIndex >= poseCount;
            }

            if (counting) {
                ++renderedFrames;
            }
            if (!frameSkipped) {
                ++presentedFrames;
            } else {
                ++skippedFrames;
            }
            // Cached for the incident block: a crash handler cannot ask the
            // renderer for anything, so the counters have to be plain integers
            // published on every frame.
            mr::setIncidentFrameCounters(presentedFrames, skippedFrames);
            ++fpsFrames;
            if (options.heartbeatFrames > 0 && presentedFrames > 0 &&
                presentedFrames % options.heartbeatFrames == 0) {
                const double elapsedSeconds =
                    static_cast<double>(nowTicks - soakStartTicks) / 1'000'000'000.0;
                mr::logInfo(
                    "Soak: frame %d | wall %.2f s (%.1f FPS avg) | retired groups %zu | "
                    "draws %u | shadow draws %u | batches %u | instances %u | "
                    "shadow instances %u | visible %u | culled %u",
                    presentedFrames,
                    elapsedSeconds,
                    elapsedSeconds > 0.0 ? static_cast<double>(presentedFrames) / elapsedSeconds : 0.0,
                    renderer.retiredTargetGroupCount(),
                    renderer.lastDrawCalls(),
                    renderer.lastShadowDrawCalls(),
                    renderer.lastBatches(),
                    renderer.lastInstances(),
                    renderer.lastShadowInstances(),
                    renderer.lastVisiblePrimitives(),
                    renderer.lastCulledPrimitives());
                renderer.logResidentMemory();
            }
            if (renderer.lastFrameSkipped()) {
                SDL_Delay(16);
            }

            if (nowTicks - fpsStartTicks >= 1'000'000'000) {
                const double seconds = static_cast<double>(nowTicks - fpsStartTicks) / 1'000'000'000.0;
                const double fps = static_cast<double>(fpsFrames) / seconds;
                std::string frameNotes = renderer.lastFrameSkipped() ? " | minimized" : "";
                if (!renderer.sceneReady()) {
                    frameNotes += " | loading";
                }
                if (renderer.hasAnimation()) {
                    char animationNote[256];
                    std::snprintf(
                        animationNote,
                        sizeof(animationNote),
                        " | anim '%s' %.2f/%.2f s %s loop %s speed %.2fx",
                        renderer.animationName().c_str(),
                        renderer.animationTime(),
                        renderer.animationDuration(),
                        renderer.animationPaused() || renderer.animationSpeed() <= 0.0f
                            ? "paused"
                            : "playing",
                        renderer.animationLoop() ? "on" : "off",
                        renderer.animationSpeed());
                    frameNotes += animationNote;
                }
                // Only scenes with chains extend the line, so every log parser
                // written before M3-09 keeps matching the FPS line byte for byte.
                if (renderer.lodChainCount() != 0) {
                    char lodNote[192];
                    std::snprintf(
                        lodNote,
                        sizeof(lodNote),
                        " | lod %u/%u/%u/%u cull %u | tris %zu of %zu",
                        renderer.lastLodPrimitives(0),
                        renderer.lastLodPrimitives(1),
                        renderer.lastLodPrimitives(2),
                        renderer.lastLodPrimitives(3),
                        renderer.lastLodCulledPrimitives(),
                        static_cast<std::size_t>(renderer.lastTrianglesDrawn()),
                        static_cast<std::size_t>(renderer.lastTrianglesAtLod0()));
                    frameNotes += lodNote;
                }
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
                    frameNotes.c_str());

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

            if (multiPose ? benchmarkDone
                          : (options.frames > 0 && renderedFrames >= options.frames)) {
                break;
            }
        }

        if (benchmark && exitCode == 0) {
            if (multiPose) {
                if (poseSummaries.empty()) {
                    mr::logWarn("Benchmark produced no samples (all frames were skipped).");
                } else {
                    std::vector<double> gpuMedians;
                    std::vector<double> wallMedians;
                    std::vector<double> cullFractions;
                    std::vector<double> lodDrops;
                    gpuMedians.reserve(poseSummaries.size());
                    wallMedians.reserve(poseSummaries.size());
                    cullFractions.reserve(poseSummaries.size());
                    lodDrops.reserve(poseSummaries.size());
                    std::size_t worstGpuIndex = 0;
                    std::size_t worstRatioIndex = 0;
                    double worstRatio = -1.0;
                    double gpuMax = 0.0;
                    for (std::size_t index = 0; index < poseSummaries.size(); ++index) {
                        const PoseSummary& pose = poseSummaries[index];
                        gpuMedians.push_back(pose.gpuMedian);
                        wallMedians.push_back(pose.wallMedian);
                        const std::uint32_t tested = pose.visible + pose.culled;
                        const double fraction = tested != 0
                            ? static_cast<double>(pose.culled) / static_cast<double>(tested)
                            : 0.0;
                        cullFractions.push_back(fraction);
                        if (pose.gpuMedian > poseSummaries[worstGpuIndex].gpuMedian) {
                            worstGpuIndex = index;
                        }
                        // Close-up street poses legitimately select LOD0 for the
                        // near towers, so the worst drop is a lower bound, not
                        // the frame-pose gate value. Report the median too.
                        const double ratio = pose.trianglesLod0 != 0
                            ? static_cast<double>(pose.triangles) /
                                static_cast<double>(pose.trianglesLod0)
                            : 0.0;
                        lodDrops.push_back(1.0 - ratio);
                        if (ratio > worstRatio) {
                            worstRatio = ratio;
                            worstRatioIndex = index;
                        }
                        gpuMax = std::max(gpuMax, pose.gpuMax);
                    }
                    const auto medianOf = [](std::vector<double> values) {
                        std::sort(values.begin(), values.end());
                        const std::size_t middle = values.size() / 2;
                        return (values.size() % 2) != 0
                            ? values[middle]
                            : (values[middle - 1] + values[middle]) * 0.5;
                    };
                    // The overview poses frame the whole block by design, so
                    // only the near (street) half can cull; the gate is defined
                    // there. The zoom split identifies the two families.
                    std::vector<double> streetCull;
                    std::size_t worstStreetIndex = 0;
                    bool haveStreet = false;
                    for (std::size_t index = 0; index < poseSummaries.size(); ++index) {
                        if (poses[index].zoom >= 1.0f) {
                            continue;
                        }
                        streetCull.push_back(cullFractions[index]);
                        if (!haveStreet || cullFractions[index] < cullFractions[worstStreetIndex]) {
                            worstStreetIndex = index;
                            haveStreet = true;
                        }
                    }
                    const double gpuMedian = medianOf(gpuMedians);
                    const double wallMedian = medianOf(wallMedians);
                    const double cullMedian = streetCull.empty()
                        ? 0.0
                        : medianOf(streetCull) * 100.0;
                    const double dropMedian = medianOf(lodDrops) * 100.0;
                    const double worstWall = *std::max_element(
                        wallMedians.begin(), wallMedians.end());
                    const double fps = wallMedian > 0.0 ? 1000.0 / wallMedian : 0.0;
                    const PoseSummary& worstTris = poseSummaries[worstRatioIndex];
                    mr::logInfo(
                        "Benchmark poses summary: %zu/%d poses, %d sample(s) each (warmup %d) | "
                        "GPU median: median %.2f, worst %.2f ms (pose %zu/%d, yaw %.1f) | "
                        "GPU max overall %.2f ms | wall median: median %.2f, worst %.2f ms "
                        "(%.1f FPS) | street cull: median %.1f%%, worst %.1f%% (pose %zu/%d) | "
                        "tris drop: median %.1f%%, worst %.1f%% (pose %zu/%d, %llu of %llu)",
                        poseSummaries.size(),
                        poseCount,
                        perPoseFrames,
                        poseWarmup,
                        gpuMedian,
                        poseSummaries[worstGpuIndex].gpuMedian,
                        worstGpuIndex + 1,
                        poseCount,
                        poses[worstGpuIndex].yawDegrees,
                        gpuMax,
                        wallMedian,
                        worstWall,
                        fps,
                        cullMedian,
                        cullFractions[worstStreetIndex] * 100.0,
                        worstStreetIndex + 1,
                        poseCount,
                        dropMedian,
                        100.0 * (1.0 - worstRatio),
                        worstRatioIndex + 1,
                        poseCount,
                        static_cast<unsigned long long>(worstTris.triangles),
                        static_cast<unsigned long long>(worstTris.trianglesLod0));
                }
            } else if (benchmarkCpuMs.empty()) {
                mr::logWarn("Benchmark produced no samples (all frames were skipped).");
            } else {
                const TimingSummary cpu = summarizeTiming(benchmarkCpuMs);
                const TimingSummary record = summarizeTiming(benchmarkRecordMs);
                const TimingSummary gpu = summarizeTiming(benchmarkGpuMs);
                const TimingSummary wall = summarizeTiming(benchmarkWallMs);
                const double fps = wall.mean > 0.0 ? 1000.0 / wall.mean : 0.0;
                std::string lodNote;
                if (renderer.lodChainCount() != 0) {
                    char head[160];
                    std::snprintf(
                        head,
                        sizeof(head),
                        " | chains %zu | lod %u/%u/%u/%u | lod culled %u",
                        renderer.lodChainCount(),
                        renderer.lastLodPrimitives(0),
                        renderer.lastLodPrimitives(1),
                        renderer.lastLodPrimitives(2),
                        renderer.lastLodPrimitives(3),
                        renderer.lastLodCulledPrimitives());
                    lodNote = head;
                }
                // The triangle census is always on: with chains it reports the
                // drawn count against the LOD0 upper bound, without it the two
                // agree, so `tris X of Y` is meaningful for every scene.
                {
                    char tri[128];
                    std::snprintf(
                        tri,
                        sizeof(tri),
                        " | tris %zu of %zu",
                        static_cast<std::size_t>(renderer.lastTrianglesDrawn()),
                        static_cast<std::size_t>(renderer.lastTrianglesAtLod0()));
                    lodNote += tri;
                }
                mr::logInfo(
                    "Benchmark: frames %zu (warmup %d) | model %s | %dx%d | MSAA %dx | "
                    "CPU mean %.2f median %.2f p95 %.2f max %.2f ms | "
                    "record mean %.2f median %.2f p95 %.2f max %.2f ms | "
                    "GPU submit-span mean %.2f median %.2f p95 %.2f max %.2f ms | "
                    "wall mean %.2f ms (%.1f FPS) | draws %u | shadow draws %u | batches %u | "
                    "instances %u | shadow instances %u | visible %u | culled %u%s",
                    benchmarkCpuMs.size(),
                    benchmarkWarmup,
                    renderer.modelName().c_str(),
                    renderer.targetWidth(),
                    renderer.targetHeight(),
                    renderer.msaaSamples(),
                    cpu.mean,
                    cpu.median,
                    cpu.p95,
                    cpu.max,
                    record.mean,
                    record.median,
                    record.p95,
                    record.max,
                    gpu.mean,
                    gpu.median,
                    gpu.p95,
                    gpu.max,
                    wall.mean,
                    fps,
                    renderer.lastDrawCalls(),
                    renderer.lastShadowDrawCalls(),
                    renderer.lastBatches(),
                    renderer.lastInstances(),
                    renderer.lastShadowInstances(),
                    renderer.lastVisiblePrimitives(),
                    renderer.lastCulledPrimitives(),
                    lodNote.c_str());
            }
            if (!benchmarkLoadingWallMs.empty()) {
                const TimingSummary cpu = summarizeTiming(benchmarkLoadingCpuMs);
                const TimingSummary wall = summarizeTiming(benchmarkLoadingWallMs);
                mr::logInfo(
                    "Benchmark loading frames: %zu (sky only) | CPU mean %.2f median %.2f "
                    "p95 %.2f max %.2f ms | wall mean %.2f ms (%.1f FPS) median %.2f p95 %.2f "
                    "max %.2f ms",
                    benchmarkLoadingWallMs.size(),
                    cpu.mean,
                    cpu.median,
                    cpu.p95,
                    cpu.max,
                    wall.mean,
                    wall.mean > 0.0 ? 1000.0 / wall.mean : 0.0,
                    wall.median,
                    wall.p95,
                    wall.max);
            }
            // Also printed at load/swap; repeating it here closes the benchmark
            // with the steady-state ledger the budgets are frozen against.
            renderer.logResidentMemory();
        }

        renderer.camera().releaseMouse(window.handle());

        // Deliberate crashes happen while the device, the ledger and the log
        // ring are all still alive, so the block carries what a mid-frame fault
        // would. Both arms abort inside the call and never come back.
        mr::runIncidentArm(options.incidentArm.c_str());

        // Release the scene before the device so the ledger report reflects
        // only genuine leaks, and let Debug fail the run on any of them.
        renderer.shutdown();
        const int live = device.liveResourceCount();
        if (live != 0) {
#ifndef NDEBUG
            mr::logError(
                "GPU resource leak: %d live after shutdown (Debug exits with failure).", live);
            exitCode = 1;
#else
            mr::logWarn(
                "GPU resource leak: %d live after shutdown (Release keeps the exit code).", live);
#endif
        }
        device.destroy();
    }

    mr::closeLogFile(exitCode);
    SDL_Quit();
    return exitCode;
}
