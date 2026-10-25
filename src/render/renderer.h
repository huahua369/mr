#pragma once

#include "asset/gltf.h"
#include "gpu/device.h"
#include "gpu/resources.h"
#include "render/camera.h"
#include "render/instance_batch.h"
#include "render/shader_types.h"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstddef>
#include <cstdint>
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
};

class Renderer
{
public:
    Renderer() = default;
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
    bool lastFrameSkipped() const { return lastFrameSkipped_; }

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
        // Weighted-blended OIT accumulation, allocated only while OIT is on.
        // The msaa* variants are resolve sources when MSAA is enabled.
        gpu::Texture oitAccum;
        gpu::Texture oitWeights;
        gpu::Texture msaaOitAccum;
        gpu::Texture msaaOitWeights;
    };

    struct RetiredTargets
    {
        std::vector<gpu::Texture> textures;
        std::size_t pendingFences = 0;
    };

    bool loadScene(std::string& error);
    void selectVertexVariants();
    bool loadShaders(std::string& error);
    bool createPipelines(std::string& error);
    bool createScenePipeline(
        const char* debugName,
        bool blend,
        bool doubleSided,
        bool oitTargets,
        VertexVariant variant,
        gpu::GraphicsPipeline& pipeline,
        std::string& error);
    bool createSkyPipeline(std::string& error);
    bool createSkyCubeResources(std::string& error);
    bool generateSkyCube(std::string& error);
    bool createShadowPipeline(
        const char* debugName,
        VertexVariant variant,
        gpu::GraphicsPipeline& pipeline,
        std::string& error);
    bool initializeSkinning(std::string& error);
    void resetPoseToBind();
    void refreshSkinPalettes();
    bool createSkinPaletteBuffers(std::string& error);
    bool uploadSkinPaletteData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    void initializeMorph();
    void refreshMorphWeights();
    bool createMorphBuffers(std::string& error);
    bool uploadMorphData(SDL_GPUCommandBuffer* command, FrameResources& frame);
    bool primitiveMorphed(std::size_t primitiveIndex) const;
    VertexVariant primitiveVariant(std::size_t primitiveIndex) const;
    void recomputeSceneBounds();
    bool createShadowResources(std::string& error);
    bool createIblResources(std::string& error);
    bool createIblPlaceholders(std::string& error);
    bool createOitPlaceholders(std::string& error);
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
        std::string& error);
    bool uploadGeometry(std::string& error);
    bool createInstanceBuffers(std::string& error);
    bool createDefaultTextures(std::string& error);
    bool createSamplers(std::string& error);
    bool createImageTextures(std::string& error);
    bool createMaterialBindings(std::string& error);
    bool ensureTargets(int width, int height, std::string& error);
    bool ensureScreenshotTarget(int width, int height, std::string& error);
    bool waitForFence(gpu::Fence& fence, std::string& error);
    bool waitForAllFences(std::string& error);
    void retireTargets(std::vector<gpu::Texture>&& textures);
    void releaseRetiredTargets();

    std::size_t ensureSampler(const asset::SamplerDesc& description, std::string& error);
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

    // Indexed by scenePipelineSlot(variant, kind) + doubleSided, and by
    // variant for the depth-only pass. Slots the scene never draws with stay
    // empty, so a static asset builds 6 scene pipelines and 1 shadow pipeline.
    std::array<gpu::GraphicsPipeline, kScenePipelineSlots> scenePipelines_;
    std::array<gpu::GraphicsPipeline, kVertexVariants> shadowPipelines_;
    gpu::GraphicsPipeline overlayLinePipeline_;
    gpu::GraphicsPipeline skyPipeline_;
    gpu::GraphicsPipeline tonemapSwapchainPipeline_;
    gpu::GraphicsPipeline tonemapScreenshotPipeline_;
    gpu::GraphicsPipeline shadowMapDebugSwapchainPipeline_;
    gpu::GraphicsPipeline shadowMapDebugScreenshotPipeline_;
    gpu::GraphicsPipeline skyCubePipeline_;
    gpu::GraphicsPipeline iblFilterPipeline_;
    gpu::GraphicsPipeline brdfLutPipeline_;

    gpu::Buffer vertexBuffer_;
    gpu::Buffer indexBuffer_;
    // Static morph deltas, uploaded once with the geometry and read by every
    // morph pipeline. Empty when the scene has no usable targets.
    gpu::Buffer morphDeltasBuffer_;
    gpu::Buffer overlayLineBuffer_;
    std::uint32_t overlayLineVertexCount_ = 0;

    gpu::Texture shadowMap_;
    gpu::Sampler shadowSampler_;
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

    std::vector<SamplerEntry> samplerEntries_;
    std::size_t defaultSamplerIndex_ = 0;
    std::vector<std::size_t> samplerRemap_;
    std::vector<ImageTextures> imageTextures_;
    std::vector<MaterialBinding> materialBindings_;

    gpu::Texture defaultWhiteSrgb_;
    gpu::Texture defaultBlackSrgb_;
    gpu::Texture defaultWhiteLinear_;
    gpu::Texture defaultFlatNormalLinear_;
    // Bound to the tonemap pass while OIT is off so its three sampler slots
    // stay populated.
    gpu::Texture oitPlaceholderAccum_;
    gpu::Texture oitPlaceholderWeights_;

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
    std::uint32_t morphStateFloat4Count_ = 0;
    std::uint32_t morphDrawCount_ = 0;
    std::uint32_t morphTargetTotal_ = 0;
    int msaaSamples_ = 1;
    SDL_GPUSampleCount sampleCount_ = SDL_GPU_SAMPLECOUNT_1;
    bool msaaMemoryWarningLogged_ = false;

    bool msaaEnabled() const { return msaaSamples_ > 1; }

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
    bool lastFrameSkipped_ = false;
    double lastRecordMs_ = 0.0;
};

}
