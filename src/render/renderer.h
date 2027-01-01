#pragma once

#include "asset/gltf.h"
#include "asset/loader.h"
#include "asset/pack.h"
#include "asset/registry.h"
#include "gpu/device.h"
#include "gpu/pipeline_cache.h"
#include "gpu/resources.h"
#include "render/animation.h"
#include "render/camera.h"
#include "render/cluster.h"
#include "render/debug_view.h"
#include "render/instance_groups.h"
#include "render/gpu_timing.h"
#include "render/instance_batch.h"
#include "render/lod.h"
#include "render/mip.h"
#include "render/particle.h"
#include "render/picking.h"
#include "render/post.h"
#include "render/shader_types.h"
#include "render/shadow.h"
#include "render/skin_palette_dirty.h"
#include "render/terrain_runtime.h"
#include "render/vegetation.h"
#include "render/water.h"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mr {

// Fault injection for the stability gate: every entry pairs a --inject-failure
// token with the message the matching detection point reports. The enum order
// is the table order, and the table is public so the classifier test can feed
// the exact bytes an arm emits instead of a copy of them.
enum InjectedStage
{
    InjectedAcquire,
    InjectedSwapchain,
    InjectedNullTexture,
    InjectedSubmit,
    InjectedFence,
    InjectedCount
};

struct InjectedFailureInfo
{
    const char* stage;
    const char* message;
};

inline constexpr InjectedFailureInfo kInjectedFailures[InjectedCount] = {
    {"acquire", "SDL_AcquireGPUCommandBuffer failed: out of memory (injected)"},
    {"swapchain",
        "SDL_AcquireGPUSwapchainTexture failed: the adapter does not support this swapchain format (injected)"},
    {"nulltexture",
        "SDL_AcquireGPUSwapchainTexture returned a null swapchain texture: window size 0 (injected)"},
    {"submit",
        "SDL_SubmitGPUCommandBufferAndAcquireFence failed: DXGI_ERROR_DEVICE_REMOVED (injected)"},
    {"fence", "SDL_WaitForGPUFences failed: D3D12 device lost (injected)"},
};

struct RendererConfig
{
    std::string shaderDir;
    std::string assetRoot;
    std::string modelPath;
    // Multi-source request (M7-02). Non-empty overrides modelPath: every entry
    // is decoded in order and merged during the async load window, so the scene
    // name and camera framing still come from the first source. Empty means the
    // single `modelPath`. The synchronous path stays single-source.
    std::vector<std::string> modelPaths;
    int sceneIndex = -1;
    float exposure = 1.0f;
    CameraMode cameraMode = CameraMode::Orbit;
    bool shadows = true;
    bool shadowDebug = false;
    bool shadowMapDebug = false;
    bool shadowFrustumDebug = false;
    bool ibl = true;
    // Post-processing runs by default; the flags are the byte-identity escape
    // hatch back to the M3-07 chain.
    bool bloom = true;
    float bloomThreshold = 1.0f;
    float bloomIntensity = 0.10f;
    bool fxaa = true;
    // M16-01 temporal anti-aliasing (opt-in, default off). It needs a
    // single-sample depth buffer to reproject through, so it is only valid with
    // msaa == 1; initialize() refuses the combination instead of silently
    // choosing one. Off keeps every historical pixel baseline byte-identical.
    bool taa = false;
    bool instancing = true;
    bool oit = true;
    // Material sampler tiers (M6-04). Off keeps every opaque draw on the
    // twelve-map entry; on routes the materials whose bound maps form a prefix
    // of length zero or one to the narrow fragment stages.
    bool materialTier = false;
    // Screen-space ambient occlusion (M6-03). Off keeps the prepass, both
    // compute stages and the AO fragment twins out of the frame, so the products
    // stay the pre-M6-03 byte for byte.
    bool screenAo = false;
    // Blurred AO lerp weight; 0 makes the blur stage publish exactly 1.0, which
    // is the byte-identity escape hatch with --ssao on.
    float aoIntensity = 1.0f;
    // Occlusion reach in view-space units, scaled against the gbuffer depth.
    float aoRadius = 0.5f;
    // Screen-space transmission runs by default; false sends every transmissive
    // and diffuse-transmissive primitive back to the opaque bucket, which is the
    // A/B baseline.
    bool transmission = true;
    bool skinning = true;
    bool morph = true;
    int msaa = 4;
    bool gltfLights = true;
    float lightScale = 1.0f;
    // Forward+ 2D clustering (M6-01). Auto follows the frozen activation rule;
    // On/Off force one shading family for the A/B arms.
    cluster::ForwardPlusMode forwardPlus = cluster::ForwardPlusMode::Auto;
    int shadowMapSize = 2048;
    float shadowBias = 0.0015f;
    float shadowNormalOffsetTexels = 2.0f;
    float shadowPcfRadius = 1.0f;
    // M21-00 cascade tunables; the tier B request is consumed at the load tail
    // that sizes the shadow resources with the count clamped to 1..4.
    float shadowCascadeLambda = 0.5f;
    float shadowCascadeMaxDistance = 0.0f;
    float shadowCascadeBlend = 0.0f;
    std::uint32_t shadowCascades = 1;
    bool animation = true;
    std::string animationSelection;
    float animationTime = 0.0f;
    float animationSpeed = 1.0f;
    bool animationPaused = false;
    bool animationLoop = true;
    // Decodes on a worker thread and uploads the result in per-frame chunks.
    // Turning this off restores the original one-shot blocking load.
    bool asyncLoad = true;
    // Asset mip levels are filtered on the GPU by default; false restores the
    // CPU chain of M3-04, which is also the per-view fallback.
    bool gpuMip = true;
    // KTX2/BasisU textures become BC7 by default; false transcodes them to
    // RGBA8 so they take the same mip path as PNG.
    bool ktx2 = true;
    // KHR_draco_mesh_compression is decoded by default; false rejects any
    // Draco primitive with an actionable error.
    bool draco = true;
    // Material variant selection by name or 0-based index; empty keeps every
    // primitive on its core material.
    std::string variant;
    // MSFT_lod chains pick a level from their screen coverage by default.
    // False pins every chain to level 0, which is the byte-identity twin of an
    // asset with the extension stripped.
    bool lod = true;
    // Highest level allowed to be chosen; also the cull floor, so 0 keeps the
    // end-of-chain drop testable on its own.
    int lodMaxLevel = static_cast<int>(lod::kMaxLevels) - 1;
    // Wireframe overlay of the level each chain currently draws.
    bool lodDebug = false;
    // Startup-only debug visualization. Line views stack with the other
    // overlays; normals/material replace lighting and bypass post-processing.
    DebugView debugView = DebugView::None;
    // Per-pass CPU samples behind --pass-timings; the summary prints at
    // shutdown and no other frame path changes.
    bool passTimings = false;
    std::uint32_t loadBudgetKib = 8192;
    // Wall clock one frame may spend preparing uploads, which is what bounds the
    // mip filtering that no byte budget can cover.
    std::uint32_t loadTimeSliceMs = 4;
    // Retains loaded scenes: metadata plus the geometry and image views that do
    // not depend on the frame, so asking for a model twice decodes and uploads
    // it once. False is the destroy-and-rebuild swap of M3-04.
    bool registry = true;
    // Entries kept besides the displayed one. 1 retains nothing across scenes,
    // which is the same shape as --no-asset-registry without the rebuild.
    int registryCapacity = 3;
    // Ceiling on the device bytes the registry may keep beyond the displayed
    // scene; over budget evicts the least recently used entries.
    int registryGpuMib = 256;
    // Scene-editor picking (M11-04 E4). Keeps the CPU copies of the geometry the
    // swap otherwise releases and builds a per-primitive hierarchy over them,
    // which is what queryRay reads. False is every earlier behaviour, and the
    // queries then report that no path exists.
    bool retainGeometry = false;
    // One of the --inject-failure stages, empty when injection is off.
    std::string injectFailure;
};

// A node's local transform as the runtime entity writes see it (M7-03). The
// rotation is a quaternion, not Euler angles, because that is what the glTF
// node stores and what composeTrs multiplies; hasMatrix is read-only and says
// whether the node's authored form was a matrix, in which case the TRS fields
// below are the importer's defaults until the host writes them.
struct EntityTransform
{
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    bool hasMatrix = false;
};

// The writable half of one imported light (M12-03 E3). Identity (type, node) is
// read from the scene and never written; the five fields are the header's
// writable set in source units -- light_scale is applied where the frame reads
// them, not here.
struct LightValues
{
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 0.0f;
    float innerConeCos = 1.0f;
    float outerConeCos = 0.0f;
};

// The per-node view behind mr_scene_node_info (M11-02 E2). The TRS and world
// matrix are the pose the frame draws -- the animation pose once a clip has
// evaluated one, the node's own TRS on a scene that never filled the pose
// table. The box is the world-space union over the node's subtree, read from
// the pose-derived primitive bounds, and is a zero-size box at the node origin
// when no primitive in the subtree carries geometry.
struct NodeSnapshot
{
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    glm::mat4 world{1.0f};
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
};

// One triangle hit of the editor picking pass (M11-04 E4), in the renderer's own
// terms; the facade copies it into MrRayHit. Everything is world space, so the
// host that fired the ray needs no second transform to draw a marker at it.
struct RayHit
{
    // Index into Scene::nodes, which is the entity index mr_query_ray publishes.
    std::size_t node = 0;
    // Index into Scene::primitives, and the triangle ordinal inside that
    // primitive's own index range -- first_index + triangle * 3 is its first
    // index, the same pair mr_scene_primitive_info reports.
    std::uint32_t primitive = 0;
    std::uint32_t triangle = 0;
    // Distance along the normalized direction.
    float t = 0.0f;
    glm::vec2 barycentric{0.0f};
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec2 uv{0.0f};
};

// Who acquires and presents the swapchain (M11-01 E1). Library is every
// earlier frame path; Host moves the picture into viewport textures and leaves
// mr_begin_frame to animation and background loading only.
enum class PresentMode
{
    Library,
    Host
};

// One endpoint of a host line list (M11-05 E5). Same two vec4 fields as the
// private OverlayVertex the overlays already upload, and published as
// MrLineVertex; the facade copies the array in and the renderer uploads it, so
// the layout agreement is compiled in rather than remembered.
struct LineVertex
{
    glm::vec4 position{0.0f, 0.0f, 0.0f, 1.0f};
    glm::vec4 color{1.0f};
};

// One sprite instance (M13-01 E1). The facade copies MrSpriteInstance
// component by component into this, so the published 56 B layout stays the
// caller's contract while the renderer keeps glm types. The array is uploaded
// as an instance-rate vertex stream, not as a constant buffer.
struct SpriteInstance
{
    glm::vec3 position{0.0f};
    glm::vec2 size{1.0f};
    float rotation = 0.0f;
    glm::vec4 color{1.0f};
    glm::vec4 uvRect{0.0f, 0.0f, 1.0f, 1.0f};
};

// The view a viewport renders with, in the renderer's own terms. The facade
// validates and copies the published MrViewParams into this.
struct ViewportView
{
    bool enabled = false;
    std::uint32_t projection = 0; // 0 perspective, 1 orthographic
    float fovY = 0.0f;
    float nearPlane = 0.0f;
    float farPlane = 0.0f;
    float orthoHeight = 0.0f;
    glm::vec3 position{0.0f};
    glm::vec3 target{0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
};

// One offscreen viewport (M11-01 E1). The renderer owns the object and its two
// targets; a host only ever holds the pointer the facade publishes as
// MrViewport*. width/height are the requested size, target* what the pair was
// actually created at, so a resize lands on the next render.
struct Viewport
{
    gpu::Texture color;
    gpu::Texture depth;
    int width = 0;
    int height = 0;
    int targetWidth = 0;
    int targetHeight = 0;
    ViewportView view;
    // v1.6 per-viewport pose: while the runtime pose layer is active, a
    // viewport with editedPose set renders the edited baseline (node table,
    // clips frozen at the layer's entry time) instead of the simulated pose,
    // so the editor's Scene view stays put while the Game view runs.
    bool editedPose = false;
};

class Renderer
{
public:
    // Both are defined in renderer.cpp because they destroy the upload slot's
    // unique_ptr and PendingScene is only complete there.
    Renderer();
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool initialize(
        gpu::Device& device,
        SDL_Window* window,
        const RendererConfig& config,
        std::string& error);
    void shutdown();

    bool renderFrame(std::string& error);
    bool waitForLastFrame(std::string& error);
    bool captureScreenshot(const std::string& path, std::string& error);

    // Present mode and offscreen viewports (M11-01 E1). Host mode keeps the
    // swapchain out of the frame entirely: beginHostFrame advances animation and
    // background loading, and each renderViewport records one frame of the
    // loaded scene into that viewport's colour target. The default path above
    // is untouched, which is what keeps every historical pixel arm identical.
    // Up to kMaxViewportCount can share one host frame (M11-06 E6). Each render
    // runs the whole chain again for its own viewport, shadow map included, and
    // the shared intermediate targets take the size of whichever viewport drew
    // last, so a size difference between two viewports is paid for twice.
    static constexpr std::size_t kMaxViewportCount = 4;

    void setPresentMode(PresentMode mode) { presentMode_ = mode; }
    PresentMode presentMode() const { return presentMode_; }
    std::size_t viewportCount() const { return viewports_.size(); }
    bool beginHostFrame(std::string& error);
    // width/height of zero pick the window pixel size, as the published
    // MrViewportDesc says. Returns nullptr with an error on failure.
    Viewport* createViewport(int width, int height, std::string& error);
    bool ownsViewport(const Viewport* viewport) const;
    // Both wait out the last host submit first, so the targets cannot be
    // released under a command buffer that still names them.
    bool destroyViewport(Viewport* viewport, std::string& error);
    bool resizeViewport(Viewport& viewport, int width, int height);
    bool setViewportView(Viewport& viewport, const ViewportView& view, std::string& error);
    bool renderViewport(Viewport& viewport, std::string& error);
    // Names no viewport because the fence it waits is not per viewport either:
    // hostFence_ carries the last submit of the frame, so this can only
    // over-wait a viewport, never under-wait it (M11-06 E6).
    bool waitViewport(std::string& error);

    // Host line list (M11-05 E5): the endpoints an editor wants drawn over the
    // scene -- selection boxes, gizmos, highlight shapes. The renderer keeps the
    // copy, so the host's array is finished with when this returns, and the
    // upload happens ahead of the draw that first uses a generation rather than
    // inside the call, which keeps every GPU write on the frame thread. count is
    // vertices, not lines: two endpoints make a line and a lone trailing vertex
    // draws nothing. kMaxHostLineVertices is what mr_overlay_set_lines refuses
    // above. By default the lines use the overlay pipeline and land on top of
    // the scene (editor gizmos); depthTested selects the depth-tested pipeline
    // instead so scene guides such as a ground grid are occluded by geometry.
    // They are drawn on their own -- turning the library's overlays off leaves
    // these exactly as they were, and clearing these leaves the scene.
    static constexpr std::uint32_t kMaxHostLineVertices = 1u << 20;

    void setHostLines(const LineVertex* vertices, std::uint32_t count,
        bool depthTested = false);
    void clearHostLines() { setHostLines(nullptr, 0); }
    std::uint32_t hostLineCount() const
    {
        return static_cast<std::uint32_t>(hostLines_.size());
    }

    // Sprite batches (M13-01 E1). The texture path is copied and decoded on the
    // next drawn frame; the instance array is copied whole and sorted per frame
    // by the camera it is drawn with. Both are host state, not scene state: they
    // survive a model load and only mr_destroy ends them.
    static constexpr std::uint32_t kMaxSpriteInstances = 65536u;

    void setSpriteTexture(const std::string& path);
    void setSpriteInstances(const SpriteInstance* instances, std::uint32_t count);
    void clearSprites() { setSpriteInstances(nullptr, 0); }

    // TreeGenStudio vegetation channel (memory-uploaded mesh, wind + bark).
    bool setVegetationMesh(const VegetationMesh& mesh, std::string& error);
    void clearVegetationMesh();
    void setVegetationWind(float time, float force, glm::vec2 breeze,
        float flutter = 1.0f, float flutterHz = 0.0f);
    // Tree instance local->world transform (identity by default). Used by the
    // vegetation vertex shader and, for the 25-view impostor, to undo yaw and
    // non-uniform scale into the capture space before selecting views and
    // reconstructing surface depth.
    void setVegetationTransform(const glm::mat4& model);
    void setVegetationLighting(glm::vec3 sunDir, glm::vec3 sunColor,
        glm::vec3 skyColor, glm::vec3 groundColor, glm::vec3 fogColor,
        float fogDensity);
    bool vegetationReady() const { return vegetationVertexCount_ > 0; }

    // Attached-form window geometry and state (M8-01 batch E7). The convenience
    // form reads the window it owns through SDL every time it needs the size;
    // the attached form is told instead, because the host owns the window.
    // Calling setExternalWindowSize switches this renderer to the host's size
    // for the rest of its life.
    void setExternalWindowSize(int width, int height);
    void setWindowMinimized(bool minimized);
    bool windowMinimized() const { return windowMinimized_; }

    // Queues a background decode of another model. The result is uploaded in
    // budget-sized chunks and adopted whole by a later frame; a newer request
    // replaces one still in the upload slot. False means the loader is gone or
    // the request names no usable source. The vector form decodes every source
    // in order and merges them on the worker; a one-element vector is the
    // single-source request unchanged.
    bool requestModelLoad(const std::vector<std::string>& paths, int sceneIndex);
    bool requestModelLoad(const std::string& path, int sceneIndex);
    // Runtime world sources (M7-06). The committed table is what the current
    // scene was merged from; add/remove edit a pending copy and request one
    // whole-list merge. A source id is stable for the session and never reused;
    // a single-source load keeps id 0 and leaves Scene::sources empty.
    bool asyncLoadEnabled() const { return config_.asyncLoad; }
    // The same transaction blocks source edits from queueing through install.
    bool worldRequestPending() const { return pendingLoad(); }
    std::size_t worldSourceCount() const { return worldSources_.size(); }
    bool worldSourceInfo(
        std::uint32_t id,
        std::uint32_t& firstNode,
        std::uint32_t& nodeCount) const;
    bool addWorldSource(const std::string& path, std::uint32_t& outId);
    bool removeWorldSource(std::uint32_t id);
    // M20-03: mounted .mrpkg packages. mountPack validates the file
    // structurally and keeps its reader in memory; packSourceAdd extracts the
    // whole entry set into a per-mount directory under the OS temp and
    // appends the entry's path as a regular world source (same id space as
    // addWorldSource, so mr_world_source_info / mr_world_load_remove apply).
    // A source can outlive its mount. Extracted directories belong to the
    // renderer and are removed only after the loader stops at shutdown.
    bool mountPack(const std::string& path, std::uint32_t& outId,
        std::string& error);
    bool unmountPack(std::uint32_t id, std::string& error);
    bool packEntryCount(std::uint32_t id, std::uint32_t& outCount,
        std::string& error) const;
    bool packEntryInfo(std::uint32_t id, std::uint32_t index,
        std::string& outName, std::uint32_t& outType, std::uint64_t& outSize,
        std::uint64_t& outHash, std::string& error) const;
    bool packSourceAdd(std::uint32_t id, const std::string& entryName,
        std::uint32_t& outSourceId, std::string& error);
    // False until the first scene has been adopted; frames before that render
    // the sky only.
    bool sceneReady() const { return sceneReady_; }
    // True while a decode, a chunked upload or a queued registry hit is still
    // on its way to the display. `--capture-at` waits for this to clear so a
    // scripted capture never shows the scene the swap is replacing.
    bool pendingLoad() const { return loadRequest_.has_value(); }
    // True when a load or a swap left the renderer with nothing drawable,
    // which the application still treats as fatal.
    bool loadFailed() const { return loadFailed_; }
    // A swap re-frames the camera only while the view is still the automatic
    // one, so reloading the same model cannot steal the user's viewpoint.
    void markCameraUserAdjusted() { cameraUserAdjusted_ = true; }
    // The cluster probe uses this to keep an explicit --camera-* pose instead
    // of pinning its own default.
    bool cameraUserAdjusted() const { return cameraUserAdjusted_; }

    Camera& camera() { return camera_; }
    const Camera& camera() const { return camera_; }
    // Startup mode and live mode move together: a swap re-frames the camera from
    // config_.cameraMode, so a host that changed the mode mid-session has to have
    // written that field or the next scene silently restores the original one.
    void setCameraMode(CameraMode mode);
    // Main-camera pose override (M12-01 E1). The write stores the pose; the
    // read reports the override when set and the convenience camera's
    // eye / eye + forward / world-up otherwise. The reset clears the override
    // and re-frames from the loaded scene's bounds.
    void setCameraView(
        const glm::vec3& position,
        const glm::vec3& target,
        const glm::vec3& up);
    void cameraView(
        glm::vec3& position,
        glm::vec3& target,
        glm::vec3& up) const;
    void resetCameraView();
    const asset::Scene& scene() const { return scene_; }
    // Material factor write (M11-03 E3). The facade replaces factors only, so
    // this exposes the stored record and leaves the bounds decision with the
    // caller; null means the index is outside the table.
    asset::Material* materialForWrite(std::size_t material)
    {
        if (material >= scene_.materials.size()) {
            return nullptr;
        }
        // Factor writes can flip the transmission predicates the draw list
        // buckets on (M25-01), so every write handle invalidates the cache.
        ++drawListVersion_;
        return &scene_.materials[material];
    }
    // Runtime entity surface (M7-03). An entity is an index into the scene's node
    // table, which is what entityCount reports; the table is an upper bound
    // because a node that is not part of the scene is not addressable and both
    // the read and the write return false for it. The write stores a local TRS
    // and marks the scene dirty; the read reports that stored baseline -- what a
    // write would write -- not the pose the current frame draws.
    std::size_t entityCount() const { return scene_.nodes.size(); }
    bool entityTransform(std::size_t entity, EntityTransform& out) const;
    bool setEntityTransform(std::size_t entity, const EntityTransform& transform);
    // Runtime pose layer (v1.5 Scene/Game split). While active, pose evaluation
    // seeds overridden nodes from the layer instead of the node table, so a
    // simulation drives what the frame draws while `entityTransform` keeps
    // reporting -- and `setEntityTransform` keeps writing -- the edited pose
    // the editor owns. Clearing the layer restores the edited pose by
    // construction. The layer dies with the scene generation (load tail), the
    // same way the clip slots and every other runtime write do.
    bool beginRuntimePose(std::string& error);
    bool endRuntimePose();
    bool runtimePoseActive() const { return runtimePoseActive_; }
    std::size_t runtimePoseOverrideCount() const { return runtimeOverrides_.size(); }
    bool setEntityRuntimeTransform(std::size_t entity, const EntityTransform& transform);
    // v1.6.1 Play 编辑解锁：把编辑基线折叠进共享姿态表（无运行期覆盖、
    // clip 冻结在开层时刻）——Scene 视口的拾取/gizmo 读「所见即所得」的
    // 编辑姿态。非运行层时为 no-op（编辑姿态 = 现行姿态，无需折叠）。
    // 不置脏：折叠即目的；下一次 renderViewport 按其模式正常重折叠。
    void foldEditedPose();
    // The one pose-dirty choke point (v1.5): the edited write, the runtime
    // override write and the layer clear all end here, so the channel stays a
    // single flag consumed once by flushEntityTransforms.
    void markEntityTransformsDirty();
    // Runtime visibility (M12-02 E2). The write stores the node's own flag; the
    // read returns the effective answer -- this node and every ancestor. A
    // hidden primitive leaves the draw, shadow and transmission lists before the
    // cull test, so it is counted as neither visible nor culled. A write does not
    // survive a load; the importer leaves every node visible.
    bool setEntityVisible(std::size_t entity, bool visible);
    bool entityVisible(std::size_t entity, bool& out) const;
    // Runtime scene-structure edits (M17-01). Append-only: the node table never
    // shifts, a removal tombstones the subtree (in_scene = 0, primitives
    // disabled) and new nodes append at the end, so indices and MrEntityId stay
    // valid within one load generation. add creates an empty grouping node;
    // duplicate deep-copies the subtree and its static primitives, sharing the
    // source's vertex/index ranges; reparent only changes the parent and keeps
    // the node's local TRS. Every write drains the GPU (waitForAllFences) before
    // touching shared tables. None of them survives a load or a world-source
    // change, and none of them increments worldGeneration_.
    static constexpr std::size_t kMaxRuntimeNodes = 65536;
    bool addEntityNode(int parent, uint32_t& out, std::string& error);
    bool duplicateEntityNode(std::size_t source, uint32_t& out, std::string& error);
    bool removeEntityNode(std::size_t node, std::string& error);
    bool reparentEntityNode(std::size_t node, int newParent, std::string& error);
    // Runtime light writes (M12-03 E3). The table is scene_.lights in import
    // order; the read is the source record (light_scale is not folded in), and
    // the write stores the five values and marks the pools for a one-frame
    // fold. Identity fields stay with the importer.
    std::size_t lightCount() const { return scene_.lights.size(); }
    bool setLightParams(std::size_t light, const LightValues& values);
    // Runtime light add/remove (M7-05). An added light must attach to a loaded
    // node: its position and direction are read from that node's pose and follow
    // it every frame. The imported prefix [0, importedLightCount) cannot be
    // removed, so the key light, the shadow map and the environment keep their
    // owner; a removal compacts only the runtime suffix. Both writes mark the
    // light table dirty, and Auto Forward+ activation is re-decided on the next
    // drawn frame. A family change is deferred: flushLightWrites records it and
    // applyPendingForwardPlusSwitch commits it before the next command buffer.
    static constexpr std::size_t kMaxLightTable = 1024;
    std::size_t importedLightCount() const { return importedLightCount_; }
    bool addLight(std::size_t node, asset::LightType type, const LightValues& values);
    bool removeLight(std::size_t light);
    // Runtime material reference override (M7-04). A primitive already carries
    // a material index; the write stores the load-time index once and points it
    // at another index in the same loaded table, copying the target's alpha
    // mode and sidedness into the two caches the frame path reads. The reset
    // restores all three. A target that would need a transmission pass this
    // load did not create is the facade's one refusal, asked here before any
    // write. Overrides do not survive a reload.
    bool setPrimitiveMaterial(std::size_t primitive, std::size_t material);
    bool resetPrimitiveMaterial(std::size_t primitive);
    bool primitiveMaterialOverridden(std::size_t primitive) const;
    bool primitiveMaterialNeedsMissingTransmission(std::size_t material) const;
    // Scene introspection (M11-02 E2). The snapshot accepts every slot of the
    // node table, in or out of the selected glTF scene, because the count is an
    // upper bound and the caller is told which slots are not drawn.
    bool nodeSnapshot(std::size_t node, NodeSnapshot& out) const;
    // Editor picking (M11-04 E4). The ray query reads the CPU copies a load keeps
    // only when MrDesc.retain_geometry asked for them, so geometryRetained() is
    // the answer to "does this path exist at all" and the facade reports
    // MR_ERR_UNAVAILABLE when it does not. The direction is normalized here and
    // the box test runs against the node world boxes the pose pass maintains,
    // which is what makes both queries follow mr_entity_set_transform.
    bool geometryRetained() const { return config_.retainGeometry; }
    bool queryRay(const glm::vec3& origin, const glm::vec3& direction, RayHit& out) const;
    // Total number of matching nodes, which may exceed what was written: the list
    // receives the first `capacity` node indices and is emptied first.
    std::size_t queryBox(
        const glm::vec3& center,
        const glm::vec3& halfExtent,
        std::size_t capacity,
        std::vector<std::size_t>& outNodes) const;
    // Successful installs since construction; 0 while no scene is installed.
    std::uint64_t worldGeneration() const { return worldGeneration_; }
    const std::string& modelName() const { return modelName_; }
    std::pair<glm::vec3, glm::vec3> sceneBounds() const
    {
        return { scene_.boundsMin, scene_.boundsMax };
    }

    // M22 terrain. At most one terrain exists per renderer (MR_TERRAIN_MAX_COUNT).
    // createTerrain validates and copies the descriptor synchronously, uploads
    // the height and splat maps and starts the async layer decode; layer
    // textures draw with neutral fallbacks until the worker completes. All
    // five queries below take the terrain id and refuse an unknown or destroyed
    // id by returning false without touching the output.
    bool createTerrain(const terrain::Desc& desc, std::uint32_t& outId,
        std::string& error);
    // M22-04: creates the terrain from a mounted package. entryName names a
    // data entry holding an MTR1 payload; albedoEntries / normalEntries name
    // data entries of the same package for the active layers (see
    // createTerrainFromPack in pass_terrain.cpp).
    bool createTerrainFromPack(std::uint32_t packId, const std::string& entryName,
        const std::array<std::string, terrain::kMaxLayers>& albedoEntries,
        const std::array<std::string, terrain::kMaxLayers>& normalEntries,
        std::uint32_t& outId, std::string& error);
    bool destroyTerrain(std::uint32_t id);
    bool terrainExists(std::uint32_t id) const;
    bool terrainSetParams(std::uint32_t id, std::uint32_t visible,
        std::uint32_t castShadows, float lodBias, std::string& error);
    bool terrainGetParams(std::uint32_t id, std::uint32_t& visible,
        std::uint32_t& castShadows, float& lodBias) const;
    bool terrainSampleHeight(std::uint32_t id, float x, float z,
        float& outHeight) const;
    bool terrainRaycast(std::uint32_t id, const glm::vec3& origin,
        const glm::vec3& direction, terrain::Result& out) const;

    // M27 water. Up to 8 bodies with monotonic session ids; creation requires
    // a ready scene and is cleared on every successful adopt. The synchronous
    // sample query uses the same analytic wave field as the GPU stage.
    struct WaterBody
    {
        std::uint32_t id = 0;
        water::Desc desc;
        water::Params params;
    };
    bool createWater(const water::Desc& desc, std::uint32_t& outId,
        std::string& error);
    bool destroyWater(std::uint32_t id);
    bool waterExists(std::uint32_t id) const;
    bool waterSetParams(std::uint32_t id, const water::Params& params);
    bool waterGetParams(std::uint32_t id, water::Params& out) const;
    bool waterSample(std::uint32_t id, float x, float z,
        water::Sample& out) const;
    std::size_t waterBodyCount() const { return waterBodies_.size(); }

    // M23 fog and weather tunables. Defaults are the all-zero identity state:
    // fog mode 0 leaves every shade formula untouched and weather zero draws no
    // precipitation and changes no surface response. Both survive a scene
    // adopt (G4) and are reset only by shutdown.
    struct FogParams
    {
        std::uint32_t mode = 0;
        float density = 0.0f;
        float heightFalloff = 0.0f;
        float baseHeight = 0.0f;
        float startDistance = 0.0f;
        float maxOpacity = 0.0f;
        glm::vec3 color{ 0.0f };
        float sunScatter = 0.0f;
    };
    struct WeatherParams
    {
        float windX = 0.0f;
        float windZ = 0.0f;
        float wetness = 0.0f;
        float snowCover = 0.0f;
        float rain = 0.0f;
        float snow = 0.0f;
    };

    void setFogParams(const FogParams& params) { fog_ = params; }
    FogParams fogParams() const { return fog_; }
    void setWeatherParams(const WeatherParams& params) { weather_ = params; }
    WeatherParams weatherParams() const { return weather_; }
    // G5: creation only inside the scene-ready, no-pending-load window.
    bool createParticleEmitter(const particle::EmitterDesc& desc,
        std::uint32_t& outId, std::string& error);
    bool setParticleEmitterParams(std::uint32_t id, const particle::EmitterDesc& desc,
        std::string& error);
    bool destroyParticleEmitter(std::uint32_t id, std::string& error);
    bool emitParticles(std::uint32_t id, std::uint32_t count, std::string& error);
    particle::Stats particleStats() const { return particleSim_.stats(); }
    // Advances the CPU simulation and the deterministic precipitation clock.
    // The C facade calls this once per fixed tick after the registered systems
    // and before advanceAnimation, and once per legacy begin_frame.
    void advanceParticles(float dt, std::uint64_t seed, std::uint64_t tickIndex);

    // M26: runtime sky parameters and the amortised environment rebake.
    enum class SkyMode : std::uint32_t { Legacy = 0, Runtime = 1 };
    enum class SkyBakeMode : std::uint32_t { Quick = 0, Full = 1 };
    struct SkyParams
    {
        SkyMode mode = SkyMode::Legacy;
        glm::vec3 sunDirection{ 0.0f, 1.0f, 0.0f };
        glm::vec3 sunColor{ 1.0f, 1.0f, 1.0f };
        glm::vec3 zenithColor{ 0.05f, 0.12f, 0.35f };
        glm::vec3 horizonColor{ 0.55f, 0.68f, 0.85f };
        glm::vec3 groundColor{ 0.10f, 0.09f, 0.08f };
        bool operator==(const SkyParams& other) const
        {
            return mode == other.mode && sunDirection == other.sunDirection &&
                sunColor == other.sunColor && zenithColor == other.zenithColor &&
                horizonColor == other.horizonColor && groundColor == other.groundColor;
        }
        bool operator!=(const SkyParams& other) const { return !(*this == other); }
    };
    struct SkyStatus
    {
        std::uint32_t pending = 0;
        std::uint32_t generation = 0;
        std::uint32_t bakedGeneration = 0;
        float lastBakeMs = 0.0f;
    };
    bool setSkyParams(const SkyParams& params, std::string& error);
    SkyParams skyParams() const { return sky_; }
    bool skyBake(SkyBakeMode mode, std::string& error);
    SkyStatus skyStatus() const;
    bool stepSkyBake(std::string& error);

    void setExposure(float exposure) { exposure_ = exposure; }
    float exposure() const { return exposure_; }
    // The clamped --light-scale the loaded scene is ranked and shaded with.
    float lightScale() const { return lightScale_; }

    // Runtime tunables behind the libmr C ABI (M8-00 tier A): every one writes
    // config_ and re-derives the member the frame path actually reads, with the
    // same expression initialize uses. Writing only the member would make the
    // next load tail restore the startup value, because initializeAnimation,
    // initializeLod and the shadow block all re-derive from config_.
    void setBloomThreshold(float threshold);
    void setBloomIntensity(float intensity);
    void setShadowsEnabled(bool enabled);
    void setShadowDebug(bool enabled);
    void setShadowMapDebug(bool enabled);
    void setShadowBias(float bias);
    void setShadowNormalOffsetTexels(float texels);
    void setShadowPcfRadius(float radius);
    void setShadowCascadeLambda(float lambda);
    void setShadowCascadeMaxDistance(float distance);
    void setShadowCascadeBlend(float blend);
    void setAoIntensity(float intensity);
    void setAoRadius(float radius);
    void setInstancingEnabled(bool enabled);
    void setLodEnabled(bool enabled);
    void setLodMaxLevel(int level);
    void setAnimationSpeed(float speed);
    void setPassTimingsEnabled(bool enabled);
    void setLoadBudgetKib(std::uint32_t kib);
    void setLoadTimeSliceMs(std::uint32_t ms);

    // The read side of the same tunables. These report what the frame path uses,
    // which for the clamped weights is the clamped value rather than the number
    // a host asked for; the three without a member are read straight out of
    // config_ because their only consumers read config_ at the point of use.
    float bloomThreshold() const { return bloomThreshold_; }
    float bloomIntensity() const { return bloomIntensity_; }
    // The switch the host asked for, not the pass state: shadowsEnabled() is the
    // OR of the three debug views with it, so reporting that as the knob value
    // would turn a read-modify-write round trip into a shadow switch that can
    // never be turned off again.
    bool shadowsRequested() const { return config_.shadows; }
    bool shadowDebug() const { return config_.shadowDebug; }
    bool shadowMapDebug() const { return config_.shadowMapDebug; }
    float shadowBias() const { return shadowBias_; }
    float shadowNormalOffsetTexels() const { return shadowNormalOffsetTexels_; }
    float shadowPcfRadius() const { return shadowPcfRadius_; }
    float shadowCascadeLambda() const { return shadowCascadeLambda_; }
    float shadowCascadeMaxDistance() const { return shadowCascadeMaxDistance_; }
    float shadowCascadeBlend() const { return shadowCascadeBlend_; }
    float aoIntensity() const { return config_.aoIntensity; }
    float aoRadius() const { return config_.aoRadius; }
    bool instancingEnabled() const { return instancingEnabled_; }
    bool passTimingsEnabled() const { return passTimingsEnabled_; }
    std::uint32_t loadBudgetKib() const { return config_.loadBudgetKib; }
    std::uint32_t loadTimeSliceMs() const { return config_.loadTimeSliceMs; }

    // Runtime requests behind the libmr C ABI that need a rebuild (M8-00 batch
    // E3, tier B). Eight of these write config_ only: the member the frame path
    // reads is re-derived by the next load tail, which is where each of them is
    // consumed, so a write between two frames is deliberately inert until that
    // tail runs. Six are the exception and the reason this block is not uniform:
    // the four pass toggles and the debug view have members that the frame path
    // itself reads, and setShadowFrustumDebug ORs into the shadow pass gate the
    // same way the other three shadow views do.
    void setBloomEnabled(bool enabled);
    void setFxaaEnabled(bool enabled);
    void setOitEnabled(bool enabled);
    void setTransmissionEnabled(bool enabled);
    void setTaaEnabled(bool enabled);
    void setSkinningEnabled(bool enabled);
    void setMorphEnabled(bool enabled);
    void setIblEnabled(bool enabled);
    void setShadowMapSize(int size);
    void setShadowCascades(std::uint32_t cascades);
    void setAnimationEnabled(bool enabled);
    void setAnimationSelection(const std::string& selection);
    void setLodDebug(bool enabled);
    void setDebugView(DebugView view);
    void setShadowFrustumDebug(bool enabled);
    void setLightScale(float scale);

    // The read side of those requests. Each reports what the host asked for
    // rather than the state the current frame is drawing with, because between a
    // write and the next load tail the two differ on purpose -- the same split
    // shadowsRequested() draws for tier A. debugView() above already reads
    // config_, so the overlay view needs no second getter.
    bool bloomRequested() const { return config_.bloom; }
    bool fxaaRequested() const { return config_.fxaa; }
    bool taaRequested() const { return config_.taa; }
    bool oitRequested() const { return config_.oit; }
    bool transmissionRequested() const { return config_.transmission; }
    bool skinningRequested() const { return config_.skinning; }
    bool morphRequested() const { return config_.morph; }
    bool iblRequested() const { return config_.ibl; }
    int shadowMapSizeRequested() const { return config_.shadowMapSize; }
    std::uint32_t shadowCascadesRequested() const { return config_.shadowCascades; }
    bool animationRequested() const { return config_.animation; }
    const std::string& animationSelectionRequested() const { return config_.animationSelection; }
    bool lodDebugRequested() const { return config_.lodDebug; }
    bool shadowFrustumDebugRequested() const { return config_.shadowFrustumDebug; }
    float lightScaleRequested() const { return config_.lightScale; }

    // The requests behind group 15 of the libmr C ABI (M8-00 batch E4, tier C).
    // All four decide which fragment stages and pipelines exist, and all four are
    // read straight out of config_ -- at the load tail that builds them and in
    // the frame path that draws with them -- so storing the request is all this
    // side can do. The gating that keeps a write from landing between two draws
    // is the facade's: it accepts these only while a load window is open, so the
    // tail of that load builds what was asked before the first frame uses it.
    // Nothing here releases a pipeline; see msaaSamples().
    void setScreenAoEnabled(bool enabled);
    void setMaterialTierEnabled(bool enabled);
    void setForwardPlusMode(cluster::ForwardPlusMode mode);
    void setGltfLightsEnabled(bool enabled);

    // The read side of those four. msaaSamples(), further down with the other
    // diagnostics, already reports the count the support probe chose in
    // initialize and the pipelines bake; a different count would mean releasing
    // objects that outlive every load, so the facade refuses it and treats the
    // live one as a no-op.
    bool screenAoRequested() const { return config_.screenAo; }
    bool materialTierRequested() const { return config_.materialTier; }
    cluster::ForwardPlusMode forwardPlusRequested() const { return config_.forwardPlus; }
    bool gltfLightsRequested() const { return config_.gltfLights; }

    std::uint32_t lastDrawCalls() const { return lastDrawCalls_; }
    std::uint32_t lastShadowDrawCalls() const { return lastShadowDrawCalls_; }
    std::uint32_t lastInstances() const { return lastInstances_; }
    std::uint32_t lastShadowInstances() const { return lastShadowInstances_; }
    std::uint32_t lastBatches() const { return lastBatches_; }
    std::uint32_t lastCulledPrimitives() const { return lastCulledPrimitives_; }
    std::uint32_t lastVisiblePrimitives() const { return lastVisiblePrimitives_; }
    // Shadow casters the last buildDrawList accepted, before batching. The
    // --cull-probe compares against this and not lastShadowInstances(), which
    // only the shadow pass itself fills and therefore lags a probe pose behind.
    std::uint32_t lastShadowCasters() const { return lastShadowCasters_; }
    // M25-01 draw-list cache counters: hits skip the rebuild, rebuilds count
    // misses. Read-only, for verification logs and soak checks.
    std::uint64_t drawListCacheHits() const { return drawListCacheHits_; }
    std::uint64_t drawListCacheRebuilds() const { return drawListCacheRebuilds_; }
    bool lastFrameSkipped() const { return lastFrameSkipped_; }
    // Deferred-destroy groups queued but not yet released. The soak heartbeat
    // watches this for growth; steady-state rendering queues none.
    std::size_t retiredTargetGroupCount() const { return retiredTargets_.size(); }

    bool lodEnabled() const { return lodEnabled_; }
    std::uint32_t lodMaxLevel() const { return lodMaxLevel_; }
    std::size_t lodChainCount() const { return scene_.lodChains.size(); }
    std::size_t lodLevelCount() const { return lodLevelTotal_; }
    // Level a chain drew in the last buildDrawList, or -1 when it was dropped.
    int lodChoice(std::size_t chain) const
    {
        return chain < lodChoice_.size() ? lodChoice_[chain] : -1;
    }
    std::uint32_t lastLodCulledPrimitives() const { return lastLodCulledPrimitives_; }
    std::uint32_t lastLodPrimitives(std::size_t level) const
    {
        return level < lodChoiceLevels_.size() ? lodChoiceLevels_[level] : 0u;
    }
    std::uint64_t lastTrianglesDrawn() const { return lastTrianglesDrawn_; }
    std::uint64_t lastTrianglesAtLod0() const { return lastTrianglesAtLod0_; }
    DebugView debugView() const { return config_.debugView; }
    // Boxes the last debug overlay build emitted, and whether the AABB view hit
    // its cap. Read-only, for verification logs.
    std::uint32_t lastDebugOverlayBoxes() const { return debugOverlayBoxesDrawn_; }
    std::uint32_t lastDebugOverlayVertices() const { return debugOverlayVertexCount_; }

    // One-line ledger of every device-resident allocation this renderer owns,
    // grouped by category. Read-only: it changes neither allocation nor output.
    void logResidentMemory() const;

    bool shadowsEnabled() const { return shadowsEnabled_; }
    const glm::mat4& shadowViewProjection() const { return shadowViewProjection_; }
    // --cull-probe support: rebuild the draw list for one explicit view without
    // presenting anything, and expose the spheres its evaluator has to agree with.
    void buildProbeDrawList(const glm::mat4& viewProjection);
    const std::vector<lod::Sphere>& lodSpheres() const { return lodSpheres_; }

    bool hasAnimation() const { return animationIndex_ >= 0; }
    int animationIndex() const { return animationIndex_; }
    const std::string& animationName() const { return animationName_; }
    float animationTime() const { return animationTime_; }
    float animationDuration() const { return animationDuration_; }
    float animationSpeed() const { return animationSpeed_; }
    bool animationPaused() const { return animationPaused_; }
    bool animationLoop() const { return animationLoop_; }
    void setAnimationPaused(bool paused);
    void toggleAnimationPaused();
    void setAnimationLoop(bool loop);
    void toggleAnimationLoop();
    void seekAnimation(float time);
    void resetAnimation();
    void advanceAnimation(float deltaSeconds);

    // Per-entity animation bindings (v1.2). A slot pins one scene node to one
    // clip at its own clock; the slot owns the node's whole subtree (channels
    // targeting inside it follow the slot's clip, the global clip skips the
    // subtree; unbound nodes keep following the global clip). Slots carry their
    // own time/speed/paused/loop and are cleared whenever a scene install
    // re-numbers node indices (initializeAnimation).
    struct AnimationSlot
    {
        std::size_t node = 0;
        std::size_t clip = 0;
        float time = 0.0f;
        float speed = 1.0f;
        bool paused = false;
        bool loop = true;
    };
    bool bindEntityClip(std::size_t entity, std::size_t clip);
    bool unbindEntityClip(std::size_t entity);
    bool seekEntityClip(std::size_t entity, float time);
    bool setEntityClipPlayback(std::size_t entity, float speed, bool paused, bool loop);
    bool entityClipBound(std::size_t entity, std::size_t& outClip) const;
    bool entityClipTime(std::size_t entity, float& outTime) const;
    bool entityClipPlayback(std::size_t entity, float& outSpeed, bool& outPaused,
        bool& outLoop) const;
    std::size_t entityClipSlotCount() const { return animationSlots_.size(); }
    // v1.2: slot-table enumeration for serialization (snapshot save).
    bool entitySlotAt(std::size_t slotIndex, AnimationSlot& out) const
    {
        if (slotIndex >= animationSlots_.size()) {
            return false;
        }
        out = animationSlots_[slotIndex];
        return true;
    }
    // v1.2: the clips whose channels target inside the entity's subtree, in
    // load order — what mr_entity_clip_info publishes.
    std::vector<std::size_t> entityTouchingClips(std::size_t entity) const;

    // M24: TAA resolve knobs, clip layers and FIFO clip events.
    bool setTaaParams(float historyWeight, float sharpening, std::string& error);
    bool getTaaParams(float& historyWeight, float& sharpening) const;
    bool setEntityClipLayer(std::size_t entity,
        const animation::LayerParams& params, std::string& error);
    bool clearEntityClipLayer(std::size_t entity, std::uint32_t layer,
        std::string& error);
    bool crossfadeEntityClip(std::size_t entity, std::uint32_t clip,
        std::uint32_t flags, float startTime, float speed, float duration,
        std::string& error);
    bool addClipEvent(const animation::EventDesc& desc, std::string& error);
    bool pollClipEvents(std::uint32_t entity, animation::EventTrigger* out,
        std::uint32_t capacity, std::uint32_t& outCount);
    std::size_t clipEventCount() const { return animationLayers_.eventCount(); }
    bool hasEntityClipLayers(std::uint32_t entity) const
    {
        return animationLayers_.hasLayers(entity);
    }

    // M25: instance groups and HZB occlusion culling.
    bool createInstanceGroup(const instances::GroupDesc& desc,
        std::uint32_t& outGroup, std::string& error);
    bool destroyInstanceGroup(std::uint32_t group, std::string& error);
    bool setInstanceGroupTransforms(std::uint32_t group,
        const instances::Transform* instances, std::uint32_t count,
        std::string& error);
    bool updateInstanceGroupTransforms(std::uint32_t group, std::uint32_t first,
        const instances::Transform* instances, std::uint32_t count,
        std::string& error);
    bool setInstanceGroupVisible(std::uint32_t group, bool visible,
        std::string& error);
    bool setOcclusionCulling(bool enabled, std::string& error);
    // M25-03: explicit opt-in CPU coarse occlusion fallback that never uses an
    // indirect draw. Off by default; requires MrDesc.msaa == 1.
    bool setOcclusionCullingCpu(bool enabled, std::string& error);
    bool ensureInstanceCapacity(std::uint32_t needed, std::string& error);
    bool ensureHzbResources(std::string& error);
    void pollHzbStats();
    bool occlusionCullingRequested() const { return occlusionCullingRequested_; }
    bool occlusionCullingCpuRequested() const
    {
        return occlusionCullingCpuRequested_;
    }

    // Fixed-step fold (M9-01): consumes the entity and light write flags the
    // same way the top of renderContent does, so a step that wrote either table
    // is applied before the next system of the same tick runs. A frame driven
    // by ticks reaches renderContent with both flags already clear.
    void flushRuntimeWrites();

    double lastRecordMilliseconds() const { return lastRecordMs_; }
    int msaaSamples() const { return msaaSamples_; }
    int targetWidth() const { return targetWidth_; }
    int targetHeight() const { return targetHeight_; }

private:
    // The four shadow switches OR into one gate, the same expression initialize
    // uses at the top of the member copies. Only the runtime setters route through
    // here; the startup path keeps its literal line.
    void applyShadowSwitches();

    struct SamplerEntry
    {
        asset::SamplerDesc description;
        gpu::Sampler sampler;
    };

    struct ImageTextures
    {
        // Borrowed from the view cache, which is the only owner. Two scenes that
        // ask for the same image view therefore bind the same handle.
        SDL_GPUTexture* srgb = nullptr;
        SDL_GPUTexture* linear = nullptr;
    };

    struct TextureSlot
    {
        SDL_GPUTexture* texture = nullptr;
        SDL_GPUSampler* sampler = nullptr;
    };

    // The device objects one retained entry owns. `AssetRegistry` keeps the
    // metadata and the refcounts; this is the GPU half of the same entry, keyed
    // by the registry key's id. The display members borrow from here so that an
    // entry can outlive the swap that installed it, which is what lets a second
    // load of the same model upload nothing at all.
    struct RetainedScene
    {
        // One image's two views, named by their shared tokens. A token is empty
        // when this image has no such view; the bytes say what it costs, because
        // the entry has to report a retain it did not create as a borrow.
        struct Views
        {
            std::string srgb;
            std::string linear;
            std::size_t srgbBytes = 0;
            std::size_t linearBytes = 0;

            bool empty() const { return srgb.empty() && linear.empty(); }
            std::size_t bytes() const { return srgbBytes + linearBytes; }
        };

        gpu::Buffer vertexBuffer;
        gpu::Buffer indexBuffer;
        gpu::Buffer morphDeltasBuffer;
        std::vector<Views> images;

        // The counts a hit has to report: scene_ keeps no vertices once the
        // snapshot emptied them, so the summary reads these instead.
        std::uint32_t vertexCount = 0;
        std::uint32_t indexCount = 0;
        std::size_t vertexBytes = 0;
        std::size_t indexBytes = 0;
        std::size_t deltaBytes = 0;
        // Sum over the *distinct* tokens, which is what the device holds; two
        // images of one file share one texture and count once.
        std::size_t viewBytes = 0;

        std::size_t geometryTotal() const
        {
            return vertexBytes + indexBytes + deltaBytes;
        }
    };

    // The cache entry an image view resolves to: either a handle already on the
    // device, or the empty slot this caller must create into.
    struct ViewLookup
    {
        SDL_GPUTexture* resident = nullptr;
        gpu::Texture* slot = nullptr;
    };

    // Everything one swap has to report once its scene is installed. The hit
    // path fills the upload fields with zeros, so both paths print the same
    // shaped lines and the gates that count them cannot degrade.
    struct SwapReport
    {
        double drainMs = 0.0;
        double waitMs = 0.0;
        double retireMs = 0.0;
        double derivedMs = 0.0;
        double deviceMs = 0.0;
        double prepareMs = 0.0;
        double finishMs = 0.0;
        double decodeMs = 0.0;
        std::size_t jobs = 0;
        std::size_t deviceBytes = 0;
        std::size_t uploadFrames = 0;
        std::size_t peakFrameBytes = 0;
        std::size_t mipViews = 0;
        std::size_t mipLevels = 0;
        std::size_t mipStagedBytes = 0;
        std::size_t mipGeneratedBytes = 0;
        std::size_t mipJobs = 0;
        std::size_t releasedBytes = 0;
        bool hit = false;
    };

    struct MaterialBinding
    {
        // The scene and OIT pipelines bind only the first twelve slots; the
        // transmission fragment adds transmission, thickness and the two
        // diffuse-transmission maps at 12..15.
        TextureSlot slots[shader::kMaterialBindingSlots];
        // M6-04 tier for the opaque batch: the material prefix length when the
        // bound maps are dense from slot 0, else Full.
        shader::MaterialTier tier = shader::MaterialTier::Full;
    };

    struct DrawItem
    {
        std::uint32_t primitive = 0;
        float depthSquared = 0.0f;
    };

    struct OverlayVertex
    {
        glm::vec4 position;
        glm::vec4 color;
    };

    // Pure material/geometry -> pipeline mappings. They are public only so
    // `mr_render` can pin their algebra; nothing outside the renderer uses them.
public:
    enum class BatchPipeline
    {
        Opaque,
        Blend,
        Oit,
        Transmission
    };

    // The vertex stage is selected by the two orthogonal features, so each
    // shading state needs one pipeline per variant the scene actually uses.
    enum class VertexVariant : std::uint8_t
    {
        Static = 0,
        Morph = 1,
        Skin = 2,
        SkinMorph = 3
    };

    static constexpr std::size_t kVertexVariants = 4;
    // Opaque, Blend and OIT form the original block whose indices the earlier
    // milestones pinned; Transmission is appended after it.
    static constexpr std::size_t kCoreBatchPipelines = 3;
    static constexpr std::size_t kBatchPipelines = 4;
    // One family is the variant, batch and sidedness product the pre-M6-01
    // shading states always owned. Forward+ repeats exactly these slots from
    // kForwardPlusPipelineBase; only the active family's pipelines are created
    // at runtime.
    static constexpr std::size_t kScenePipelineCoreSlots =
        kVertexVariants * kBatchPipelines * 2;
    // M6-04 adds one opaque block per narrow tier, and only to the legacy
    // family: the Forward+ stages keep the twelve-map entry, so the extra
    // sixteen slots sit above the original block rather than renumbering it.
    static constexpr std::size_t kNarrowOpaquePipelineSlots =
        (shader::kMaterialTierCount - 1u) * kVertexVariants * 2u;
    // The pre-M6-01 shading family owns slots 0..31 forever and the narrow
    // opaque tiers own 32..47.
    static constexpr std::size_t kScenePipelineFamilySlots =
        kScenePipelineCoreSlots + kNarrowOpaquePipelineSlots;
    static constexpr std::size_t kForwardPlusPipelineBase = kScenePipelineFamilySlots;
    // M6-03 appends one AO twin block per shading family above that table, so
    // every pre-M6-03 index keeps its meaning. The block repeats the core slots,
    // not the narrow tiers: MR_SCREEN_AO requires the twelve-map entry, so a
    // narrow opaque draw has no AO pipeline and falls back to the Full stage.
    static constexpr std::size_t kScenePipelinePreAoSlots =
        kForwardPlusPipelineBase + kScenePipelineCoreSlots;
    static constexpr std::size_t kScenePipelineAoBase = kScenePipelinePreAoSlots;
    static constexpr std::size_t kScenePipelineAoForwardPlusBase =
        kScenePipelineAoBase + kScenePipelineCoreSlots;
    static constexpr std::size_t kScenePipelineSlots =
        kScenePipelineAoForwardPlusBase + kScenePipelineCoreSlots;
    static constexpr std::uint8_t kNoVariantBound = 0xff;

    // Debug-name suffix; empty for the static variant so the pre-M3 pipelines
    // keep the names the docs and captures already use.
    static constexpr const char* variantSuffix(VertexVariant variant)
    {
        switch (variant) {
        case VertexVariant::Static:
            return "";
        case VertexVariant::Morph:
            return "-morph";
        case VertexVariant::Skin:
            return "-skin";
        case VertexVariant::SkinMorph:
            return "-skin-morph";
        }
        return "";
    }

    // Same rule for the M6-04 tiers: Full keeps the pre-M6-04 pipeline names.
    static constexpr const char* tierSuffix(shader::MaterialTier tier)
    {
        switch (tier) {
        case shader::MaterialTier::Full:
            return "";
        case shader::MaterialTier::BaseColor:
            return "-mat1";
        case shader::MaterialTier::None:
            return "-mat0";
        }
        return "";
    }

    static constexpr std::size_t scenePipelineSlot(
        VertexVariant variant,
        BatchPipeline kind,
        bool forwardPlus = false,
        shader::MaterialTier tier = shader::MaterialTier::Full,
        bool screenAo = false)
    {
        // The AO twins are the last block, so an AO request never disturbs a
        // pre-M6-03 index. A narrow tier is impossible here: `opaqueTier` pins
        // the tier to Full while AO is on, and the callers obey.
        if (screenAo) {
            const std::size_t aoBase = forwardPlus
                ? kScenePipelineAoForwardPlusBase
                : kScenePipelineAoBase;
            if (kind == BatchPipeline::Transmission) {
                return aoBase + kVertexVariants * kCoreBatchPipelines * 2 +
                    static_cast<std::size_t>(variant) * 2;
            }
            return aoBase + (static_cast<std::size_t>(variant) * kCoreBatchPipelines +
                static_cast<std::size_t>(kind)) * 2;
        }
        // The transmission block sits above the twenty-four original slots so
        // every earlier index keeps its meaning.
        const std::size_t base = forwardPlus ? kForwardPlusPipelineBase : 0u;
        if (kind == BatchPipeline::Transmission) {
            return base + kVertexVariants * kCoreBatchPipelines * 2 +
                static_cast<std::size_t>(variant) * 2;
        }
        // A narrow tier is an opaque pipeline of the legacy family; the callers
        // resolve anything else to Full, so the block below is never reached
        // with a blended, OIT or Forward+ request.
        if (tier != shader::MaterialTier::Full) {
            return kScenePipelineCoreSlots +
                (static_cast<std::size_t>(tier) - 1u) * kVertexVariants * 2u +
                static_cast<std::size_t>(variant) * 2;
        }
        return base + (static_cast<std::size_t>(variant) * kCoreBatchPipelines +
            static_cast<std::size_t>(kind)) * 2;
    }

    // The tier a batch actually draws with. Only opaque draws of the legacy
    // family have narrow pipelines, so everything else keeps the twelve-map
    // entry that every earlier milestone pinned.
    // M6-03 adds the second condition: an AO draw needs the AO pipeline, and an
    // AO stage exists only for the twelve-map entry, so active AO pins every
    // opaque batch back to Full.
    static constexpr shader::MaterialTier opaqueTier(
        shader::MaterialTier tier,
        BatchPipeline kind,
        bool forwardPlus,
        bool tiersEnabled,
        bool screenAo = false)
    {
        if (!tiersEnabled ||
            screenAo ||
            forwardPlus ||
            kind != BatchPipeline::Opaque ||
            tier == shader::MaterialTier::Full) {
            return shader::MaterialTier::Full;
        }
        return tier;
    }

    static constexpr VertexVariant variantFor(bool skinned, bool morphed)
    {
        if (skinned) {
            return morphed ? VertexVariant::SkinMorph : VertexVariant::Skin;
        }
        return morphed ? VertexVariant::Morph : VertexVariant::Static;
    }

    static constexpr std::uint8_t variantBit(VertexVariant variant)
    {
        return static_cast<std::uint8_t>(1u << static_cast<std::uint8_t>(variant));
    }

    // One material state maps to exactly one of the four batch pipelines, and
    // the helpers below are the only reading of it: only Blend gets SRC_ALPHA
    // blending, only OIT swaps in the additive two-target pass, and only Opaque
    // and Transmission write depth (the transmission pass keeps the opaque depth
    // buffer so the nearest layer wins). The pipeline cache key has no
    // blend-state fields, so the kind below is what keeps those states from
    // sharing a compiled pipeline.
    // M6-04 adds a second axis to the opaque block only: a draw's material tier
    // picks which fragment stage reads its maps, and every other batch keeps the
    // twelve-map entry. `pipelineKindFor` stays tier-blind on purpose — the key
    // distinguishes the tiers through the fragment shader pointer, which is why
    // `scenePipelineSlot` resolves its transmission block before it looks at the
    // tier and `batchWritesDepth` keeps depth writes for all three opaque blocks
    // unchanged.
    static constexpr bool batchBlends(BatchPipeline kind)
    {
        return kind == BatchPipeline::Blend;
    }

    static constexpr bool batchUsesOitTargets(BatchPipeline kind)
    {
        return kind == BatchPipeline::Oit;
    }

    static constexpr bool batchWritesDepth(BatchPipeline kind)
    {
        return kind == BatchPipeline::Opaque || kind == BatchPipeline::Transmission;
    }

    static constexpr gpu::PipelineKind pipelineKindFor(BatchPipeline kind)
    {
        switch (kind) {
        case BatchPipeline::Opaque:
            return gpu::PipelineKind::Opaque;
        case BatchPipeline::Blend:
            return gpu::PipelineKind::Blend;
        case BatchPipeline::Oit:
            return gpu::PipelineKind::Oit;
        case BatchPipeline::Transmission:
            return gpu::PipelineKind::Transmission;
        }
        return gpu::PipelineKind::Opaque;
    }

    // The decomposition of `variantFor`; the two together are what let the
    // instance key, the vertex layout and the shader choice agree on one variant.
    static constexpr bool variantSkinned(VertexVariant variant)
    {
        return variant == VertexVariant::Skin || variant == VertexVariant::SkinMorph;
    }

    static constexpr bool variantMorphed(VertexVariant variant)
    {
        return variant == VertexVariant::Morph || variant == VertexVariant::SkinMorph;
    }

private:
    static constexpr std::uint32_t kNoMorphBlock = 0xffffffffu;

    // An AABB has 12 edges and the overlay pipeline is a line list, so a box is
    // 24 vertices. The cap bounds both the scratch and the per-slot buffer no
    // matter how many chains an asset declares.
    static constexpr std::uint32_t kLodOverlayMaxBoxes = 512u;
    static constexpr std::uint32_t kLodOverlayBoxVertices = 24u;

    // The AABB debug view draws one box per visible primitive, capped so the
    // line buffer stays bounded on a 60 m block. The frustum view needs exactly
    // two boxes: the frozen automatic camera frustum and the scene bounds.
    static constexpr std::uint32_t kDebugOverlayMaxBoxes = 4096u;
    static constexpr std::uint32_t kDebugFrustumBoxes = 2u;
    static constexpr std::uint32_t kDebugOverlayBoxVertices = kDebugBoxVertices;

    static constexpr std::size_t kFramesInFlight = 2;

    // M25-01: persistent static scene instance stream. One GPU buffer shared by
    // every frame slot because a copy pass executed in frame N's command buffer
    // is ordered after frame N-1's draws; `shadow` mirrors what the buffer
    // holds so only changed spans are uploaded again.
    struct SceneInstanceStream
    {
        gpu::Buffer buffer;
        std::vector<shader::SceneDrawVS> shadow;
    };

    struct SceneStreams
    {
        // M25-01: only the dynamic instance-group payloads are ring-buffered per
        // frame slot; the static scene payloads live in the shared persistent
        // buffer above. The per-slot transfer stages changed spans of both
        // streams for the one slot whose fence already passed.
        gpu::TransferBuffer instanceTransfer;
        gpu::Buffer groupInstanceBuffer;
        gpu::TransferBuffer groupInstanceTransfer;
        std::uint32_t groupInstanceCapacity = 0;
        // Concatenated world-space joint palettes read by the skinned vertex
        // shaders. Only allocated when the scene has a usable skinned node.
        gpu::Buffer skinPaletteBuffer;
        gpu::TransferBuffer skinPaletteTransfer;
        // Per-morph-draw header and weights, rewritten every frame like the
        // palette. Only allocated when a morph pipeline is used.
        gpu::Buffer morphStateBuffer;
        gpu::TransferBuffer morphStateTransfer;
        // --lod-debug wireframes of the level each chain draws. Rewritten every
        // frame like the instance stream, only allocated while the overlay is on.
        gpu::Buffer lodOverlayBuffer;
        gpu::TransferBuffer lodOverlayTransfer;
        // --debug-view aabb/frustum line list, rewritten every frame. Slots are
        // sized by the view: 3.00 MiB for the capped AABB view, 1.5 KiB for the
        // two-box frozen frustum.
        gpu::Buffer debugOverlayBuffer;
        gpu::TransferBuffer debugOverlayTransfer;
    };

    struct FrameResources : SceneStreams
    {
        // hdrColor is the 1x resolve target sampled by tonemap; msaaColor only
        // exists while MSAA is on. depth follows the same rule.
        gpu::Texture hdrColor;
        // The resolved HDR colour as it stood before the transmission pass,
        // which is what a transmissive surface refracts.
        gpu::Texture sceneColorCopy;
        // M27 water copies, allocated only when at least one body is visible.
        gpu::Texture waterColorCopy;
        gpu::Texture waterDepthCopy;
        gpu::Texture msaaColor;
        gpu::Texture depth;
        gpu::Fence fence;
        // Host line list (M11-05 E5). One slot per frame because two frames are
        // in flight, and the generation the slot carries is what tells a draw
        // whether it already holds the current copy. Sized on demand and grown
        // only, so a host that submits 1k endpoints then 100k pays one rebuild.
        gpu::Buffer hostLineBuffer;
        gpu::TransferBuffer hostLineTransfer;
        std::uint32_t hostLineGeneration = 0;
        // Sprite instance stream (M13-01 E1). One slot per frame, rewritten on
        // every drawn sprite frame because the sort follows the camera. Sized
        // on demand and grown only, like the host line pair above.
        gpu::Buffer spriteInstanceBuffer;
        gpu::TransferBuffer spriteInstanceTransfer;
        // Forward+ cluster data (M6-01 P2): the up-to-256 entry light list and
        // its 16 B params are rewritten every frame because the view-space
        // centers follow the camera; counts/indices are written by the compute
        // pass. Allocated only while the active scene uses the clustered family.
        gpu::Buffer clusterLightsBuffer;
        gpu::TransferBuffer clusterLightsTransfer;
        gpu::Buffer clusterParamsBuffer;
        gpu::TransferBuffer clusterParamsTransfer;
        gpu::Buffer clusterCountsBuffer;
        gpu::Buffer clusterIndicesBuffer;
        // Screen-space AO (M6-03): the depth-normal gbuffer and its own
        // write-only depth, then the raw visibility term and the blurred factor
        // the fragment stages read. Allocated only while --ssao is on; the
        // buffers carry a four-float header before the texels.
        gpu::Texture aoGbuffer;
        gpu::Texture aoDepth;
        gpu::Buffer aoRawBuffer;
        gpu::Buffer aoBuffer;
        // Weighted-blended OIT accumulation, allocated only while OIT is on.
        // The msaa* variants are resolve sources when MSAA is enabled.
        gpu::Texture oitAccum;
        gpu::Texture oitWeights;
        gpu::Texture msaaOitAccum;
        gpu::Texture msaaOitWeights;
        // Bloom pyramid; level 0 is half resolution and every level below it
        // halves again. Only allocated while bloom is on.
        gpu::Texture bloomMips[kBloomLevelCount];
        // Linear HDR tonemap output, allocated only while FXAA is on so the
        // anti-aliasing pass gets a sampleable source in every mode and the
        // screenshot path reuses the exact same shader chain.
        gpu::Texture ldrColor;
        // TAA (M16-01): two RGBA16F HDR colors per slot, ping-ponged so the
        // pass reads the previous resolve of this slot and writes the current
        // one. The slot's fence is waited before recording, which is what makes
        // reusing this slot's own history safe with two frames in flight.
        gpu::Texture taaColor[2];
        // M24 opaque motion vectors (RGBA16F, XY = prevUv - currentUv) and the
        // per-frame instance block carrying current / previous transforms.
        gpu::Texture motionTarget;
        // M25 HZB: single R32F max-depth pyramid level built from this slot's
        // previous-frame depth before the main pass clears it.
        gpu::Texture hzbTexture;
        gpu::Buffer motionDrawBuffer;
        gpu::TransferBuffer motionDrawTransfer;
        std::uint32_t motionDrawCapacity = 0;
        // Previous-frame joint palettes and morph state for the motion VS.
        gpu::Buffer prevSkinPaletteBuffer;
        gpu::Buffer prevMorphStateBuffer;
        // M23 particle layer. particleColor is the single-sample premultiplied
        // layer composited after the OIT resolve; particleDepth is the
        // single-sample main-view depth the soft-particle shader samples when
        // the scene target is multisampled (otherwise frame.depth is sampled).
        gpu::Texture particleColor;
        gpu::Texture particleDepth;
        gpu::Buffer particleInstanceBuffer;
        gpu::TransferBuffer particleInstanceTransfer;
        bool particleLayerValid = false;
        // The jittered view-projection this slot rendered the current frame
        // with, and the one its history was resolved against. Both include the
        // sub-pixel jitter so the reprojection matches the depth it samples.
        glm::mat4 taaViewProjection{ 1.0f };
        glm::mat4 taaPrevViewProjection{ 1.0f };
        // Index taaColor is written this frame; 1 - index holds the history.
        std::uint32_t taaIndex = 0;
        // False after a resize or a scene swap, and on the slot's first use.
        bool taaHistoryValid = false;
    };

    // The view and depth one renderContent call runs against. A viewport with
    // an explicit view supplies its own; every other caller leaves it null and
    // the frame path keeps reading the library camera and the slot's depth.
    struct FrameView
    {
        glm::mat4 view{1.0f};
        glm::mat4 projection{1.0f};
        glm::vec3 position{0.0f};
        float radius = 1.0f;
        float nearZ = 0.05f;
        float farZ = 1000.0f;
        bool perspective = true;
    };

    // One retirement group is everything a swap gave up: the textures and the
    // geometry buffers it may no longer name. Both wait out the fences of the
    // frames that were in flight at that moment, which is what lets a registry
    // hit evict an entry without waiting for anything.
    struct RetiredTargets
    {
        std::vector<gpu::Texture> textures;
        std::vector<gpu::Buffer> buffers;
        // The per-frame scratch staging buffers count like the rest: the hit path
        // replaces them without a fence wait, so their handles may still be bound
        // by the frames in flight.
        std::vector<gpu::TransferBuffer> transfers;
        std::size_t pendingFences = 0;
    };

    // One complete sky + IBL environment triplet. The BRDF LUT is static and
    // shared by every set, so it is owned separately.
    struct EnvironmentSet
    {
        gpu::Texture skyCube;
        gpu::Texture irradianceCube;
        gpu::Texture prefilteredCube;
        std::uint32_t skyCubeSize = 0;
        std::uint32_t skyCubeMips = 0;
        std::uint32_t irradianceSize = 0;
        std::uint32_t prefilterSize = 0;
        std::uint32_t prefilterMips = 0;
        explicit operator bool() const { return static_cast<bool>(skyCube); }
        std::size_t residentBytes(std::size_t hdrBytes) const
        {
            std::size_t skyTexels = 0;
            for (std::uint32_t level = 0; level < skyCubeMips; ++level) {
                const std::size_t side = skyCubeSize >> level;
                skyTexels += side * side;
            }
            std::size_t prefilterTexels = 0;
            for (std::uint32_t level = 0; level < prefilterMips; ++level) {
                const std::size_t side = prefilterSize >> level;
                prefilterTexels += side * side;
            }
            // Six cube faces.
            return (skyTexels + prefilterTexels) * 6u * hdrBytes +
                static_cast<std::size_t>(irradianceSize) * irradianceSize * 6u * hdrBytes;
        }
    };

    // M26: one amortised environment rebake, advanced a bounded number of face
    // passes per frame with fences so the commit never stalls the main thread.
    struct SkyBakeStep
    {
        enum class Kind : std::uint8_t { SkyFace, IrradianceFace, PrefilterFace };
        Kind kind = Kind::SkyFace;
        std::uint32_t face = 0;
        std::uint32_t level = 0;
        std::uint32_t size = 0;
        float roughness = 0.0f;
        float sourceMip = 0.0f;
    };
    struct SkyBakeJob
    {
        SkyBakeMode mode = SkyBakeMode::Quick;
        std::uint32_t generation = 0;
        EnvironmentSet target;
        shader::SkyCubePSUniforms skyUniforms{};
        shader::IblFilterPSUniforms filterUniforms{};
        std::vector<SkyBakeStep> steps;
        std::size_t nextStep = 0;
        std::vector<gpu::Fence> fences;
        std::chrono::steady_clock::time_point startedAt{};
        bool skyOnly = false;
    };
    struct RetiredSkyBake
    {
        std::vector<gpu::Fence> fences;
        EnvironmentSet env;
    };

    // A decoded scene plus the GPU objects and cursor that carry it to the
    // device one budget-sized step at a time. Defined in renderer.cpp because
    // its cursor only needs the upload code.
    struct PendingScene;

    bool loadScene(std::string& error);
    // Rebuilds the load-time material index table after a scene install and
    // clears it on shutdown (M7-04).
    void syncPrimitiveMaterialBaseline();
    void selectVertexVariants();
    // A scene needs the transmission pipelines only while the channel is on and
    // some material actually refracts.
    void selectTransmissionNeed();
    bool loadShaders(std::string& error);
    bool ensureSceneShaders(std::string& error);
    bool createPipelines(std::string& error);
    bool ensureVariantPipelines(
        std::string& error,
        std::uint32_t* createdScene = nullptr,
        std::uint32_t* createdShadow = nullptr,
        std::uint32_t* createdPrepass = nullptr);
    bool createScenePipeline(
        const char* debugName,
        BatchPipeline kind,
        bool doubleSided,
        VertexVariant variant,
        bool forwardPlus,
        shader::MaterialTier tier,
        bool screenAo,
        SDL_GPUGraphicsPipeline*& pipeline,
        std::string& error);
    // Cluster buffers are sized from the offscreen target and rebuilt with it.
    bool ensureClusterBuffers(int width, int height, std::string& error);
    bool ensureClusterPipeline(std::string& error);
    // Uploads the per-frame light list and params, then records the 2D tile
    // build. Runs before the main HDR pass so every FP draw sees this frame's
    // lists.
    bool recordClusterBuild(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const glm::mat4& view,
        const glm::mat4& projection,
        std::string& error);
    void logForwardPlus() const;
    // Screen-space ambient occlusion (M6-03). The three entry points below are
    // only reached while --ssao is on: the gbuffer streams follow the offscreen
    // target like the cluster buffers do, the prepass reuses the shipped scene
    // vertex shaders, and the two compute stages turn the gbuffer into the
    // blurred ambient factor the AO fragment twins multiply in.
    bool ensureAoBuffers(int width, int height, std::string& error);
    bool ensureAoPipelines(std::string& error);
    bool createPrepassPipeline(
        const char* debugName,
        bool doubleSided,
        VertexVariant variant,
        SDL_GPUGraphicsPipeline*& pipeline,
        std::string& error);
    bool renderPrepassPass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const shader::SceneFrameVS& frameVS,
        const glm::mat4& view);
    bool recordAoCompute(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const glm::mat4& projection,
        bool gbufferValid,
        std::string& error);
    bool createSkyPipeline(std::string& error);
    gpu::Texture createSkyCubeTexture(std::string& error);
    bool createSkyCubeResources(std::string& error);
    bool generateSkyCube(std::string& error);
    shader::SkyCubePSUniforms makeSkyCubeUniforms() const;
    void applyRuntimeSun(bool forceShadowRefresh = false);
    void restoreLegacySky();
    bool startSkyBake(SkyBakeMode mode, std::string& error);
    void abandonSkyBake();
    void drainRetiredSkyBakes();
    // Refilters the sky cubemap and the IBL when a swapped-in scene names a
    // different key light than the one they were built from.
    // The two tier-B-2 requests that no per-frame gate can serve (M8-00 batch E3):
    // a shadow map whose live size differs from the request is rebuilt, and IBL
    // resources are rebuilt when the request they were built for has changed. The
    // load tail calls this once, after every frame fence has passed and after the
    // environment refilter, so an unchanged request costs nothing.
    bool rebuildStaleResources(std::string& error);
    bool createShadowPipeline(
        const char* debugName,
        VertexVariant variant,
        SDL_GPUGraphicsPipeline*& pipeline,
        std::string& error);
    bool initializeSkinning(std::string& error);
    void resetPoseToBind();
    void refreshSkinPalettes();
    bool createSkinPaletteBuffers(std::string& error);
    bool uploadSkinPaletteData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    void initializeMorph(bool deltasAlreadyOnDevice = false);
    void refreshMorphWeights();
    bool createMorphBuffers(std::string& error);
    bool createMorphStateBuffers(std::string& error);
    bool uploadMorphDeltas(std::string& error);
    bool uploadMorphData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    bool primitiveMorphed(std::size_t primitiveIndex) const;
    VertexVariant primitiveVariant(std::size_t primitiveIndex) const;
    void recomputeSceneBounds();
    void initializeLod();
    // Screen coverage of each chain from its level-0 world AABBs, then the
    // stateless level pick. Runs once per draw list, never per primitive.
    void updateLodChoices(const glm::vec3& cameraPosition);
    // --lod-debug wireframes: one AABB per chain, the level the current choice
    // draws (level 0 in dark red when the chain is culled). Rebuilt with the
    // choices, uploaded into the frame slot whose fence just passed.
    void buildLodOverlay();
    bool createLodOverlayBuffers(std::string& error);
    bool uploadLodOverlayData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    // Startup-only --debug-view overlays. The AABB view follows the visible
    // draw list; the frustum view reuses the camera pose captured when the
    // scene became ready, so orbiting away cannot move the box being inspected.
    void captureDebugFrustum();
    void buildDebugOverlay();
    bool createDebugOverlayBuffers(std::string& error);
    bool uploadDebugOverlayData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    // Host line list upload (M11-05 E5). Both run on the draw's own command
    // buffer before the scene pass opens, so a generation reaches the GPU
    // exactly once per slot; ensure only rebuilds the pair when the list needs
    // more bytes than the slots already hold.
    bool ensureHostLineBuffers(FrameResources& frame, std::string& error);
    bool uploadHostLineData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    void releaseHostLineBuffers();

    // Sprite batch (M13-01 E1). The texture decode / upload runs at the top of
    // a drawn frame, the sort + upload before the HDR pass that stores depth
    // for the sprite pass, and the pass itself after OIT / transmission.
    bool createSpriteResources(std::string& error);
    bool ensureVegetationPipeline(std::string& error);
    void drawVegetation(SDL_GPUCommandBuffer* command, SDL_GPURenderPass* renderPass,
        const shader::VegetationFrameVS& frameVS);
    void applyPendingSpriteTexture();
    void releaseRetiredSpriteTextures();
    bool ensureSpriteInstanceBuffers(FrameResources& frame, std::uint32_t bytes, std::string& error);
    bool uploadSpriteInstances(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const glm::vec3& cameraPosition);
    void releaseSpriteInstanceBuffers();

    // M23 particle rendering. The CPU simulation lives in renderer.h state;
    // shaders, pipelines, samplers and per-emitter atlases are created lazily
    // on the first frame that has an emitter or nonzero precipitation.
    struct ParticleBatch
    {
        std::uint32_t firstInstance = 0;
        std::uint32_t instanceCount = 0;
        std::uint32_t emitterId = 0;
        std::uint32_t flags = 0;
        std::uint32_t weatherMode = 0;
    };
    struct ParticleEmitterTexture
    {
        std::string path;
        gpu::Texture texture;
        std::size_t bytes = 0;
        bool attempted = false;
        bool failed = false;
    };
    struct RetiredParticleTexture
    {
        gpu::Texture texture;
        std::size_t bytes = 0;
        std::uint64_t releaseAfterSubmit = 0;
    };
    shader::FogWeatherBlock makeFogWeatherBlock() const;
    bool particleLayerActive() const;
    std::uint32_t weatherRainCount() const;
    std::uint32_t weatherSnowCount() const;
    bool ensureParticleResources(std::string& error);
    void applyPendingParticleTextures();
    void releaseRetiredParticleTextures();
    void retireParticleEmitterTexture(std::uint32_t emitterId);
    void retireAllParticleTextures();
    bool ensureParticleInstanceBuffers(FrameResources& frame, std::uint32_t bytes, std::string& error);
    void releaseParticleInstanceBuffers();
    bool uploadParticleInstances(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const glm::mat4& view,
        const glm::mat4& viewProjection,
        const glm::vec3& cameraPosition);
    void renderParticleDepthPass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const glm::mat4& viewProjection);
    void renderParticlePass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const glm::mat4& view,
        const glm::mat4& viewProjection,
        const glm::vec3& cameraPosition,
        float nearZ,
        float farZ,
        bool perspective);

    bool createShadowResources(std::string& error);
    // M22 terrain resource and pass helpers (pass_terrain.cpp).
    bool ensureTerrainResources(std::string& error);
    void pollTerrainDecode();
    void releaseRetiredTerrainResources();
    void invalidateTerrainForSceneAdopt();
    void releaseTerrain();
    void prepareTerrainFrame(const glm::vec3& cameraPosition);
    void computeTerrainFrameUniforms(const glm::mat4& viewProjection,
        const shader::SceneFramePS& scenePS,
        shader::TerrainFrameVS& outVS,
        shader::TerrainFramePS& outPS) const;
    void drawTerrainMain(SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass, const FrameResources& frame,
        const shader::TerrainFrameVS& terrainVS,
        const shader::TerrainFramePS& terrainPS);
    void drawTerrainPrepass(SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const shader::TerrainFrameVS& terrainVS, const glm::mat4& view);
    void drawTerrainShadow(SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass, const glm::mat4& lightViewProjection);
    std::string resolveTerrainAssetPath(const std::string& path);
    bool ensurePackExtracted(std::uint32_t id, std::string& outDirectory,
        std::string& error);
    // M27 water resource and pass helpers (pass_water.cpp).
    bool setWaterSingleSample(bool active, std::string& error);
    bool ensureWaterResources(std::string& error);
    void releaseWaterResources();
    void releaseWaterCopyTargets();
    void invalidateWaterForSceneAdopt();
    void computeWaterFrameUniforms(const shader::SceneFramePS& scenePS,
        shader::WaterFramePS& outPS) const;
    void recordWaterCopies(SDL_GPUCommandBuffer* command,
        FrameResources& frame, float nearZ, float farZ, bool perspective);
    void drawWaterPass(SDL_GPUCommandBuffer* command, FrameResources& frame,
        const glm::mat4& viewProjection,
        const shader::SceneFramePS& scenePS,
        SDL_GPUTexture* depthTexture);
    bool visibleWaterBodies(std::vector<const WaterBody*>& out) const;
    // M21-01: per-frame cascade matrices from the active camera. `perspective`
    // is false for an orthographic viewport, which stays on the legacy single map.
    void updateShadowCascadeData(
        const glm::mat4& view,
        const glm::mat4& projection,
        float nearZ,
        float farZ,
        bool perspective);
    bool createIblTextures(std::string& error);
    bool createIblResources(std::string& error);
    bool createIblPlaceholders(std::string& error);
    bool createOitPlaceholders(std::string& error);
    bool createPostResources(std::string& error);
    bool precomputeIbl(std::string& error);
    bool runCubeFacePass(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* target,
        Uint32 face,
        Uint32 level,
        Uint32 levelSize,
        SDL_GPUGraphicsPipeline* pipeline,
        const void* uniforms,
        std::size_t uniformSize,
        const SDL_GPUTextureSamplerBinding* samplerBindings,
        Uint32 samplerBindingCount,
        std::string& error);
    bool runBrdfLutPass(SDL_GPUCommandBuffer* command, Uint32 size, std::string& error);
    bool submitAndAwait(SDL_GPUCommandBuffer* command, std::string& error);
    void releaseSkyCube();
    void releaseIblResources();
    bool uploadShadowDebugLines(std::string& error);
    bool createOverlayLinePipeline(std::string& error, bool depthTested,
        gpu::GraphicsPipeline& outPipeline);
    void prepareLights();
    // Rebuilds the key uniforms and both Forward+ pools from scene_.lights.
    // updateActivation is the load-time half: the activation decision, the
    // shadow switch and the zero-intensity warning only run there. A runtime
    // range write calls this with false, which re-selects pool membership under
    // the activation the load froze.
    void resolveLights(bool updateActivation);
    // Consumes lightsDirty_ once, at the top of renderContent: the key uniforms
    // and the pools take the stored values and the activation line is republished.
    // In Auto mode the same pass re-decides the Forward+ activation and records
    // a deferred family switch when the answer moved.
    void flushLightWrites();
    // Commits the deferred Forward+ family switch (M7-05). Runs before a draw
    // entry acquires its command buffer, never inside a recorded frame; builds
    // the stages, pipelines and cluster resources the new family needs and keeps
    // the current family if any of them fails.
    void applyPendingForwardPlusSwitch();
    void updateShadowMatrix(bool logDetails = false);
    bool initializeAnimation(std::string& error);
    void applyAnimationTime(float time);
    // The pose -> draw-state half both evaluators share: primitive world and
    // normal matrices, bounds, skin palettes, morph weights, light transforms
    // and the selected-light uniforms. The clip path lets refreshSelectedLights
    // refit the shadow map when the key light turns (the pre-M7-03 behaviour);
    // the dirty-entity path passes false and refits once itself, so a frame in
    // which a write also turned the key light still fits the shadow map once.
    void applyPoseDerivedState(bool refitShadow);
    void refreshSelectedLights(bool refitShadow = true);
    // Consumes entityTransformsDirty_ once, at the top of renderContent: pose,
    // derived state, scene bounds, and at most one shadow refit. Writes only set
    // the flag, and a skipped frame leaves it set for the next frame that draws.
    void flushEntityTransforms();
    // The frame's visibility answer for one node (M12-02 E2): its own flag and
    // every ancestor's. Bounded by the node count so a malformed chain cannot spin.
    bool nodeVisibleEffective(std::size_t node) const;
    // M17-01 helpers: the in-scene subtree of one node (root first, parents
    // before children), and the one bookkeeping tail every structural edit ends
    // with (visibility stamp, light reselect, TAA history).
    void collectSubtreeNodes(std::size_t root, std::vector<std::size_t>& out) const;
    void finishStructuralEdit();
    // v1.2: the layered-clip mixer. Builds the layer table (global clip over
    // nodes no slot owns, then one layer per slot over its own subtree) and
    // evaluates it into animationPose_; per-slot clocks advance in advanceSlots.
    void applyMixerPose(float globalTime, bool editedPose = false);
    bool advanceSlots(float deltaSeconds);
    AnimationSlot* findSlot(std::size_t entity);
    bool createFullscreenPipeline(
        SDL_GPUShader* vertexShader,
        SDL_GPUShader* fragmentShader,
        SDL_GPUTextureFormat format,
        const char* debugName,
        gpu::GraphicsPipeline& pipeline,
        std::string& error,
        bool additiveBlend = false);
    bool uploadGeometry(std::string& error);
    bool createInstanceBuffers(std::string& error);
    // M17-01: the same allocation sized for a primitive table a structural edit
    // is about to produce, so a failed grow leaves the tables untouched.
    bool createInstanceBuffers(std::size_t primitiveCount, std::string& error);
    bool createDefaultTextures(std::string& error);
    bool createSamplers(std::string& error);
    bool initializeMipGenerator(std::string& error);
    bool createImageTextures(std::string& error);
    // Creates one view with a GPU-filled mip chain: the texture owns the whole
    // chain, level 0 is staged and the remaining levels become `generation`.
    // Failure leaves no texture behind, so the caller can fall back to the CPU.
    bool createGpuImageTexture(
        const asset::ImageData& image,
        SDL_GPUTextureFormat format,
        bool normalMap,
        std::uint32_t levels,
        gpu::Texture& texture,
        gpu::PendingUpload& levelZero,
        gpu::PendingUpload& generation,
        std::string& error) const;
    bool createMaterialBindings(std::string& error);
    // Which GPU views each image of `scene` needs; the worker's scene is
    // scanned before it becomes scene_, so the source is a parameter.
    static void collectImageUsage(
        const asset::Scene& scene,
        std::vector<std::uint8_t>& flags);

    // Async loading. poll/queue work happens on the frame path only, so every
    // GPU call stays on the thread that owns the device.
    void pumpAsyncLoad();
    bool adoptLoadResult(
        asset::LoadResult& result,
        asset::AssetKey key,
        std::string& error);
    bool beginPendingUpload(PendingScene& slot, std::string& error);
    bool advancePendingUpload(std::uint32_t budgetBytes, std::string& error);
    bool uploadPendingChunk(
        gpu::Buffer& buffer,
        std::uint32_t destinationBase,
        std::uint32_t& cursor,
        std::uint32_t totalBytes,
        std::uint32_t elementBytes,
        std::uint32_t budgetBytes,
        const void* source,
        std::string& error);
    bool uploadPendingImageWindow(
        std::uint32_t budgetBytes,
        bool frameDidWork,
        std::string& error);
    bool drainPendingUploads(PendingScene& slot, std::string& error);
    void discardPendingSlot();
    bool activatePending(std::string& error);
    // Installs a retained entry with no decode and no upload. Runs on the same
    // frame path as activatePending() because that is where an eviction is
    // allowed to happen; what the swap gives up goes through the deferred
    // retirement queue instead of the fence wait the miss path can afford.
    bool activateRegistryHit(const asset::AssetKey& key, std::string& error);
    // The path table of one request: `modelPaths` when set, else the single
    // `modelPath`. The initial queue and requestModelLoad() both go through it,
    // so a multi-source initialization cannot load only the first source.
    std::vector<std::string> requestedPaths() const;
    // The registry identity of one load request; invalid when the registry is
    // off, which is what makes every bypass step key off `valid()`.
    asset::AssetKey makeSceneKey(const std::string& path, int sceneIndex) const;

    // M7-06. One entry of the session's source table. The path is the request
    // input; the id is the stable identity the public surface reports.
    struct WorldSource
    {
        std::uint32_t id = 0;
        asset::SceneInput input;
    };
    struct LoadRequest
    {
        std::vector<WorldSource> sources;
        asset::AssetKey key;
        std::uint64_t workerId = 0;
        bool cached = false;
        bool resetSourceIds = false;
        std::chrono::steady_clock::time_point queuedAt;
    };
    static std::vector<WorldSource> initialWorldSources(
        const std::vector<std::string>& paths, int sceneIndex);
    bool requestModelLoadInternal(std::vector<WorldSource> sources, bool resetSourceIds);
    bool addWorldSource(const std::string& path, int sceneIndex, std::uint32_t& outId);
    void resetWorldSources(const std::vector<std::string>& paths);
    void commitWorldSources();
    void failLoad();
    // Shared-view key of one image channel: the identity of the bytes plus
    // everything that can change what a sampler reads out of them. With the
    // registry off a serial takes the place of the source key, so no two views
    // can ever collide and the bypass path keeps creating one texture per image
    // exactly as it did before the cache existed.
    std::string imageToken(
        const asset::Scene& scene,
        std::size_t image,
        bool srgbChannel,
        bool normalMap,
        char mipMode);
    ViewLookup lookupView(const std::string& token);
    // The resident handle a token names, or null when it names nothing. Reading
    // through a missing token is a bookkeeping bug, so it asserts.
    SDL_GPUTexture* viewObject(const std::string& token);
    // The entry the display members are borrowed from, created empty on first
    // use so the synchronous path can fill it in place. `id` is the registry key
    // of a retained scene or the serial of the bypass path's current one.
    RetainedScene& retainedFor(const std::string& id);
    // Points the display members and `imageTextures_` at an entry and refills the
    // resident accounting from it.
    void installDisplay(const std::string& id);
    // Distinct image views of an entry with the bytes each costs, which is what
    // the registry counts and the resident ledger reports. Two image indices of
    // one file name one token and are charged once.
    std::vector<asset::AssetRegistry::ViewRef> collectViews(RetainedScene& entry);
    // Registers the entry: metadata snapshot in, geometry and views accounted,
    // LRU stamped. The insert has to precede the eviction or a shared view could
    // be freed while the entry that just borrowed it still names it.
    void retainEntry(
        const asset::AssetKey& key,
        asset::SceneMetadata&& metadata,
        RetainedScene& entry,
        std::vector<asset::AssetRegistry::ViewRef>&& views);
    // Gives one view back: with the registry on only after its last holder went
    // away, in bypass mode immediately because nothing there can share it.
    void dropView(const std::string& token, std::vector<gpu::Texture>& textures);
    // Retires what the swap left without a holder: whole entries and the views
    // whose refcount reached zero. With the registry off this is the destroy-and-
    // rebuild swap of M3-04, which keeps every previous pixel identical.
    void retireAfterSwap(const std::string& displayed);
    // Derived state, per-frame buffers, pipelines and bindings for the scene and
    // the handles that are already installed, then the swap's log lines. Shared
    // by both swap paths because a hit must reproduce the miss path's logs and
    // its pixel state exactly.
    bool prepareSceneInstall(asset::Scene&& scene, const std::string& entryId,
        SwapReport& report, std::string& error);
    void finishSceneInstall(SwapReport& report);
    void logSceneInstall(const SwapReport& report);
    void retireCommittedScene(const std::string& id);
    void logRegistrySwap(const asset::AssetKey& key, bool hit, double metadataCopyMs);
    void logRegistryStats();
    std::size_t releaseSceneCpuCopies();
    // One hierarchy per primitive over the copies that were just kept
    // (M11-04 E4). Costs a pass over the index buffer at load and one triangle
    // list per primitive for the life of the install.
    void buildPickGeometry();
    void logSceneSummary(double importMs);
    // The one place that answers "how big is the drawable": SDL in the
    // convenience form, the host's last notification in the attached form.
    void windowPixelSize(int& width, int& height) const;
    bool ensureTargets(int width, int height, std::string& error);
    // M16-05: the resolve shaders, pipeline and depth sampler exist only while
    // the pass is on, so a runtime enable creates them on the frame's target
    // gate instead of at initialize.
    bool ensureTaaResources(std::string& error);
    bool ensureMotionResources(std::string& error);
    bool createMotionPipeline(const char* debugName, VertexVariant variant,
        bool doubleSided, SDL_GPUGraphicsPipeline*& pipeline,
        std::string& error);
    bool ensureScreenshotTarget(int width, int height, std::string& error);
    // Recreates the viewport's colour/depth pair when the requested size moved.
    // The caller has already waited the host fence on every path that could
    // still name the old pair.
    bool ensureViewportTargets(Viewport& viewport, std::string& error);
    bool waitForFence(gpu::Fence& fence, std::string& error);
    // The fence of the last HOST submit. All host work is serialised through
    // it, which is what lets the frame-slot buffers be reused with one frame
    // in flight instead of two.
    bool waitForHostFence(std::string& error);
    bool waitForAllFences(std::string& error);
    // Fault injection for the stability gate: replaces the message of an
    // existing detection point with synthetic text of the same shape, once per
    // run, so every failure class is reachable without a real driver fault.
    bool consumeInjectedFailure(InjectedStage stage, std::string& error);
    void retireTargets(
        std::vector<gpu::Texture>&& textures,
        std::vector<gpu::Buffer>&& buffers = {},
        std::vector<gpu::TransferBuffer>&& transfers = {});
    void releaseRetiredTargets();

    std::size_t ensureSampler(const asset::SamplerDesc& description, std::string& error);
    std::uint32_t loadBudgetBytes() const;
    std::uint64_t loadTimeSliceNs() const;
    SDL_GPUTexture* resolveTexture(
        const asset::TextureRef& reference,
        bool srgbSlot,
        SDL_GPUTexture* fallback) const;
    SDL_GPUSampler* resolveSampler(const asset::TextureRef& reference) const;
    // The opaque fragment stage of the legacy family. Full keeps the shipped
    // twelve-map object so the pre-M6-04 pipeline is built from the same shader.
    // An AO request always lands on the twelve-map twin: a narrow stage has no
    // AO product, because MR_SCREEN_AO requires the twelve-map tier.
    const gpu::Shader& opaqueFragmentShaderFor(
        shader::MaterialTier tier,
        bool screenAo = false) const
    {
        if (screenAo) {
            return sceneAoFragmentShader_;
        }
        return tier == shader::MaterialTier::Full
            ? sceneFragmentShader_
            : sceneTierFragmentShaders_[static_cast<std::size_t>(tier) - 1u];
    }
    // Shadow map then the three IBL views, in the order a narrow tier packs them
    // right behind its own material prefix.
    std::array<SDL_GPUTextureSamplerBinding, shader::kEnvironmentSamplers>
    sceneEnvironmentBindings() const;
    SDL_GPUGraphicsPipeline* pipelineFor(
        bool blend,
        bool doubleSided,
        VertexVariant variant,
        shader::MaterialTier tier) const;
    SDL_GPUGraphicsPipeline* pipelineForOit(bool doubleSided, VertexVariant variant) const;
    SDL_GPUGraphicsPipeline* pipelineForTransmission(
        bool doubleSided, VertexVariant variant) const;
    void bindVariantStorage(
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        VertexVariant variant,
        std::uint8_t& boundVariant) const;

    // cameraPosition is null for every library frame, which keeps the LOD
    // choice on camera_ exactly as it was; a viewport passes its own eye so
    // chain selection follows the view it is rendering.
    void buildDrawList(
        const glm::mat4& viewProjection,
        const glm::vec3* cameraPosition = nullptr);
    bool uploadInstanceData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    bool uploadStaticInstanceData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    bool uploadGroupInstanceData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    // Recreates the persistent static stream and both ring slots for the given
    // static capacity, relocating instance-group bases when the shared prefix
    // grows. Old buffers are retired through the fence-aware queue.
    bool rebuildInstanceStreams(std::uint32_t newCapacity, std::string& error);
    bool createGroupInstanceBuffer(FrameResources& frame, std::uint32_t needed, std::string& error);
    bool ensureMotionDrawBuffers(std::string& error);
    std::uint32_t motionDrawCapacity() const
    {
        return std::max<std::uint32_t>(64u, instanceCapacity_) + groupHighWater_;
    }
    // Instance-group region allocator inside the dynamic ring buffer.
    void resetInstanceGroupAllocator();
    void ensureGroupAllocation(instances::Group& group);
    void releaseGroupAllocation(instances::Group& group);
    static shader::SceneDrawVS makeInstancePayload(const instances::Transform& item);
    void renderContent(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const FrameView* view = nullptr,
        SDL_GPUTexture* depthOverride = nullptr);
    // True only while the frame's accumulation targets hold this frame's
    // transparency; they are per-slot and only cleared by the pass that fills
    // them, so a frame that skips the pass must not resolve the old content.
    bool oitComposited(const FrameResources& frame) const;
    void renderOitPass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const shader::SceneFrameVS& frameVS,
        const shader::SceneFramePS& framePS,
        SDL_GPUTexture* depthTexture);
    void renderSpritePass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const shader::SpriteFrameVS& frameVS,
        SDL_GPUTexture* depthTexture);
    // Refracts the copied pre-transmission colour through every transmissive
    // surface and replaces those pixels. Runs between the main pass and OIT.
    void renderTransmissionPass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        const shader::SceneFrameVS& frameVS,
        const shader::SceneFramePS& framePS,
        SDL_GPUTexture* depthTexture);
    void drawTransmissionBatches(
        SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        const std::vector<InstanceBatch>& batches);
    void bindTransmissionResources(
        SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        const shader::SceneFrameVS& frameVS,
        const shader::SceneFramePS& framePS);
    void drawBatches(
        SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        const std::vector<InstanceBatch>& batches,
        BatchPipeline kind);
    void bindSceneResources(
        SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        const shader::SceneFrameVS& frameVS,
        const shader::SceneFramePS& framePS);
    void renderShadowPass(SDL_GPUCommandBuffer* command, FrameResources& frame);
    void renderSky(
        SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const glm::mat4& viewProjection,
        const glm::vec3& cameraPosition);
    void renderTonemap(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* sourceColor,
        SDL_GPUTexture* target,
        SDL_GPUGraphicsPipeline* pipeline,
        bool encodeSrgb,
        const FrameResources& frame);
    // Thresholds the tonemapped exposure-scaled HDR into the level-0 mip and
    // rebuilds the pyramid: every level below is a 13-tap downsample of the one
    // above, then every level is tent-upsampled additively into its parent.
    void renderBloom(SDL_GPUCommandBuffer* command, SDL_GPUTexture* sourceColor, const FrameResources& frame);
    // One bloom chain draw: the prefilter adds the two OIT sampler slots, the
    // pyramid steps only sample their source level.
    void runBloomPass(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* source,
        SDL_GPUTexture* target,
        SDL_GPUGraphicsPipeline* pipeline,
        const shader::BloomPSUniforms& uniforms,
        bool prefilter,
        const FrameResources& frame);
    void renderFxaa(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* source,
        SDL_GPUTexture* target,
        SDL_GPUGraphicsPipeline* pipeline,
        bool targetSrgb);
    // M16-01: resolves the current jittered HDR frame against this slot's
    // history. The caller passes the color to resolve and the ping-pong target;
    // the pass flips the slot's index and marks the history valid afterwards.
    void renderTaa(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
        SDL_GPUTexture* sourceColor,
        SDL_GPUTexture* target,
        SDL_GPUTexture* motionTarget);
    // Drops every slot's history: resize, scene swap and the debug views use it,
    // because a reprojection across those boundaries samples content that no
    // longer corresponds to the current depth.
    void resetTaaHistory();
    void recordMotionPass(SDL_GPUCommandBuffer* command, FrameResources& frame,
        const glm::mat4& unjitteredViewProjection,
        const std::vector<InstanceBatch>& opaqueBatches);
    void renderShadowMapDebug(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* target,
        SDL_GPUGraphicsPipeline* pipeline,
        float targetAspect,
        bool encodeSrgb);

    gpu::Device* device_ = nullptr;
    SDL_Window* window_ = nullptr;
    // False in the convenience form, where SDL is the only source of the
    // window size. Set once by setExternalWindowSize in the attached form.
    bool externalWindowSize_ = false;
    int externalWidth_ = 0;
    int externalHeight_ = 0;
    bool windowMinimized_ = false;
    RendererConfig config_;
    asset::Scene scene_;
    // Load-time material index of every primitive (M7-04). Only the index is
    // stored: alphaMode and doubleSided are re-read from `scene_.materials` on
    // restore because M11-03 factor writes cannot change them. Sized with the
    // scene, cleared by shutdown.
    std::vector<std::uint32_t> primitiveLoadMaterial_;
    // Per-primitive pick hierarchies over the CPU copies of `scene_` (M11-04 E4),
    // built with each install and empty while retention is off. Indexed the same
    // way as Scene::primitives, so an entry is empty for a primitive whose
    // triangles were all dropped as out-of-range.
    std::vector<pick::Geometry> pickGeometry_;
    // Vertex plus index bytes the retention kept, reported by the swap log.
    std::size_t pickGeometryBytes_ = 0;
    Camera camera_;
    std::string modelName_;
    float exposure_ = 1.0f;
    std::size_t uploadedBytes_ = 0;
    // Resident breakdown of the adopted scene, for logResidentMemory(). The
    // geometry and index sizes come from the retained entry because a hit
    // installs handles without uploading anything.
    std::size_t residentGeometryBytes_ = 0;
    std::size_t residentIndexBytes_ = 0;
    std::size_t residentImageBytes_ = 0;
    std::uint32_t residentVertexCount_ = 0;
    std::uint32_t residentIndexCount_ = 0;

    // The worker decodes while frames keep presenting; the slot is the single
    // scene on its way to the device, so a second Ready result replaces it
    // instead of queueing a second upload.
    std::unique_ptr<asset::AssetLoader> loader_;
    std::unique_ptr<PendingScene> pending_;
    bool sceneReady_ = false;
    // The load generation behind mr_world_generation: incremented once per
    // successful install, back to 0 when shutdown drops the scene.
    std::uint64_t worldGeneration_ = 0;
    bool loadFailed_ = false;
    bool cameraUserAdjusted_ = false;

    // Retained scenes. `registry_` holds the metadata and the image-view
    // refcounts, `retained_` the geometry buffers and view tokens of the same
    // entries, and `viewCache_` every view at least one entry retains. All three
    // are only touched at a swap, where the frame fences have just passed.
    bool registryEnabled_ = false;
    asset::AssetRegistry registry_;
    std::unordered_map<std::string, RetainedScene> retained_;
    std::unordered_map<std::string, gpu::Texture> viewCache_;
    // The entry currently displayed; invalid while nothing is retained.
    asset::AssetKey displayedKey_;
    // `retained_` key of the displayed entry. The registry path uses the key id,
    // the bypass path a fresh serial per swap so the entry it replaces is a
    // different key and its views can be retired by name.
    std::string displayedId_;
    // Only the latest request owns a source table, cache key and upload slot.
    // Its identity is independent of whether the registry is enabled.
    std::optional<LoadRequest> loadRequest_;
    std::vector<WorldSource> worldSources_;
    std::uint32_t nextWorldSourceId_ = 0;
    // M20-03: mounted .mrpkg packages (session-monotonic ids, 0 = invalid).
    struct MountedPack
    {
        std::uint32_t id = 0;
        asset::PackReader reader;
        std::string extractDir; // populated by the first packSourceAdd
    };
    std::vector<MountedPack> packs_;
    std::vector<std::filesystem::path> packDirectories_;
    std::uint32_t nextPackId_ = 1;
    // LRU clock: one tick per swap, which is the only moment usage changes.
    std::uint64_t registryClock_ = 0;
    // Suffix that makes every bypass view token unique while the registry is off.
    std::uint64_t bypassViewSerial_ = 0;
    // Serial of the bypass path's single retained entry.
    std::uint64_t bypassEntrySerial_ = 0;

    // Indexed by VertexVariant. An entry stays empty when the scene needs no
    // such combination, which is how a static asset keeps loading and building
    // exactly the shaders and pipelines it draws with.
    std::array<gpu::Shader, kVertexVariants> sceneVertexShaders_;
    std::array<gpu::Shader, kVertexVariants> shadowVertexShaders_;
    gpu::Shader sceneFragmentShader_;
    // The narrow M6-04 opaque stages, indexed by tier minus one so the Full
    // tier keeps its own sceneFragmentShader_. They exist only while the tier
    // switch is on.
    std::array<gpu::Shader, shader::kMaterialTierCount - 1u> sceneTierFragmentShaders_;
    gpu::Shader oitFragmentShader_;
    gpu::Shader transmissionFragmentShader_;
    // The Forward+ family's fragment stages bind the four cluster storage
    // buffers at t16..t19; they exist only while a scene activates clustering.
    gpu::Shader sceneFpFragmentShader_;
    gpu::Shader oitFpFragmentShader_;
    gpu::Shader transmissionFpFragmentShader_;
    // The M6-03 AO twins: the same entries with MR_SCREEN_AO defined, so each
    // one declares one more fragment storage buffer than its twin above. Only
    // created while --ssao is on, and only the AO pipelines bind them.
    gpu::Shader sceneAoFragmentShader_;
    gpu::Shader oitAoFragmentShader_;
    gpu::Shader transmissionAoFragmentShader_;
    gpu::Shader sceneFpAoFragmentShader_;
    gpu::Shader oitFpAoFragmentShader_;
    gpu::Shader transmissionFpAoFragmentShader_;
    // The depth-normal prepass is fragment-only and reuses the scene vertex
    // shaders, so it has no vertex product of its own.
    gpu::Shader prepassFragmentShader_;
    gpu::Shader shadowFragmentShader_;
    gpu::Shader skyVertexShader_;
    gpu::Shader skyFragmentShader_;
    gpu::Shader tonemapVertexShader_;
    gpu::Shader tonemapFragmentShader_;
    gpu::Shader shadowMapDebugVertexShader_;
    gpu::Shader shadowMapDebugFragmentShader_;
    gpu::Shader overlayLineVertexShader_;
    gpu::Shader overlayLineFragmentShader_;
    gpu::Shader spriteVertexShader_;
    gpu::Shader spriteFragmentShader_;
    gpu::Shader particleVertexShader_;
    gpu::Shader particleFragmentShader_;
    gpu::Shader skyCubeVertexShader_;
    gpu::Shader skyCubeFragmentShader_;
    gpu::Shader iblFilterVertexShader_;
    gpu::Shader iblFilterFragmentShader_;
    gpu::Shader brdfLutVertexShader_;
    gpu::Shader brdfLutFragmentShader_;
    gpu::Shader bloomPrefilterVertexShader_;
    gpu::Shader bloomPrefilterFragmentShader_;
    gpu::Shader bloomDownsampleVertexShader_;
    gpu::Shader bloomDownsampleFragmentShader_;
    gpu::Shader bloomUpsampleVertexShader_;
    gpu::Shader bloomUpsampleFragmentShader_;
    gpu::Shader fxaaVertexShader_;
    gpu::Shader fxaaFragmentShader_;
    gpu::Shader taaVertexShader_;
    gpu::Shader taaFragmentShader_;
    // M24 motion-vector family (4 vertex variants, shared fragment stage).
    gpu::Shader motionVertexShaders_[4];
    gpu::Shader motionFragmentShader_;

    // Indexed by scenePipelineSlot(variant, kind) + doubleSided, and by
    // variant for the depth-only pass. Slots the scene never draws with stay
    // null, so a static asset builds 6 scene pipelines and 1 shadow pipeline.
    // The pipeline cache owns the objects; these are borrowed handles.
    std::array<SDL_GPUGraphicsPipeline*, kScenePipelineSlots> scenePipelines_{};
    std::array<SDL_GPUGraphicsPipeline*, kVertexVariants> shadowPipelines_{};
    // The depth-normal prepass, indexed by variant then sidedness. It has no
    // tier or family dimension: one fragment stage reads only the view and the
    // material UBO, and it always renders single-sample.
    std::array<SDL_GPUGraphicsPipeline*, kVertexVariants * 2> prepassPipelines_{};
    std::array<SDL_GPUGraphicsPipeline*, kVertexVariants * 2> motionPipelines_{};
    gpu::GraphicsPipelineCache pipelineCache_;
    gpu::GraphicsPipeline overlayLinePipeline_;
    gpu::GraphicsPipeline hostLineDepthPipeline_;
    gpu::GraphicsPipeline spritePipeline_;
    gpu::Shader vegetationVertexShader_;
    gpu::Shader vegetationFragmentShader_;
    gpu::GraphicsPipeline vegetationPipeline_;
    gpu::Sampler vegetationSampler_;
    gpu::GraphicsPipeline particleAdditivePipeline_;
    gpu::GraphicsPipeline particleAlphaPipeline_;
    gpu::GraphicsPipeline skyPipeline_;
    gpu::GraphicsPipeline tonemapSwapchainPipeline_;
    gpu::GraphicsPipeline tonemapScreenshotPipeline_;
    gpu::GraphicsPipeline shadowMapDebugSwapchainPipeline_;
    gpu::GraphicsPipeline shadowMapDebugScreenshotPipeline_;
    gpu::GraphicsPipeline skyCubePipeline_;
    gpu::GraphicsPipeline iblFilterPipeline_;
    gpu::GraphicsPipeline brdfLutPipeline_;
    gpu::GraphicsPipeline bloomPrefilterPipeline_;
    gpu::GraphicsPipeline bloomDownsamplePipeline_;
    // Draws with ONE/ONE blending: each pyramid level is added into its parent.
    gpu::GraphicsPipeline bloomUpsamplePipeline_;
    gpu::GraphicsPipeline fxaaSwapchainPipeline_;
    gpu::GraphicsPipeline fxaaScreenshotPipeline_;
    gpu::GraphicsPipeline taaPipeline_;

    // Borrowed from the retained scene of the displayed entry, which owns them
    // for as long as the registry keeps it.
    SDL_GPUBuffer* vertexBuffer_ = nullptr;
    SDL_GPUBuffer* indexBuffer_ = nullptr;
    // Static morph deltas, uploaded once with the geometry and read by every
    // morph pipeline. Empty when the scene has no usable targets.
    SDL_GPUBuffer* morphDeltasBuffer_ = nullptr;
    gpu::Buffer overlayLineBuffer_;
    std::uint32_t overlayLineVertexCount_ = 0;

    gpu::Texture shadowMap_;
    gpu::Sampler shadowSampler_;
    // M22 terrain state and GPU objects. Everything stays null until the host
    // creates a terrain, so the no-terrain path owns no shader, pipeline,
    // sampler or texture beyond the historical set.
    std::unique_ptr<TerrainRuntime> terrain_;
    std::uint32_t nextTerrainId_ = 1;
    gpu::Shader terrainVertexShader_;
    gpu::Shader terrainFragmentShader_;
    gpu::Shader terrainFpFragmentShader_;
    gpu::Shader terrainAoFragmentShader_;
    gpu::Shader terrainFpAoFragmentShader_;
    gpu::Shader terrainPrepassFragmentShader_;
    gpu::Shader terrainShadowVertexShader_;
    gpu::Shader terrainShadowFragmentShader_;
    gpu::GraphicsPipeline terrainPipeline_;
    gpu::GraphicsPipeline terrainFpPipeline_;
    gpu::GraphicsPipeline terrainAoPipeline_;
    gpu::GraphicsPipeline terrainFpAoPipeline_;
    gpu::GraphicsPipeline terrainPrepassPipeline_;
    gpu::GraphicsPipeline terrainShadowPipeline_;
    gpu::Sampler terrainRepeatSampler_;
    gpu::Sampler terrainClampSampler_;
    gpu::Sampler terrainNearestSampler_;
    // Per-frame terrain clipmap centre (xy, snapped to the base cell) and
    // base-cell scale from lod_bias; shared by main, prepass and shadow draws.
    glm::vec4 terrainClusterCenter_{ 0.0f, 0.0f, 0.0f, 1.0f };
    // M27 water state and GPU objects. All stay empty/null until the host
    // creates a visible water body, so the default path owns zero extra
    // pipeline, texture or buffer and records zero extra pass.
    std::vector<WaterBody> waterBodies_;
    std::uint32_t nextWaterId_ = 1;
    gpu::Shader waterVertexShader_;
    gpu::Shader waterFragmentShader_;
    gpu::Shader waterFpFragmentShader_;
    gpu::Shader waterDepthCopyVertexShader_;
    gpu::Shader waterDepthCopyFragmentShader_;
    gpu::GraphicsPipeline waterPipeline_;
    gpu::GraphicsPipeline waterFpPipeline_;
    gpu::GraphicsPipeline waterDepthCopyPipeline_;
    gpu::Sampler waterClampSampler_;
    gpu::Texture waterHeightFallback_;
    gpu::Buffer waterGridVertexBuffer_;
    gpu::Buffer waterGridIndexBuffer_;
    std::uint32_t waterGridIndexCount_ = 0;
    std::size_t waterGridBytes_ = 0;
    std::size_t waterPipelineBytes_ = 0;
    std::size_t waterCopyBytes_ = 0;
    bool waterCopyActive_ = false;
    // Original MSAA count before a visible water body forced single-sample
    // depth (SDL has no depth multisample resolve for the water depth copy).
    int configuredMsaa_ = 0;
    // Linear clamp-to-edge sampler for the post chain: the FXAA taps step past
    // the border at the frame edges, where repeat wrapping would sample the
    // opposite edge instead of the edge texel.
    gpu::Sampler postSampler_;
    // Nearest clamp-to-edge sampler for the depth the TAA resolve reprojects;
    // linear depth filtering would blend across silhouette depths.
    gpu::Sampler taaDepthSampler_;
    gpu::Sampler spriteSampler_;
    gpu::Sampler particleSampler_;
    gpu::Sampler particleDepthSampler_;
    glm::mat4 shadowViewProjection_{ 1.0f };
    float shadowWorldTexelSize_ = 1.0f;
    int shadowMapSize_ = 2048;
    bool shadowsEnabled_ = true;
    float shadowBias_ = 0.0015f;
    float shadowNormalOffsetTexels_ = 2.0f;
    float shadowPcfRadius_ = 1.0f;
    float shadowCascadeLambda_ = 0.5f;
    float shadowCascadeMaxDistance_ = 0.0f;
    float shadowCascadeBlend_ = 0.0f;
    // M21-01 live cascade count (texture-array layers) and per-frame cascade fit.
    // The mode flag is false for the legacy single map and orthographic views.
    std::uint32_t shadowCascadeCount_ = 1;
    bool shadowCascadeMode_ = false;
    std::array<shadow::Cascade, shadow::kMaxCascades> shadowCascades_{};
    std::array<bool, shadow::kMaxCascades> shadowCascadeEmpty_{};

    // The key directional starts as the built-in sun and may be replaced by the
    // first imported directional. Point/spot entries live in lightsPS_ and do
    // not cast shadows yet.
    glm::vec3 keyLightDirection_{ 0.0f };
    glm::vec3 keyLightColor_{ 1.0f, 0.94f, 0.85f };
    float keyLightIntensity_ = 4.4f;
    shader::SceneLightsPS lightsPS_{};
    std::size_t importedLightCount_ = 0;
    std::size_t selectedLightCount_ = 0;
    std::size_t droppedLightsByRange_ = 0;
    std::size_t droppedLightsByLimit_ = 0;
    std::size_t keyLightSourceIndex_ = static_cast<std::size_t>(-1);
    std::vector<std::size_t> selectedLightIndices_;
    float lightScale_ = 1.0f;

    // Forward+ state resolved by prepareLights(): the clustered pool keeps
    // finite-range point/spot candidates (source indices into scene_.lights),
    // the global pool keeps the remaining lights in lightsPS_. The activation
    // line is recomputed on every swap, not per frame.
    std::vector<std::size_t> clusterLightSourceIndices_;
    std::size_t nonKeyCandidateCount_ = 0;
    std::size_t clusterableCandidateCount_ = 0;
    std::size_t clusteredLightCount_ = 0;
    std::size_t clusterDroppedByRange_ = 0;
    std::size_t clusterDroppedByLimit_ = 0;
    bool forwardPlusActive_ = false;
    const char* forwardPlusReason_ = "no imported lights";
    // Deferred Forward+ family switch (M7-05): flushLightWrites records the
    // answer Auto moved to, and the next draw entry commits it before taking a
    // command buffer. Both are cleared by a load.
    bool forwardPlusPending_ = false;
    bool forwardPlusPendingActive_ = false;
    const char* forwardPlusPendingReason_ = "";
    std::uint32_t clusterTilesX_ = 0;
    std::uint32_t clusterTilesY_ = 0;
    gpu::ComputePipeline clusterBuildPipeline_;
    // The M6-03 compute stages: the hemisphere visibility term and the 4x4 blur
    // that folds in the intensity. Created with the AO family, so an AO-free
    // frame never compiles them.
    gpu::ComputePipeline aoComputePipeline_;
    gpu::ComputePipeline aoBlurComputePipeline_;
    // M25 HZB compute stages: 4x4 max reduction and conservative batch cull.
    gpu::ComputePipeline hzbBuildPipeline_;
    gpu::ComputePipeline hzbCullPipeline_;
    gpu::Sampler hzbSampler_;
    gpu::Buffer hzbBoxBuffer_;
    gpu::Buffer hzbCommandBuffer_;
    gpu::TransferBuffer hzbBoxTransfer_;
    gpu::TransferBuffer hzbCommandTransfer_;
    std::vector<shader::HzbBox> hzbBoxes_;
    std::uint32_t hzbFrustumCulledGroups_ = 0;
    std::uint32_t hzbCandidateGroups_ = 0;
    std::uint32_t hzbOcclusionCulledGroups_ = 0;
    // Per HZB slot, the instance / triangle counts the batch would submit
    // without occlusion culling. pollHzbStats compares them with the zeroed
    // indirect arguments to report how much overdraw the HZB pass removed.
    std::array<std::uint32_t, 256u> hzbInitialInstances_{};
    std::array<std::uint32_t, 256u> hzbInitialTriangles_{};
    std::uint32_t hzbSkippedInstances_ = 0;
    std::uint32_t hzbSkippedTriangles_ = 0;
    std::uint32_t hzbFramesSinceLog_ = 0;
    bool hzbDepthValid_ = false;
    void recordHzbPass(SDL_GPUCommandBuffer* command, FrameResources& frame,
        const glm::mat4& viewProjection);
    // M25-03 CPU coarse occlusion fallback. The CPU reads the 1/4-resolution HZB
    // snapshot back every kCpuOcclusionInterval frames, tests each candidate
    // group AABB conservatively against it and skips whole groups in
    // drawBatches while the view and scene state stay unchanged. `hzbCpuCulled_`
    // is indexed by the same `hzbSlot` the opaque batches already carry.
    struct HzbCpuKey
    {
        glm::mat4 viewProjection{ 1.0f };
        glm::vec3 cameraPosition{ 0.0f };
        std::uint64_t sceneVersion = 0;
        std::uint64_t visibilityStamp = 0;
        std::uint64_t groupRevision = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t boxCount = 0;
    };
    bool hzbCpuKeyValid_ = false;
    HzbCpuKey hzbCpuKey_{};
    std::uint32_t hzbCpuStableFrames_ = 0;
    std::uint32_t hzbCpuFramesSinceReadback_ = 0;
    bool hzbCpuResultsValid_ = false;
    std::vector<std::uint8_t> hzbCpuCulled_;
    std::uint32_t hzbCpuCandidateGroups_ = 0;
    std::uint32_t hzbCpuCulledGroups_ = 0;
    std::uint32_t hzbCpuInconclusiveGroups_ = 0;
    std::uint32_t hzbCpuSkippedInstances_ = 0;
    std::uint32_t hzbCpuSkippedTriangles_ = 0;
    // Window counters since the last "M25 HZB CPU" log line. stale-frames are
    // frames that drew without a valid cached result; missed-groups is the sum
    // of candidate groups those frames left untested (the explicit missed-cull
    // metric the plan asks for).
    std::uint32_t hzbCpuStaleFrames_ = 0;
    std::uint32_t hzbCpuMissedGroups_ = 0;
    std::uint32_t hzbCpuAppliedFrames_ = 0;
    std::uint32_t hzbCpuReadbacks_ = 0;
    std::uint32_t hzbCpuLogFrames_ = 0;
    bool occlusionCullingCpuRequested_ = false;
    bool occlusionCullingActive() const
    {
        return occlusionCullingRequested_ || occlusionCullingCpuRequested_;
    }
    void clearCpuOcclusionResults();
    void updateCpuOcclusion(FrameResources& frame,
        const glm::mat4& viewProjection, const glm::vec3& cameraPosition);

    EnvironmentSet activeEnv_;
    EnvironmentSet legacyEnv_;
    gpu::Texture brdfLut_;
    gpu::Sampler cubeSampler_;
    bool skyCubeEnabled_ = false;
    bool iblEnabled_ = false;
    bool legacyIblEnabled_ = false;
    // True between a 0->1 switch and the first committed runtime bake: the
    // active set is still the legacy set, which is moved (not retired) into
    // legacyEnv_ when that first bake lands.
    bool legacyEnvIsActive_ = false;
    SkyParams sky_;
    std::uint32_t skyGeneration_ = 0;
    std::uint32_t skyBakedGeneration_ = 0;
    float skyLastBakeMs_ = 0.0f;
    float skyBakeLastSliceMs_ = 0.0f;
    std::optional<SkyBakeJob> skyBakeJob_;
    std::vector<RetiredSkyBake> retiredSkyBakes_;
    // The request the resident IBL resources were built for, written where they
    // are built. `config_.ibl` alone cannot answer that: a request that fell back
    // to placeholders because the device has no sky cubemap is satisfied by the
    // placeholders it got, and re-running the build on every swap would fail the
    // same way each time. shadowMapSize_ plays this role for the shadow map,
    // which doubles as the size its texture was actually created at.
    bool iblResourcesRequested_ = false;
    float iblPrefilterMaxMip_ = 0.0f;
    // The key light the sky cubemap and the filtered IBL were built from. Only
    // a loaded scene names it, so this is what a swap compares against.
    glm::vec3 environmentLightDirection_{ 0.0f };
    glm::vec3 environmentLightColor_{ 0.0f };
    float environmentLightIntensity_ = 0.0f;

    std::vector<SamplerEntry> samplerEntries_;
    std::size_t defaultSamplerIndex_ = 0;
    std::vector<std::size_t> samplerRemap_;
    std::vector<ImageTextures> imageTextures_;
    // Shared by the blocking and the amortised image paths. An empty generator
    // means --no-gpu-mip, which keeps the M3-04 CPU chain.
    MipGenerator mipGenerator_;
    std::vector<MaterialBinding> materialBindings_;

    gpu::Texture defaultWhiteSrgb_;
    gpu::Texture defaultBlackSrgb_;
    gpu::Texture defaultWhiteLinear_;
    gpu::Texture defaultFlatNormalLinear_;
    // Bound to the tonemap pass while OIT is off so its three sampler slots
    // stay populated.
    gpu::Texture oitPlaceholderAccum_;
    gpu::Texture oitPlaceholderWeights_;
    // Bound to the bloom sampler slot while the composite is off, for the same
    // reason the OIT placeholders exist.
    gpu::Texture bloomPlaceholder_;

    std::vector<DrawItem> opaqueDraws_;
    std::vector<DrawItem> transparentDraws_;
    std::vector<DrawItem> transmissionDraws_;
    std::vector<DrawItem> shadowDraws_;
    std::vector<InstanceBatch> opaqueBatches_;
    std::vector<InstanceBatch> transparentBatches_;
    std::vector<InstanceBatch> transmissionBatches_;
    std::vector<InstanceBatch> shadowBatches_;
    // M21-01 cascade culling results: one list per cascade layer, empty in the
    // legacy single-map path.
    std::array<std::vector<DrawItem>, shadow::kMaxCascades> shadowCascadeDraws_;
    std::array<std::vector<InstanceBatch>, shadow::kMaxCascades> shadowCascadeBatches_;
    // M25-01 packed static scene payloads: [opaque | transparent |
    // transmission | shadow casters]. Dynamic instance groups live in the
    // per-slot ring buffers instead.
    std::vector<shader::SceneDrawVS> instanceScratch_;
    SceneInstanceStream sceneInstances_;
    // First group instance index inside the ring buffers; always at least
    // instanceCapacity_ so the motion-vector block can index both streams.
    std::uint32_t groupBufferBase_ = 0;
    // Bump high-water of group allocations relative to groupBufferBase_.
    std::uint32_t groupHighWater_ = 0;
    // Free (offset, capacity) blocks of released group regions, disjoint and
    // sorted so a sorted-by-base batch order stays monotonic.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> groupFreeBlocks_;
    std::uint32_t lastStaticInstanceUploadBytes_ = 0;
    std::uint32_t lastStaticInstanceUploadRanges_ = 0;
    std::uint32_t lastGroupInstanceUploadBytes_ = 0;
    std::uint32_t lastGroupInstanceUploadRanges_ = 0;
    // Reused by recordClusterBuild so a clustered frame allocates nothing.
    std::vector<cluster::Light> clusterScratch_;
    std::uint32_t instanceCapacity_ = 0;
    bool instancingEnabled_ = true;
    bool oitEnabled_ = true;
    // The channel flag from --no-transmission / --debug-view / --shadow-map-debug,
    // and whether the adopted scene actually needs the transmission pipelines.
    bool transmissionEnabled_ = true;
    bool transmissionNeeded_ = false;
    bool skinningEnabled_ = true;

    struct SkinPaletteRange
    {
        int node = -1;
        int skin = -1;
        std::uint32_t offset = 0;
        std::uint32_t matrixCount = 0;
        // Per-instance joint node per palette slot (M25-02). Empty keeps the
        // skin's own joint table, which is the imported prototype's case.
        std::vector<int> joints;
    };

    static constexpr std::uint32_t kNoSkinPalette = 0xffffffffu;

    // One contiguous range per skinned mesh node; every primitive of the node
    // shares it. primitivePaletteOffsets_ is indexed like scene_.primitives and
    // holds kNoSkinPalette for static or fallen-back primitives.
    std::vector<SkinPaletteRange> skinPaletteRanges_;

    // M25-02: a palette range is the slice of the shared palette storage one
    // skinned node writes. `range.joints` carries the per-instance joint node
    // mapping a duplicated skeleton needs; empty means the skin's own joints.
    bool computeRangePalette(
        const SkinPaletteRange& range, std::vector<glm::mat4>& palette) const;
    // Returns a removed skeleton's slice to the free list.
    void releaseSkinPaletteRange(const SkinPaletteRange& range);
    // Replaces the palette scratch + per-frame GPU buffers at a larger matrix
    // count. The caller has already waited the frame fences.
    bool growSkinPaletteStorage(std::uint32_t matrixCount, std::string& error);
    void markAllSkinPaletteDirty();

    std::vector<std::uint32_t> primitivePaletteOffsets_;
    std::vector<glm::mat4> skinPaletteScratch_;
    std::uint32_t skinPaletteMatrixCount_ = 0;
    // Blocks released by a removed entity, reused by later duplicates so a
    // create/destroy loop never grows the storage.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> skinPaletteFreeBlocks_;
    // Per-frame-slot pending upload intervals (M25-02 dirty-only upload).
    std::array<SkinPaletteDirty, kFramesInFlight> skinPaletteDirty_{};
    // Per-range view of which palette blocks changed in the last refresh so
    // the bounds pass only touches skinned primitives whose palette moved.
    std::vector<std::uint8_t> skinPaletteChangedMark_;
    // Bytes uploaded by the last frame; a non-zero -> zero edge logs the idle
    // transition once so a paused crowd is visible in the log.
    std::uint32_t lastSkinPaletteUploadBytes_ = 0;

    // M25-02: duplicated skinned skeletons. Each entry maps a node of the
    // copied-from subtree (template ids, which are what clips reference) to the
    // copy's node. duplicateOwners_ maps every copied node id back to the
    // duplicate root, so binding a clip to any node of the copy resolves too.
    std::unordered_map<std::uint32_t, std::unordered_map<int, int>> duplicateNodeMaps_;
    std::unordered_map<std::uint32_t, std::uint32_t> duplicateOwners_;
    const std::unordered_map<int, int>* duplicateNodeMapFor(std::size_t entity) const;

    // Morph state. Blocks are packed in float4 units: [header, weights...],
    // where the header holds the raw bits of (deltaBase, vertexBase,
    // targetCount | layout << 16, reserved) and is written once with the
    // buffer; refreshMorphWeights() rewrites only the weight words.
    // morphBlockRanges_ is indexed like scene_.primitives and keeps
    // stateOffset == kNoMorphBlock for a primitive without morph geometry;
    // the stateOffset is the morphOffset carried per instance.
    struct MorphBlockRange
    {
        std::uint32_t stateOffset = kNoMorphBlock;
        // Targets the shader may index, after import dropped or capped them.
        std::uint32_t targetCount = 0;
        // Declared slice the weights are normalized over; >= targetCount.
        std::uint32_t weightCount = 0;
        std::uint32_t weightBase = 0;
    };

    bool morphEnabled_ = true;
    std::uint8_t neededVariants_ = variantBit(VertexVariant::Static);
    std::vector<MorphBlockRange> morphBlockRanges_;
    std::vector<glm::vec4> morphDeltaScratch_;
    std::vector<glm::vec4> morphStateScratch_;
    std::vector<std::uint32_t> morphDeltaBases_;
    // Delta float4s of the adopted scene. The amortised path uploads straight
    // from the imported geometry and keeps no scratch, so this is what the
    // summary line reports.
    std::uint32_t morphDeltaFloat4Count_ = 0;
    std::uint32_t morphStateFloat4Count_ = 0;
    std::uint32_t morphDrawCount_ = 0;
    std::uint32_t morphTargetTotal_ = 0;
    int msaaSamples_ = 1;
    SDL_GPUSampleCount sampleCount_ = SDL_GPU_SAMPLECOUNT_1;
    bool msaaMemoryWarningLogged_ = false;

    bool msaaEnabled() const { return msaaSamples_ > 1; }

    bool bloomEnabled_ = true;
    float bloomThreshold_ = 1.0f;
    float bloomIntensity_ = 0.10f;
    bool fxaaEnabled_ = true;
    // M16-01: startup-fixed like the other pass switches. taaPhase_ indexes the
    // eight-sample Halton(2,3) jitter sequence and advances once per main-frame
    // renderContent, so a fixed frame count reproduces the same capture.
    bool taaEnabled_ = false;
    std::uint32_t taaPhase_ = 0;
    // The current-frame weight of the temporal blend (1/8, the length of the
    // jitter cycle). Copied into the pass uniform so the shader holds no
    // constant that the C++ side cannot explain.
    static constexpr float kTaaBlend = 0.125f;
    // M24 tier A resolve knobs; default reproduces the frozen 1/8 + no sharpen.
    float taaHistoryWeight_ = 0.9f;
    float taaSharpening_ = 0.0f;

    bool postEnabled() const { return bloomEnabled_ || fxaaEnabled_; }

    // M24 animation layers and clip events; cleared on scene adopt.
    animation::State animationLayers_;
    // M25 instance groups; cleared on scene adopt.
    instances::Registry instanceGroups_;
    bool occlusionCullingRequested_ = false;

    int animationIndex_ = -1;
    std::string animationName_;
    float animationTime_ = 0.0f;
    float animationDuration_ = 0.0f;
    float animationSpeed_ = 1.0f;
    bool animationPaused_ = false;
    bool animationLoop_ = true;
    asset::AnimationPose animationPose_;
    // M24 previous-frame pose / palette / morph state for motion vectors.
    asset::AnimationPose prevAnimationPose_;
    std::vector<glm::mat4> prevSkinPaletteScratch_;
    std::vector<glm::vec4> prevMorphStateScratch_;
    glm::mat4 prevUnjitteredViewProjection_{ 1.0f };
    glm::vec2 jitterUv_{ 0.0f };
    glm::vec2 prevJitterUv_{ 0.0f };
    std::vector<glm::mat4> prevPrimitiveWorlds_;
    bool motionHistoryValid_ = false;
    std::string motionError_;
    std::vector<std::int8_t> primitiveWindingSigns_;
    // Set by a successful setEntityTransform and consumed once by
    // flushEntityTransforms. Cleared again at the load tail, so a write never
    // outlives the scene it addressed. Runtime-pose writes (v1.5) set the same
    // flag: both writers end in one pose re-derivation, and the derivation
    // sources -- node table for the edited baseline, runtimeOverrides_ for the
    // simulation -- decide which values the frame draws.
    bool entityTransformsDirty_ = false;
    // Runtime pose layer (v1.5 Scene/Game split). While active, the pose
    // evaluators seed from these overrides instead of the node table for their
    // nodes, so a simulation (physics) drives what the frame draws without
    // ever writing the edited SceneNode TRS the editor owns. Clearing the
    // layer restores the edited pose by construction -- there is nothing to
    // re-write. Dies with the scene generation at the load tail, exactly like
    // the clip slots and every other runtime write.
    std::vector<asset::PoseOverride> runtimeOverrides_;
    bool runtimePoseActive_ = false;
    // v1.6 per-viewport pose: the clip time the edited pose freezes at,
    // captured when the runtime pose layer opens (the editor's scrub position
    // at Play start). The edited-pose viewport renders clips at this time
    // while the simulation clock keeps advancing.
    float editedAnimationTime_ = 0.0f;
    // The per-slot times frozen alongside editedAnimationTime_ (parallel to
    // animationSlots_; the Play interlock freezes structural edits, so the
    // sizes stay aligned while the layer is open).
    std::vector<float> editedSlotTimes_;
    // Which pose mode the in-flight renderViewport folds: true = the edited
    // baseline (node table + frozen clip times, no runtime overrides), false
    // = the simulated pose (overrides + live clocks). Set by renderViewport
    // from the viewport's editedPose flag; the library frame and captures
    // never set it, so they keep the simulated pose.
    bool renderEditedPoseFilter_ = false;
    // The mode the last pose fold produced, so the fold re-runs when the next
    // render wants the other mode even though nothing is dirty.
    bool lastFoldedEditedPose_ = false;
    std::vector<AnimationSlot> animationSlots_;
    // Set by a runtime light write (M12-03 E3); consumed at most once per drawn
    // frame, and a skipped frame leaves it pending.
    bool lightsDirty_ = false;
    // Bumped by a visibility write and by the load tail. buildDrawList asks for
    // the effective flags only when the stamp moved, so a scene nobody hides pays
    // one comparison per frame rather than a parent walk per primitive.
    std::uint64_t visibilityStamp_ = 1;
    mutable std::uint64_t visibilityCacheStamp_ = 0;
    mutable std::vector<std::uint8_t> visibilityCache_;
    // M25-01 second half: the draw list is cached against the scene state that
    // produced it. `drawListVersion_` moves on every scene-side write that can
    // change a bucket, payload or batch (load, pose fold that moved a
    // primitive, primitive material swap, material factor write, instance
    // group region move); the visibility and group stamps cover node hiding and
    // the group registry. The key also carries the exact camera / shadow-fit
    // matrices and the pass flags, so a hit is byte-identical to a rebuild.
    std::uint64_t drawListVersion_ = 1;
    struct DrawListCacheKey
    {
        glm::mat4 viewProjection{ 1.0f };
        glm::vec3 cameraPosition{ 0.0f };
        glm::mat4 shadowViewProjection{ 1.0f };
        std::array<glm::mat4, shadow::kMaxCascades> cascadeViewProjections{};
        std::uint64_t sceneVersion = 0;
        std::uint64_t visibilityStamp = 0;
        std::uint64_t groupRevision = 0;
        std::uint32_t shadowCascadeCount = 0;
        std::uint32_t lodMaxLevel = 0;
        // Bitmask of the pass flags buildDrawList branches on.
        std::uint32_t flags = 0;
    };
    // Outputs buildDrawList stores in members that a frame preamble resets
    // (renderFrame / beginHostFrame) or that updateShadowCascadeData rewrites
    // each frame. A hit restores them from the build that produced the cached
    // list so stats and cascade masks read the same values a rebuild would.
    struct DrawListCacheStats
    {
        std::uint32_t culledPrimitives = 0;
        std::uint32_t visiblePrimitives = 0;
        std::uint32_t shadowCasters = 0;
        std::uint32_t lodCulledPrimitives = 0;
        std::uint64_t trianglesDrawn = 0;
        std::uint64_t trianglesAtLod0 = 0;
        std::array<std::uint32_t, lod::kMaxLevels> lodChoiceLevels{};
        std::array<bool, shadow::kMaxCascades> shadowCascadeEmpty{};
        std::uint32_t hzbFrustumCulledGroups = 0;
    };
    bool drawListCacheValid_ = false;
    bool drawListCacheWasHit_ = false;
    DrawListCacheKey drawListCacheKey_{};
    DrawListCacheStats drawListCacheStats_{};
    std::uint64_t drawListCacheHits_ = 0;
    std::uint64_t drawListCacheRebuilds_ = 0;
    bool windingChangeWarned_ = false;
    bool singularNormalWarned_ = false;
    bool collapsedLightWarned_ = false;
    bool nonFiniteBoundsWarned_ = false;

    std::array<FrameResources, kFramesInFlight> frames_;
    std::size_t frameSlot_ = 0;
    std::vector<RetiredTargets> retiredTargets_;
    gpu::Texture screenshotTarget_;

    // M11-01 E1 host presentation. No frame slot fence is ever armed in this
    // mode, so the single hostFence_ is what orders every submitted viewport
    // frame; the retire queue counts it like a slot fence.
    PresentMode presentMode_ = PresentMode::Library;
    std::vector<std::unique_ptr<Viewport>> viewports_;
    gpu::Fence hostFence_;

    int targetWidth_ = 0;
    int targetHeight_ = 0;
    int screenshotWidth_ = 0;
    int screenshotHeight_ = 0;

    std::uint32_t lastDrawCalls_ = 0;
    std::uint32_t lastShadowDrawCalls_ = 0;
    std::uint32_t lastInstances_ = 0;
    std::uint32_t lastShadowInstances_ = 0;
    std::uint32_t lastBatches_ = 0;
    std::uint32_t lastCulledPrimitives_ = 0;
    std::uint32_t lastVisiblePrimitives_ = 0;
    std::uint32_t lastShadowCasters_ = 0;
    bool lastFrameSkipped_ = false;
    bool oitFrameRecorded_ = false;
    double lastRecordMs_ = 0.0;

    // Fault injection bookkeeping: the shot only arms while a real frame runs,
    // and only after the first one, so a screenshot or shutdown wait cannot
    // spend it.
    bool injectFrameActive_ = false;
    bool injectConsumed_ = false;
    int renderFrameCount_ = 0;

    bool lodEnabled_ = true;
    std::uint32_t lodMaxLevel_ = static_cast<std::uint32_t>(lod::kMaxLevels) - 1u;
    // One entry per chain: the level the last buildDrawList chose, -1 when the
    // chain fell below its cull floor.
    std::vector<std::int8_t> lodChoice_;
    // Level-0 primitive indices per chain, the set the bounding sphere of the
    // chain is rebuilt from every frame.
    std::vector<std::vector<std::uint32_t>> lodChainLevel0_;
    // Level-0 world sphere per chain, rebuilt with the choices. The probe hands
    // these to the GPU evaluator, so both sides measure one sphere.
    std::vector<lod::Sphere> lodSpheres_;
    std::size_t lodLevelTotal_ = 0;
    // World AABB of the level each chain draws this frame, kept from the choice
    // pass so --lod-debug needs no second sweep over the primitives.
    struct LodOverlayBox
    {
        glm::vec3 boundsMin;
        glm::vec3 boundsMax;
        int level = 0;
        bool valid = false;
    };
    std::vector<LodOverlayBox> lodOverlayBoxes_;
    std::vector<OverlayVertex> lodOverlayScratch_;
    std::uint32_t lodOverlayVertexCount_ = 0;
    bool lodOverlayTruncationLogged_ = false;
    std::vector<OverlayVertex> debugOverlayScratch_;
    std::uint32_t debugOverlayVertexCount_ = 0;
    std::uint32_t debugOverlayBoxesDrawn_ = 0;
    std::size_t debugOverlayBytes_ = 0;
    bool debugOverlayTruncationLogged_ = false;
    bool debugOverlayBuildLogged_ = false;
    bool debugFrustumValid_ = false;
    std::array<glm::vec3, 8> debugFrustumCorners_{};
    glm::vec3 debugFrustumBoundsMin_{ 0.0f };
    glm::vec3 debugFrustumBoundsMax_{ 0.0f };
    // Host line list (M11-05 E5): the copy the ABI handed over, the generation
    // that copy belongs to, and the byte size both slots are allocated at. A
    // slot uploads when the generation it holds falls behind this one, which is
    // what makes "at most one upload per generation" true whether the next draw
    // is the library presentation, a viewport, or both.
    std::vector<LineVertex> hostLines_;
    bool hostLinesDepthTested_ = false;
    std::uint32_t hostLineGeneration_ = 1;
    std::uint32_t hostLineBytes_ = 0;

    // TreeGenStudio vegetation channel: dedicated vertex/index buffers,
    // baked bark texture and the original wind contract uniforms.
    gpu::Buffer vegetationVertexBuffer_;
    gpu::Buffer vegetationIndexBuffer_;
    gpu::Texture vegetationAtlas_;
    gpu::Texture vegetationAux_; // 512x1024 companion atlas: normal.xy / roughness / AO
    glm::vec4 vegetationUnderside_{ 1.0f, 1.0f, 1.0f, 0.0f };
    glm::vec4 vegetationMaterial_{ 1.0f, 0.57f, 1.26f, 0.88f };
    std::uint32_t vegetationVertexCount_ = 0;
    std::uint32_t vegetationIndexCount_ = 0;
    std::vector<VegetationDraw> vegetationDraws_;
    float vegetationHeight_ = 1.0f;
    glm::mat4 vegetationModel_{ 1.0f };
    float vegetationTime_ = 0.0f;
    float vegetationForce_ = 0.75f;
    glm::vec2 vegetationBreeze_{ 1.0f, 0.0f };
    float vegetationFlutter_ = 1.0f;   // leaf flutter amplitude multiplier
    float vegetationFlutterHz_ = 0.0f; // extra flutter frequency offset (Hz)
    glm::vec3 vegetationSunDir_{ 0.46f, 0.78f, 0.42f };
    glm::vec3 vegetationSunColor_{ 1.15f, 1.08f, 0.95f };
    glm::vec3 vegetationSkyColor_{ 0.62f, 0.74f, 0.92f };
    glm::vec3 vegetationGroundColor_{ 0.30f, 0.32f, 0.28f };
    glm::vec3 vegetationFogColor_{ 0.58f, 0.68f, 0.78f };
    float vegetationFogDensity_ = 0.008f;

    // Sprite batch (M13-01 E1): host order is kept in spriteInstances_; the
    // per-frame far-to-near copy lives in spriteScratch_. The texture path is
    // decoded once per generation, and an old texture waits in the retired
    // list until the frame submissions that could still sample it have landed.
    struct RetiredSpriteTexture
    {
        gpu::Texture texture;
        std::uint64_t releaseAfterSubmit = 0;
    };

    std::vector<SpriteInstance> spriteInstances_;
    std::vector<SpriteInstance> spriteScratch_;
    std::string spriteTexturePath_;
    std::uint32_t spriteTextureGeneration_ = 1;
    std::uint32_t spriteTextureAppliedGeneration_ = 1;
    gpu::Texture spriteTexture_;
    std::size_t spriteTextureBytes_ = 0;
    std::uint32_t spriteInstanceBytes_ = 0;
    std::vector<RetiredSpriteTexture> retiredSpriteTextures_;

    // M23 fog/weather/particles. These knobs survive a scene adopt (G4); the
    // emitter table and its atlases are cleared by the adopt path instead.
    FogParams fog_;
    WeatherParams weather_;
    particle::System particleSim_;
    float particleClock_ = 0.0f;
    std::unordered_map<std::uint32_t, ParticleEmitterTexture> particleTextures_;
    std::vector<RetiredParticleTexture> retiredParticleTextures_;
    std::vector<shader::ParticleInstance> particleInstanceScratch_;
    std::vector<ParticleBatch> particleBatches_;
    std::uint32_t particleInstanceBytes_ = 0;
    // Last per-emitter frustum cull tally that was logged, so the info line
    // fires on changes instead of every frame. Both start as 0xffffffff.
    std::uint32_t lastParticleCullActive_ = 0xffffffffu;
    std::uint32_t lastParticleCullCulled_ = 0xffffffffu;
    bool particleTargetsNeeded_ = false;

    // M22 terrain GPU objects handed back by a destroy stay alive until the
    // submissions that could still reference them have retired. Textures and
    // buffers go through retireTargets_; the small wrappers below queue here.
    struct RetiredTerrainResources
    {
        gpu::Shader vertexShader;
        gpu::Shader fragmentShader;
        gpu::Shader fpFragmentShader;
        gpu::Shader aoFragmentShader;
        gpu::Shader fpAoFragmentShader;
        gpu::Shader prepassFragmentShader;
        gpu::Shader shadowVertexShader;
        gpu::Shader shadowFragmentShader;
        gpu::GraphicsPipeline mainPipeline;
        gpu::GraphicsPipeline fpPipeline;
        gpu::GraphicsPipeline aoPipeline;
        gpu::GraphicsPipeline fpAoPipeline;
        gpu::GraphicsPipeline prepassPipeline;
        gpu::GraphicsPipeline shadowPipeline;
        gpu::Sampler repeatSampler;
        gpu::Sampler clampSampler;
        gpu::Sampler nearestSampler;
        std::uint64_t releaseAfterSubmit = 0;
    };
    std::vector<RetiredTerrainResources> retiredTerrainResources_;
    std::uint64_t frameSubmits_ = 0;
    std::uint32_t lastLodCulledPrimitives_ = 0;
    std::array<std::uint32_t, lod::kMaxLevels> lodChoiceLevels_{};
    std::uint64_t lastTrianglesDrawn_ = 0;
    std::uint64_t lastTrianglesAtLod0_ = 0;

    // --pass-timings keeps a fixed ring per segment, so a long benchmark reports
    // the steady state instead of a handful of first-frame spikes.
    enum PassTimingId
    {
        PassTimingDrawList,
        PassTimingCluster,
        PassTimingShadow,
        PassTimingPrepass,
        PassTimingAo,
        PassTimingScene,
        PassTimingTransmission,
        PassTimingOit,
        PassTimingTaa,
        PassTimingBloom,
        PassTimingTonemap,
        PassTimingFxaa,
        PassTimingShadowMapDebug,
        kPassTimingCount
    };

    static constexpr std::size_t kPassTimingCapacity = 240;

    struct PassTimingSeries
    {
        const char* name = nullptr;
        std::array<double, kPassTimingCapacity> samples{};
        std::size_t count = 0;
        std::size_t cursor = 0;
    };

    std::array<PassTimingSeries, kPassTimingCount> passTimings_{ {
        { "draw list" },
        { "cluster" },
        { "shadow" },
        { "prepass" },
        { "ao" },
        { "scene" },
        { "transmission" },
        { "OIT" },
        { "TAA" },
        { "bloom" },
        { "tonemap" },
        { "FXAA" },
        { "shadow map debug" },
    } };
    std::array<double, kPassTimingCapacity> frameCpuTimings_{};
    std::size_t frameCpuTimingCount_ = 0;
    std::size_t frameCpuTimingCursor_ = 0;
    bool passTimingsEnabled_ = false;
    // Only the renderFrame path samples; the one-shot screenshot and probe
    // passes reuse renderContent but must not pollute the frame statistics.
    bool passTimingFrameActive_ = false;
    bool passTimingActive() const
    {
        return passTimingsEnabled_ && passTimingFrameActive_;
    }
    void recordPassTiming(PassTimingId id, double milliseconds);
    void recordFrameCpuTiming(double milliseconds);
    void logPassTimings() const;
};

}
