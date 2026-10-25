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
    int msaa = 4;
    bool gltfLights = true;
    float lightScale = 1.0f;
    int shadowMapSize = 2048;
    float shadowBias = 0.0015f;
    float shadowNormalOffsetTexels = 2.0f;
    float shadowPcfRadius = 1.0f;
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
    bool loadShaders(std::string& error);
    bool createPipelines(std::string& error);
    bool createScenePipeline(
        const char* debugName,
        bool blend,
        bool doubleSided,
        bool oitTargets,
        gpu::GraphicsPipeline& pipeline,
        std::string& error);
    bool createSkyPipeline(std::string& error);
    bool createSkyCubeResources(std::string& error);
    bool generateSkyCube(std::string& error);
    bool createShadowPipeline(std::string& error);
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
    void updateShadowMatrix();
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
    SDL_GPUGraphicsPipeline* pipelineFor(bool blend, bool doubleSided) const;
    SDL_GPUGraphicsPipeline* pipelineForOit(bool doubleSided) const;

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
        const std::vector<InstanceBatch>& batches,
        BatchPipeline kind);
    void bindSceneResources(
        SDL_GPUCommandBuffer* command,
        SDL_GPURenderPass* renderPass,
        const FrameResources& frame,
        const shader::SceneFrameVS& frameVS,
        const shader::SceneFramePS& framePS);
    void renderShadowPass(SDL_GPUCommandBuffer* command, const gpu::Buffer& instanceBuffer);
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

    gpu::Shader sceneVertexShader_;
    gpu::Shader sceneFragmentShader_;
    gpu::Shader oitFragmentShader_;
    gpu::Shader shadowVertexShader_;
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

    gpu::GraphicsPipeline opaqueCullBackPipeline_;
    gpu::GraphicsPipeline opaqueCullNonePipeline_;
    gpu::GraphicsPipeline blendCullBackPipeline_;
    gpu::GraphicsPipeline blendCullNonePipeline_;
    gpu::GraphicsPipeline oitCullBackPipeline_;
    gpu::GraphicsPipeline oitCullNonePipeline_;
    gpu::GraphicsPipeline shadowPipeline_;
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
    int msaaSamples_ = 1;
    SDL_GPUSampleCount sampleCount_ = SDL_GPU_SAMPLECOUNT_1;
    bool msaaMemoryWarningLogged_ = false;

    bool msaaEnabled() const { return msaaSamples_ > 1; }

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
