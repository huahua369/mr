#pragma once

#include "asset/gltf.h"
#include "asset/loader.h"
#include "gpu/device.h"
#include "gpu/pipeline_cache.h"
#include "gpu/resources.h"
#include "render/camera.h"
#include "render/debug_view.h"
#include "render/gpu_timing.h"
#include "render/instance_batch.h"
#include "render/lod.h"
#include "render/mip.h"
#include "render/post.h"
#include "render/shader_types.h"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mr {

struct RendererConfig
{
    std::string shaderDir;
    std::string assetRoot;
    std::string modelPath;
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
    bool instancing = true;
    bool oit = true;
    bool skinning = true;
    bool morph = true;
    int msaa = 4;
    bool gltfLights = true;
    float lightScale = 1.0f;
    int shadowMapSize = 2048;
    float shadowBias = 0.0015f;
    float shadowNormalOffsetTexels = 2.0f;
    float shadowPcfRadius = 1.0f;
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

    // Queues a background decode of another model. The result is uploaded in
    // budget-sized chunks and adopted whole by a later frame; a newer request
    // replaces one still in the upload slot. False means the loader is gone.
    bool requestModelLoad(const std::string& path, int sceneIndex);
    // False until the first scene has been adopted; frames before that render
    // the sky only.
    bool sceneReady() const { return sceneReady_; }
    // True when a load or a swap left the renderer with nothing drawable,
    // which the application still treats as fatal.
    bool loadFailed() const { return loadFailed_; }
    // A swap re-frames the camera only while the view is still the automatic
    // one, so reloading the same model cannot steal the user's viewpoint.
    void markCameraUserAdjusted() { cameraUserAdjusted_ = true; }

    Camera& camera() { return camera_; }
    const Camera& camera() const { return camera_; }
    const asset::Scene& scene() const { return scene_; }
    const std::string& modelName() const { return modelName_; }

    void setExposure(float exposure) { exposure_ = exposure; }
    float exposure() const { return exposure_; }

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

    double lastRecordMilliseconds() const { return lastRecordMs_; }
    int msaaSamples() const { return msaaSamples_; }
    int targetWidth() const { return targetWidth_; }
    int targetHeight() const { return targetHeight_; }

private:
    struct SamplerEntry
    {
        asset::SamplerDesc description;
        gpu::Sampler sampler;
    };

    struct ImageTextures
    {
        gpu::Texture srgb;
        gpu::Texture linear;
    };

    struct TextureSlot
    {
        SDL_GPUTexture* texture = nullptr;
        SDL_GPUSampler* sampler = nullptr;
    };

    struct MaterialBinding
    {
        TextureSlot slots[5];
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

    enum class BatchPipeline
    {
        Opaque,
        Blend,
        Oit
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
    static constexpr std::size_t kBatchPipelines = 3;
    static constexpr std::size_t kScenePipelineSlots =
        kVertexVariants * kBatchPipelines * 2;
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

    static constexpr std::size_t scenePipelineSlot(VertexVariant variant, BatchPipeline kind)
    {
        return (static_cast<std::size_t>(variant) * kBatchPipelines +
            static_cast<std::size_t>(kind)) * 2;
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

    struct FrameResources
    {
        // hdrColor is the 1x resolve target sampled by tonemap; msaaColor only
        // exists while MSAA is on. depth follows the same rule.
        gpu::Texture hdrColor;
        gpu::Texture msaaColor;
        gpu::Texture depth;
        gpu::Fence fence;
        // One instance buffer per slot so a slot is only rewritten after its
        // own fence passed, which is what makes the per-frame repack safe with
        // two frames in flight.
        gpu::Buffer instanceBuffer;
        gpu::TransferBuffer instanceTransfer;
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
    };

    struct RetiredTargets
    {
        std::vector<gpu::Texture> textures;
        std::size_t pendingFences = 0;
    };

    // A decoded scene plus the GPU objects and cursor that carry it to the
    // device one budget-sized step at a time. Defined in renderer.cpp because
    // its cursor only needs the upload code.
    struct PendingScene;

    bool loadScene(std::string& error);
    void selectVertexVariants();
    bool loadShaders(std::string& error);
    bool ensureSceneShaders(std::string& error);
    bool createPipelines(std::string& error);
    bool ensureVariantPipelines(
        std::string& error,
        std::uint32_t* createdScene = nullptr,
        std::uint32_t* createdShadow = nullptr);
    bool createScenePipeline(
        const char* debugName,
        bool blend,
        bool doubleSided,
        bool oitTargets,
        VertexVariant variant,
        SDL_GPUGraphicsPipeline*& pipeline,
        std::string& error);
    bool createSkyPipeline(std::string& error);
    bool createSkyCubeResources(std::string& error);
    bool generateSkyCube(std::string& error);
    // Refilters the sky cubemap and the IBL when a swapped-in scene names a
    // different key light than the one they were built from.
    bool refreshEnvironment(std::string& error);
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
    bool createShadowResources(std::string& error);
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
    bool createOverlayLinePipeline(std::string& error);
    void prepareLights();
    void updateShadowMatrix(bool logDetails = false);
    bool initializeAnimation(std::string& error);
    void applyAnimationTime(float time);
    void refreshSelectedLights();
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
    bool adoptLoadResult(asset::LoadResult& result, std::string& error);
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
    std::size_t releaseSceneCpuCopies();
    void logSceneSummary(double importMs);
    bool ensureTargets(int width, int height, std::string& error);
    bool ensureScreenshotTarget(int width, int height, std::string& error);
    bool waitForFence(gpu::Fence& fence, std::string& error);
    bool waitForAllFences(std::string& error);
    void retireTargets(std::vector<gpu::Texture>&& textures);
    void releaseRetiredTargets();

    std::size_t ensureSampler(const asset::SamplerDesc& description, std::string& error);
    std::uint32_t loadBudgetBytes() const;
    std::uint64_t loadTimeSliceNs() const;
    SDL_GPUTexture* resolveTexture(
        const asset::TextureRef& reference,
        bool srgbSlot,
        SDL_GPUTexture* fallback) const;
    SDL_GPUSampler* resolveSampler(const asset::TextureRef& reference) const;
    SDL_GPUGraphicsPipeline* pipelineFor(
        bool blend, bool doubleSided, VertexVariant variant) const;
    SDL_GPUGraphicsPipeline* pipelineForOit(bool doubleSided, VertexVariant variant) const;
    void bindVariantStorage(
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        VertexVariant variant,
        std::uint8_t& boundVariant) const;

    void buildDrawList(const glm::mat4& viewProjection);
    bool uploadInstanceData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    void renderContent(SDL_GPUCommandBuffer* command, FrameResources& frame);
    // True only while the frame's accumulation targets hold this frame's
    // transparency; they are per-slot and only cleared by the pass that fills
    // them, so a frame that skips the pass must not resolve the old content.
    bool oitComposited(const FrameResources& frame) const;
    void renderOitPass(
        SDL_GPUCommandBuffer* command,
        FrameResources& frame,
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
        const glm::mat4& viewProjection);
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
    void renderShadowMapDebug(
        SDL_GPUCommandBuffer* command,
        SDL_GPUTexture* target,
        SDL_GPUGraphicsPipeline* pipeline,
        float targetAspect,
        bool encodeSrgb);

    gpu::Device* device_ = nullptr;
    SDL_Window* window_ = nullptr;
    RendererConfig config_;
    asset::Scene scene_;
    Camera camera_;
    std::string modelName_;
    float exposure_ = 1.0f;
    std::size_t uploadedBytes_ = 0;
    // Part of uploadedBytes_ owned by the adopted scene, so a swap can drop it
    // instead of letting the live total grow with every reload.
    std::size_t sceneBytes_ = 0;
    // Resident breakdown of the adopted scene, for logResidentMemory(). The
    // geometry and index sizes come from the upload because a leaked CPU copy
    // cannot be asked afterwards.
    std::size_t residentGeometryBytes_ = 0;
    std::size_t residentIndexBytes_ = 0;
    std::size_t residentImageBytes_ = 0;

    // The worker decodes while frames keep presenting; the slot is the single
    // scene on its way to the device, so a second Ready result replaces it
    // instead of queueing a second upload.
    std::unique_ptr<asset::AssetLoader> loader_;
    std::unique_ptr<PendingScene> pending_;
    bool sceneReady_ = false;
    bool loadFailed_ = false;
    bool cameraUserAdjusted_ = false;

    // Indexed by VertexVariant. An entry stays empty when the scene needs no
    // such combination, which is how a static asset keeps loading and building
    // exactly the shaders and pipelines it draws with.
    std::array<gpu::Shader, kVertexVariants> sceneVertexShaders_;
    std::array<gpu::Shader, kVertexVariants> shadowVertexShaders_;
    gpu::Shader sceneFragmentShader_;
    gpu::Shader oitFragmentShader_;
    gpu::Shader shadowFragmentShader_;
    gpu::Shader skyVertexShader_;
    gpu::Shader skyFragmentShader_;
    gpu::Shader tonemapVertexShader_;
    gpu::Shader tonemapFragmentShader_;
    gpu::Shader shadowMapDebugVertexShader_;
    gpu::Shader shadowMapDebugFragmentShader_;
    gpu::Shader overlayLineVertexShader_;
    gpu::Shader overlayLineFragmentShader_;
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

    // Indexed by scenePipelineSlot(variant, kind) + doubleSided, and by
    // variant for the depth-only pass. Slots the scene never draws with stay
    // null, so a static asset builds 6 scene pipelines and 1 shadow pipeline.
    // The pipeline cache owns the objects; these are borrowed handles.
    std::array<SDL_GPUGraphicsPipeline*, kScenePipelineSlots> scenePipelines_{};
    std::array<SDL_GPUGraphicsPipeline*, kVertexVariants> shadowPipelines_{};
    gpu::GraphicsPipelineCache pipelineCache_;
    gpu::GraphicsPipeline overlayLinePipeline_;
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

    gpu::Buffer vertexBuffer_;
    gpu::Buffer indexBuffer_;
    // Static morph deltas, uploaded once with the geometry and read by every
    // morph pipeline. Empty when the scene has no usable targets.
    gpu::Buffer morphDeltasBuffer_;
    gpu::Buffer overlayLineBuffer_;
    std::uint32_t overlayLineVertexCount_ = 0;

    gpu::Texture shadowMap_;
    gpu::Sampler shadowSampler_;
    // Linear clamp-to-edge sampler for the post chain: the FXAA taps step past
    // the border at the frame edges, where repeat wrapping would sample the
    // opposite edge instead of the edge texel.
    gpu::Sampler postSampler_;
    glm::mat4 shadowViewProjection_{ 1.0f };
    float shadowWorldTexelSize_ = 1.0f;
    int shadowMapSize_ = 2048;
    bool shadowsEnabled_ = true;
    float shadowBias_ = 0.0015f;
    float shadowNormalOffsetTexels_ = 2.0f;
    float shadowPcfRadius_ = 1.0f;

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

    gpu::Texture skyCube_;
    gpu::Texture irradianceCube_;
    gpu::Texture prefilteredCube_;
    gpu::Texture brdfLut_;
    gpu::Sampler cubeSampler_;
    bool skyCubeEnabled_ = false;
    bool iblEnabled_ = false;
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
    std::vector<DrawItem> shadowDraws_;
    std::vector<InstanceBatch> opaqueBatches_;
    std::vector<InstanceBatch> transparentBatches_;
    std::vector<InstanceBatch> shadowBatches_;
    // Packed per frame as [opaque instances | transparent | shadow casters];
    // every batch range above indexes into it.
    std::vector<shader::SceneDrawVS> instanceScratch_;
    std::uint32_t instanceCapacity_ = 0;
    bool instancingEnabled_ = true;
    bool oitEnabled_ = true;
    bool skinningEnabled_ = true;

    struct SkinPaletteRange
    {
        int node = -1;
        int skin = -1;
        std::uint32_t offset = 0;
        std::uint32_t matrixCount = 0;
    };

    static constexpr std::uint32_t kNoSkinPalette = 0xffffffffu;

    // One contiguous range per skinned mesh node; every primitive of the node
    // shares it. primitivePaletteOffsets_ is indexed like scene_.primitives and
    // holds kNoSkinPalette for static or fallen-back primitives.
    std::vector<SkinPaletteRange> skinPaletteRanges_;
    std::vector<std::uint32_t> primitivePaletteOffsets_;
    std::vector<glm::mat4> skinPaletteScratch_;
    std::uint32_t skinPaletteMatrixCount_ = 0;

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

    bool postEnabled() const { return bloomEnabled_ || fxaaEnabled_; }

    int animationIndex_ = -1;
    std::string animationName_;
    float animationTime_ = 0.0f;
    float animationDuration_ = 0.0f;
    float animationSpeed_ = 1.0f;
    bool animationPaused_ = false;
    bool animationLoop_ = true;
    asset::AnimationPose animationPose_;
    std::vector<std::int8_t> primitiveWindingSigns_;
    bool windingChangeWarned_ = false;
    bool singularNormalWarned_ = false;
    bool collapsedLightWarned_ = false;
    bool nonFiniteBoundsWarned_ = false;

    std::array<FrameResources, kFramesInFlight> frames_;
    std::size_t frameSlot_ = 0;
    std::vector<RetiredTargets> retiredTargets_;
    gpu::Texture screenshotTarget_;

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
    std::uint32_t lastLodCulledPrimitives_ = 0;
    std::array<std::uint32_t, lod::kMaxLevels> lodChoiceLevels_{};
    std::uint64_t lastTrianglesDrawn_ = 0;
    std::uint64_t lastTrianglesAtLod0_ = 0;

    // --pass-timings keeps a fixed ring per segment, so a long benchmark reports
    // the steady state instead of a handful of first-frame spikes.
    enum PassTimingId
    {
        PassTimingDrawList,
        PassTimingShadow,
        PassTimingScene,
        PassTimingOit,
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
        { "shadow" },
        { "scene" },
        { "OIT" },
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
