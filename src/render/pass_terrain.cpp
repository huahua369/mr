// M22 terrain: runtime creation, asynchronous layer decode and the three pass
// recordings (main shading, AO prepass, cascade shadow). Every entry point is
// inert while terrain_ is null, so a session that never creates a terrain keeps
// the historical object set and the historical frame bytes.

#include "render/renderer.h"

#include "asset/path.h"
#include "core/log.h"
#include "platform/window.h"
#include "render/frustum.h"
#include "render/pass_common.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_properties.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mr {
namespace {

constexpr SDL_GPUTextureFormat kTerrainHdrFormat =
    SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kTerrainDepthFormat =
    SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

SDL_GPUGraphicsPipeline* createTerrainGraphicsPipeline(
    SDL_GPUDevice* device,
    SDL_GPUShader* vertexShader,
    SDL_GPUShader* fragmentShader,
    bool colorTarget,
    SDL_GPUColorTargetDescription* colorDescription,
    SDL_GPUSampleCount sampleCount,
    const char* debugName,
    std::string& error)
{
    SDL_GPUVertexBufferDescription vertexBuffer{};
    vertexBuffer.slot = 0;
    vertexBuffer.pitch = sizeof(terrain::Vertex);
    vertexBuffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attributes[2]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[0].offset = static_cast<Uint32>(offsetof(terrain::Vertex, cellX));
    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[1].offset = static_cast<Uint32>(offsetof(terrain::Vertex, cellSize));

    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = &vertexBuffer;
    vertexInputState.num_vertex_buffers = 1;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes = 2;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    if (colorTarget) {
        targetInfo.color_target_descriptions = colorDescription;
        targetInfo.num_color_targets = 1;
    }
    targetInfo.depth_stencil_format = kTerrainDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = vertexShader;
    pipelineInfo.fragment_shader = fragmentShader;
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    // The heightfield is a single open sheet whose winding flips with the
    // terrain slope; culling is off so every block draws on both backends.
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = sampleCount;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = true;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(
            properties,
            SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_NAME_STRING,
            debugName);
        pipelineInfo.props = properties;
    }
    SDL_GPUGraphicsPipeline* handle = SDL_CreateGPUGraphicsPipeline(device, &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") + debugName +
            ": " + SDL_GetError();
    }
    return handle;
}

} // namespace

std::string Renderer::resolveTerrainAssetPath(const std::string& path)
{
    if (path.empty()) {
        return {};
    }
    const std::string normalized = asset::normalizePath(path);
    if (asset::isAbsolutePath(normalized)) {
        return normalized;
    }
    std::vector<std::string> roots;
    if (!config_.assetRoot.empty()) {
        roots.push_back(asset::normalizePath(config_.assetRoot));
    }
    if (!config_.modelPath.empty()) {
        roots.push_back(asset::directoryOf(asset::normalizePath(config_.modelPath)));
    }
    for (const std::filesystem::path& directory : packDirectories_) {
        roots.push_back(asset::normalizePath(directory.string()));
    }
    for (const std::string& root : roots) {
        const std::string candidate = asset::normalizePath(root + "/" + normalized);
        SDL_PathInfo info;
        if (SDL_GetPathInfo(candidate.c_str(), &info) && info.type == SDL_PATHTYPE_FILE) {
            return candidate;
        }
    }
    if (!roots.empty()) {
        return asset::normalizePath(roots.front() + "/" + normalized);
    }
    return normalized;
}

bool Renderer::ensureTerrainResources(std::string& error)
{
    if (terrainPipeline_) {
        return true;
    }
    if (!device_) {
        error = "Renderer is not initialized.";
        return false;
    }
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }

    const auto cleanup = [&]() {
        terrainPipeline_.reset();
        terrainFpPipeline_.reset();
        terrainAoPipeline_.reset();
        terrainFpAoPipeline_.reset();
        terrainPrepassPipeline_.reset();
        terrainShadowPipeline_.reset();
        terrainVertexShader_.reset();
        terrainFragmentShader_.reset();
        terrainFpFragmentShader_.reset();
        terrainAoFragmentShader_.reset();
        terrainFpAoFragmentShader_.reset();
        terrainPrepassFragmentShader_.reset();
        terrainShadowVertexShader_.reset();
        terrainShadowFragmentShader_.reset();
        terrainRepeatSampler_.reset();
        terrainClampSampler_.reset();
        terrainNearestSampler_.reset();
    };

    const auto shaderPath = [&](const char* name) {
        return joinPath(config_.shaderDir, std::string(name) + "." + extension);
    };
    const auto createStage = [&](const char* name, SDL_GPUShaderStage stage,
                                 const char* entry, Uint32 samplers, Uint32 uniforms,
                                 Uint32 storage, gpu::Shader& shader) {
        if (!device_->createShader(
                shaderPath(name),
                stage,
                entry,
                samplers,
                uniforms,
                shader,
                error,
                storage)) {
            error = std::string("Terrain shader '") + name + "': " + error;
            return false;
        }
        return true;
    };

    if (!createStage("terrain.vert", SDL_GPU_SHADERSTAGE_VERTEX, "VSMain",
            1, 1, 0, terrainVertexShader_) ||
        !createStage("terrain.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, "PSMain",
            14, 2, 0, terrainFragmentShader_) ||
        !createStage("terrain_fp.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, "PSMain",
            14, 2, 4, terrainFpFragmentShader_) ||
        !createStage("terrain_ao.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, "PSMain",
            14, 2, 1, terrainAoFragmentShader_) ||
        !createStage("terrain_fp_ao.frag", SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain", 14, 2, 5, terrainFpAoFragmentShader_) ||
        !createStage("terrain_prepass.frag", SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain", 0, 1, 0, terrainPrepassFragmentShader_) ||
        !createStage("terrain_shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain", 1, 1, 0, terrainShadowVertexShader_) ||
        !createStage("terrain_shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain", 0, 0, 0, terrainShadowFragmentShader_)) {
        cleanup();
        return false;
    }

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kTerrainHdrFormat;
    const auto createPipeline = [&](SDL_GPUShader* vs, SDL_GPUShader* fs, bool color,
                                    SDL_GPUSampleCount samples, const char* name) {
        SDL_GPUGraphicsPipeline* handle = createTerrainGraphicsPipeline(
            device_->handle(), vs, fs, color, &colorTarget, samples, name, error);
        return gpu::GraphicsPipeline(device_->handle(), handle);
    };

    terrainPipeline_ = createPipeline(terrainVertexShader_.get(),
        terrainFragmentShader_.get(), true, sampleCount_, "terrain");
    if (!terrainPipeline_) {
        cleanup();
        return false;
    }
    terrainFpPipeline_ = createPipeline(terrainVertexShader_.get(),
        terrainFpFragmentShader_.get(), true, sampleCount_, "terrain-fp");
    terrainAoPipeline_ = createPipeline(terrainVertexShader_.get(),
        terrainAoFragmentShader_.get(), true, sampleCount_, "terrain-ao");
    terrainFpAoPipeline_ = createPipeline(terrainVertexShader_.get(),
        terrainFpAoFragmentShader_.get(), true, sampleCount_, "terrain-fp-ao");
    terrainPrepassPipeline_ = createPipeline(terrainVertexShader_.get(),
        terrainPrepassFragmentShader_.get(), true, SDL_GPU_SAMPLECOUNT_1,
        "terrain-prepass");
    terrainShadowPipeline_ = createPipeline(terrainShadowVertexShader_.get(),
        terrainShadowFragmentShader_.get(), false, SDL_GPU_SAMPLECOUNT_1,
        "terrain-shadow");
    if (!terrainFpPipeline_ || !terrainAoPipeline_ || !terrainFpAoPipeline_ ||
        !terrainPrepassPipeline_ || !terrainShadowPipeline_) {
        cleanup();
        return false;
    }

    const auto createSampler = [&](SDL_GPUFilter filter,
                                   SDL_GPUSamplerMipmapMode mipMode,
                                   SDL_GPUSamplerAddressMode address,
                                   float maxLod, bool anisotropy,
                                   const char* name, gpu::Sampler& out) {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = filter;
        info.mag_filter = filter;
        info.mipmap_mode = mipMode;
        info.address_mode_u = address;
        info.address_mode_v = address;
        info.address_mode_w = address;
        info.min_lod = 0.0f;
        info.max_lod = maxLod;
        info.enable_anisotropy = anisotropy;
        info.max_anisotropy = anisotropy ? 4.0f : 1.0f;
        info.enable_compare = false;
        SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties) {
            SDL_SetStringProperty(
                properties,
                SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
                name);
            info.props = properties;
        }
        SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = std::string("SDL_CreateGPUSampler failed for ") + name + ": " +
                SDL_GetError();
            return false;
        }
        out = gpu::Sampler(device_->handle(), handle);
        return true;
    };

    if (!createSampler(SDL_GPU_FILTER_LINEAR,
            SDL_GPU_SAMPLERMIPMAPMODE_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
            1000.0f, true, "terrain-repeat", terrainRepeatSampler_) ||
        !createSampler(SDL_GPU_FILTER_LINEAR,
            SDL_GPU_SAMPLERMIPMAPMODE_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            0.0f, false, "terrain-clamp", terrainClampSampler_) ||
        !createSampler(SDL_GPU_FILTER_NEAREST,
            SDL_GPU_SAMPLERMIPMAPMODE_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            0.0f, false, "terrain-nearest", terrainNearestSampler_)) {
        cleanup();
        return false;
    }
    return true;
}

void Renderer::pollTerrainDecode()
{
    if (!terrain_ || !terrain_->decode) {
        return;
    }
    TerrainDecodeState& decode = *terrain_->decode;
    if (!decode.done.load(std::memory_order_acquire)) {
        return;
    }
    if (decode.thread.joinable()) {
        decode.thread.join();
    }
    const auto uploadMips = [&](const std::vector<MipLevel>& mips,
                                SDL_GPUTextureFormat format, gpu::Texture& texture) {
        if (mips.empty()) {
            return false;
        }
        std::vector<gpu::Device::TextureMipData> views;
        views.reserve(mips.size());
        for (const MipLevel& mip : mips) {
            views.push_back(gpu::Device::TextureMipData{
                mip.pixels.data(), mip.width, mip.height, 0 });
        }
        std::string uploadError;
        if (!device_->createTextureWithRgba8Mips(
                format,
                SDL_GPU_TEXTUREUSAGE_SAMPLER,
                views.data(),
                static_cast<Uint32>(views.size()),
                texture,
                uploadError)) {
            logWarn("Terrain layer upload failed: %s.", uploadError.c_str());
            return false;
        }
        return true;
    };

    const std::uint32_t layerCount = std::min(
        terrain_->data.desc.layerCount, terrain::kMaxLayers);
    for (std::uint32_t layer = 0; layer < layerCount; ++layer) {
        if (decode.albedoRequested[layer]) {
            if (!decode.albedoMips[layer].empty() &&
                uploadMips(decode.albedoMips[layer],
                    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
                    terrain_->albedoTextures[layer])) {
                terrain_->albedoDecoded[layer] = true;
                terrain_->residentBytes += mipChainBytes(decode.albedoMips[layer]);
            } else if (!decode.albedoError[layer].empty()) {
                logWarn("Terrain layer %u albedo '%s': %s.", layer,
                    terrain_->data.desc.albedoPaths[layer].c_str(),
                    decode.albedoError[layer].c_str());
            }
        }
        if (decode.normalRequested[layer]) {
            if (!decode.normalMips[layer].empty() &&
                uploadMips(decode.normalMips[layer],
                    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                    terrain_->normalTextures[layer])) {
                terrain_->normalDecoded[layer] = true;
                terrain_->hasNormal[layer] = true;
                terrain_->residentBytes += mipChainBytes(decode.normalMips[layer]);
            } else if (!decode.normalError[layer].empty()) {
                logWarn("Terrain layer %u normal '%s': %s.", layer,
                    terrain_->data.desc.normalPaths[layer].c_str(),
                    decode.normalError[layer].c_str());
            }
        }
    }
    terrain_->decode.reset();
}

void Renderer::releaseRetiredTerrainResources()
{
    std::erase_if(retiredTerrainResources_, [this](const RetiredTerrainResources& retired) {
        return frameSubmits_ >= retired.releaseAfterSubmit;
    });
}

bool Renderer::createTerrainFromPack(
    std::uint32_t packId,
    const std::string& entryName,
    const std::array<std::string, terrain::kMaxLayers>& albedoEntries,
    const std::array<std::string, terrain::kMaxLayers>& normalEntries,
    std::uint32_t& outId,
    std::string& error)
{
    outId = 0;
    MountedPack* pack = nullptr;
    for (MountedPack& candidate : packs_) {
        if (candidate.id == packId) {
            pack = &candidate;
            break;
        }
    }
    if (!pack) {
        error = "no mounted pack with id " + std::to_string(packId);
        return false;
    }
    std::uint32_t entryIndex = 0;
    if (!pack->reader.findEntry(entryName, entryIndex, error)) {
        error = "terrain pack entry: " + error;
        return false;
    }
    asset::PackEntryDesc entry;
    pack->reader.info(entryIndex, entry);
    if (entry.type != asset::PackEntryType::other) {
        error = "terrain pack entry '" + entryName + "' must be a data entry (type other).";
        return false;
    }
    std::vector<std::uint8_t> payload;
    if (!pack->reader.entryBytes(entryIndex, payload, error)) {
        error = "terrain pack entry: " + error;
        return false;
    }
    terrain::Desc desc;
    std::string parseError;
    if (!terrain::parseTbin(payload.data(), payload.size(), desc, parseError)) {
        error = "terrain pack entry '" + entryName + "': " + parseError;
        return false;
    }
    const auto validateLayerEntry = [&](const std::string& name,
                                        const std::string& label,
                                        bool required) -> bool {
        if (name.empty()) {
            if (required) {
                error = "layer_albedo entries for active layers must be non-empty.";
                return false;
            }
            return true;
        }
        std::uint32_t layerIndex = 0;
        std::string findError;
        if (!pack->reader.findEntry(name, layerIndex, findError)) {
            error = label + " entry '" + name + "' is not in the package.";
            return false;
        }
        asset::PackEntryDesc layerEntry;
        pack->reader.info(layerIndex, layerEntry);
        if (layerEntry.type != asset::PackEntryType::other) {
            error = label + " entry '" + name + "' must be a data entry (type other).";
            return false;
        }
        return true;
    };
    for (std::uint32_t layer = 0; layer < terrain::kMaxLayers; ++layer) {
        desc.albedoPaths[layer].clear();
        desc.normalPaths[layer].clear();
    }
    for (std::uint32_t layer = 0; layer < desc.layerCount; ++layer) {
        if (!validateLayerEntry(albedoEntries[layer],
                "layer_albedo[" + std::to_string(layer) + "]", true)) {
            return false;
        }
        if (!validateLayerEntry(normalEntries[layer],
                "layer_normal[" + std::to_string(layer) + "]", false)) {
            return false;
        }
        desc.albedoPaths[layer] = albedoEntries[layer];
        desc.normalPaths[layer] = normalEntries[layer];
    }
    std::string directory;
    if (!ensurePackExtracted(packId, directory, error)) {
        return false;
    }
    for (std::uint32_t layer = 0; layer < desc.layerCount; ++layer) {
        desc.albedoPaths[layer] = directory + "/" + desc.albedoPaths[layer];
        if (!desc.normalPaths[layer].empty()) {
            desc.normalPaths[layer] = directory + "/" + desc.normalPaths[layer];
        }
    }
    return createTerrain(desc, outId, error);
}

bool Renderer::createTerrain(
    const terrain::Desc& desc,
    std::uint32_t& outId,
    std::string& error)
{
    outId = 0;
    if (!device_) {
        error = "Renderer is not initialized.";
        return false;
    }
    if (terrain_) {
        error = "Only one terrain may exist per renderer (MR_TERRAIN_MAX_COUNT).";
        return false;
    }
    if (desc.layerCount < 1u || desc.layerCount > terrain::kMaxLayers) {
        error = "layer_count must be in 1..4.";
        return false;
    }
    if (desc.heightWidth < 2u || desc.heightWidth > terrain::kMaxHeight ||
        desc.heightHeight < 2u || desc.heightHeight > terrain::kMaxHeight ||
        static_cast<std::uint64_t>(desc.heightWidth) * desc.heightHeight >
            static_cast<std::uint64_t>(terrain::kMaxHeight) * terrain::kMaxHeight) {
        error = "height dimensions must be 2..2048 with at most 2048*2048 samples.";
        return false;
    }
    if (desc.splatWidth < 1u || desc.splatWidth > terrain::kMaxSplat ||
        desc.splatHeight < 1u || desc.splatHeight > terrain::kMaxSplat) {
        error = "splat dimensions must be 1..1024.";
        return false;
    }
    if (!std::isfinite(desc.spacing) || desc.spacing <= 0.0f) {
        error = "spacing must be finite and positive.";
        return false;
    }
    if (!std::isfinite(desc.originX) || !std::isfinite(desc.originZ)) {
        error = "origin_x/origin_z must be finite.";
        return false;
    }
    const std::size_t heightSamples =
        static_cast<std::size_t>(desc.heightWidth) * desc.heightHeight;
    if (desc.heights.size() != heightSamples) {
        error = "heights must hold height_width * height_height samples.";
        return false;
    }
    for (std::size_t index = 0; index < heightSamples; ++index) {
        if (!std::isfinite(desc.heights[index])) {
            error = "heights must be finite.";
            return false;
        }
    }
    const std::size_t splatBytes =
        static_cast<std::size_t>(desc.splatWidth) * desc.splatHeight * 4u;
    if (desc.splat.size() != splatBytes) {
        error = "splat_rgba must hold splat_width * splat_height * 4 bytes.";
        return false;
    }
    for (std::uint32_t layer = 0; layer < desc.layerCount; ++layer) {
        if (desc.albedoPaths[layer].empty()) {
            error = "layer_albedo[" + std::to_string(layer) + "] is required.";
            return false;
        }
    }
    for (std::uint32_t layer = 0; layer < terrain::kMaxLayers; ++layer) {
        if (!std::isfinite(desc.tiling[layer]) || desc.tiling[layer] <= 0.0f) {
            error = "layer_tiling must be finite and positive.";
            return false;
        }
        if (!std::isfinite(desc.roughness[layer])) {
            error = "layer_roughness must be finite.";
            return false;
        }
    }

    if (!ensureTerrainResources(error)) {
        return false;
    }

    auto runtime = std::make_unique<TerrainRuntime>();
    runtime->data.desc = desc;
    runtime->data.desc.albedoPaths = desc.albedoPaths;
    runtime->data.desc.normalPaths = desc.normalPaths;
    for (std::uint32_t layer = 0; layer < terrain::kMaxLayers; ++layer) {
        runtime->data.desc.albedoPaths[layer] = resolveTerrainAssetPath(desc.albedoPaths[layer]);
        runtime->data.desc.normalPaths[layer] = resolveTerrainAssetPath(desc.normalPaths[layer]);
        runtime->data.desc.tiling[layer] = desc.tiling[layer];
        runtime->data.desc.roughness[layer] =
            std::clamp(desc.roughness[layer], 0.0f, 1.0f);
    }

    runtime->data.minHeight = *std::min_element(desc.heights.begin(), desc.heights.end());
    runtime->data.maxHeight = *std::max_element(desc.heights.begin(), desc.heights.end());
    terrain::buildGeometry(runtime->data.desc, runtime->data.geometry);
    if (runtime->data.geometry.vertices.empty() || runtime->data.geometry.indices.empty()) {
        error = "Terrain geometry could not be built.";
        return false;
    }

    if (!device_->createTextureWithPixels(
            SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            desc.heightWidth,
            desc.heightHeight,
            desc.heights.data(),
            runtime->heightTexture,
            error)) {
        error = "Terrain height texture: " + error;
        return false;
    }
    if (!device_->createTextureWithPixels(
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            desc.splatWidth,
            desc.splatHeight,
            desc.splat.data(),
            runtime->splatTexture,
            error)) {
        error = "Terrain splat texture: " + error;
        return false;
    }

    const auto& geometry = runtime->data.geometry;
    const Uint32 vertexBytes = static_cast<Uint32>(
        geometry.vertices.size() * sizeof(terrain::Vertex));
    const Uint32 indexBytes = static_cast<Uint32>(
        geometry.indices.size() * sizeof(std::uint32_t));
    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_VERTEX,
            geometry.vertices.data(),
            vertexBytes,
            runtime->vertexBuffer,
            error) ||
        !device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_INDEX,
            geometry.indices.data(),
            indexBytes,
            runtime->indexBuffer,
            error)) {
        error = "Terrain geometry upload: " + error;
        return false;
    }
    runtime->indexCount = static_cast<std::uint32_t>(geometry.indices.size());
    runtime->geometryBytes = vertexBytes + indexBytes;
    runtime->residentBytes = runtime->geometryBytes +
        static_cast<std::size_t>(desc.heightWidth) * desc.heightHeight * 4u +
        splatBytes;

    runtime->id = nextTerrainId_;
    terrain_ = std::move(runtime);
    outId = terrain_->id;
    ++nextTerrainId_;

    // The layer decode runs on its own worker so create returns at once; the
    // frame thread uploads the finished chains on its next poll. A thread that
    // cannot start leaves the neutral fallbacks in place rather than failing
    // the create.
    auto decode = std::make_unique<TerrainDecodeState>();
    TerrainDecodeState* state = decode.get();
    const std::uint32_t layerCount = desc.layerCount;
    const auto albedoPaths = terrain_->data.desc.albedoPaths;
    const auto normalPaths = terrain_->data.desc.normalPaths;
    for (std::uint32_t layer = 0; layer < layerCount; ++layer) {
        state->albedoRequested[layer] = !albedoPaths[layer].empty();
        state->normalRequested[layer] = !normalPaths[layer].empty();
    }
    try {
        state->thread = std::thread([state, layerCount, albedoPaths, normalPaths]() {
            for (std::uint32_t layer = 0; layer < layerCount; ++layer) {
                if (state->albedoRequested[layer]) {
                    asset::ImageData image;
                    std::string reason;
                    if (asset::loadImageFile(albedoPaths[layer], image, reason)) {
                        state->albedoMips[layer] = buildMipChain(image, true, false);
                    } else {
                        state->albedoError[layer] = reason;
                    }
                }
                if (state->normalRequested[layer]) {
                    asset::ImageData image;
                    std::string reason;
                    if (asset::loadImageFile(normalPaths[layer], image, reason)) {
                        state->normalMips[layer] = buildMipChain(image, false, true);
                    } else {
                        state->normalError[layer] = reason;
                    }
                }
            }
            state->done.store(true, std::memory_order_release);
        });
        state->started = true;
    } catch (const std::exception& exception) {
        logWarn("Terrain layer decode thread could not start: %s", exception.what());
        state->done.store(true, std::memory_order_release);
    }
    terrain_->decode = std::move(decode);
    logInfo(
        "Terrain created: id %u | %ux%u height | %ux%u splat | %u layer(s) | "
        "%zu blocks | %.2f MiB",
        terrain_->id,
        desc.heightWidth,
        desc.heightHeight,
        desc.splatWidth,
        desc.splatHeight,
        desc.layerCount,
        terrain_->data.geometry.blocks.size(),
        static_cast<double>(terrain_->residentBytes) / (1024.0 * 1024.0));
    logResidentMemory();
    return true;
}

bool Renderer::destroyTerrain(std::uint32_t id)
{
    if (!terrain_ || terrain_->id != id) {
        return false;
    }
    if (terrain_->decode) {
        if (terrain_->decode->thread.joinable()) {
            terrain_->decode->thread.join();
        }
        terrain_->decode.reset();
    }

    // Textures and buffers wait on the retire queue; the small pipeline and
    // shader wrappers follow the sprite texture timing, so neither a frame in
    // flight nor a viewport referencing the terrain loses its handles.
    std::vector<gpu::Texture> textures;
    textures.push_back(std::move(terrain_->heightTexture));
    textures.push_back(std::move(terrain_->splatTexture));
    for (gpu::Texture& texture : terrain_->albedoTextures) {
        textures.push_back(std::move(texture));
    }
    for (gpu::Texture& texture : terrain_->normalTextures) {
        textures.push_back(std::move(texture));
    }
    std::vector<gpu::Buffer> buffers;
    buffers.push_back(std::move(terrain_->vertexBuffer));
    buffers.push_back(std::move(terrain_->indexBuffer));
    retireTargets(std::move(textures), std::move(buffers), {});

    RetiredTerrainResources retired;
    retired.vertexShader = std::move(terrainVertexShader_);
    retired.fragmentShader = std::move(terrainFragmentShader_);
    retired.fpFragmentShader = std::move(terrainFpFragmentShader_);
    retired.aoFragmentShader = std::move(terrainAoFragmentShader_);
    retired.fpAoFragmentShader = std::move(terrainFpAoFragmentShader_);
    retired.prepassFragmentShader = std::move(terrainPrepassFragmentShader_);
    retired.shadowVertexShader = std::move(terrainShadowVertexShader_);
    retired.shadowFragmentShader = std::move(terrainShadowFragmentShader_);
    retired.mainPipeline = std::move(terrainPipeline_);
    retired.fpPipeline = std::move(terrainFpPipeline_);
    retired.aoPipeline = std::move(terrainAoPipeline_);
    retired.fpAoPipeline = std::move(terrainFpAoPipeline_);
    retired.prepassPipeline = std::move(terrainPrepassPipeline_);
    retired.shadowPipeline = std::move(terrainShadowPipeline_);
    retired.repeatSampler = std::move(terrainRepeatSampler_);
    retired.clampSampler = std::move(terrainClampSampler_);
    retired.nearestSampler = std::move(terrainNearestSampler_);
    retired.releaseAfterSubmit = frameSubmits_ + kFramesInFlight;
    retiredTerrainResources_.push_back(std::move(retired));

    terrain_.reset();
    terrainClusterCenter_ = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    return true;
}

bool Renderer::terrainExists(std::uint32_t id) const
{
    return terrain_ && terrain_->id == id;
}

bool Renderer::terrainSetParams(
    std::uint32_t id,
    std::uint32_t visible,
    std::uint32_t castShadows,
    float lodBias,
    std::string& error)
{
    if (!terrain_ || terrain_->id != id) {
        error = "unknown terrain id";
        return false;
    }
    if (!std::isfinite(lodBias)) {
        error = "lod_bias must be finite.";
        return false;
    }
    terrain_->visible = visible != 0u ? 1u : 0u;
    terrain_->castShadows = castShadows != 0u ? 1u : 0u;
    terrain_->lodBias = std::clamp(lodBias, -4.0f, 4.0f);
    return true;
}

bool Renderer::terrainGetParams(
    std::uint32_t id,
    std::uint32_t& visible,
    std::uint32_t& castShadows,
    float& lodBias) const
{
    if (!terrain_ || terrain_->id != id) {
        return false;
    }
    visible = terrain_->visible;
    castShadows = terrain_->castShadows;
    lodBias = terrain_->lodBias;
    return true;
}

bool Renderer::terrainSampleHeight(
    std::uint32_t id,
    float x,
    float z,
    float& outHeight) const
{
    if (!terrain_ || terrain_->id != id) {
        return false;
    }
    return terrain_->data.sampleHeight(x, z, outHeight);
}

bool Renderer::terrainRaycast(
    std::uint32_t id,
    const glm::vec3& origin,
    const glm::vec3& direction,
    terrain::Result& out) const
{
    if (!terrain_ || terrain_->id != id) {
        return false;
    }
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) {
        return false;
    }
    if (!std::isfinite(direction.x) || !std::isfinite(direction.y) ||
        !std::isfinite(direction.z)) {
        return false;
    }
    const float length = glm::length(direction);
    if (!(length > 0.0f) || !std::isfinite(length)) {
        return false;
    }
    return terrain_->data.raycast(origin, direction / length, out);
}

void Renderer::prepareTerrainFrame(const glm::vec3& cameraPosition)
{
    if (!terrain_) {
        return;
    }
    const float bias = std::clamp(terrain_->lodBias, -4.0f, 4.0f);
    const float scale = std::clamp(std::exp2(-bias), 0.0625f, 16.0f);
    const float baseCell = terrain_->data.desc.spacing * scale;
    if (!(baseCell > 0.0f) || !std::isfinite(baseCell)) {
        terrainClusterCenter_ = glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
        return;
    }
    const double snappedX = std::round(
        static_cast<double>(cameraPosition.x) / static_cast<double>(baseCell)) *
        static_cast<double>(baseCell);
    const double snappedZ = std::round(
        static_cast<double>(cameraPosition.z) / static_cast<double>(baseCell)) *
        static_cast<double>(baseCell);
    terrainClusterCenter_ = glm::vec4(
        static_cast<float>(snappedX),
        static_cast<float>(snappedZ),
        scale,
        0.0f);
}

void Renderer::computeTerrainFrameUniforms(
    const glm::mat4& viewProjection,
    const shader::SceneFramePS& scenePS,
    shader::TerrainFrameVS& outVS,
    shader::TerrainFramePS& outPS) const
{
    outVS = shader::TerrainFrameVS{};
    outPS = shader::TerrainFramePS{};
    if (!terrain_) {
        return;
    }
    const terrain::Desc& desc = terrain_->data.desc;
    outVS.viewProjection = viewProjection;
    outVS.center = glm::vec4(
        terrainClusterCenter_.x, terrainClusterCenter_.y, terrainClusterCenter_.z, 0.0f);
    outVS.heightInfo = glm::vec4(
        static_cast<float>(desc.heightWidth),
        static_cast<float>(desc.heightHeight),
        1.0f / static_cast<float>(desc.heightWidth),
        1.0f / static_cast<float>(desc.heightHeight));
    outVS.heightWorld = glm::vec4(
        desc.originX, desc.originZ, 1.0f / desc.spacing, desc.spacing);

    outPS.cameraPosition = scenePS.cameraPosition;
    outPS.lightDirectionIntensity = scenePS.lightDirectionIntensity;
    outPS.lightColor = scenePS.lightColor;
    outPS.skyAmbient = scenePS.skyAmbient;
    outPS.groundAmbient = scenePS.groundAmbient;
    outPS.lightViewProjection = scenePS.lightViewProjection;
    outPS.shadowParams = scenePS.shadowParams;
    outPS.shadowTexel = scenePS.shadowTexel;
    outPS.iblParams = scenePS.iblParams;
    outPS.debugParams = scenePS.debugParams;
    outPS.fogWeather = scenePS.fogWeather;
    for (std::uint32_t index = 0; index < 4u; ++index) {
        outPS.cascadeLightViewProjection[index] = scenePS.cascadeLightViewProjection[index];
        outPS.cascadeShadowParams[index] = scenePS.cascadeShadowParams[index];
        outPS.cascadeTexel[index] = scenePS.cascadeTexel[index];
    }
    outPS.cascadeCameraView = scenePS.cascadeCameraView;
    outPS.cascadeParams = scenePS.cascadeParams;

    outPS.terrainWorld = glm::vec4(
        desc.originX, desc.originZ, terrain_->data.extentX(), terrain_->data.extentZ());
    outPS.splatParams = glm::vec4(
        static_cast<float>(desc.splatWidth),
        static_cast<float>(desc.splatHeight),
        static_cast<float>(desc.layerCount),
        0.0f);
    for (std::uint32_t layer = 0; layer < terrain::kMaxLayers; ++layer) {
        outPS.layerTiling[layer] = glm::vec4(
            desc.tiling[layer], desc.tiling[layer], 0.0f, 0.0f);
        const bool hasNormal = layer < desc.layerCount && terrain_->hasNormal[layer];
        outPS.layerInfo[layer] = glm::vec4(
            desc.roughness[layer], hasNormal ? 1.0f : 0.0f, 0.0f, 0.0f);
    }
    outPS.heightGrid = glm::vec4(
        static_cast<float>(desc.heightWidth),
        static_cast<float>(desc.heightHeight),
        1.0f / desc.spacing,
        desc.spacing);
}

void Renderer::drawTerrainMain(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const FrameResources& frame,
    const shader::TerrainFrameVS& terrainVS,
    const shader::TerrainFramePS& terrainPS)
{
    if (!terrain_ || !terrain_->visible || !terrain_->vertexBuffer ||
        !terrain_->indexBuffer || terrain_->indexCount == 0u || !terrainPipeline_) {
        return;
    }
    const bool forwardPlus = forwardPlusActive_ && frame.clusterLightsBuffer;
    const bool screenAo = config_.screenAo && frame.aoBuffer;
    SDL_GPUGraphicsPipeline* pipeline = forwardPlus
        ? (screenAo ? terrainFpAoPipeline_.get() : terrainFpPipeline_.get())
        : (screenAo ? terrainAoPipeline_.get() : terrainPipeline_.get());
    if (!pipeline) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, pipeline);

    SDL_PushGPUVertexUniformData(command, 0, &terrainVS, sizeof(terrainVS));
    SDL_GPUTextureSamplerBinding heightBinding{};
    heightBinding.texture = terrain_->heightTexture.get();
    heightBinding.sampler = terrainNearestSampler_.get();
    SDL_BindGPUVertexSamplers(renderPass, 0, &heightBinding, 1);

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = terrain_->vertexBuffer.get();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);
    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = terrain_->indexBuffer.get();
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    SDL_PushGPUFragmentUniformData(command, 0, &terrainPS, sizeof(terrainPS));
    SDL_PushGPUFragmentUniformData(command, 1, &lightsPS_, sizeof(lightsPS_));

    std::array<SDL_GPUTextureSamplerBinding, 14> samplers{};
    for (std::uint32_t layer = 0; layer < terrain::kMaxLayers; ++layer) {
        const bool albedoReady = terrain_->albedoDecoded[layer] &&
            terrain_->albedoTextures[layer];
        samplers[layer].texture = albedoReady
            ? terrain_->albedoTextures[layer].get()
            : defaultWhiteSrgb_.get();
        samplers[layer].sampler = terrainRepeatSampler_.get();
        const bool normalReady = terrain_->hasNormal[layer] &&
            terrain_->normalTextures[layer];
        samplers[4u + layer].texture = normalReady
            ? terrain_->normalTextures[layer].get()
            : defaultFlatNormalLinear_.get();
        samplers[4u + layer].sampler = terrainRepeatSampler_.get();
    }
    samplers[8].texture = terrain_->splatTexture.get();
    samplers[8].sampler = terrainClampSampler_.get();
    samplers[9].texture = terrain_->heightTexture.get();
    samplers[9].sampler = terrainNearestSampler_.get();
    samplers[10].texture = shadowMap_.get();
    samplers[10].sampler = shadowSampler_.get();
    samplers[11].texture = activeEnv_.irradianceCube.get();
    samplers[11].sampler = cubeSampler_.get();
    samplers[12].texture = activeEnv_.prefilteredCube.get();
    samplers[12].sampler = cubeSampler_.get();
    samplers[13].texture = brdfLut_.get();
    samplers[13].sampler = cubeSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, samplers.data(), 14);

    if (forwardPlus) {
        SDL_GPUBuffer* clusterBindings[4] = {
            frame.clusterLightsBuffer.get(),
            frame.clusterCountsBuffer.get(),
            frame.clusterIndicesBuffer.get(),
            frame.clusterParamsBuffer.get(),
        };
        SDL_BindGPUFragmentStorageBuffers(renderPass, 0, clusterBindings, 4);
    }
    if (screenAo) {
        SDL_GPUBuffer* aoBinding[1] = { frame.aoBuffer.get() };
        SDL_BindGPUFragmentStorageBuffers(
            renderPass, forwardPlus ? 4u : 0u, aoBinding, 1);
    }

    Frustum frustum;
    frustum.fromViewProjection(terrainVS.viewProjection);
    const float scale = terrainClusterCenter_.z;
    const float centerX = terrainClusterCenter_.x;
    const float centerZ = terrainClusterCenter_.y;
    const float minY = terrain_->data.minHeight;
    const float maxY = terrain_->data.maxHeight;
    for (const terrain::Block& block : terrain_->data.geometry.blocks) {
        const float cell = block.cellSize * scale;
        const glm::vec3 boundsMin(
            centerX + block.x0 * cell, minY, centerZ + block.z0 * cell);
        const glm::vec3 boundsMax(
            centerX + block.x1 * cell, maxY, centerZ + block.z1 * cell);
        if (!frustum.intersects(boundsMin, boundsMax)) {
            continue;
        }
        SDL_DrawGPUIndexedPrimitives(
            renderPass,
            block.indexCount,
            1,
            block.firstIndex,
            0,
            0);
        ++lastDrawCalls_;
    }
}

void Renderer::drawTerrainPrepass(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const shader::TerrainFrameVS& terrainVS,
    const glm::mat4& view)
{
    if (!terrain_ || !terrain_->visible || !terrain_->vertexBuffer ||
        !terrain_->indexBuffer || terrain_->indexCount == 0u ||
        !terrainPrepassPipeline_) {
        return;
    }
    SDL_BindGPUGraphicsPipeline(renderPass, terrainPrepassPipeline_.get());

    SDL_PushGPUVertexUniformData(command, 0, &terrainVS, sizeof(terrainVS));
    SDL_GPUTextureSamplerBinding heightBinding{};
    heightBinding.texture = terrain_->heightTexture.get();
    heightBinding.sampler = terrainNearestSampler_.get();
    SDL_BindGPUVertexSamplers(renderPass, 0, &heightBinding, 1);

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = terrain_->vertexBuffer.get();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);
    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = terrain_->indexBuffer.get();
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    shader::TerrainPrepassPS prepassPS{};
    prepassPS.view = view;
    SDL_PushGPUFragmentUniformData(command, 0, &prepassPS, sizeof(prepassPS));

    Frustum frustum;
    frustum.fromViewProjection(terrainVS.viewProjection);
    const float scale = terrainClusterCenter_.z;
    const float centerX = terrainClusterCenter_.x;
    const float centerZ = terrainClusterCenter_.y;
    const float minY = terrain_->data.minHeight;
    const float maxY = terrain_->data.maxHeight;
    for (const terrain::Block& block : terrain_->data.geometry.blocks) {
        const float cell = block.cellSize * scale;
        const glm::vec3 boundsMin(
            centerX + block.x0 * cell, minY, centerZ + block.z0 * cell);
        const glm::vec3 boundsMax(
            centerX + block.x1 * cell, maxY, centerZ + block.z1 * cell);
        if (!frustum.intersects(boundsMin, boundsMax)) {
            continue;
        }
        SDL_DrawGPUIndexedPrimitives(
            renderPass,
            block.indexCount,
            1,
            block.firstIndex,
            0,
            0);
    }
}

void Renderer::drawTerrainShadow(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const glm::mat4& lightViewProjection)
{
    if (!terrain_ || !terrain_->visible || !terrain_->castShadows ||
        !terrain_->vertexBuffer || !terrain_->indexBuffer ||
        terrain_->indexCount == 0u || !terrainShadowPipeline_) {
        return;
    }
    const terrain::Desc& desc = terrain_->data.desc;
    shader::TerrainFrameVS terrainVS{};
    terrainVS.viewProjection = lightViewProjection;
    terrainVS.center = glm::vec4(
        terrainClusterCenter_.x, terrainClusterCenter_.y, terrainClusterCenter_.z, 0.0f);
    terrainVS.heightInfo = glm::vec4(
        static_cast<float>(desc.heightWidth),
        static_cast<float>(desc.heightHeight),
        1.0f / static_cast<float>(desc.heightWidth),
        1.0f / static_cast<float>(desc.heightHeight));
    terrainVS.heightWorld = glm::vec4(
        desc.originX, desc.originZ, 1.0f / desc.spacing, desc.spacing);

    SDL_BindGPUGraphicsPipeline(renderPass, terrainShadowPipeline_.get());
    SDL_PushGPUVertexUniformData(command, 0, &terrainVS, sizeof(terrainVS));
    SDL_GPUTextureSamplerBinding heightBinding{};
    heightBinding.texture = terrain_->heightTexture.get();
    heightBinding.sampler = terrainNearestSampler_.get();
    SDL_BindGPUVertexSamplers(renderPass, 0, &heightBinding, 1);

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = terrain_->vertexBuffer.get();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);
    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = terrain_->indexBuffer.get();
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    Frustum frustum;
    frustum.fromViewProjection(lightViewProjection);
    const float scale = terrainClusterCenter_.z;
    const float centerX = terrainClusterCenter_.x;
    const float centerZ = terrainClusterCenter_.y;
    const float minY = terrain_->data.minHeight;
    const float maxY = terrain_->data.maxHeight;
    for (const terrain::Block& block : terrain_->data.geometry.blocks) {
        const float cell = block.cellSize * scale;
        const glm::vec3 boundsMin(
            centerX + block.x0 * cell, minY, centerZ + block.z0 * cell);
        const glm::vec3 boundsMax(
            centerX + block.x1 * cell, maxY, centerZ + block.z1 * cell);
        if (!frustum.intersects(boundsMin, boundsMax)) {
            continue;
        }
        SDL_DrawGPUIndexedPrimitives(
            renderPass,
            block.indexCount,
            1,
            block.firstIndex,
            0,
            0);
    }
}

void Renderer::invalidateTerrainForSceneAdopt()
{
    if (terrain_) {
        destroyTerrain(terrain_->id);
    }
}

void Renderer::releaseTerrain()
{
    if (terrain_) {
        if (terrain_->decode) {
            if (terrain_->decode->thread.joinable()) {
                terrain_->decode->thread.join();
            }
            terrain_->decode.reset();
        }
        terrain_.reset();
    }
    terrainPipeline_.reset();
    terrainFpPipeline_.reset();
    terrainAoPipeline_.reset();
    terrainFpAoPipeline_.reset();
    terrainPrepassPipeline_.reset();
    terrainShadowPipeline_.reset();
    terrainVertexShader_.reset();
    terrainFragmentShader_.reset();
    terrainFpFragmentShader_.reset();
    terrainAoFragmentShader_.reset();
    terrainFpAoFragmentShader_.reset();
    terrainPrepassFragmentShader_.reset();
    terrainShadowVertexShader_.reset();
    terrainShadowFragmentShader_.reset();
    terrainRepeatSampler_.reset();
    terrainClampSampler_.reset();
    terrainNearestSampler_.reset();
    retiredTerrainResources_.clear();
    terrainClusterCenter_ = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
}

} // namespace mr
