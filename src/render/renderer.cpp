#include "render/renderer.h"

#include "core/log.h"
#include "platform/window.h"
#include "asset/merge.h"
#include "asset/morph.h"
#include "asset/skinning.h"
#include "asset/texture_transform.h"
#include "render/frustum.h"
#include "render/mip.h"
#include "render/oit.h"
#include "render/pass_common.h"
#include "render/shader_types.h"
#include "render/shadow.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_surface.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mr {
namespace {

namespace fs = std::filesystem;

// Hold the displayed scene's mutable state until the candidate has finished
// allocating. Moving the state back needs no GPU allocation or replay of edits.
template<class... Fields>
class SceneCheckpoint {
public:
    explicit SceneCheckpoint(Fields&... fields)
        : live_(fields...), saved_(std::move(fields)...)
    {
    }
    SceneCheckpoint(const SceneCheckpoint&) = delete;
    SceneCheckpoint& operator=(const SceneCheckpoint&) = delete;
    ~SceneCheckpoint()
    {
        if (!committed_) {
            live_ = std::move(saved_);
        }
    }
    void commit() { committed_ = true; }

private:
    std::tuple<Fields&...> live_;
    std::tuple<Fields...> saved_;
    bool committed_ = false;
};

template<class... Fields>
auto checkpointIf(bool condition, Fields&... fields)
{
    using Checkpoint = std::optional<SceneCheckpoint<Fields...>>;
    return condition ? Checkpoint(std::in_place, fields...) : Checkpoint{};
}

// A valid TOC name is not necessarily a safe host file name. Apply these
// rules at materialization, without changing the v1 container format.
bool packDiskName(std::string_view name)
{
    for (char ch : name) {
        if (static_cast<unsigned char>(ch) < 32 ||
            std::string_view{"<>:\"\\|?*"}.find(ch) != name.npos) {
            return false;
        }
    }
    while (!name.empty()) {
        const auto slash = name.find('/');
        const auto part = name.substr(0, slash);
        if (part.empty() || part.front() == ' ' || part.back() == ' ' ||
            part.back() == '.') {
            return false;
        }
        auto stem = part.substr(0, part.find('.'));
        while (!stem.empty() && stem.back() == ' ') {
            stem.remove_suffix(1);
        }
        std::string upper(stem);
        for (char& ch : upper) {
            if (ch >= 'a' && ch <= 'z') {
                ch = static_cast<char>(ch - ('a' - 'A'));
            }
        }
        if (upper == "CON" || upper == "PRN" || upper == "AUX" ||
            upper == "NUL" || upper == "CONIN$" || upper == "CONOUT$") {
            return false;
        }
        if (upper.starts_with("COM") || upper.starts_with("LPT")) {
            const auto digit = std::string_view(upper).substr(3);
            if ((digit.size() == 1 && digit[0] >= '0' && digit[0] <= '9') ||
                digit == "\xc2\xb9" || digit == "\xc2\xb2" || digit == "\xc2\xb3") {
                return false;
            }
        }
        if (slash == name.npos) {
            return true;
        }
        name.remove_prefix(slash + 1);
    }
    return false;
}

std::string packPathUtf8(const fs::path& path)
{
    const auto utf8 = path.generic_u8string();
    return {utf8.begin(), utf8.end()};
}

void removePackDirectory(const fs::path& path) noexcept try
{
    std::error_code ec;
    fs::remove_all(path, ec);
    if (ec) {
        logWarn("pack: could not clean up temporary directory: %s", ec.message().c_str());
    }
}
catch (...) {
    // remove_all(error_code) can still allocate. Cleanup is best effort and
    // must not terminate while a failed add is already unwinding.
}

struct PackExtraction {
    explicit PackExtraction(std::vector<fs::path>& directories)
        : sessionDirectories(directories)
    {
        sessionDirectories.emplace_back();
    }
    PackExtraction(const PackExtraction&) = delete;
    PackExtraction& operator=(const PackExtraction&) = delete;

    std::vector<fs::path>& sessionDirectories;
    fs::path directory;
    std::vector<fs::path> createdPaths;
    bool committed = false;

    void retain() noexcept
    {
        sessionDirectories.back().swap(directory);
        committed = true;
    }

    ~PackExtraction() noexcept
    {
        if (committed) {
            return;
        }
        if (!directory.empty()) {
            // Use the already constructed native paths: recursive remove_all
            // may allocate and fail again while handling an allocation error.
            std::error_code ec;
            for (auto it = createdPaths.rbegin(); it != createdPaths.rend(); ++it) {
                fs::remove(*it, ec);
            }
            fs::remove(directory, ec);
            if (ec) {
                // The OS refused removal; let shutdown retry the whole tree.
                sessionDirectories.back().swap(directory);
                return;
            }
        }
        sessionDirectories.pop_back();
    }
};

bool createPackDirectory(PackExtraction& extraction, std::string& error)
{
    std::error_code ec;
    const auto temp = fs::temp_directory_path(ec);
    if (ec) {
        error = "could not locate the temporary directory: " + ec.message();
        return false;
    }
    std::random_device random;
    for (int attempt = 0; attempt < 8; ++attempt) {
        auto directory = temp / ("mr-pack-" + std::to_string(random())
            + "-" + std::to_string(random()));
        if (fs::create_directory(directory, ec)) {
            extraction.directory = std::move(directory);
#if !defined(_WIN32)
            fs::permissions(extraction.directory, fs::perms::owner_all, ec);
            if (ec) {
                error = "could not restrict the package directory: " + ec.message();
                return false;
            }
#endif
            return true;
        }
        if (ec && ec != std::errc::file_exists) {
            error = "could not create a temporary package directory: " + ec.message();
            return false;
        }
    }
    error = "could not allocate a unique temporary package directory";
    return false;
}

bool extractPack(asset::PackReader& reader, PackExtraction& extraction,
    std::string& error)
{
    for (std::uint32_t i = 0; i < reader.count(); ++i) {
        asset::PackEntryDesc desc;
        reader.info(i, desc);
        if (!packDiskName(desc.name)) {
            error = "entry cannot be materialized as a file: " + desc.name;
            return false;
        }
        fs::path relative;
        try {
            relative = fs::path(std::u8string(desc.name.begin(), desc.name.end()));
        } catch (const std::system_error& ex) {
            // A name the host path encoding cannot represent is an input
            // refusal, not an internal failure. Let allocation failures escape.
            error = "entry cannot be materialized as a file: " + desc.name + ": " + ex.what();
            return false;
        }
        std::vector<std::uint8_t> bytes;
        if (!reader.entryBytes(i, bytes, error)) {
            return false;
        }
        fs::path target = extraction.directory;
        for (auto component = relative.begin(); component != relative.end();) {
            target /= *component;
            if (++component == relative.end()) {
                break;
            }
            extraction.createdPaths.push_back(target);
            std::error_code ec;
            if (!fs::create_directory(target, ec)) {
                extraction.createdPaths.pop_back();
            }
            if (ec) {
                error = "could not create the parent directory for " + desc.name
                    + ": " + ec.message();
                return false;
            }
        }
        // Exclusive creation also catches aliases on case-insensitive disks.
        // Track even if opening fails: SDL may have created the file before
        // failing to wrap its native handle in a stream.
        const auto filename = packPathUtf8(target);
        extraction.createdPaths.push_back(std::move(target));
        SDL_IOStream* file = SDL_IOFromFile(filename.c_str(), "wbx");
        if (!file) {
            error = "could not create package entry " + desc.name + ": " + SDL_GetError();
            return false;
        }
        const auto written = bytes.empty() ? 0u : SDL_WriteIO(file, bytes.data(), bytes.size());
        const bool closed = SDL_CloseIO(file);
        if (written != bytes.size() || !closed) {
            error = "could not write package entry " + desc.name;
            return false;
        }
    }
    return true;
}

double elapsedMilliseconds(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
}

constexpr SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
constexpr SDL_GPUTextureFormat kScreenshotFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kBrdfLutFormat = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
// OIT keeps the weight sum and the summed ln(1 - alpha) in two half floats; the
// colour target reuses kHdrFormat.
constexpr SDL_GPUTextureFormat kOitWeightsFormat = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;

// Destination rows filtered before the amortised CPU mip path reconsiders the
// frame's CPU slice. 32 rows of a 1024px level is the worst-case overshoot,
// about 1.6 ms of box filtering on the reference machine.
constexpr std::uint32_t kFilterBandRows = 32u;

const glm::vec3 kLightDirection = glm::normalize(glm::vec3(-0.5f, -0.85f, 0.35f));
constexpr float kLightIntensity = 4.4f;
const glm::vec3 kLightColor(1.0f, 0.94f, 0.85f);
const glm::vec3 kSkyAmbient(0.22f, 0.28f, 0.38f);
const glm::vec3 kGroundAmbient(0.060f, 0.065f, 0.075f);

static_assert(sizeof(asset::Vertex) == 96);

// The morph header words carry integers, but the state buffer is a float4
// stream and the shader recovers them with asuint(); reinterpreting the bits
// keeps both sides honest without a float round trip.
glm::vec4 float4FromBits(
    std::uint32_t x,
    std::uint32_t y,
    std::uint32_t z,
    std::uint32_t w)
{
    return glm::vec4(
        std::bit_cast<float>(x),
        std::bit_cast<float>(y),
        std::bit_cast<float>(z),
        std::bit_cast<float>(w));
}

bool isSrgbFormat(SDL_GPUTextureFormat format)
{
    switch (format) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
        return true;
    default:
        return false;
    }
}

bool transformedBounds(
    const glm::mat4& matrix,
    const glm::vec3& localMin,
    const glm::vec3& localMax,
    glm::vec3& worldMin,
    glm::vec3& worldMax)
{
    worldMin = glm::vec3(std::numeric_limits<float>::max());
    worldMax = glm::vec3(-std::numeric_limits<float>::max());
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point(
            (corner & 1) ? localMax.x : localMin.x,
            (corner & 2) ? localMax.y : localMin.y,
            (corner & 4) ? localMax.z : localMin.z);
        const glm::vec3 transformed(matrix * glm::vec4(point, 1.0f));
        if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y) ||
            !std::isfinite(transformed.z)) {
            return false;
        }
        worldMin = glm::min(worldMin, transformed);
        worldMax = glm::max(worldMax, transformed);
    }
    return true;
}

SDL_GPUSampleCount sdlSampleCount(int samples)
{
    switch (samples) {
    case 8:
        return SDL_GPU_SAMPLECOUNT_8;
    case 4:
        return SDL_GPU_SAMPLECOUNT_4;
    case 2:
        return SDL_GPU_SAMPLECOUNT_2;
    default:
        return SDL_GPU_SAMPLECOUNT_1;
    }
}

bool supportsMsaaSampleCount(gpu::Device& device, int samples, bool oit)
{
    const SDL_GPUSampleCount count = sdlSampleCount(samples);
    if (!SDL_GPUTextureSupportsSampleCount(device.handle(), kHdrFormat, count) ||
        !SDL_GPUTextureSupportsSampleCount(device.handle(), kDepthFormat, count)) {
        return false;
    }
    return !oit || SDL_GPUTextureSupportsSampleCount(device.handle(), kOitWeightsFormat, count);
}

} // namespace

shader::SceneMaterialPS makeMaterialUniform(const asset::Material& material)
{
    shader::SceneMaterialPS uniforms{};
    uniforms.baseColorFactor = material.baseColorFactor;
    uniforms.emissiveFactor = glm::vec4(material.emissiveFactor, 0.0f);

    float alphaMode = 0.0f;
    if (material.alphaMode == asset::AlphaMode::Mask) {
        alphaMode = 1.0f;
    } else if (material.alphaMode == asset::AlphaMode::Blend) {
        alphaMode = 2.0f;
    }
    uniforms.factors = glm::vec4(
        material.metallicFactor,
        material.roughnessFactor,
        material.alphaCutoff,
        alphaMode);
    uniforms.textureParams = glm::vec4(
        material.normalScale,
        material.occlusionStrength,
        asset::isIdentity(material.normalTexture.transform) ? 0.0f : 1.0f,
        0.0f);
    uniforms.specularColorFactor = glm::vec4(material.specularColorFactor, 0.0f);
    uniforms.clearcoatParams = glm::vec4(
        material.clearcoatFactor,
        material.clearcoatRoughnessFactor,
        material.clearcoatNormalScale,
        material.clearcoatNormalTexture.hasTransform ? 1.0f : 0.0f);
    uniforms.sheenParams = glm::vec4(material.sheenColorFactor, material.sheenRoughnessFactor);
    uniforms.anisotropyParams = glm::vec4(
        material.anisotropyStrength,
        material.anisotropyRotation,
        material.anisotropyTexture ? 1.0f : 0.0f,
        material.anisotropyTexture.hasTransform ? 1.0f : 0.0f);
    uniforms.iridescenceParams = glm::vec4(
        material.iridescenceFactor,
        material.iridescenceIor,
        material.iridescenceThicknessMinimum,
        material.iridescenceThicknessMaximum);

    std::uint32_t extensionFlags = 0;
    if (material.unlit) {
        extensionFlags |= shader::kMaterialFlagUnlit;
    }
    if (material.hasIor) {
        extensionFlags |= shader::kMaterialFlagIor;
    }
    if (material.hasSpecular) {
        extensionFlags |= shader::kMaterialFlagSpecular;
    }
    if (material.hasClearcoat) {
        extensionFlags |= shader::kMaterialFlagClearcoat;
    }
    if (material.hasSheen) {
        extensionFlags |= shader::kMaterialFlagSheen;
    }
    if (material.hasAnisotropy) {
        extensionFlags |= shader::kMaterialFlagAnisotropy;
    }
    if (material.hasIridescence) {
        extensionFlags |= shader::kMaterialFlagIridescence;
    }
    uniforms.extensionParams = glm::vec4(
        material.ior,
        material.specularFactor,
        static_cast<float>(extensionFlags),
        0.0f);

    const asset::TextureRef* textures[shader::kMaterialTextureSlots] = {
        &material.baseColorTexture,
        &material.metallicRoughnessTexture,
        &material.normalTexture,
        &material.occlusionTexture,
        &material.emissiveTexture,
        &material.specularTexture,
        &material.specularColorTexture,
        &material.clearcoatTexture,
        &material.clearcoatNormalTexture,
        &material.sheenColorTexture,
        &material.anisotropyTexture,
        &material.iridescenceThicknessTexture,
    };
    for (std::size_t slot = 0; slot < shader::kMaterialTextureSlots; ++slot) {
        const asset::TextureTransform transform = textures[slot]->transform;
        const glm::mat2 matrix = asset::textureTransformMatrix(transform);
        uniforms.uvTransformA[slot] = glm::vec4(
            matrix[0][0],
            matrix[1][0],
            matrix[0][1],
            matrix[1][1]);
        uniforms.uvTransformB[slot] = glm::vec4(transform.offset, 0.0f, 0.0f);
    }
    return uniforms;
}

namespace {

// The M6-04 ladder only has stages for a material whose bound maps are a prefix
// of the bind order: the narrow entries name baseColor and nothing else, so a
// sparse set stays on the twelve-map stage. Two maps already need a stage the
// ladder does not compile, which is why only the zero and one lengths are ever
// returned here.
shader::MaterialTier materialTierOf(const asset::Material& material)
{
    const asset::TextureRef* textures[shader::kMaterialTextureSlots] = {
        &material.baseColorTexture,
        &material.metallicRoughnessTexture,
        &material.normalTexture,
        &material.occlusionTexture,
        &material.emissiveTexture,
        &material.specularTexture,
        &material.specularColorTexture,
        &material.clearcoatTexture,
        &material.clearcoatNormalTexture,
        &material.sheenColorTexture,
        &material.anisotropyTexture,
        &material.iridescenceThicknessTexture,
    };
    std::size_t declared = 0;
    std::size_t prefix = 0;
    for (std::size_t slot = 0; slot < shader::kMaterialTextureSlots; ++slot) {
        if (!*textures[slot]) {
            break;
        }
        ++prefix;
    }
    for (const asset::TextureRef* texture : textures) {
        declared += *texture ? 1u : 0u;
    }
    if (declared != prefix) {
        return shader::MaterialTier::Full;
    }
    if (prefix == 0u) {
        return shader::MaterialTier::None;
    }
    if (prefix == 1u) {
        return shader::MaterialTier::BaseColor;
    }
    return shader::MaterialTier::Full;
}

// Unlit and BLEND keep their existing paths and never refract; the caller ANDs
// in the channel switch so --no-transmission sends these primitives to the
// opaque bucket.
bool materialTransmissive(const asset::Material& material)
{
    return material.hasTransmission && material.transmissionFactor > 0.0f &&
        !material.unlit && material.alphaMode != asset::AlphaMode::Blend;
}

// Diffuse transmission shares the transmission pass but is exclusive with the
// specular mode: an effective transmission factor overrides it, matching the
// shader's diffuseParams.z selection bit.
bool materialDiffuseTransmissive(const asset::Material& material)
{
    return material.hasDiffuseTransmission && material.diffuseTransmissionFactor > 0.0f &&
        !material.unlit && material.alphaMode != asset::AlphaMode::Blend &&
        !materialTransmissive(material);
}

bool materialDispersive(const asset::Material& material)
{
    return materialTransmissive(material) && material.hasVolume &&
        material.hasDispersion && material.dispersion > 0.0f;
}

shader::TransmissionPS makeTransmissionUniform(
    const asset::Material& material,
    const glm::mat4& viewProjection,
    const glm::vec4& screenParams)
{
    shader::TransmissionPS uniforms{};
    uniforms.viewProjection = viewProjection;
    uniforms.screenParams = screenParams;
    // Infinity is the importer's "no volume" default; the uniform stores 0 and
    // the shader gates on volumeEnabled, so no infinity ever reaches the GPU.
    const float attenuationDistance = material.hasVolume
        ? material.attenuationDistance
        : 0.0f;
    uniforms.transmissionParams = glm::vec4(
        material.transmissionFactor,
        material.thicknessFactor,
        attenuationDistance,
        material.hasIor ? material.ior : 1.5f);
    uniforms.attenuationColor = glm::vec4(
        material.attenuationColor,
        material.hasVolume ? 1.0f : 0.0f);

    const auto packUv = [](
                            const asset::TextureTransform& transform,
                            glm::vec4& transformA,
                            glm::vec4& transformB) {
        const glm::mat2 matrix = asset::textureTransformMatrix(transform);
        transformA = glm::vec4(
            matrix[0][0], matrix[1][0], matrix[0][1], matrix[1][1]);
        transformB = glm::vec4(transform.offset, 0.0f, 0.0f);
    };
    packUv(
        material.transmissionTexture.transform,
        uniforms.transmissionUvA,
        uniforms.transmissionUvB);
    packUv(
        material.thicknessTexture.transform,
        uniforms.thicknessUvA,
        uniforms.thicknessUvB);

    uniforms.diffuseParams = glm::vec4(
        material.diffuseTransmissionFactor,
        material.hasDispersion ? material.dispersion : 0.0f,
        materialDiffuseTransmissive(material) ? 1.0f : 0.0f,
        materialDispersive(material) ? 1.0f : 0.0f);
    uniforms.diffuseColor = glm::vec4(material.diffuseTransmissionColorFactor, 0.0f);
    packUv(
        material.diffuseTransmissionTexture.transform,
        uniforms.diffuseUvA,
        uniforms.diffuseUvB);
    packUv(
        material.diffuseTransmissionColorTexture.transform,
        uniforms.diffuseColorUvA,
        uniforms.diffuseColorUvB);
    return uniforms;
}

gpu::Texture createTexture(
    gpu::Device& device,
    SDL_GPUTextureType type,
    SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage,
    Uint32 width,
    Uint32 height,
    Uint32 layers,
    Uint32 numLevels,
    SDL_GPUSampleCount sampleCount,
    const char* debugName,
    std::string& error)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = type;
    info.format = format;
    info.usage = usage;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = layers;
    info.num_levels = numLevels;
    info.sample_count = sampleCount;

    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(properties, SDL_PROP_GPU_TEXTURE_CREATE_NAME_STRING, debugName);
        info.props = properties;
    }

    SDL_GPUTexture* handle = SDL_CreateGPUTexture(device.handle(), &info);
    if (properties) {
        SDL_DestroyProperties(properties);
    }

    if (!handle) {
        error = std::string("SDL_CreateGPUTexture failed for ") + debugName + ": " + SDL_GetError();
        return {};
    }
    return gpu::Texture(device.handle(), handle);
}

gpu::Texture createTexture(
    gpu::Device& device,
    SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage,
    Uint32 width,
    Uint32 height,
    Uint32 numLevels,
    SDL_GPUSampleCount sampleCount,
    const char* debugName,
    std::string& error)
{
    return createTexture(
        device,
        SDL_GPU_TEXTURETYPE_2D,
        format,
        usage,
        width,
        height,
        1,
        numLevels,
        sampleCount,
        debugName,
        error);
}

SDL_PropertiesID createPipelineProperties(const char* debugName)
{
    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(
            properties,
            SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_NAME_STRING,
            debugName);
    }
    return properties;
}

bool createTextureFromMips(
    gpu::Device& device,
    SDL_GPUTextureFormat format,
    const std::vector<MipLevel>& mips,
    gpu::Texture& texture,
    std::string& error,
    const std::string& label)
{
    if (mips.empty()) {
        error = "Texture '" + label + "' has no mip levels.";
        return false;
    }

    std::vector<gpu::Device::TextureMipData> views;
    views.reserve(mips.size());
    for (const MipLevel& mip : mips) {
        views.push_back(gpu::Device::TextureMipData{
            mip.pixels.data(),
            mip.width,
            mip.height,
        });
    }

    if (!device.createTextureWithRgba8Mips(
            format,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            views.data(),
            static_cast<Uint32>(views.size()),
            texture,
            error)) {
        error = "Texture '" + label + "': " + error;
        return false;
    }
    return true;
}

bool createSolidTexture(
    gpu::Device& device,
    SDL_GPUTextureFormat format,
    const std::array<std::uint8_t, 4>& pixel,
    gpu::Texture& texture,
    std::string& error,
    const char* label)
{
    if (!device.createTextureWithPixels(
            format,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            pixel.data(),
            texture,
            error)) {
        error = std::string("Default texture '") + label + "': " + error;
        return false;
    }
    return true;
}

SDL_GPUFilter gltfFilter(int filter)
{
    switch (filter) {
    case 9728:
    case 9984:
    case 9986:
        return SDL_GPU_FILTER_NEAREST;
    default:
        return SDL_GPU_FILTER_LINEAR;
    }
}

SDL_GPUSamplerMipmapMode gltfMipmapMode(int filter)
{
    switch (filter) {
    case 9984:
    case 9985:
    case 9728:
    case 9729:
        return SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    default:
        return SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    }
}

bool filterUsesMips(int filter)
{
    return filter == 9984 || filter == 9985 || filter == 9986 || filter == 9987 || filter == -1;
}

SDL_GPUSamplerAddressMode gltfAddressMode(int mode)
{
    switch (mode) {
    case 33071:
        return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    case 33648:
        return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
    default:
        return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    }
}

gpu::Sampler createCubeSampler(gpu::Device& device, std::string& error)
{
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = SDL_GPU_FILTER_LINEAR;
    info.mag_filter = SDL_GPU_FILTER_LINEAR;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.max_anisotropy = 1.0f;
    info.min_lod = 0.0f;
    info.max_lod = 1000.0f;

    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(properties, SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING, "cube-linear");
        info.props = properties;
    }
    SDL_GPUSampler* handle = SDL_CreateGPUSampler(device.handle(), &info);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUSampler failed for cube-linear: ") + SDL_GetError();
        return {};
    }
    return gpu::Sampler(device.handle(), handle);
}

SDL_GPUTextureFormat imageViewFormat(const asset::ImageData& image, bool srgbChannel)
{
    if (image.format == asset::ImageFormat::Bc7) {
        return srgbChannel
            ? SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB
            : SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM;
    }
    return srgbChannel
        ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
        : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

// The bypass path keeps exactly one entry, and a fresh id per swap makes the
// entry it replaces a different key so its views can be retired by name. The
// prefix cannot occur in an AssetKey, which is always a path plus '|'.
std::string bypassEntryId(std::uint64_t serial)
{
    return "no-registry#" + std::to_string(serial);
}

double mibOf(std::size_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

}

// The decoded scene travels to the device through a single slot. Its cursors
// record where the frame budget stopped and its handle vectors become the
// renderer's own members when a later frame adopts the whole thing. Defined
// before the special functions because they destroy the slot's unique_ptr.
struct Renderer::PendingScene
{
    enum class Phase : std::uint8_t
    {
        Vertices,
        Indices,
        MorphDeltas,
        Images,
        Done
    };

    std::uint64_t id = 0;
    std::string path;
    asset::Scene scene;
    double decodeMs = 0.0;
    // Registry identity of this decode, invalid with the registry off. The swap
    // adopts the entry under this key, so a hit can find it again without
    // re-statting the file -- the size and mtime that made the key are already
    // baked into it.
    asset::AssetKey key;
    // `retained_` key this slot's GPU half will be adopted under: the registry key
    // when the cache is on, a fresh serial when it is off.
    std::string entryId;
    // Metadata-only deep copy of `scene`, taken before anything derived from it
    // runs. It becomes the entry's CPU half; the hit path copies it back.
    asset::SceneMetadata metadata;
    double metadataCopyMs = 0.0;
    // The GPU half, moved into `retained_` once the swap succeeds.
    RetainedScene retained;

    Phase phase = Phase::Vertices;
    // GPU bytes this slot is responsible for; they join uploadedBytes_ only if
    // the slot is adopted, so a replaced slot never leaves a phantom behind.
    std::size_t uploadedBytes = 0;
    // The CPU-to-GPU half of uploadedBytes, which is what the frame budget can
    // actually throttle once mips are generated on the device.
    std::size_t stagedBytes = 0;
    std::size_t jobCount = 0;
    // GPU mip totals of this slot: views whose chain was generated on the
    // device, the levels that generation produced, and the split of the chain
    // bytes between the level-0 staging and the generated remainder.
    std::size_t mipViews = 0;
    std::size_t mipLevels = 0;
    std::size_t mipStagedBytes = 0;
    std::size_t generatedBytes = 0;
    std::size_t mipJobs = 0;
    // How the budget actually spread the upload, which is the whole point of
    // the async path and therefore has to be readable from the log.
    std::size_t uploadFrames = 0;
    std::size_t peakFrameUploadBytes = 0;

    std::uint32_t vertexBytes = 0;
    std::uint32_t vertexCursor = 0;
    std::uint32_t indexBytes = 0;
    std::uint32_t indexCursor = 0;

    // Delta blocks stream straight from the imported geometry, so no
    // concatenated scratch is duplicated on the way. The bases are the same
    // float4 prefixes the morph state headers will address.
    std::vector<std::uint32_t> deltaBases;
    std::size_t deltaIndex = 0;
    std::uint32_t deltaCursor = 0;

    std::vector<std::uint8_t> imageUsage;
    // The subset of `retained.images` tokens this slot created itself; a slot
    // dropped before the swap has to take them back out of the view cache, while
    // a borrowed view stays with the entry that owns it. `borrowedViews` counts
    // what the upload skipped.
    std::vector<std::string> createdTokens;
    std::size_t borrowedViews = 0;
    std::size_t imageIndex = 0;
    // 0 streams the sRGB view of imageIndex, 1 the linear one.
    std::uint32_t imageChannel = 0;
    std::uint32_t imageLevels = 0;
    std::uint32_t imageLevel = 0;
    // Filtered levels of the channel being streamed, index = mip - 1. Level 0
    // is the imported pixels themselves, so it never gets a copy here. The tail
    // is the level still being filtered: chainRows destination rows of it are
    // finished, and it only becomes readable as a source once the rows reach
    // its height.
    std::vector<MipLevel> chain;
    std::uint32_t chainRows = 0;
    // Wall clock this frame may spend preparing uploads, including the CPU side
    // of filtering. The byte budget cannot express that limit because one
    // MiB of box filtering costs far more than one MiB of memcpy.
    std::uint64_t cpuDeadlineNs = 0;

    std::vector<gpu::PendingUpload> uploads;
};

Renderer::Renderer() = default;

Renderer::~Renderer()
{
    shutdown();
}

bool Renderer::initialize(
    gpu::Device& device,
    SDL_Window* window,
    const RendererConfig& config,
    std::string& error)
{
    shutdown();

    device_ = &device;
    window_ = window;
    config_ = config;
    // M16-01: TAA reprojects through the single-sample depth buffer, so the
    // combination with MSAA is refused rather than silently downgraded. The
    // refusal sits before any target is created so a rejected config leaves no
    // half-initialized renderer behind.
    taaEnabled_ = config.taa;
    if (taaEnabled_ && std::clamp(config.msaa, 1, 8) > 1) {
        error = "TAA requires MSAA 1: the resolve reprojects through the single-sample "
            "depth buffer, so --taa cannot be combined with --msaa 2, 4 or 8.";
        return false;
    }
    exposure_ = config.exposure;
    shadowsEnabled_ = config.shadows || config.shadowDebug ||
        config.shadowMapDebug || config.shadowFrustumDebug;
    shadowMapSize_ = std::clamp(config.shadowMapSize, 256, 4096);
    shadowCascadeCount_ = shadow::sanitizeCascadeCount(config.shadowCascades);
    shadowCascadeLambda_ = shadow::sanitizeLambda(config.shadowCascadeLambda);
    shadowCascadeMaxDistance_ = std::isfinite(config.shadowCascadeMaxDistance)
        ? std::max(config.shadowCascadeMaxDistance, 0.0f)
        : 0.0f;
    shadowCascadeBlend_ = shadow::sanitizeBlend(config.shadowCascadeBlend);
    shadowBias_ = std::max(config.shadowBias, 0.0f);
    shadowNormalOffsetTexels_ = std::max(config.shadowNormalOffsetTexels, 0.0f);
    shadowPcfRadius_ = std::max(config.shadowPcfRadius, 0.0f);
    instancingEnabled_ = config.instancing;
    oitEnabled_ = config.oit;
    transmissionEnabled_ = config.transmission;
    bloomEnabled_ = config.bloom;
    bloomThreshold_ = std::max(config.bloomThreshold, 0.0f);
    bloomIntensity_ = std::max(config.bloomIntensity, 0.0f);
    fxaaEnabled_ = config.fxaa;
    passTimingsEnabled_ = config.passTimings;
    registryEnabled_ = config.registry;
    asset::AssetRegistry::Options registryOptions;
    registryOptions.capacity = static_cast<std::size_t>(std::max(config.registryCapacity, 1));
    registryOptions.gpuBudgetBytes =
        static_cast<std::size_t>(std::max(config.registryGpuMib, 0)) * 1024u * 1024u;
    registry_.setOptions(registryOptions);
    if (registryEnabled_) {
        logInfo("Asset registry: on | capacity %zu, GPU budget %u MiB",
            registryOptions.capacity,
            static_cast<Uint32>(std::max(config.registryGpuMib, 0)));
    }
    logInfo("GPU pass timing: %s",
        gpuPassTimingAvailable()
            ? "available"
            : "unavailable (SDL_GPU has no timestamp query API; interface reserved)");

    // Normals and material replace lighting with values that must not be
    // exposure-scaled, bloomed or resolved through OIT. The bypass is logged as
    // a consequence of --debug-view, not disguised as the --no-* flags.
    if (debugShading(config.debugView)) {
        logInfo("Debug view %s: OIT, Bloom and FXAA bypassed (由 --debug-view 绕过); MSAA stays enabled",
            debugViewName(config.debugView));
        oitEnabled_ = false;
        bloomEnabled_ = false;
        fxaaEnabled_ = false;
        // TAA joins the bypass without changing the frozen log line above: a
        // debug view must show the raw value, never a temporally blended one.
        taaEnabled_ = false;
    } else if (config.debugView != DebugView::None) {
        logInfo("Debug view: %s (startup-only overlay)", debugViewName(config.debugView));
    }

    // The transmission channel replaces whole pixels with a refracted copy of
    // the frame, so the views that bypass shading or display the shadow map keep
    // it out of the frame entirely.
    if (debugShading(config.debugView) || config.shadowMapDebug) {
        transmissionEnabled_ = false;
    }

    const int requestedMsaa = std::clamp(config.msaa, 1, 8);
    int selectedMsaa = 1;
    for (int candidate = requestedMsaa; candidate >= 1; candidate /= 2) {
        if (candidate == 1 || supportsMsaaSampleCount(*device_, candidate, oitEnabled_)) {
            selectedMsaa = candidate;
            break;
        }
    }
    msaaSamples_ = selectedMsaa;
    sampleCount_ = sdlSampleCount(selectedMsaa);
    if (selectedMsaa < requestedMsaa) {
        logWarn("MSAA %dx is not supported for the HDR/depth%s targets; falling back to %dx",
            requestedMsaa,
            oitEnabled_ ? "/OIT weights" : "",
            selectedMsaa);
    }
    if (taaEnabled_) {
        logInfo("TAA: on | 8-phase Halton(2,3) | history RGBA16F | MSAA 1");
    }

    const auto loadStart = std::chrono::steady_clock::now();
    if (config_.asyncLoad) {
        const bool ktx2 = config_.ktx2;
        const bool draco = config_.draco;
        const std::string variant = config_.variant;
        loader_ = std::make_unique<asset::AssetLoader>(
            [ktx2, draco, variant](const std::string& path, int sceneIndex, asset::Scene& scene,
                std::string& error) {
                return asset::loadGltf(path, sceneIndex, scene, error,
                    asset::LoadOptions{ ktx2, draco, variant });
            });
        const std::vector<std::string> paths = requestedPaths();
        const std::string requestLabel = asset::joinSourcePaths(paths);
        if (!requestModelLoad(paths, config_.sceneIndex)) {
            error = "Could not queue '" + requestLabel + "' for background loading.";
            shutdown();
            return false;
        }
        logInfo("Async load queued: %s | budget %u MiB per frame",
            requestLabel.c_str(),
            static_cast<Uint32>(loadBudgetBytes() / (1024u * 1024u)));

        // Everything the scene does not influence is built here, so the frames
        // before the first swap already present the sky and the IBL. The key
        // light has to be named first because the sky is filtered from it.
        prepareLights();
        if (!loadShaders(error) ||
            !createPipelines(error) ||
            !createDefaultTextures(error) ||
            !createSamplers(error) ||
            !initializeMipGenerator(error) ||
            !createShadowResources(error) ||
            !createSkyCubeResources(error) ||
            !createIblResources(error) ||
            !createOitPlaceholders(error) ||
            !createPostResources(error)) {
            shutdown();
            return false;
        }

        int width = 0;
        int height = 0;
        windowPixelSize(width, height);
        if (!ensureTargets(width, height, error)) {
            shutdown();
            return false;
        }

        // The scene-owned categories are still empty here; the swap and the
        // benchmark tail print the populated ledger.
        logResidentMemory();
        logInfo("Renderer initialized: PBR metallic-roughness, shader format %s",
            device_->shaderFormatName());
        return true;
    }

    if (!loadScene(error)) {
        shutdown();
        return false;
    }
    const auto loadEnd = std::chrono::steady_clock::now();
    const double loadMs =
        std::chrono::duration<double, std::milli>(loadEnd - loadStart).count();

    // The synchronous path is the one scene of the process, but it registers like
    // the async one: the same key, the same snapshot before any derived state is
    // written into the working copy, the same entry owning the GPU half.
    const asset::AssetKey key = makeSceneKey(config_.modelPath, config_.sceneIndex);
    displayedKey_ = key;
    displayedId_ = key.valid()
        ? key.id
        : bypassEntryId(++bypassEntrySerial_);
    asset::SceneMetadata metadata;
    double metadataCopyMs = 0.0;
    if (key.valid()) {
        registry_.countMiss();
        const auto snapshotStart = std::chrono::steady_clock::now();
        metadata = asset::makeSceneMetadata(scene_, loadMs);
        metadataCopyMs = elapsedMilliseconds(snapshotStart);
    }

    if (!initializeSkinning(error)) {
        shutdown();
        return false;
    }
    initializeMorph();
    if (!initializeAnimation(error)) {
        shutdown();
        return false;
    }
    initializeLod();
    refreshMorphWeights();
    prepareLights();

    int initialWidth = 0;
    int initialHeight = 0;
    windowPixelSize(initialWidth, initialHeight);
    const float initialAspect =
        initialWidth > 0 && initialHeight > 0
        ? static_cast<float>(initialWidth) / static_cast<float>(initialHeight)
        : 16.0f / 9.0f;
    camera_.frame(scene_.boundsMin, scene_.boundsMax, config_.cameraMode, initialAspect);
    captureDebugFrustum();

    selectVertexVariants();
    selectTransmissionNeed();
    if (!loadShaders(error) ||
        !createPipelines(error) ||
        !uploadGeometry(error) ||
        !createInstanceBuffers(error) ||
        !createLodOverlayBuffers(error) ||
        !createDebugOverlayBuffers(error) ||
        !createSkinPaletteBuffers(error) ||
        !createMorphBuffers(error) ||
        !createDefaultTextures(error) ||
        !createSamplers(error) ||
        !initializeMipGenerator(error) ||
        !createImageTextures(error)) {
        shutdown();
        return false;
    }

    // The entry now names every view this scene samples, so the display handles
    // and the resident ledger can be filled from it before the bindings resolve.
    RetainedScene& entry = retainedFor(displayedId_);
    std::vector<asset::AssetRegistry::ViewRef> views = collectViews(entry);
    installDisplay(displayedId_);

    if (!createMaterialBindings(error) ||
        !createShadowResources(error) ||
        !createSkyCubeResources(error) ||
        !createIblResources(error) ||
        !createOitPlaceholders(error) ||
        !createPostResources(error)) {
        shutdown();
        return false;
    }
    updateShadowMatrix(true);
    if (!uploadShadowDebugLines(error)) {
        shutdown();
        return false;
    }

    int width = 0;
    int height = 0;
    windowPixelSize(width, height);
    if (!ensureTargets(width, height, error)) {
        shutdown();
        return false;
    }

    opaqueDraws_.reserve(scene_.primitives.size());
    transparentDraws_.reserve(scene_.primitives.size());
    transmissionDraws_.reserve(scene_.primitives.size());
    shadowDraws_.reserve(scene_.primitives.size());
    instanceScratch_.reserve(instanceCapacity_);

    retainEntry(key, std::move(metadata), entry, std::move(views));
    retireAfterSwap(displayedId_);

    sceneReady_ = true;
    // A different scene has no relationship to the retained history.
    invalidateTerrainForSceneAdopt();
    invalidateWaterForSceneAdopt();
    particleSim_.clearForAdopt();
    retireAllParticleTextures();
    resetTaaHistory();
    ++worldGeneration_;
    logSceneSummary(loadMs);
    // The synchronous path never released the CPU copies, so building over them is
    // the whole cost retention adds here.
    buildPickGeometry();
    logRegistrySwap(key, false, metadataCopyMs);
    logInfo("Renderer initialized: PBR metallic-roughness, shader format %s",
        device_->shaderFormatName());
    return true;
}

// Printed once the scene is fully described, either by the synchronous load or
// by the frame that adopts an asynchronously uploaded scene.
void Renderer::logSceneSummary(double importMs)
{
    // The counts come from the installed entry, not the working copy: a registry
    // hit has no vertices in `scene_` at all, and its summary has to read the
    // same numbers as the swap that uploaded them.
    logInfo("Scene loaded: %s | %u vertices, %u indices, %zu primitives, %zu materials, %zu images",
        scene_.path.c_str(),
        residentVertexCount_,
        residentIndexCount_,
        scene_.primitives.size(),
        scene_.materials.size(),
        scene_.images.size());
    logInfo("Scene import: %.2f ms, GPU upload %.2f MiB",
        importMs,
        static_cast<double>(uploadedBytes_) / (1024.0 * 1024.0));
    std::size_t shadowCasters = 0;
    std::size_t skinnedPrimitiveCount = 0;
    std::size_t lod0Instances = 0;
    std::uint64_t totalLod0Triangles = 0;
    for (const asset::Primitive& primitive : scene_.primitives) {
        if (!primitive.enabled) {
            continue;
        }
        if (primitive.skin >= 0) {
            ++skinnedPrimitiveCount;
        }
        // Only the level a chain resolves to at LOD0 is an instance at rest;
        // deeper levels exist in the buffers but never draw untagged. The same
        // filter gives the asset census its instance and shadow-instance rows.
        if (primitive.lod >= 0 && primitive.lodLevel != 0) {
            continue;
        }
        ++lod0Instances;
        if (primitive.alphaMode != asset::AlphaMode::Blend) {
            ++shadowCasters;
        }
        // LOD0 upper bound: untagged primitives plus every chain at its root
        // level. Matches the asset census and the `tris X of Y` HUD at a fully
        // visible pose.
        totalLod0Triangles += primitive.indexCount / 3;
    }
    std::size_t totalLodLevels = 0;
    for (const asset::LodChain& chain : scene_.lodChains) {
        totalLodLevels += chain.levels.size();
    }
    logInfo("Scene summary: %zu nodes, %zu primitives, %zu materials, %zu images, %zu samplers, %zu instances, %zu shadow instances, %llu triangles(LOD0), %zu chains, %zu levels",
        scene_.nodes.size(),
        scene_.primitives.size(),
        scene_.materials.size(),
        scene_.images.size(),
        scene_.samplers.size(),
        lod0Instances,
        shadowCasters,
        static_cast<unsigned long long>(totalLod0Triangles),
        scene_.lodChains.size(),
        totalLodLevels);
    logInfo("Directional shadows: %s | %dx%d D32 x %u cascade(s) | lambda %.2f | max distance %.0f | blend %.2f | bias %.5f | normal offset %.1f texels (%.4f world) | PCF %.1f texels | %zu casters",
        shadowsEnabled_ ? "on" : "off",
        shadowMapSize_,
        shadowMapSize_,
        shadowCascadeCount_,
        shadowCascadeLambda_,
        shadowCascadeMaxDistance_,
        shadowCascadeBlend_,
        shadowBias_,
        shadowNormalOffsetTexels_,
        shadowNormalOffsetTexels_ * shadowWorldTexelSize_,
        shadowPcfRadius_,
        shadowCasters);
    logInfo("Instancing: %s | %u instance slots x %u B per frame (%zu primitives)",
        instancingEnabled_ ? "batched" : "off (--no-instancing)",
        instanceCapacity_,
        static_cast<Uint32>(sizeof(shader::SceneDrawVS)),
        scene_.primitives.size());
    logInfo("Skinning: %s | %zu skin(s) | %zu skinned node(s) | %u palette matrices (%.2f MiB/frame) | %zu skinned primitive(s)",
        !skinningEnabled_
            ? "off (--no-skinning)"
            : (skinPaletteMatrixCount_ > 0 ? "GPU LBS" : "none"),
        scene_.skins.size(),
        skinPaletteRanges_.size(),
        skinPaletteMatrixCount_,
        static_cast<double>(skinPaletteMatrixCount_ * sizeof(glm::mat4)) /
            (1024.0 * 1024.0),
        skinnedPrimitiveCount);
    logInfo("Morph: %s | %zu geometry block(s) | %u target(s) | %zu morph draw(s) | %u delta float4 (%.2f MiB) | %u state float4 per frame",
        !morphEnabled_
            ? "off (--no-morph)"
            : (morphDrawCount_ > 0 ? "GPU additive" : "none"),
        scene_.morphs.size(),
        morphTargetTotal_,
        morphDrawCount_,
        morphDeltaFloat4Count_,
        static_cast<double>(morphDeltaFloat4Count_ * sizeof(glm::vec4)) /
            (1024.0 * 1024.0),
        morphStateFloat4Count_);
    logInfo("Transparency: %s",
        oitEnabled_
            ? "OIT | weighted-blended per-fragment accumulation, depth scale follows the framed camera"
            : "object-level far-to-near sort (--no-oit)");
    logForwardPlus();
    logInfo("MSAA: %s | %d samples | HDR RGBA16F + D32 depth%s",
        msaaEnabled() ? "offscreen resolve" : "off (--msaa 1)",
        msaaSamples_,
        oitEnabled_ ? " + OIT accumulation" : "");
    logInfo("Post: bloom %s | threshold %.2f | intensity %.2f | %u half-res pyramid levels | FXAA %s | exposure %.2f",
        bloomEnabled_ ? "on" : "off (--no-bloom)",
        static_cast<double>(bloomThreshold_),
        static_cast<double>(bloomIntensity_),
        kBloomLevelCount,
        fxaaEnabled_ ? "on (sRGB-space luma)" : "off (--no-fxaa)",
        static_cast<double>(exposure_));
    logInfo("LOD: %s | %zu chain(s), %zu level(s) | max level %u%s",
        lodEnabled_ ? "on" : "off (--no-lod)",
        scene_.lodChains.size(),
        lodLevelTotal_,
        lodMaxLevel_,
        scene_.lodChains.empty() ? "" : ", thresholds from MSFT_lod extras");
    if (config_.shadowMapDebug) {
        logInfo("Shadow debug view: shadow map depth ramp (%dx%d, near = warm, far = blue)",
            shadowMapSize_,
            shadowMapSize_);
    } else if (config_.shadowFrustumDebug) {
        logInfo("Shadow debug view: light frustum (yellow) and scene bounds (cyan), %u line vertices",
            overlayLineVertexCount_);
    }
    logResidentMemory();
}

// The fixed-prefix activation line P3's gates grep. Tiles are the offscreen
// target's 16x16 grid, so the number changes with resize exactly like the
// cluster buffers do.
void Renderer::logForwardPlus() const
{
    const std::uint32_t width =
        targetWidth_ > 0 ? static_cast<std::uint32_t>(targetWidth_) : 0u;
    const std::uint32_t height =
        targetHeight_ > 0 ? static_cast<std::uint32_t>(targetHeight_) : 0u;
    logInfo("Forward+: %s (%s) | clustered %zu/%u (%zu dropped) | global %zu/%zu | tiles %ux%u, K=%u",
        forwardPlusActive_ ? "on" : "off",
        forwardPlusReason_,
        clusteredLightCount_,
        cluster::kMaxLights,
        clusterDroppedByRange_ + clusterDroppedByLimit_,
        selectedLightCount_,
        light::kMaxPunctualLights,
        cluster::tileCount(width),
        cluster::tileCount(height),
        cluster::kMaxIndicesPerTile);
}

namespace {

std::size_t mipChainTexels(Uint32 width, Uint32 height, Uint32 levels)
{
    std::size_t texels = 0;
    for (Uint32 level = 0; level < levels; ++level) {
        texels += static_cast<std::size_t>(std::max(1u, width >> level)) *
            std::max(1u, height >> level);
    }
    return texels;
}

}

// The ledger sums what the renderer owns at the moment it is called: scene
// buffers as their upload sizes, textures as size x mip chain, and the
// per-frame targets once per frames-in-flight slot. Swapchain images belong to
// the window and staging/transfer buffers are host-side, so neither is counted.
void Renderer::logResidentMemory() const
{
    constexpr std::size_t kHdrBytes = 8;       // RGBA16F
    constexpr std::size_t kDepthBytes = 4;     // D32
    constexpr std::size_t kOitWeightBytes = 4; // RG16F
    constexpr std::size_t kLdrBytes = 4;       // RGBA8

    const std::size_t geometry = residentGeometryBytes_;
    const std::size_t index = residentIndexBytes_;
    // The four 1x1 defaults (16 B total) fill image slots a scene leaves empty.
    const std::size_t images = residentImageBytes_ + 16;
    const std::size_t instances =
        static_cast<std::size_t>(instanceCapacity_) * sizeof(shader::SceneDrawVS) +
        (static_cast<std::size_t>(frames_[0].groupInstanceCapacity) +
            static_cast<std::size_t>(frames_[1].groupInstanceCapacity)) *
            sizeof(shader::SceneDrawVS);
    const std::size_t palette = frames_[0].skinPaletteBuffer
        ? static_cast<std::size_t>(skinPaletteMatrixCount_) * sizeof(glm::mat4) * kFramesInFlight
        : 0;
    std::size_t morph = frames_[0].morphStateBuffer
        ? static_cast<std::size_t>(morphStateFloat4Count_) * sizeof(glm::vec4) * kFramesInFlight
        : 0;
    if (morphDeltasBuffer_) {
        morph += static_cast<std::size_t>(morphDeltaFloat4Count_) * sizeof(glm::vec4);
    }
    std::size_t overlays = overlayLineBuffer_
        ? static_cast<std::size_t>(overlayLineVertexCount_) * sizeof(OverlayVertex)
        : 0;
    if (frames_[0].lodOverlayBuffer) {
        overlays += static_cast<std::size_t>(kLodOverlayMaxBoxes) * kLodOverlayBoxVertices *
            sizeof(OverlayVertex) * kFramesInFlight;
    }
    overlays += debugOverlayBytes_ * kFramesInFlight;
    // Host line list (M11-05 E5): both slots hold the same generation, so both
    // are counted. An empty list releases the pair and adds nothing, which is
    // why the default path still reports the historical total.
    if (frames_[0].hostLineBuffer) {
        overlays += static_cast<std::size_t>(hostLineBytes_) * kFramesInFlight;
    }
    // Sprite batch (M13-01 E1): both instance slots and the current texture.
    // A default path with no sprite state adds nothing, so the historical total
    // is unchanged.
    if (frames_[0].spriteInstanceBuffer) {
        overlays += static_cast<std::size_t>(spriteInstanceBytes_) * kFramesInFlight;
    }
    if (spriteTexture_) {
        overlays += spriteTextureBytes_;
    }
    if (frames_[0].particleInstanceBuffer) {
        overlays += static_cast<std::size_t>(particleInstanceBytes_) * kFramesInFlight;
    }
    for (const auto& entry : particleTextures_) {
        overlays += entry.second.bytes;
    }
    const std::size_t shadowMap = shadowMap_
        ? static_cast<std::size_t>(shadowMapSize_) * shadowMapSize_ *
            shadowCascadeCount_ * kDepthBytes
        : 0;
    if (skyBakeJob_) {
        overlays += skyBakeJob_->target.residentBytes(kHdrBytes);
    }
    if (waterGridVertexBuffer_) {
        overlays += waterGridBytes_;
    }
    const bool runtimeEnv = sky_.mode == SkyMode::Runtime;
    const std::uint32_t envSkySize = runtimeEnv ? activeEnv_.skyCubeSize : kSkyCubeSize;
    const std::uint32_t envSkyMips = runtimeEnv ? activeEnv_.skyCubeMips : kSkyCubeMipLevels;
    const std::uint32_t envIrradianceSize =
        runtimeEnv ? activeEnv_.irradianceSize : kIrradianceCubeSize;
    const std::uint32_t envPrefilterSize = runtimeEnv ? activeEnv_.prefilterSize : kPrefilterSize;
    const std::uint32_t envPrefilterMips =
        runtimeEnv ? activeEnv_.prefilterMips : kPrefilterMipLevels;
    const std::size_t sky = skyCubeEnabled_
        ? mipChainTexels(envSkySize, envSkySize, envSkyMips) *
            kCubeFaceCount * kHdrBytes
        : 0;
    // The 1x1 fallbacks are what actually sits on the device when IBL is off.
    const std::size_t ibl = iblEnabled_
        ? static_cast<std::size_t>(envIrradianceSize) * envIrradianceSize *
                kCubeFaceCount * kHdrBytes
            + mipChainTexels(envPrefilterSize, envPrefilterSize, envPrefilterMips) *
                kCubeFaceCount * kHdrBytes
            + static_cast<std::size_t>(kBrdfLutSize) * kBrdfLutSize * 4
        : kCubeFaceCount * kHdrBytes * 2 + 4;

    const std::uint32_t width = static_cast<std::uint32_t>(std::max(0, targetWidth_));
    const std::uint32_t height = static_cast<std::uint32_t>(std::max(0, targetHeight_));
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    std::size_t post = bloomPlaceholder_ ? kHdrBytes : 0;
    if (frames_[0].bloomMips[0]) {
        for (Uint32 level = 0; level < kBloomLevelCount; ++level) {
            post += static_cast<std::size_t>(bloom::levelSize(width, level)) *
                bloom::levelSize(height, level) * kHdrBytes * kFramesInFlight;
        }
    }
    if (frames_[0].ldrColor) {
        post += pixels * kLdrBytes * kFramesInFlight;
    }

    std::size_t targets = 0;
    if (frames_[0].hdrColor) {
        const std::size_t samples =
            static_cast<std::size_t>(msaaEnabled() ? msaaSamples_ : 1);
        std::size_t slotBytes = pixels * kHdrBytes;
        if (frames_[0].msaaColor) {
            slotBytes += pixels * kHdrBytes * samples;
        }
        if (frames_[0].depth) {
            slotBytes += pixels * kDepthBytes * samples;
        }
        if (frames_[0].oitAccum) {
            slotBytes += pixels * kHdrBytes + pixels * kOitWeightBytes;
        }
        if (frames_[0].msaaOitAccum) {
            slotBytes += (pixels * kHdrBytes + pixels * kOitWeightBytes) * samples;
        }
        // M16-01: two ping-pong RGBA16F resolves per slot, both resident.
        if (frames_[0].taaColor[0]) {
            slotBytes += pixels * kHdrBytes * 2u;
        }
        if (frames_[0].particleColor) {
            slotBytes += pixels * kHdrBytes;
        }
        if (frames_[0].particleDepth) {
            slotBytes += pixels * kDepthBytes;
        }
        if (frames_[0].waterColorCopy) {
            slotBytes += pixels * (kHdrBytes + kDepthBytes);
        }
        targets += slotBytes * kFramesInFlight;
    }
    if (oitPlaceholderAccum_) {
        targets += kHdrBytes;
    }
    if (oitPlaceholderWeights_) {
        targets += kOitWeightBytes;
    }
    if (screenshotTarget_) {
        targets += static_cast<std::size_t>(screenshotWidth_) * screenshotHeight_ * kLdrBytes;
    }

    // The per-slot cluster set follows the target size, so it is reported next
    // to the targets instead of being folded into them; an inactive family owns
    // no buffers and contributes zero.
    std::size_t clusters = 0;
    if (frames_[0].clusterLightsBuffer) {
        const std::size_t tileTotal =
            static_cast<std::size_t>(clusterTilesX_) * clusterTilesY_;
        clusters =
            (static_cast<std::size_t>(cluster::kMaxLights) * sizeof(cluster::Light) +
                sizeof(cluster::Params) + tileTotal * sizeof(std::uint32_t) +
                tileTotal * cluster::kMaxIndicesPerTile * sizeof(std::uint32_t)) *
            kFramesInFlight;
    }

    const std::size_t total = geometry + index + images + instances + palette + morph +
        overlays + shadowMap + sky + ibl + post + targets + clusters;
    const std::size_t terrain = terrain_ ? terrain_->residentBytes : 0;
    const auto mib = [](std::size_t bytes) {
        return static_cast<double>(bytes) / (1024.0 * 1024.0);
    };
    if (terrain) {
        logInfo(
            "Resident GPU memory: %.2f MiB (geometry %.2f, index %.2f, images+mips %.2f, "
            "instances %.2f, palette %.2f, morph %.2f, overlays %.2f, shadow map %.2f, "
            "sky %.2f, IBL %.2f, post %.2f, targets x%zu %.2f, clusters %.2f, terrain %.2f)",
            mib(total + terrain),
            mib(geometry),
            mib(index),
            mib(images),
            mib(instances),
            mib(palette),
            mib(morph),
            mib(overlays),
            mib(shadowMap),
            mib(sky),
            mib(ibl),
            mib(post),
            kFramesInFlight,
            mib(targets),
            mib(clusters),
            mib(terrain));
    } else {
        logInfo(
            "Resident GPU memory: %.2f MiB (geometry %.2f, index %.2f, images+mips %.2f, "
            "instances %.2f, palette %.2f, morph %.2f, overlays %.2f, shadow map %.2f, "
            "sky %.2f, IBL %.2f, post %.2f, targets x%zu %.2f, clusters %.2f)",
            mib(total),
            mib(geometry),
            mib(index),
            mib(images),
            mib(instances),
            mib(palette),
            mib(morph),
            mib(overlays),
            mib(shadowMap),
            mib(sky),
            mib(ibl),
            mib(post),
            kFramesInFlight,
            mib(targets),
            mib(clusters));
    }
}

void Renderer::shutdown()
{
    logPassTimings();
    logRegistryStats();

    // Joining the worker comes first: it never touches the device, and a
    // running decode cannot be interrupted, so this waits out at most one
    // import instead of leaving a thread that can still call the importer.
    loader_.reset();
    // An unmounted package may still back a queued or committed world source.
    // No importer can access the extracted files after the worker has joined.
    for (const auto& directory : packDirectories_) {
        removePackDirectory(directory);
    }
    packDirectories_.clear();
    packs_.clear();
    nextPackId_ = 1;

    if (device_) {
        std::string ignored;
        waitForAllFences(ignored);
        SDL_WaitForGPUIdle(device_->handle());
        discardPendingSlot();
    } else {
        pending_.reset();
    }

    releaseTerrain();
    releaseWaterResources();
    retiredTargets_.clear();
    // The viewports' colour/depth pairs are released here, after the idle wait
    // above, so the device ledger reaches zero with the frame targets.
    viewports_.clear();
    for (FrameResources& frame : frames_) {
        frame.hdrColor.reset();
        frame.sceneColorCopy.reset();
        frame.msaaColor.reset();
        frame.depth.reset();
        frame.oitAccum.reset();
        frame.oitWeights.reset();
        frame.msaaOitAccum.reset();
        frame.msaaOitWeights.reset();
        for (gpu::Texture& bloomMip : frame.bloomMips) {
            bloomMip.reset();
        }
        frame.ldrColor.reset();
        // M16-01: the ping-pong history pair belongs to the slot and has to go
        // with the rest of its targets, or the device ledger exits non-zero.
        frame.taaColor[0].reset();
        frame.taaColor[1].reset();
        frame.motionTarget.reset();
        frame.hzbTexture.reset();
        frame.motionDrawBuffer.reset();
        frame.motionDrawTransfer.reset();
        frame.motionDrawCapacity = 0;
        frame.prevSkinPaletteBuffer.reset();
        frame.prevMorphStateBuffer.reset();
        frame.particleColor.reset();
        frame.particleDepth.reset();
        frame.particleLayerValid = false;
        frame.fence.reset();
        frame.instanceTransfer.reset();
        frame.groupInstanceBuffer.reset();
        frame.groupInstanceTransfer.reset();
        frame.groupInstanceCapacity = 0;
        frame.skinPaletteBuffer.reset();
        frame.skinPaletteTransfer.reset();
        frame.morphStateBuffer.reset();
        frame.morphStateTransfer.reset();
        frame.lodOverlayBuffer.reset();
        frame.lodOverlayTransfer.reset();
        frame.debugOverlayBuffer.reset();
        frame.debugOverlayTransfer.reset();
        frame.clusterLightsBuffer.reset();
        frame.clusterLightsTransfer.reset();
        frame.clusterParamsBuffer.reset();
        frame.clusterParamsTransfer.reset();
        frame.clusterCountsBuffer.reset();
        frame.clusterIndicesBuffer.reset();
        frame.aoRawBuffer.reset();
        frame.aoBuffer.reset();
        frame.aoGbuffer.reset();
        frame.aoDepth.reset();
    }
    frameSlot_ = 0;

    materialBindings_.clear();
    imageTextures_.clear();
    // The retained entries own the scene's device objects, so they are given back
    // here rather than one swap at a time. Borrows first, then the entries that
    // own the buffers, then the cache that owns the textures: with the fences
    // already waited this is the last point anything can still hold.
    vertexBuffer_ = nullptr;
    indexBuffer_ = nullptr;
    morphDeltasBuffer_ = nullptr;
    retained_.clear();
    viewCache_.clear();
    // The metadata and the reference counts describe the handles above, so they
    // go with them: a re-initialized renderer must not believe an old entry is
    // still resident.
    registry_ = asset::AssetRegistry{ registry_.options() };
    samplerRemap_.clear();
    samplerEntries_.clear();
    defaultFlatNormalLinear_.reset();
    defaultWhiteLinear_.reset();
    defaultBlackSrgb_.reset();
    defaultWhiteSrgb_.reset();

    screenshotTarget_.reset();
    shadowMap_.reset();
    shadowSampler_.reset();
    postSampler_.reset();
    taaDepthSampler_.reset();
    hzbBuildPipeline_.reset();
    hzbCullPipeline_.reset();
    hzbSampler_.reset();
    hzbBoxBuffer_.reset();
    hzbCommandBuffer_.reset();
    hzbBoxTransfer_.reset();
    hzbCommandTransfer_.reset();
    hzbBoxes_.clear();
    hzbCpuKeyValid_ = false;
    hzbCpuStableFrames_ = 0u;
    hzbCpuFramesSinceReadback_ = 0u;
    clearCpuOcclusionResults();
    hzbCpuStaleFrames_ = 0u;
    hzbCpuMissedGroups_ = 0u;
    hzbCpuAppliedFrames_ = 0u;
    hzbCpuReadbacks_ = 0u;
    hzbCpuLogFrames_ = 0u;
    oitPlaceholderWeights_.reset();
    oitPlaceholderAccum_.reset();
    bloomPlaceholder_.reset();
    releaseIblResources();
    releaseSkyCube();
    mipGenerator_ = MipGenerator{};

    tonemapScreenshotPipeline_.reset();
    tonemapSwapchainPipeline_.reset();
    shadowMapDebugScreenshotPipeline_.reset();
    shadowMapDebugSwapchainPipeline_.reset();
    fxaaScreenshotPipeline_.reset();
    fxaaSwapchainPipeline_.reset();
    bloomUpsamplePipeline_.reset();
    bloomDownsamplePipeline_.reset();
    bloomPrefilterPipeline_.reset();
    overlayLinePipeline_.reset();
    hostLineDepthPipeline_.reset();
    spritePipeline_.reset();
    spriteSampler_.reset();
    vegetationPipeline_.reset();
    vegetationVertexShader_.reset();
    vegetationFragmentShader_.reset();
    vegetationSampler_.reset();
    vegetationVertexBuffer_.reset();
    vegetationIndexBuffer_.reset();
    vegetationAtlas_.reset();
    vegetationAux_.reset();
    vegetationDraws_.clear();
    particleAlphaPipeline_.reset();
    particleAdditivePipeline_.reset();
    particleDepthSampler_.reset();
    particleSampler_.reset();
    particleFragmentShader_.reset();
    particleVertexShader_.reset();
    releaseParticleInstanceBuffers();
    retireAllParticleTextures();
    retiredParticleTextures_.clear();
    particleInstanceScratch_.clear();
    particleBatches_.clear();
    particleTargetsNeeded_ = false;
    particleClock_ = 0.0;
    particleSim_ = particle::System{};
    fog_ = FogParams{};
    weather_ = WeatherParams{};
    skyPipeline_.reset();
    pipelineCache_.clear();
    scenePipelines_.fill(nullptr);
    shadowPipelines_.fill(nullptr);
    prepassPipelines_.fill(nullptr);
    clusterBuildPipeline_.reset();
    aoComputePipeline_.reset();
    aoBlurComputePipeline_.reset();

    brdfLutFragmentShader_.reset();
    brdfLutVertexShader_.reset();
    fxaaFragmentShader_.reset();
    fxaaVertexShader_.reset();
    taaFragmentShader_.reset();
    taaVertexShader_.reset();
    taaPipeline_.reset();
    motionFragmentShader_.reset();
    for (gpu::Shader& shader : motionVertexShaders_) {
        shader.reset();
    }
    motionPipelines_.fill(nullptr);
    motionError_.clear();
    bloomUpsampleFragmentShader_.reset();
    bloomUpsampleVertexShader_.reset();
    bloomDownsampleFragmentShader_.reset();
    bloomDownsampleVertexShader_.reset();
    bloomPrefilterFragmentShader_.reset();
    bloomPrefilterVertexShader_.reset();
    iblFilterFragmentShader_.reset();
    iblFilterVertexShader_.reset();
    skyCubeFragmentShader_.reset();
    skyCubeVertexShader_.reset();
    overlayLineFragmentShader_.reset();
    overlayLineVertexShader_.reset();
    spriteFragmentShader_.reset();
    spriteVertexShader_.reset();
    shadowMapDebugFragmentShader_.reset();
    shadowMapDebugVertexShader_.reset();
    tonemapFragmentShader_.reset();
    tonemapVertexShader_.reset();
    skyFragmentShader_.reset();
    skyVertexShader_.reset();
    shadowFragmentShader_.reset();
    sceneFragmentShader_.reset();
    oitFragmentShader_.reset();
    transmissionFragmentShader_.reset();
    sceneFpFragmentShader_.reset();
    oitFpFragmentShader_.reset();
    transmissionFpFragmentShader_.reset();
    sceneAoFragmentShader_.reset();
    oitAoFragmentShader_.reset();
    transmissionAoFragmentShader_.reset();
    sceneFpAoFragmentShader_.reset();
    oitFpAoFragmentShader_.reset();
    transmissionFpAoFragmentShader_.reset();
    prepassFragmentShader_.reset();
    for (gpu::Shader& shader : sceneVertexShaders_) {
        shader.reset();
    }
    for (gpu::Shader& shader : shadowVertexShaders_) {
        shader.reset();
    }
    for (gpu::Shader& shader : sceneTierFragmentShaders_) {
        shader.reset();
    }

    overlayLineBuffer_.reset();
    overlayLineVertexCount_ = 0;
    // The host line list is session state, not scene state, but it owns device
    // bytes just the same, so a session coming down releases the copy and the
    // pair together. Restarting the generation at 1 against the slots' 0 is
    // what makes the first draw after a re-initialize upload again.
    hostLines_.clear();
    hostLineGeneration_ = 1;
    releaseHostLineBuffers();
    // Sprite host state goes with the session; the two textures the ledger may
    // still hold are released through their own owners.
    spriteInstances_.clear();
    spriteScratch_.clear();
    spriteTexture_.reset();
    retiredSpriteTextures_.clear();
    spriteTexturePath_.clear();
    spriteTextureGeneration_ = 1;
    spriteTextureAppliedGeneration_ = 1;
    spriteTextureBytes_ = 0;
    releaseSpriteInstanceBuffers();
    releaseParticleInstanceBuffers();
    frameSubmits_ = 0;
    opaqueDraws_.clear();
    transparentDraws_.clear();
    transmissionDraws_.clear();
    shadowDraws_.clear();
    for (std::vector<DrawItem>& draws : shadowCascadeDraws_) {
        draws.clear();
    }
    for (std::vector<InstanceBatch>& batches : shadowCascadeBatches_) {
        batches.clear();
    }
    opaqueBatches_.clear();
    transparentBatches_.clear();
    transmissionBatches_.clear();
    shadowBatches_.clear();
    for (std::vector<DrawItem>& draws : shadowCascadeDraws_) {
        draws.clear();
    }
    for (std::vector<InstanceBatch>& batches : shadowCascadeBatches_) {
        batches.clear();
    }
    instanceScratch_.clear();
    sceneInstances_.buffer.reset();
    sceneInstances_.shadow.clear();
    groupBufferBase_ = 0;
    groupHighWater_ = 0;
    groupFreeBlocks_.clear();
    lastStaticInstanceUploadBytes_ = 0;
    lastStaticInstanceUploadRanges_ = 0;
    lastGroupInstanceUploadBytes_ = 0;
    lastGroupInstanceUploadRanges_ = 0;
    instanceCapacity_ = 0;
    lodOverlayScratch_.clear();
    lodOverlayBoxes_.clear();
    lodOverlayVertexCount_ = 0;
    drawListCacheValid_ = false;
    drawListCacheWasHit_ = false;
    ++drawListVersion_;
    skinningEnabled_ = true;
    skinPaletteRanges_.clear();
    primitivePaletteOffsets_.clear();
    skinPaletteScratch_.clear();
    skinPaletteMatrixCount_ = 0;
    morphEnabled_ = true;
    neededVariants_ = variantBit(VertexVariant::Static);
    morphBlockRanges_.clear();
    morphDeltaScratch_.clear();
    morphStateScratch_.clear();
    morphDeltaBases_.clear();
    morphDeltaFloat4Count_ = 0;
    morphStateFloat4Count_ = 0;
    morphDrawCount_ = 0;
    morphTargetTotal_ = 0;
    scene_ = {};
    primitiveLoadMaterial_.clear();
    pickGeometry_.clear();
    pickGeometryBytes_ = 0;
    worldGeneration_ = 0;
    worldSources_.clear();
    loadRequest_.reset();
    nextWorldSourceId_ = 0;
    nextTerrainId_ = 1;
    modelName_.clear();
    config_ = {};
    exposure_ = 1.0f;
    uploadedBytes_ = 0;
    residentGeometryBytes_ = 0;
    residentIndexBytes_ = 0;
    residentImageBytes_ = 0;
    residentVertexCount_ = 0;
    residentIndexCount_ = 0;
    displayedKey_ = asset::AssetKey{};
    displayedId_.clear();
    registryClock_ = 0;
    bypassViewSerial_ = 0;
    bypassEntrySerial_ = 0;
    targetWidth_ = 0;
    targetHeight_ = 0;
    screenshotWidth_ = 0;
    screenshotHeight_ = 0;
    clusterLightSourceIndices_.clear();
    nonKeyCandidateCount_ = 0;
    clusterableCandidateCount_ = 0;
    clusteredLightCount_ = 0;
    clusterDroppedByRange_ = 0;
    clusterDroppedByLimit_ = 0;
    forwardPlusActive_ = false;
    forwardPlusReason_ = "no imported lights";
    clusterTilesX_ = 0;
    clusterTilesY_ = 0;
    clusterScratch_.clear();
    shadowViewProjection_ = glm::mat4(1.0f);
    shadowWorldTexelSize_ = 1.0f;
    shadowMapSize_ = 2048;
    shadowCascadeCount_ = 1;
    shadowCascadeMode_ = false;
    shadowCascades_.fill(shadow::Cascade{});
    shadowCascadeEmpty_.fill(true);
    shadowsEnabled_ = true;
    shadowBias_ = 0.0015f;
    shadowNormalOffsetTexels_ = 2.0f;
    shadowPcfRadius_ = 1.0f;
    instancingEnabled_ = true;
    oitEnabled_ = true;
    transmissionEnabled_ = true;
    transmissionNeeded_ = false;
    bloomEnabled_ = true;
    bloomThreshold_ = 1.0f;
    bloomIntensity_ = 0.10f;
    fxaaEnabled_ = true;
    lastDrawCalls_ = 0;
    lastShadowDrawCalls_ = 0;
    lastInstances_ = 0;
    lastShadowInstances_ = 0;
    lastBatches_ = 0;
    lastCulledPrimitives_ = 0;
    lastVisiblePrimitives_ = 0;
    lastFrameSkipped_ = false;
    lastLodCulledPrimitives_ = 0;
    lastTrianglesDrawn_ = 0;
    lastTrianglesAtLod0_ = 0;
    lodChoiceLevels_.fill(0u);
    lodChoice_.clear();
    lodChainLevel0_.clear();
    lodSpheres_.clear();
    lodLevelTotal_ = 0;
    animationIndex_ = -1;
    animationName_.clear();
    animationTime_ = 0.0f;
    animationDuration_ = 0.0f;
    sceneReady_ = false;
    loadFailed_ = false;
    cameraUserAdjusted_ = false;
    passTimingsEnabled_ = false;
    passTimingFrameActive_ = false;
    for (PassTimingSeries& series : passTimings_) {
        series.count = 0;
        series.cursor = 0;
    }
    frameCpuTimingCount_ = 0;
    frameCpuTimingCursor_ = 0;
    window_ = nullptr;
    device_ = nullptr;
}

void Renderer::recordPassTiming(PassTimingId id, double milliseconds)
{
    if (!passTimingActive()) {
        return;
    }
    PassTimingSeries& series = passTimings_[id];
    series.samples[series.cursor] = milliseconds;
    series.cursor = (series.cursor + 1) % kPassTimingCapacity;
    series.count = std::min(series.count + 1, kPassTimingCapacity);
}

void Renderer::recordFrameCpuTiming(double milliseconds)
{
    if (!passTimingsEnabled_) {
        return;
    }
    frameCpuTimings_[frameCpuTimingCursor_] = milliseconds;
    frameCpuTimingCursor_ = (frameCpuTimingCursor_ + 1) % kPassTimingCapacity;
    frameCpuTimingCount_ = std::min(frameCpuTimingCount_ + 1, kPassTimingCapacity);
}

void Renderer::logPassTimings() const
{
    if (!passTimingsEnabled_ || frameCpuTimingCount_ == 0) {
        return;
    }

    struct Stats
    {
        double mean = 0.0;
        double median = 0.0;
        double max = 0.0;
    };
    const auto summarize = [](const double* samples, std::size_t count, std::size_t cursor) {
        Stats stats;
        if (count == 0) {
            return stats;
        }
        std::vector<double> ordered;
        ordered.reserve(count);
        if (count < kPassTimingCapacity) {
            ordered.assign(samples, samples + count);
        } else {
            // Once the ring wraps, the cursor is the oldest sample.
            ordered.insert(ordered.end(), samples + cursor, samples + kPassTimingCapacity);
            ordered.insert(ordered.end(), samples, samples + cursor);
        }
        double sum = 0.0;
        for (double value : ordered) {
            sum += value;
        }
        std::sort(ordered.begin(), ordered.end());
        stats.mean = sum / static_cast<double>(count);
        stats.median = ordered[count / 2];
        stats.max = ordered.back();
        return stats;
    };

    logInfo("Pass timings: %zu frame(s) sampled (ring %zu)",
        frameCpuTimingCount_,
        kPassTimingCapacity);
    for (const PassTimingSeries& series : passTimings_) {
        const Stats stats = summarize(series.samples.data(), series.count, series.cursor);
        logInfo("Pass timing %s: mean %.3f median %.3f max %.3f ms (%zu sample(s))",
            series.name,
            stats.mean,
            stats.median,
            stats.max,
            series.count);
    }
    const Stats frame =
        summarize(frameCpuTimings_.data(), frameCpuTimingCount_, frameCpuTimingCursor_);
    logInfo("Pass timing frame CPU: mean %.3f median %.3f max %.3f ms (%zu sample(s))",
        frame.mean,
        frame.median,
        frame.max,
        frameCpuTimingCount_);
}

bool Renderer::loadScene(std::string& error)
{
    if (config_.modelPath.empty()) {
        error = "No glTF model was specified.";
        return false;
    }

    if (!asset::loadGltf(config_.modelPath, config_.sceneIndex, scene_, error,
            asset::LoadOptions{ config_.ktx2, config_.draco, config_.variant })) {
        error = "Could not load '" + config_.modelPath + "': " + error;
        return false;
    }

    const std::size_t separator = scene_.path.find_last_of("/\\");
    modelName_ = separator == std::string::npos
        ? scene_.path
        : scene_.path.substr(separator + 1);
    resetWorldSources(std::vector<std::string>{ config_.modelPath });
    syncPrimitiveMaterialBaseline();
    return true;
}

void Renderer::resetPoseToBind()
{
    animationPose_.world.assign(scene_.nodes.size(), glm::mat4(1.0f));
    for (std::size_t index = 0; index < scene_.nodes.size(); ++index) {
        animationPose_.world[index] = scene_.nodes[index].worldTransform;
    }
}

void Renderer::recomputeSceneBounds()
{
    bool any = false;
    for (const asset::Primitive& primitive : scene_.primitives) {
        if (!primitive.enabled) {
            continue;
        }
        if (!any) {
            scene_.boundsMin = primitive.boundsMin;
            scene_.boundsMax = primitive.boundsMax;
            any = true;
        } else {
            scene_.boundsMin = glm::min(scene_.boundsMin, primitive.boundsMin);
            scene_.boundsMax = glm::max(scene_.boundsMax, primitive.boundsMax);
        }
    }
    if (!any) {
        // Every primitive was tombstoned by a structural edit: the scene has no
        // geometry left to fit a camera or a shadow box to.
        scene_.boundsMin = glm::vec3(0.0f);
        scene_.boundsMax = glm::vec3(0.0f);
    }
}

void Renderer::initializeLod()
{
    lodEnabled_ = config_.lod;
    lodMaxLevel_ = static_cast<std::uint32_t>(
        std::clamp(config_.lodMaxLevel, 0, static_cast<int>(lod::kMaxLevels) - 1));

    lodChoice_.assign(scene_.lodChains.size(), 0);
    lodChainLevel0_.assign(scene_.lodChains.size(), {});
    lodSpheres_.assign(scene_.lodChains.size(), lod::Sphere{});
    lodLevelTotal_ = 0;
    for (const asset::LodChain& chain : scene_.lodChains) {
        lodLevelTotal_ += chain.levels.size();
    }
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        if (primitive.lod < 0 || primitive.lodLevel != 0 ||
            static_cast<std::size_t>(primitive.lod) >= lodChainLevel0_.size()) {
            continue;
        }
        lodChainLevel0_[static_cast<std::size_t>(primitive.lod)].push_back(
            static_cast<std::uint32_t>(index));
    }

    lastLodCulledPrimitives_ = 0;
    lastTrianglesDrawn_ = 0;
    lastTrianglesAtLod0_ = 0;
    lodChoiceLevels_.fill(0u);
    lodOverlayScratch_.clear();
    lodOverlayBoxes_.clear();
    lodOverlayVertexCount_ = 0;
}

void Renderer::updateLodChoices(const glm::vec3& cameraPosition)
{
    const float tanHalfAngle = lod::tanHalfFovY();
    for (std::size_t chain = 0; chain < scene_.lodChains.size(); ++chain) {
        const asset::LodChain& source = scene_.lodChains[chain];
        const std::vector<std::uint32_t>& level0 = lodChainLevel0_[chain];

        lod::Sphere sphere;
        if (!level0.empty()) {
            glm::vec3 boundsMin(std::numeric_limits<float>::max());
            glm::vec3 boundsMax(-std::numeric_limits<float>::max());
            for (const std::uint32_t index : level0) {
                const asset::Primitive& primitive = scene_.primitives[index];
                boundsMin = glm::min(boundsMin, primitive.boundsMin);
                boundsMax = glm::max(boundsMax, primitive.boundsMax);
            }
            sphere = lod::sphereFromBounds(boundsMin, boundsMax);
        }
        lodSpheres_[chain] = sphere;

        // --no-lod pins every chain to its first level and never drops one, which
        // is what makes the flag byte-identical to an asset without MSFT_lod.
        if (!lodEnabled_ || level0.empty() || source.levels.empty()) {
            lodChoice_[chain] = 0;
            continue;
        }

        // selectLevel walks a contiguous bound per level, while LodLevel also
        // carries its draw cost. Copied out here, the stride cannot leak into the
        // comparison.
        const std::uint32_t levelCount = static_cast<std::uint32_t>(
            std::min<std::size_t>(source.levels.size(), lod::kMaxLevels));
        float thresholds[lod::kMaxLevels]{};
        for (std::uint32_t level = 0; level < levelCount; ++level) {
            thresholds[level] = source.levels[level].coverage;
        }

        const float coverage =
            lod::screenCoverage(sphere, cameraPosition, tanHalfAngle);
        lodChoice_[chain] = static_cast<std::int8_t>(lod::selectLevel(
            coverage,
            thresholds,
            levelCount,
            lodMaxLevel_));
    }
    buildLodOverlay();
}

void Renderer::buildLodOverlay()
{
    lodOverlayScratch_.clear();
    lodOverlayVertexCount_ = 0;
    if (!config_.lodDebug || lodChoice_.empty()) {
        return;
    }

    lodOverlayBoxes_.assign(lodChoice_.size(), LodOverlayBox{});
    for (std::size_t chain = 0; chain < lodOverlayBoxes_.size(); ++chain) {
        lodOverlayBoxes_[chain].level = lodChoice_[chain];
    }

    // One pass over the primitives: whatever the current choice draws joins its
    // chain's union, so a box is exactly the geometry of this frame. A culled
    // chain keeps its level-0 union, the set the coverage was measured from.
    for (const asset::Primitive& primitive : scene_.primitives) {
        if (primitive.lod < 0 ||
            static_cast<std::size_t>(primitive.lod) >= lodOverlayBoxes_.size()) {
            continue;
        }
        LodOverlayBox& box = lodOverlayBoxes_[static_cast<std::size_t>(primitive.lod)];
        const int wanted = box.level < 0 ? 0 : box.level;
        if (static_cast<int>(primitive.lodLevel) != wanted) {
            continue;
        }
        if (!box.valid) {
            box.boundsMin = primitive.boundsMin;
            box.boundsMax = primitive.boundsMax;
            box.valid = true;
        } else {
            box.boundsMin = glm::min(box.boundsMin, primitive.boundsMin);
            box.boundsMax = glm::max(box.boundsMax, primitive.boundsMax);
        }
    }

    constexpr int edges[12][2] = {
        { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 },
        { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 },
        { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },
    };
    // Over 1.0 because the lines land in the HDR buffer before tonemap, the same
    // reason the shadow overlay pushes its channels up.
    const glm::vec4 levelColors[lod::kMaxLevels] = {
        glm::vec4(0.15f, 1.5f, 0.3f, 0.85f),
        glm::vec4(1.5f, 1.35f, 0.15f, 0.85f),
        glm::vec4(0.2f, 1.2f, 1.8f, 0.85f),
        glm::vec4(1.5f, 0.35f, 1.4f, 0.85f),
    };
    const glm::vec4 culledColor(0.7f, 0.08f, 0.06f, 0.8f);

    std::size_t emitted = 0;
    for (const LodOverlayBox& box : lodOverlayBoxes_) {
        if (!box.valid || emitted >= kLodOverlayMaxBoxes) {
            continue;
        }
        ++emitted;
        const std::size_t colorIndex =
            box.level < 0 ? lod::kMaxLevels
            : static_cast<std::size_t>(box.level) < lod::kMaxLevels
                ? static_cast<std::size_t>(box.level)
                : lod::kMaxLevels - 1;
        const glm::vec4 color =
            colorIndex == lod::kMaxLevels ? culledColor : levelColors[colorIndex];
        for (const auto& edge : edges) {
            for (const int corner : edge) {
                const glm::vec3 position(
                    (corner & 1) ? box.boundsMax.x : box.boundsMin.x,
                    (corner & 2) ? box.boundsMax.y : box.boundsMin.y,
                    (corner & 4) ? box.boundsMax.z : box.boundsMin.z);
                lodOverlayScratch_.push_back(
                    OverlayVertex{ glm::vec4(position, 1.0f), color });
            }
        }
    }

    lodOverlayVertexCount_ = static_cast<std::uint32_t>(lodOverlayScratch_.size());

    if (config_.lodDebug && emitted < lodOverlayBoxes_.size() &&
        !lodOverlayTruncationLogged_) {
        logInfo("LOD overlay: %zu chain box(es) exceed the %u-box cap; drawing %zu, truncating %zu",
            lodOverlayBoxes_.size(),
            kLodOverlayMaxBoxes,
            emitted,
            lodOverlayBoxes_.size() - emitted);
        lodOverlayTruncationLogged_ = true;
    }
}

void Renderer::buildProbeDrawList(const glm::mat4& viewProjection)
{
    // The probe changes the view without presenting, so it has to refresh the
    // one matrix the frame path would have derived from the same scene bounds.
    updateShadowMatrix(false);
    buildDrawList(viewProjection);
}

bool Renderer::initializeSkinning(std::string& error)
{
    (void)error;
    skinningEnabled_ = config_.skinning;
    skinPaletteRanges_.clear();
    primitivePaletteOffsets_.assign(scene_.primitives.size(), kNoSkinPalette);
    skinPaletteScratch_.clear();
    skinPaletteMatrixCount_ = 0;
    skinPaletteFreeBlocks_.clear();
    skinPaletteChangedMark_.clear();
    skinPaletteDirty_ = {};
    lastSkinPaletteUploadBytes_ = 0;
    resetPoseToBind();

    if (!skinningEnabled_) {
        std::size_t affected = 0;
        for (asset::Primitive& primitive : scene_.primitives) {
            if (primitive.skin < 0) {
                continue;
            }
            ++affected;
            glm::vec3 boundsMin;
            glm::vec3 boundsMax;
            if (transformedBounds(
                    primitive.worldTransform,
                    primitive.localBoundsMin,
                    primitive.localBoundsMax,
                    boundsMin,
                    boundsMax)) {
                primitive.boundsMin = boundsMin;
                primitive.boundsMax = boundsMax;
            }
        }
        if (affected > 0) {
            recomputeSceneBounds();
            logInfo("Skinning: off (--no-skinning) | %zu skinned primitive(s) rendered through node transforms",
                affected);
        }
        return true;
    }

    if (scene_.skins.empty()) {
        return true;
    }

    const auto fallbackToStatic = [](asset::Primitive& primitive, const char* reason) {
        logWarn("primitive on node[%d] cannot be skinned (%s); rendering the node-transformed bind pose.",
            primitive.node,
            reason);
        primitive.skin = -1;
        primitive.jointBoundsMin.clear();
        primitive.jointBoundsMax.clear();
        glm::vec3 boundsMin;
        glm::vec3 boundsMax;
        if (transformedBounds(
                primitive.worldTransform,
                primitive.localBoundsMin,
                primitive.localBoundsMax,
                boundsMin,
                boundsMax)) {
            primitive.boundsMin = boundsMin;
            primitive.boundsMax = boundsMax;
        } else {
            primitive.boundsMin = primitive.localBoundsMin;
            primitive.boundsMax = primitive.localBoundsMax;
        }
    };

    std::unordered_map<int, std::uint32_t> rangeIndexByNode;
    std::size_t fallbackCount = 0;
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        asset::Primitive& primitive = scene_.primitives[index];
        if (primitive.skin < 0) {
            continue;
        }
        if (primitive.node < 0 ||
            static_cast<std::size_t>(primitive.skin) >= scene_.skins.size()) {
            fallbackToStatic(primitive, "the primitive has no valid skin or mesh node");
            ++fallbackCount;
            continue;
        }

        auto found = rangeIndexByNode.find(primitive.node);
        if (found == rangeIndexByNode.end()) {
            const asset::Skin& skin =
                scene_.skins[static_cast<std::size_t>(primitive.skin)];
            const std::size_t matrixCount = skin.joints.size();
            if (!skin.valid || matrixCount == 0 ||
                skinPaletteMatrixCount_ + matrixCount > asset::kMaxPaletteMatrices) {
                fallbackToStatic(
                    primitive,
                    !skin.valid
                        ? "the skin definition is invalid"
                        : (matrixCount == 0
                            ? "the skin has no joints"
                            : "the global palette matrix limit would be exceeded"));
                ++fallbackCount;
                continue;
            }

            SkinPaletteRange range;
            range.node = primitive.node;
            range.skin = primitive.skin;
            range.offset = skinPaletteMatrixCount_;
            range.matrixCount = static_cast<std::uint32_t>(matrixCount);
            skinPaletteMatrixCount_ += static_cast<std::uint32_t>(matrixCount);
            rangeIndexByNode.emplace(primitive.node, static_cast<std::uint32_t>(skinPaletteRanges_.size()));
            skinPaletteRanges_.push_back(range);
            found = rangeIndexByNode.find(primitive.node);
        }
        primitivePaletteOffsets_[index] = skinPaletteRanges_[found->second].offset;
    }

    if (skinPaletteMatrixCount_ > 0) {
        // NaN sentinel: the first refresh must see every range as changed so
        // the bounds pass and the upload both run for it.
        glm::mat4 sentinel = glm::mat4(0.0f);
        sentinel[0][0] = std::numeric_limits<float>::quiet_NaN();
        skinPaletteScratch_.assign(skinPaletteMatrixCount_, sentinel);
        refreshSkinPalettes();
    }
    recomputeSceneBounds();

    if (!skinPaletteRanges_.empty() || fallbackCount > 0) {
        logInfo("Skinning: %zu skinned node(s), %u palette matrix/matrices, %zu renderer fallback(s).",
            skinPaletteRanges_.size(),
            skinPaletteMatrixCount_,
            fallbackCount);
    }
    return true;
}

bool Renderer::computeRangePalette(
    const SkinPaletteRange& range, std::vector<glm::mat4>& palette) const
{
    if (range.skin < 0 ||
        static_cast<std::size_t>(range.skin) >= scene_.skins.size()) {
        return false;
    }
    const asset::Skin& skin = scene_.skins[static_cast<std::size_t>(range.skin)];
    // A duplicated skeleton carries its own joint nodes; the imported prototype
    // leaves `joints` empty and reads the skin's table.
    const std::vector<int>& joints = range.joints.empty() ? skin.joints : range.joints;
    if (!skin.valid || joints.size() != skin.inverseBindMatrices.size() ||
        joints.size() > asset::kMaxSkinJoints) {
        return false;
    }
    palette.resize(joints.size());
    for (std::size_t joint = 0; joint < joints.size(); ++joint) {
        const int node = joints[joint];
        if (node < 0 ||
            static_cast<std::size_t>(node) >= animationPose_.world.size()) {
            return false;
        }
        palette[joint] = animationPose_.world[static_cast<std::size_t>(node)] *
            skin.inverseBindMatrices[joint];
    }
    return true;
}

void Renderer::markAllSkinPaletteDirty()
{
    const std::uint32_t size = static_cast<std::uint32_t>(skinPaletteScratch_.size());
    for (SkinPaletteDirty& dirty : skinPaletteDirty_) {
        dirty.setAll(size);
    }
}

void Renderer::releaseSkinPaletteRange(const SkinPaletteRange& range)
{
    if (range.matrixCount == 0) {
        return;
    }
    skinPaletteFreeBlocks_.emplace_back(range.offset, range.matrixCount);
    // The freed block is poisoned so the next owner is always seen as changed.
    glm::mat4 sentinel = glm::mat4(0.0f);
    sentinel[0][0] = std::numeric_limits<float>::quiet_NaN();
    if (range.offset + range.matrixCount <= skinPaletteScratch_.size()) {
        std::fill(
            skinPaletteScratch_.begin() + range.offset,
            skinPaletteScratch_.begin() + range.offset + range.matrixCount,
            sentinel);
    }
    // Coalesce an adjacent pair: duplicates of one prototype allocate and
    // release in step, so the blocks merge back to the prototype's own size.
    for (std::size_t left = 0; left < skinPaletteFreeBlocks_.size(); ++left) {
        for (std::size_t right = left + 1; right < skinPaletteFreeBlocks_.size(); ++right) {
            const std::uint32_t leftEnd = skinPaletteFreeBlocks_[left].first +
                skinPaletteFreeBlocks_[left].second;
            const std::uint32_t rightEnd = skinPaletteFreeBlocks_[right].first +
                skinPaletteFreeBlocks_[right].second;
            if (leftEnd == skinPaletteFreeBlocks_[right].first ||
                rightEnd == skinPaletteFreeBlocks_[left].first) {
                const std::uint32_t begin = std::min(
                    skinPaletteFreeBlocks_[left].first,
                    skinPaletteFreeBlocks_[right].first);
                skinPaletteFreeBlocks_[left] = { begin,
                    skinPaletteFreeBlocks_[left].second + skinPaletteFreeBlocks_[right].second };
                skinPaletteFreeBlocks_.erase(
                    skinPaletteFreeBlocks_.begin() + static_cast<std::ptrdiff_t>(right));
                left = static_cast<std::size_t>(-1);
                break;
            }
        }
    }
}

bool Renderer::growSkinPaletteStorage(std::uint32_t matrixCount, std::string& error)
{
    if (matrixCount <= skinPaletteMatrixCount_) {
        return true;
    }
    const std::size_t perMatrix = sizeof(glm::mat4);
    std::size_t oldBytes =
        frames_.size() * static_cast<std::size_t>(skinPaletteMatrixCount_) * perMatrix;
    if (frames_[0].prevSkinPaletteBuffer) {
        oldBytes += frames_.size() * static_cast<std::size_t>(skinPaletteMatrixCount_) * perMatrix;
    }
    uploadedBytes_ = uploadedBytes_ >= oldBytes ? uploadedBytes_ - oldBytes : 0;

    glm::mat4 sentinel = glm::mat4(0.0f);
    sentinel[0][0] = std::numeric_limits<float>::quiet_NaN();
    skinPaletteScratch_.resize(matrixCount, sentinel);
    skinPaletteMatrixCount_ = matrixCount;
    prevSkinPaletteScratch_.resize(matrixCount, glm::mat4(1.0f));
    if (!createSkinPaletteBuffers(error)) {
        return false;
    }
    markAllSkinPaletteDirty();
    return true;
}

void Renderer::refreshSkinPalettes()
{
    if (!skinningEnabled_ || skinPaletteScratch_.empty()) {
        return;
    }
    skinPaletteChangedMark_.assign(skinPaletteScratch_.size(), 0);

    std::vector<glm::mat4> palette;
    for (const SkinPaletteRange& range : skinPaletteRanges_) {
        if (range.offset + range.matrixCount > skinPaletteScratch_.size()) {
            continue;
        }
        if (!computeRangePalette(range, palette) || palette.size() != range.matrixCount) {
            continue;
        }
        const glm::mat4* current = skinPaletteScratch_.data() + range.offset;
        // M25-02: only a palette that actually moved is copied and uploaded.
        if (std::memcmp(
                current,
                palette.data(),
                palette.size() * sizeof(glm::mat4)) == 0) {
            continue;
        }
        std::copy(palette.begin(), palette.end(), skinPaletteScratch_.begin() + range.offset);
        skinPaletteChangedMark_[range.offset] = 1;
        for (SkinPaletteDirty& dirty : skinPaletteDirty_) {
            dirty.include(range.offset, range.offset + range.matrixCount);
        }
    }

    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        asset::Primitive& primitive = scene_.primitives[index];
        if (primitive.skin < 0 || index >= primitivePaletteOffsets_.size()) {
            continue;
        }
        const std::uint32_t offset = primitivePaletteOffsets_[index];
        if (offset == kNoSkinPalette || offset >= skinPaletteChangedMark_.size() ||
            skinPaletteChangedMark_[offset] == 0) {
            continue;
        }
        const std::size_t matrixCount =
            scene_.skins[static_cast<std::size_t>(primitive.skin)].joints.size();
        glm::vec3 boundsMin;
        glm::vec3 boundsMax;
        if (asset::computeSkinnedBounds(
                primitive,
                skinPaletteScratch_.data() + offset,
                matrixCount,
                boundsMin,
                boundsMax)) {
            primitive.boundsMin = boundsMin;
            primitive.boundsMax = boundsMax;
        }
    }
}

void Renderer::initializeMorph(bool deltasAlreadyOnDevice)
{
    morphEnabled_ = config_.morph;
    morphBlockRanges_.assign(scene_.primitives.size(), MorphBlockRange{});
    morphDeltaScratch_.clear();
    morphStateScratch_.clear();
    morphDeltaBases_.clear();
    morphDeltaFloat4Count_ = 0;
    morphStateFloat4Count_ = 0;
    morphDrawCount_ = 0;
    morphTargetTotal_ = 0;

    if (!morphEnabled_) {
        std::size_t affected = 0;
        for (const asset::Primitive& primitive : scene_.primitives) {
            if (primitive.morph >= 0) {
                ++affected;
            }
        }
        if (affected > 0) {
            logInfo("Morph: off (--no-morph) | %zu morphed primitive(s) drawn as base geometry",
                affected);
        }
        return;
    }

    if (scene_.morphs.empty()) {
        return;
    }

    // The delta buffer is the geometries concatenated in asset order, so each
    // block can address it with a float4 base plus its own (vertex, target)
    // index. The import already caps the total at kMaxMorphDeltaFloat4s.
    morphDeltaBases_.assign(scene_.morphs.size(), 0);
    for (std::size_t index = 0; index < scene_.morphs.size(); ++index) {
        const asset::MorphGeometry& geometry = scene_.morphs[index];
        morphDeltaBases_[index] = static_cast<std::uint32_t>(morphDeltaFloat4Count_);
        // The count comes from the geometry header, not the array: a registry hit
        // installs a snapshot whose deltas were already given back.
        morphDeltaFloat4Count_ += static_cast<std::uint32_t>(geometry.deltaCount());
        if (deltasAlreadyOnDevice) {
            // The amortised upload streamed these blocks from the imported
            // geometry already; keeping a CPU copy would only double it.
            continue;
        }
        morphDeltaScratch_.insert(
            morphDeltaScratch_.end(),
            geometry.deltas.begin(),
            geometry.deltas.end());
    }

    // One state block per morph primitive: a header word then the weights.
    // Sharing a geometry across nodes is fine because weights live per node.
    std::size_t skipped = 0;
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        if (primitive.morph < 0) {
            continue;
        }
        if (static_cast<std::size_t>(primitive.morph) >= scene_.morphs.size()) {
            ++skipped;
            continue;
        }
        const asset::MorphGeometry& geometry =
            scene_.morphs[static_cast<std::size_t>(primitive.morph)];
        if (geometry.targetCount == 0 || geometry.deltaCount() == 0 ||
            primitive.node < 0 ||
            static_cast<std::size_t>(primitive.node) >= scene_.nodeMorphWeights.size()) {
            ++skipped;
            continue;
        }
        const asset::MorphWeightRange& range =
            scene_.nodeMorphWeights[static_cast<std::size_t>(primitive.node)];
        // A node slice covers every primitive of its mesh, so this primitive's
        // own window has to sit inside both the slice and the flat defaults.
        const std::uint64_t windowEnd =
            static_cast<std::uint64_t>(primitive.morphWeightBase) +
            primitive.morphWeightCount;
        if (!range.valid() || windowEnd > range.count ||
            range.offset + windowEnd > scene_.morphWeightDefaults.size() ||
            geometry.targetCount > primitive.morphWeightCount) {
            ++skipped;
            continue;
        }

        MorphBlockRange block;
        block.stateOffset = morphStateFloat4Count_;
        block.targetCount = geometry.targetCount;
        block.weightCount = primitive.morphWeightCount;
        block.weightBase = range.offset + primitive.morphWeightBase;

        // The shader reads the header with asuint(), so the words are stored as
        // the float bit patterns of the integers, not as converted values.
        morphStateScratch_.push_back(float4FromBits(
            morphDeltaBases_[static_cast<std::size_t>(primitive.morph)],
            geometry.vertexBase,
            geometry.targetCount |
                (static_cast<std::uint32_t>(geometry.layout) << 16u),
            0u));
        const std::uint32_t weightWords = (block.targetCount + 3u) / 4u;
        for (std::uint32_t word = 0; word < weightWords; ++word) {
            morphStateScratch_.push_back(glm::vec4(0.0f));
        }

        morphStateFloat4Count_ += 1u + weightWords;
        morphBlockRanges_[index] = block;
        ++morphDrawCount_;
        morphTargetTotal_ += block.targetCount;
    }

    if (skipped > 0) {
        logWarn("%zu morph primitive(s) reference unusable delta blocks; drawn as base geometry.",
            skipped);
    }
    refreshMorphWeights();
}

void Renderer::refreshMorphWeights()
{
    if (!morphEnabled_ || morphStateScratch_.empty()) {
        return;
    }

    // Animation samples land in animationPose_.weights; without a clip the
    // asset defaults describe the same vector.
    const std::vector<float>& source = animationPose_.weights.empty()
        ? scene_.morphWeightDefaults
        : animationPose_.weights;

    std::vector<float> normalized;
    for (std::size_t index = 0; index < morphBlockRanges_.size(); ++index) {
        const MorphBlockRange& block = morphBlockRanges_[index];
        if (block.stateOffset == kNoMorphBlock) {
            continue;
        }

        // Weights are normalized over the primitive's declared slice, which is
        // at least as long as the stored target count the shader indexes.
        normalized.assign(block.weightCount, 0.0f);
        const std::size_t available = block.weightBase < source.size()
            ? std::min<std::size_t>(
                block.weightCount,
                source.size() - block.weightBase)
            : 0;
        if (available > 0) {
            asset::normalizeMorphWeights(
                source.data() + block.weightBase,
                available,
                normalized.data());
        }

        glm::vec4 words(0.0f);
        for (std::uint32_t target = 0; target < block.targetCount; ++target) {
            words[target & 3u] = normalized[target];
            if ((target & 3u) == 3u || target + 1u == block.targetCount) {
                morphStateScratch_[block.stateOffset + 1u + (target >> 2u)] = words;
                words = glm::vec4(0.0f);
            }
        }
    }
}

bool Renderer::primitiveMorphed(std::size_t primitiveIndex) const
{
    return morphEnabled_ &&
        primitiveIndex < morphBlockRanges_.size() &&
        morphBlockRanges_[primitiveIndex].stateOffset != kNoMorphBlock;
}

Renderer::VertexVariant Renderer::primitiveVariant(std::size_t primitiveIndex) const
{
    return variantFor(
        skinningEnabled_ && scene_.primitives[primitiveIndex].skin >= 0,
        primitiveMorphed(primitiveIndex));
}

void Renderer::selectVertexVariants()
{
    neededVariants_ = variantBit(VertexVariant::Static);
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        neededVariants_ |= variantBit(primitiveVariant(index));
    }
}

void Renderer::selectTransmissionNeed()
{
    transmissionNeeded_ = false;
    if (!transmissionEnabled_) {
        return;
    }
    for (const asset::Material& material : scene_.materials) {
        if (materialTransmissive(material) || materialDiffuseTransmissive(material)) {
            transmissionNeeded_ = true;
            return;
        }
    }
}

bool Renderer::initializeAnimation(std::string& error)
{
    animationIndex_ = -1;
    animationName_.clear();
    animationTime_ = 0.0f;
    animationDuration_ = 0.0f;
    animationSpeed_ = std::clamp(config_.animationSpeed, 0.0f, 10.0f);
    animationPaused_ = config_.animationPaused;
    animationLoop_ = config_.animationLoop;
    animationPose_ = asset::AnimationPose{};
    // v1.2：重合并/重装载会重编号节点索引——逐实体槽按索引寻址，换代即作废
    //（宿主在装载后按新表重新绑定）。
    animationSlots_.clear();
    // M24 / M25: clip layer tables, event registrations and instance groups
    // address node indices and are cleared on every successful scene adopt.
    animationLayers_.clear();
    instanceGroups_.clear();
    resetInstanceGroupAllocator();
    // M25-02: duplicated-skeleton node maps address the adopted scene's node
    // indices and die with it.
    duplicateNodeMaps_.clear();
    duplicateOwners_.clear();
    // v1.5：运行期姿态层同样按索引寻址，换代即作废（装载尾从导入姿态重建，
    // 编辑层无从谈起——编辑器在装载后自行重启 Play 才有新层）。
    runtimeOverrides_.clear();
    runtimePoseActive_ = false;
    resetPoseToBind();
    primitiveWindingSigns_.clear();
    windingChangeWarned_ = false;
    singularNormalWarned_ = false;
    collapsedLightWarned_ = false;
    nonFiniteBoundsWarned_ = false;

    if (scene_.animations.empty()) {
        if (!config_.animationSelection.empty()) {
            error = "The model has no animations; cannot select '" +
                config_.animationSelection + "'.";
            return false;
        }
        return true;
    }
    if (!config_.animation) {
        if (!config_.animationSelection.empty()) {
            error = "--animation cannot be combined with --no-animation.";
            return false;
        }
        logInfo("Animation: %zu clip(s) imported; disabled by --no-animation.",
            scene_.animations.size());
        return true;
    }

    int selected = -1;
    if (!config_.animationSelection.empty()) {
        for (std::size_t index = 0; index < scene_.animations.size(); ++index) {
            if (scene_.animations[index].name == config_.animationSelection) {
                selected = static_cast<int>(index);
                break;
            }
        }
        if (selected < 0) {
            bool numeric = !config_.animationSelection.empty();
            std::size_t value = 0;
            for (const char character : config_.animationSelection) {
                if (character < '0' || character > '9') {
                    numeric = false;
                    break;
                }
                value = std::min<std::size_t>(
                    value * 10 + static_cast<std::size_t>(character - '0'),
                    1'000'000);
            }
            if (numeric && value < scene_.animations.size()) {
                selected = static_cast<int>(value);
            }
        }
        if (selected < 0) {
            std::string available;
            for (std::size_t index = 0; index < scene_.animations.size(); ++index) {
                if (!available.empty()) {
                    available += ", ";
                }
                available += "'" + scene_.animations[index].name + "' (" +
                    std::to_string(index) + ")";
            }
            error = "Animation clip '" + config_.animationSelection +
                "' was not found. Available clips: " + available + ".";
            return false;
        }
    } else {
        selected = 0;
    }

    animationIndex_ = selected;
    const asset::Animation& clip = scene_.animations[static_cast<std::size_t>(selected)];
    animationName_ = clip.name;
    animationDuration_ = clip.duration;
    animationTime_ = asset::wrapAnimationTime(
        config_.animationTime,
        animationDuration_,
        animationLoop_);

    std::vector<float> sampleTimes;
    sampleTimes.push_back(0.0f);
    sampleTimes.push_back(animationTime_);
    for (const asset::AnimationChannel& channel : clip.channels) {
        const std::vector<float>& times = channel.sampler.times;
        for (std::size_t index = 0; index < times.size(); ++index) {
            sampleTimes.push_back(times[index]);
            if (index + 1 < times.size()) {
                sampleTimes.push_back((times[index] + times[index + 1]) * 0.5f);
            }
        }
    }
    std::sort(sampleTimes.begin(), sampleTimes.end());
    sampleTimes.erase(
        std::unique(sampleTimes.begin(), sampleTimes.end()),
        sampleTimes.end());
    constexpr std::size_t kMaxAnimationSamples = 256;
    if (sampleTimes.size() > kMaxAnimationSamples) {
        std::vector<float> reduced;
        reduced.reserve(kMaxAnimationSamples);
        for (std::size_t index = 0; index < kMaxAnimationSamples; ++index) {
            const double position = static_cast<double>(index) *
                static_cast<double>(sampleTimes.size() - 1) /
                static_cast<double>(kMaxAnimationSamples - 1);
            reduced.push_back(
                sampleTimes[static_cast<std::size_t>(std::llround(position))]);
        }
        sampleTimes = std::move(reduced);
    }

    glm::vec3 unionMin = scene_.boundsMin;
    glm::vec3 unionMax = scene_.boundsMax;
    std::vector<std::vector<glm::mat4>> posePalettes(scene_.skins.size());
    std::vector<std::uint8_t> posePaletteReady(scene_.skins.size(), 0);
    for (const float time : sampleTimes) {
        asset::evaluateAnimationPose(scene_, clip, time, animationPose_);
        std::fill(posePaletteReady.begin(), posePaletteReady.end(), 0);
        for (const asset::Primitive& primitive : scene_.primitives) {
            glm::vec3 primitiveMin;
            glm::vec3 primitiveMax;
            bool haveBounds = false;
            if (skinningEnabled_ && primitive.skin >= 0) {
                const std::size_t skinIndex = static_cast<std::size_t>(primitive.skin);
                if (skinIndex < posePalettes.size()) {
                    if (!posePaletteReady[skinIndex]) {
                        posePaletteReady[skinIndex] = 1;
                        if (!asset::computeSkinPalette(
                                scene_,
                                animationPose_.world,
                                primitive.skin,
                                posePalettes[skinIndex])) {
                            posePalettes[skinIndex].clear();
                        }
                    }
                    haveBounds = !posePalettes[skinIndex].empty() &&
                        asset::computeSkinnedBounds(
                            primitive,
                            posePalettes[skinIndex],
                            primitiveMin,
                            primitiveMax);
                }
            }
            if (!haveBounds) {
                if (primitive.node < 0 ||
                    static_cast<std::size_t>(primitive.node) >= animationPose_.world.size()) {
                    continue;
                }
                if (!transformedBounds(
                        animationPose_.world[static_cast<std::size_t>(primitive.node)],
                        primitive.localBoundsMin,
                        primitive.localBoundsMax,
                        primitiveMin,
                        primitiveMax)) {
                    continue;
                }
            }
            unionMin = glm::min(unionMin, primitiveMin);
            unionMax = glm::max(unionMax, primitiveMax);
        }
    }
    scene_.boundsMin = unionMin;
    scene_.boundsMax = unionMax;

    primitiveWindingSigns_.resize(scene_.primitives.size());
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        if (skinningEnabled_ && scene_.primitives[index].skin >= 0) {
            primitiveWindingSigns_[index] = 1;
            continue;
        }
        const float determinant = glm::determinant(
            glm::mat3(scene_.primitives[index].worldTransform));
        primitiveWindingSigns_[index] = determinant < 0.0f
            ? static_cast<std::int8_t>(-1)
            : static_cast<std::int8_t>(determinant > 0.0f ? 1 : 0);
    }

    applyAnimationTime(animationTime_);

    logInfo("Animation: '%s' (clip %d) | %.3f s | %zu channel(s) | speed %.2fx | loop %s",
        animationName_.c_str(),
        animationIndex_,
        animationDuration_,
        clip.channels.size(),
        animationSpeed_,
        animationLoop_ ? "on" : "off");
    logInfo("Animation playback: %s at %.3f s | framed bounds [%.2f %.2f %.2f]..[%.2f %.2f %.2f]",
        animationPaused_ || animationSpeed_ <= 0.0f ? "paused" : "playing",
        animationTime_,
        scene_.boundsMin.x,
        scene_.boundsMin.y,
        scene_.boundsMin.z,
        scene_.boundsMax.x,
        scene_.boundsMax.y,
        scene_.boundsMax.z);
    return true;
}

void Renderer::applyMixerPose(float globalTime, bool editedPose)
{
    // v1.6 editedPose: the edited baseline folds with the frozen clip times
    // (editedSlotTimes_/editedAnimationTime_) and without the runtime
    // overrides; the simulated pose folds exactly as before.
    // 层表：全局 clip 一层（跳过被槽子树独占的节点），逐槽一层（各自子树 +
    // 各自时钟）。无槽时与单 clip 评估逐位一致。
    const std::size_t nodeCount = scene_.nodes.size();
    // M25-02: one children index for the whole evaluation. A crowd of N
    // skeletons would otherwise walk the node table N times per frame.
    std::vector<std::uint32_t> childStart(nodeCount + 1u, 0u);
    for (const asset::SceneNode& node : scene_.nodes) {
        if (node.inScene && node.parent >= 0 &&
            static_cast<std::size_t>(node.parent) < nodeCount) {
            ++childStart[static_cast<std::size_t>(node.parent) + 1u];
        }
    }
    for (std::size_t index = 1; index <= nodeCount; ++index) {
        childStart[index] += childStart[index - 1u];
    }
    std::vector<std::uint32_t> childIndex(childStart[nodeCount]);
    std::vector<std::uint32_t> childCursor(
        childStart.begin(), childStart.begin() + static_cast<std::ptrdiff_t>(nodeCount));
    for (std::size_t index = 0; index < nodeCount; ++index) {
        const asset::SceneNode& node = scene_.nodes[index];
        if (!node.inScene || node.parent < 0 ||
            static_cast<std::size_t>(node.parent) >= nodeCount) {
            continue;
        }
        const std::size_t parent = static_cast<std::size_t>(node.parent);
        childIndex[childCursor[parent]++] = static_cast<std::uint32_t>(index);
    }
    std::vector<std::size_t> subtree;
    const auto collect = [&](std::size_t root) {
        subtree.clear();
        if (root >= nodeCount || !scene_.nodes[root].inScene) {
            return;
        }
        subtree.push_back(root);
        for (std::size_t cursor = 0; cursor < subtree.size(); ++cursor) {
            const std::size_t node = subtree[cursor];
            for (std::uint32_t child = childStart[node]; child < childStart[node + 1u]; ++child) {
                subtree.push_back(childIndex[child]);
            }
        }
    };

    std::vector<asset::AnimationLayer> layers;
    std::vector<char> coveredMask(nodeCount, 0);
    bool anyCovered = false;
    const auto markCovered = [&](std::size_t root) {
        collect(root);
        for (const std::size_t member : subtree) {
            coveredMask[member] = 1;
            anyCovered = true;
        }
    };
    for (const AnimationSlot& slot : animationSlots_) {
        if (slot.node >= scene_.nodes.size() || !scene_.nodes[slot.node].inScene
            || slot.clip >= scene_.animations.size()) {
            continue;
        }
        markCovered(slot.node);
    }
    // M24: an entity with a clip-layer table owns its subtree exclusively; the
    // global clip and legacy slot must not write channels into it.
    for (const auto& entry : animationLayers_.entities()) {
        const std::size_t entity = entry.first;
        if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
            continue;
        }
        markCovered(entity);
    }
    if (animationIndex_ >= 0) {
        asset::AnimationLayer global;
        global.animation = &scene_.animations[static_cast<std::size_t>(animationIndex_)];
        global.time = editedPose ? editedAnimationTime_ : globalTime;
        if (anyCovered) {
            std::vector<int> remaining;
            remaining.reserve(nodeCount);
            for (std::size_t index = 0; index < nodeCount; ++index) {
                if (coveredMask[index] == 0) {
                    remaining.push_back(static_cast<int>(index));
                }
            }
            global.nodes = std::move(remaining);
        }
        layers.push_back(std::move(global));
    }
    std::size_t slotIndex = 0;
    for (const AnimationSlot& slot : animationSlots_) {
        const float layerTime = editedPose && slotIndex < editedSlotTimes_.size()
            ? editedSlotTimes_[slotIndex] : slot.time;
        ++slotIndex;
        if (animationLayers_.hasLayers(static_cast<std::uint32_t>(slot.node))) {
            continue;
        }
        if (slot.node >= scene_.nodes.size() || !scene_.nodes[slot.node].inScene
            || slot.clip >= scene_.animations.size()) {
            continue;
        }
        collect(slot.node);
        std::vector<int> nodes;
        nodes.reserve(subtree.size());
        for (const std::size_t member : subtree) {
            nodes.push_back(static_cast<int>(member));
        }
        asset::AnimationLayer layer;
        layer.animation = &scene_.animations[slot.clip];
        layer.time = layerTime;
        layer.nodes = std::move(nodes);
        layer.nodeRemap = duplicateNodeMapFor(slot.node);
        layers.push_back(std::move(layer));
    }
    // M24 weighted / additive layer table. Layers are returned with base
    // layers before additive ones by collectLayers().
    std::vector<animation::Layer> activeLayers;
    for (const auto& entry : animationLayers_.entities()) {
        const std::size_t entity = entry.first;
        if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
            continue;
        }
        animationLayers_.collectLayers(static_cast<std::uint32_t>(entity),
            activeLayers);
        if (activeLayers.empty()) {
            continue;
        }
        collect(entity);
        std::vector<int> nodes;
        nodes.reserve(subtree.size());
        for (const std::size_t member : subtree) {
            nodes.push_back(static_cast<int>(member));
        }
        const std::unordered_map<int, int>* nodeRemap = duplicateNodeMapFor(entity);
        for (const animation::Layer& layer : activeLayers) {
            if (!layer.active || layer.clip >= scene_.animations.size()) {
                continue;
            }
            asset::AnimationLayer evaluated;
            evaluated.animation = &scene_.animations[layer.clip];
            evaluated.time = layer.time;
            evaluated.nodes = nodes;
            evaluated.weight = layer.weight;
            evaluated.additive = layer.additive();
            evaluated.nodeRemap = nodeRemap;
            layers.push_back(std::move(evaluated));
        }
    }
    if (layers.empty()) {
        if (editedPose)
            asset::evaluateScenePose(scene_, animationPose_);
        else
            asset::evaluateScenePose(scene_, animationPose_, runtimeOverrides_);
        return;
    }
    if (editedPose)
        asset::evaluateLayeredPose(scene_, layers.data(), layers.size(), animationPose_);
    else
        asset::evaluateLayeredPose(scene_, layers.data(), layers.size(), animationPose_,
            runtimeOverrides_);
}

void Renderer::applyAnimationTime(float time)
{
    if (animationIndex_ < 0 && animationSlots_.empty()) {
        return;
    }
    applyMixerPose(time);
    applyPoseDerivedState(true);
}

void Renderer::applyPoseDerivedState(bool refitShadow)
{
    // Only a pose that actually moves a primitive invalidates the cached draw
    // list: skinned primitives are skipped below, so an animation that only
    // drives joints keeps every bound, transform and payload untouched.
    bool poseMoved = false;
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        asset::Primitive& primitive = scene_.primitives[index];
        if (!primitive.enabled) {
            continue;
        }
        if (skinningEnabled_ && primitive.skin >= 0) {
            // The skinned path ignores the mesh node transform and rebuilds
            // its bounds from the palette below.
            continue;
        }
        if (primitive.node < 0 ||
            static_cast<std::size_t>(primitive.node) >= animationPose_.world.size()) {
            continue;
        }
        const glm::mat4& world =
            animationPose_.world[static_cast<std::size_t>(primitive.node)];
        const glm::mat3 linear(world);
        const float determinant = glm::determinant(linear);
        const int sign = determinant < 0.0f ? -1 : (determinant > 0.0f ? 1 : 0);
        if (index < primitiveWindingSigns_.size() &&
            primitiveWindingSigns_[index] != 0 &&
            sign != 0 &&
            sign != primitiveWindingSigns_[index] &&
            !windingChangeWarned_) {
            logWarn("Node animation flips a primitive's determinant sign; baked winding stays in the default pose orientation (known limitation).");
            windingChangeWarned_ = true;
        }

        glm::mat4 normalTransform;
        if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-8f) {
            normalTransform = glm::mat4(1.0f);
            if (!singularNormalWarned_) {
                logWarn("Node animation collapses a primitive transform; its normal matrix falls back to identity.");
                singularNormalWarned_ = true;
            }
        } else {
            normalTransform = glm::mat4(
                glm::mat3(glm::transpose(glm::inverse(linear))));
        }
        if (std::memcmp(&primitive.worldTransform, &world, sizeof(glm::mat4)) != 0 ||
            std::memcmp(&primitive.normalTransform, &normalTransform, sizeof(glm::mat4)) != 0) {
            primitive.worldTransform = world;
            primitive.normalTransform = normalTransform;
            poseMoved = true;
        }

        glm::vec3 worldMin;
        glm::vec3 worldMax;
        if (transformedBounds(
                world,
                primitive.localBoundsMin,
                primitive.localBoundsMax,
                worldMin,
                worldMax)) {
            if (std::memcmp(&primitive.boundsMin, &worldMin, sizeof(glm::vec3)) != 0 ||
                std::memcmp(&primitive.boundsMax, &worldMax, sizeof(glm::vec3)) != 0) {
                primitive.boundsMin = worldMin;
                primitive.boundsMax = worldMax;
                poseMoved = true;
            }
        } else if (!nonFiniteBoundsWarned_) {
            logWarn("Node animation produced non-finite primitive bounds; keeping the previous bounds.");
            nonFiniteBoundsWarned_ = true;
        }
    }
    if (poseMoved) {
        ++drawListVersion_;
    }

    refreshSkinPalettes();
    refreshMorphWeights();

    for (std::size_t lightIndex = 0; lightIndex < scene_.lights.size(); ++lightIndex) {
        asset::PunctualLight& light = scene_.lights[lightIndex];
        if (light.node < 0 ||
            static_cast<std::size_t>(light.node) >= animationPose_.world.size()) {
            continue;
        }
        // A runtime light attached to a node a structural edit removed goes
        // dark; the imported key light is scene-level and keeps its last pose.
        if (lightIndex >= importedLightCount_ &&
            !scene_.nodes[static_cast<std::size_t>(light.node)].inScene) {
            continue;
        }
        const glm::mat4& world =
            animationPose_.world[static_cast<std::size_t>(light.node)];
        const glm::vec3 position(world[3]);
        glm::vec3 axis(world[2]);
        const float axisLength = glm::length(axis);
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z) || !std::isfinite(axisLength) ||
            axisLength < 1.0e-8f) {
            if (!collapsedLightWarned_) {
                logWarn("Node animation collapses a light transform; keeping its previous position and direction.");
                collapsedLightWarned_ = true;
            }
            continue;
        }
        light.position = position;
        light.direction = -axis / axisLength;
    }

    refreshSelectedLights(refitShadow);
}

void Renderer::refreshSelectedLights(bool refitShadow)
{
    if (!config_.gltfLights) {
        return;
    }

    if (keyLightSourceIndex_ < scene_.lights.size()) {
        const glm::vec3 direction = scene_.lights[keyLightSourceIndex_].direction;
        const float lengthSquared = glm::dot(direction, direction);
        if (std::isfinite(lengthSquared) && lengthSquared > 1.0e-12f) {
            const glm::vec3 normalized = direction / std::sqrt(lengthSquared);
            // M26: the runtime sun owns the key direction; glTF pose writes stay
            // stored and take effect again when mode 0 restores the key light.
            if (sky_.mode == SkyMode::Legacy &&
                glm::dot(normalized, keyLightDirection_) < 1.0f - 1.0e-6f) {
                keyLightDirection_ = normalized;
                if (refitShadow && shadowsEnabled_) {
                    updateShadowMatrix(false);
                }
            }
        }
    }

    for (std::size_t index = 0; index < selectedLightIndices_.size(); ++index) {
        const std::size_t sourceIndex = selectedLightIndices_[index];
        if (sourceIndex >= scene_.lights.size()) {
            continue;
        }
        const asset::PunctualLight& source = scene_.lights[sourceIndex];
        shader::SceneLightPS& target = lightsPS_.lights[index];
        target.positionRange = glm::vec4(source.position, source.range);
        const float type = source.type == asset::LightType::Directional
            ? 0.0f
            : (source.type == asset::LightType::Point ? 1.0f : 2.0f);
        target.directionType = glm::vec4(source.direction, type);
        target.colorIntensity = glm::vec4(source.color, source.intensity * lightScale_);
        target.cone = glm::vec4(source.innerConeCos, source.outerConeCos, 0.0f, 0.0f);
    }
}

void Renderer::flushEntityTransforms()
{
    if (!entityTransformsDirty_) {
        return;
    }
    entityTransformsDirty_ = false;
    lastFoldedEditedPose_ = renderEditedPoseFilter_;
    if (scene_.nodes.empty()) {
        return;
    }

    // Scenes without a clip never filled this table at the load tail (the
    // animless path returns before the animated fill), so the first write seeds
    // it from the loaded pose -- before the new pose is applied, otherwise the
    // sign after the write would become the baseline it is compared against.
    if (primitiveWindingSigns_.size() != scene_.primitives.size()) {
        primitiveWindingSigns_.resize(scene_.primitives.size());
        for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
            const asset::Primitive& primitive = scene_.primitives[index];
            if (skinningEnabled_ && primitive.skin >= 0) {
                primitiveWindingSigns_[index] = 1;
                continue;
            }
            const float determinant =
                glm::determinant(glm::mat3(primitive.worldTransform));
            primitiveWindingSigns_[index] = determinant < 0.0f
                ? static_cast<std::int8_t>(-1)
                : static_cast<std::int8_t>(determinant > 0.0f ? 1 : 0);
        }
    }

    if (animationIndex_ >= 0 || !animationSlots_.empty()) {
        // Paused playback still evaluates: the write changes the baseline under
        // the clip, and the current time is the pose the frame would have drawn.
        // v1.6: the edited-pose viewport folds the frozen edited baseline
        // (no runtime overrides) at the captured scrub time instead.
        applyMixerPose(renderEditedPoseFilter_ ? editedAnimationTime_ : animationTime_,
            renderEditedPoseFilter_);
    } else if (renderEditedPoseFilter_) {
        asset::evaluateScenePose(scene_, animationPose_);
    } else {
        asset::evaluateScenePose(scene_, animationPose_, runtimeOverrides_);
    }
    applyPoseDerivedState(false);

    if (animationIndex_ >= 0) {
        // A clip can move any joint, and its framed box was already a union over
        // the whole clip; grow that box with this pose rather than shrink it to
        // one frame, so a pose sampled later cannot fall outside it.
        for (const asset::Primitive& primitive : scene_.primitives) {
            scene_.boundsMin = glm::min(scene_.boundsMin, primitive.boundsMin);
            scene_.boundsMax = glm::max(scene_.boundsMax, primitive.boundsMax);
        }
    } else {
        recomputeSceneBounds();
    }

    // Unconditional: the fit is CPU-side, and a scene moved while shadows were
    // off must not be fitted into the old box once they are switched back on.
    updateShadowMatrix(false);
}

bool Renderer::entityTransform(std::size_t entity, EntityTransform& out) const
{
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        return false;
    }
    const asset::SceneNode& node = scene_.nodes[entity];
    out.translation = node.translation;
    out.rotation = node.rotation;
    out.scale = node.scale;
    out.hasMatrix = node.hasMatrix;
    return true;
}

bool Renderer::setEntityVisible(std::size_t entity, bool visible)
{
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        return false;
    }
    scene_.nodes[entity].visible = visible;
    ++visibilityStamp_;
    return true;
}

bool Renderer::entityVisible(std::size_t entity, bool& out) const
{
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        return false;
    }
    out = nodeVisibleEffective(entity);
    return true;
}

void Renderer::collectSubtreeNodes(
    std::size_t root,
    std::vector<std::size_t>& out) const
{
    out.clear();
    if (root >= scene_.nodes.size() || !scene_.nodes[root].inScene) {
        return;
    }
    std::vector<std::vector<std::size_t>> children(scene_.nodes.size());
    for (std::size_t index = 0; index < scene_.nodes.size(); ++index) {
        const asset::SceneNode& node = scene_.nodes[index];
        if (!node.inScene || node.parent < 0 ||
            static_cast<std::size_t>(node.parent) >= scene_.nodes.size()) {
            continue;
        }
        children[static_cast<std::size_t>(node.parent)].push_back(index);
    }
    out.push_back(root);
    for (std::size_t index = 0; index < out.size(); ++index) {
        for (const std::size_t child : children[out[index]]) {
            out.push_back(child);
        }
    }
}

void Renderer::finishStructuralEdit()
{
    // The stamps below are the frame path's "what changed" channels: the
    // visibility cache must rebuild, the light pools must reselect, and the
    // temporal history belongs to the graph the edit replaced.
    ++visibilityStamp_;
    visibilityCache_.clear();
    lightsDirty_ = true;
    // M25-02: an edit can add or drop nodes and skinned skeletons, so the pose
    // tables (and with them the per-entity palettes) re-derive at the next
    // drawn frame through the existing entity-write flush.
    entityTransformsDirty_ = true;
    resetTaaHistory();
}

bool Renderer::addEntityNode(int parent, uint32_t& out, std::string& error)
{
    if (!sceneReady_) {
        error = "there is no imported scene.";
        return false;
    }
    if (pendingLoad()) {
        error = "a load is pending.";
        return false;
    }
    if (parent >= 0 && static_cast<std::size_t>(parent) >= scene_.nodes.size()) {
        error = "parent is at or past the node table size.";
        return false;
    }
    if (parent >= 0 && !scene_.nodes[static_cast<std::size_t>(parent)].inScene) {
        error = "parent is not part of the scene.";
        return false;
    }
    if (scene_.nodes.size() >= kMaxRuntimeNodes) {
        error = "the node table is full (65536 entries).";
        return false;
    }
    if (!waitForAllFences(error)) {
        return false;
    }

    asset::SceneNode node;
    node.parent = parent;
    node.inScene = true;
    const std::size_t index = scene_.nodes.size();
    scene_.nodes.push_back(std::move(node));
    scene_.nodeMorphWeights.emplace_back();
    scene_.nodeOrder.push_back(static_cast<int>(index));
    finishStructuralEdit();
    out = static_cast<uint32_t>(index);
    return true;
}

const std::unordered_map<int, int>* Renderer::duplicateNodeMapFor(
    std::size_t entity) const
{
    if (entity > 0xffffffffu) {
        return nullptr;
    }
    const std::uint32_t key = static_cast<std::uint32_t>(entity);
    const auto direct = duplicateNodeMaps_.find(key);
    if (direct != duplicateNodeMaps_.end()) {
        return &direct->second;
    }
    const auto owner = duplicateOwners_.find(key);
    if (owner == duplicateOwners_.end()) {
        return nullptr;
    }
    const auto found = duplicateNodeMaps_.find(owner->second);
    return found == duplicateNodeMaps_.end() ? nullptr : &found->second;
}

bool Renderer::duplicateEntityNode(std::size_t source, uint32_t& out, std::string& error)
{
    if (!sceneReady_) {
        error = "there is no imported scene.";
        return false;
    }
    if (pendingLoad()) {
        error = "a load is pending.";
        return false;
    }
    if (source >= scene_.nodes.size()) {
        error = "source is at or past the node table size.";
        return false;
    }
    if (!scene_.nodes[source].inScene) {
        error = "source is not part of the scene.";
        return false;
    }

    std::vector<std::size_t> subtree;
    collectSubtreeNodes(source, subtree);
    std::vector<char> inSubtree(scene_.nodes.size(), 0);
    for (const std::size_t node : subtree) {
        inSubtree[node] = 1;
    }

    // Pre-flight: the whole copy is refused before anything moves, so a
    // morphed subtree or a full table leaves the scene untouched.
    std::vector<std::size_t> copiedPrimitives;
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        if (!primitive.enabled || primitive.node < 0 ||
            static_cast<std::size_t>(primitive.node) >= inSubtree.size() ||
            inSubtree[static_cast<std::size_t>(primitive.node)] == 0) {
            continue;
        }
        if (primitive.morph >= 0) {
            error = "source subtree has a morphed primitive.";
            return false;
        }
        // A chain's deeper levels never draw untagged; the copy keeps only the
        // root level and is untagged itself.
        if (primitive.lod >= 0 && primitive.lodLevel != 0) {
            continue;
        }
        copiedPrimitives.push_back(index);
    }
    if (scene_.nodes.size() + subtree.size() > kMaxRuntimeNodes) {
        error = "the node table is full (65536 entries).";
        return false;
    }
    if (scene_.primitives.size() + copiedPrimitives.size() > asset::kMaxPrimitives) {
        error = "the primitive table is full (65536 entries).";
        return false;
    }

    // M25-02: plan one shared-buffer palette slice per copied skinned node.
    // The plan runs against copies of the free list and high-water mark, so a
    // budget refusal leaves the scene and the palette storage untouched.
    struct PlannedPalette
    {
        std::size_t sourceNode = 0;
        int skin = -1;
        std::uint32_t matrixCount = 0;
        std::uint32_t offset = 0;
    };
    std::vector<PlannedPalette> planned;
    std::vector<char> plannedSourceNode(scene_.nodes.size(), 0);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> plannedFree =
        skinPaletteFreeBlocks_;
    std::uint32_t plannedHighWater = skinPaletteMatrixCount_;
    if (skinningEnabled_) {
        for (const std::size_t old : copiedPrimitives) {
            const asset::Primitive& primitive = scene_.primitives[old];
            if (primitive.skin < 0 || primitive.node < 0 ||
                static_cast<std::size_t>(primitive.node) >= plannedSourceNode.size() ||
                plannedSourceNode[static_cast<std::size_t>(primitive.node)] != 0) {
                continue;
            }
            const std::size_t skinIndex = static_cast<std::size_t>(primitive.skin);
            if (skinIndex >= scene_.skins.size()) {
                continue;
            }
            const asset::Skin& skin = scene_.skins[skinIndex];
            if (!skin.valid || skin.joints.empty() ||
                skin.joints.size() != skin.inverseBindMatrices.size()) {
                continue;
            }
            const std::uint32_t count = static_cast<std::uint32_t>(skin.joints.size());
            if (count > asset::kMaxPaletteMatrices) {
                error = "the skin palette matrix table is full (65536 entries).";
                return false;
            }
            bool reused = false;
            std::uint32_t offset = 0;
            for (std::size_t block = 0; block < plannedFree.size(); ++block) {
                if (plannedFree[block].second < count) {
                    continue;
                }
                offset = plannedFree[block].first;
                if (plannedFree[block].second == count) {
                    plannedFree.erase(
                        plannedFree.begin() + static_cast<std::ptrdiff_t>(block));
                } else {
                    plannedFree[block].first += count;
                    plannedFree[block].second -= count;
                }
                reused = true;
                break;
            }
            if (!reused) {
                if (plannedHighWater + count > asset::kMaxPaletteMatrices) {
                    error = "the skin palette matrix table is full (65536 entries).";
                    return false;
                }
                offset = plannedHighWater;
                plannedHighWater += count;
            }
            plannedSourceNode[static_cast<std::size_t>(primitive.node)] = 1;
            planned.push_back(PlannedPalette{
                static_cast<std::size_t>(primitive.node),
                primitive.skin,
                count,
                offset });
        }
    }

    if (!waitForAllFences(error)) {
        return false;
    }
    // Grow the per-frame instance stream before the tables change, so an
    // allocation failure leaves the edit unapplied. Runtime growth asks for
    // headroom: one duplicate at a time would otherwise reallocate the stream
    // on every call once the capacity matches the primitive count exactly.
    const std::size_t finalPrimitives =
        scene_.primitives.size() + copiedPrimitives.size();
    if (finalPrimitives * 2u > instanceCapacity_) {
        const std::size_t headroom =
            finalPrimitives + finalPrimitives / 2u + 8u;
        if (!createInstanceBuffers(headroom, error)) {
            return false;
        }
    }
    // The palette storage (and its GPU buffers) is grown here too: a failure
    // still leaves every table as it was.
    if (plannedHighWater > skinPaletteMatrixCount_ &&
        !growSkinPaletteStorage(plannedHighWater, error)) {
        return false;
    }
    skinPaletteFreeBlocks_ = plannedFree;

    // The "not copied" sentinel must not collide with a real index: the first
    // copy always lands exactly at the pre-append table size, so a size-based
    // sentinel made every child of the subtree root keep its ORIGINAL parent
    // (the copy root stayed childless). M17-01 E6 fix, found by the E06
    // editor selftest.
    const std::size_t noRemap = ~std::size_t(0);
    std::vector<std::size_t> remap(scene_.nodes.size(), noRemap);
    std::vector<int> orderTail;
    orderTail.reserve(subtree.size());
    for (const std::size_t old : subtree) {
        asset::SceneNode copy = scene_.nodes[old];
        if (copy.parent >= 0 &&
            static_cast<std::size_t>(copy.parent) < remap.size() &&
            remap[static_cast<std::size_t>(copy.parent)] != noRemap) {
            copy.parent = static_cast<int>(
                remap[static_cast<std::size_t>(copy.parent)]);
        }
        const std::size_t index = scene_.nodes.size();
        remap[old] = index;
        scene_.nodes.push_back(std::move(copy));
        scene_.nodeMorphWeights.emplace_back();
        orderTail.push_back(static_cast<int>(index));
    }
    scene_.nodeOrder.insert(scene_.nodeOrder.end(), orderTail.begin(), orderTail.end());

    const std::size_t firstNewPrimitive = scene_.primitives.size();
    scene_.primitives.reserve(firstNewPrimitive + copiedPrimitives.size());
    for (const std::size_t old : copiedPrimitives) {
        asset::Primitive copy = scene_.primitives[old];
        const std::size_t owner = static_cast<std::size_t>(copy.node);
        copy.node = static_cast<int>(remap[owner]);
        // M25-02: a skinned copy keeps its skin and gets its own palette slice
        // below; morph weights and chain membership still do not transfer.
        if (!skinningEnabled_ || copy.skin < 0) {
            copy.skin = -1;
        }
        copy.morph = -1;
        copy.morphWeightBase = 0;
        copy.morphWeightCount = 0;
        if (copy.skin < 0) {
            copy.jointBoundsMin.clear();
            copy.jointBoundsMax.clear();
        }
        copy.lod = -1;
        copy.lodLevel = 0;
        copy.enabled = true;
        scene_.primitives.push_back(std::move(copy));
    }
    const std::size_t appended = scene_.primitives.size() - firstNewPrimitive;
    if (primitiveLoadMaterial_.size() == firstNewPrimitive) {
        for (std::size_t index = firstNewPrimitive; index < scene_.primitives.size(); ++index) {
            primitiveLoadMaterial_.push_back(scene_.primitives[index].material);
        }
    } else {
        syncPrimitiveMaterialBaseline();
    }
    if (primitivePaletteOffsets_.size() == firstNewPrimitive) {
        primitivePaletteOffsets_.insert(
            primitivePaletteOffsets_.end(), appended, kNoSkinPalette);
    }
    // M25-02: register one palette range per copied skinned node, its joints
    // remapped onto the copy's skeleton, and point the copied primitives at it.
    std::unordered_map<int, std::uint32_t> paletteOffsetByNewNode;
    for (const PlannedPalette& plan : planned) {
        const std::size_t newNode = remap[plan.sourceNode];
        SkinPaletteRange range;
        range.node = static_cast<int>(newNode);
        range.skin = plan.skin;
        range.offset = plan.offset;
        range.matrixCount = plan.matrixCount;
        const asset::Skin& skin = scene_.skins[static_cast<std::size_t>(plan.skin)];
        range.joints.reserve(plan.matrixCount);
        for (const int joint : skin.joints) {
            const std::size_t jointNode = joint >= 0
                ? static_cast<std::size_t>(joint) : remap.size();
            range.joints.push_back(
                jointNode < remap.size() && remap[jointNode] != noRemap
                    ? static_cast<int>(remap[jointNode]) : joint);
        }
        paletteOffsetByNewNode.emplace(range.node, range.offset);
        skinPaletteRanges_.push_back(std::move(range));
    }
    for (std::size_t index = firstNewPrimitive; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        if (primitive.skin < 0 || primitive.node < 0 ||
            index >= primitivePaletteOffsets_.size()) {
            continue;
        }
        const auto found = paletteOffsetByNewNode.find(primitive.node);
        if (found != paletteOffsetByNewNode.end()) {
            primitivePaletteOffsets_[index] = found->second;
        }
    }
    // M25-02: node map of the duplicated skeleton, so clips authored on the
    // prototype resolve onto the copy's joints through the M24 layer mixer.
    const bool tracksSkeleton =
        !planned.empty() || duplicateNodeMapFor(source) != nullptr;
    if (tracksSkeleton) {
        std::unordered_map<int, int> nodeMap;
        nodeMap.reserve(subtree.size() + 8u);
        for (const std::size_t oldNode : subtree) {
            nodeMap.emplace(static_cast<int>(oldNode), static_cast<int>(remap[oldNode]));
        }
        if (const std::unordered_map<int, int>* sourceMap = duplicateNodeMapFor(source)) {
            for (const auto& entry : *sourceMap) {
                const std::size_t mapped = entry.second >= 0
                    ? static_cast<std::size_t>(entry.second) : remap.size();
                if (mapped < remap.size() && remap[mapped] != noRemap) {
                    nodeMap[entry.first] = static_cast<int>(remap[mapped]);
                }
            }
        }
        const std::uint32_t root = static_cast<std::uint32_t>(remap[source]);
        duplicateNodeMaps_[root] = std::move(nodeMap);
        for (const std::size_t oldNode : subtree) {
            duplicateOwners_[static_cast<std::uint32_t>(remap[oldNode])] = root;
        }
    }
    if (morphBlockRanges_.size() == firstNewPrimitive) {
        morphBlockRanges_.insert(morphBlockRanges_.end(), appended, MorphBlockRange{});
    }
    if (config_.retainGeometry) {
        pickGeometry_.resize(scene_.primitives.size());
        for (std::size_t index = firstNewPrimitive; index < scene_.primitives.size(); ++index) {
            const asset::Primitive& primitive = scene_.primitives[index];
            pickGeometry_[index].build(
                scene_.vertices,
                scene_.indices,
                primitive.firstIndex,
                primitive.indexCount);
        }
    }
    instanceScratch_.reserve(instanceCapacity_);
    finishStructuralEdit();
    out = static_cast<uint32_t>(remap[source]);
    return true;
}

bool Renderer::removeEntityNode(std::size_t node, std::string& error)
{
    if (!sceneReady_) {
        error = "there is no imported scene.";
        return false;
    }
    if (pendingLoad()) {
        error = "a load is pending.";
        return false;
    }
    if (node >= scene_.nodes.size()) {
        error = "entity is at or past the node table size.";
        return false;
    }
    if (!scene_.nodes[node].inScene) {
        error = "entity is not part of the scene.";
        return false;
    }

    std::vector<std::size_t> subtree;
    collectSubtreeNodes(node, subtree);
    if (!waitForAllFences(error)) {
        return false;
    }
    std::vector<char> removed(scene_.nodes.size(), 0);
    for (const std::size_t member : subtree) {
        removed[member] = 1;
    }
    for (const std::size_t member : subtree) {
        scene_.nodes[member].inScene = false;
    }
    for (asset::Primitive& primitive : scene_.primitives) {
        if (primitive.node >= 0 &&
            static_cast<std::size_t>(primitive.node) < removed.size() &&
            removed[static_cast<std::size_t>(primitive.node)] != 0) {
            primitive.enabled = false;
        }
    }
    // M25-02: return the removed skeletons' palette slices to the free list and
    // drop their node maps, so a create/destroy loop reuses the same storage.
    for (auto it = skinPaletteRanges_.begin(); it != skinPaletteRanges_.end();) {
        if (it->node >= 0 && static_cast<std::size_t>(it->node) < removed.size() &&
            removed[static_cast<std::size_t>(it->node)] != 0) {
            releaseSkinPaletteRange(*it);
            it = skinPaletteRanges_.erase(it);
        } else {
            ++it;
        }
    }
    for (const std::size_t member : subtree) {
        duplicateNodeMaps_.erase(static_cast<std::uint32_t>(member));
    }
    for (auto it = duplicateOwners_.begin(); it != duplicateOwners_.end();) {
        if (static_cast<std::size_t>(it->first) < removed.size() &&
            removed[static_cast<std::size_t>(it->first)] != 0) {
            it = duplicateOwners_.erase(it);
        } else {
            ++it;
        }
    }
    finishStructuralEdit();
    return true;
}

bool Renderer::reparentEntityNode(std::size_t node, int newParent, std::string& error)
{
    if (!sceneReady_) {
        error = "there is no imported scene.";
        return false;
    }
    if (pendingLoad()) {
        error = "a load is pending.";
        return false;
    }
    if (node >= scene_.nodes.size()) {
        error = "entity is at or past the node table size.";
        return false;
    }
    if (!scene_.nodes[node].inScene) {
        error = "entity is not part of the scene.";
        return false;
    }
    if (newParent >= 0 && static_cast<std::size_t>(newParent) >= scene_.nodes.size()) {
        error = "new_parent is at or past the node table size.";
        return false;
    }
    if (newParent >= 0 && !scene_.nodes[static_cast<std::size_t>(newParent)].inScene) {
        error = "new_parent is not part of the scene.";
        return false;
    }
    // Walking the new parent's chain also catches newParent == node.
    std::size_t walk = newParent >= 0
        ? static_cast<std::size_t>(newParent)
        : scene_.nodes.size();
    std::size_t guard = 0;
    while (walk < scene_.nodes.size()) {
        if (walk == node) {
            error = "new_parent is inside the moved subtree.";
            return false;
        }
        if (guard++ > scene_.nodes.size()) {
            error = "new_parent's parent chain does not terminate.";
            return false;
        }
        const int parent = scene_.nodes[walk].parent;
        walk = parent < 0 ? scene_.nodes.size() : static_cast<std::size_t>(parent);
    }

    if (!waitForAllFences(error)) {
        return false;
    }
    scene_.nodes[node].parent = newParent;
    // The moved subtree has to be composed after its new parent, which may have
    // sat later in the old order.
    std::vector<std::size_t> subtree;
    collectSubtreeNodes(node, subtree);
    std::vector<char> moved(scene_.nodes.size(), 0);
    for (const std::size_t member : subtree) {
        moved[member] = 1;
    }
    std::vector<int> tail;
    tail.reserve(subtree.size());
    for (const int ordered : scene_.nodeOrder) {
        if (ordered >= 0 && static_cast<std::size_t>(ordered) < moved.size() &&
            moved[static_cast<std::size_t>(ordered)] != 0) {
            tail.push_back(ordered);
        }
    }
    std::erase_if(scene_.nodeOrder, [&moved](int ordered) {
        return ordered >= 0 && static_cast<std::size_t>(ordered) < moved.size() &&
            moved[static_cast<std::size_t>(ordered)] != 0;
    });
    scene_.nodeOrder.insert(scene_.nodeOrder.end(), tail.begin(), tail.end());
    finishStructuralEdit();
    return true;
}

bool Renderer::setLightParams(std::size_t light, const LightValues& values)
{
    if (light >= scene_.lights.size()) {
        return false;
    }
    asset::PunctualLight& target = scene_.lights[light];
    target.color = values.color;
    target.intensity = values.intensity;
    target.range = values.range;
    target.innerConeCos = values.innerConeCos;
    target.outerConeCos = values.outerConeCos;
    lightsDirty_ = true;
    return true;
}

// Runtime light add (M7-05). The node owns position and direction, exactly like
// an imported light: the pose table is the source when the scene has one, the
// node's loaded world matrix otherwise. The facade has already checked the node,
// the type, the values and the table cap; false here means the node transform
// collapses the -Z axis.
bool Renderer::addLight(std::size_t node, asset::LightType type, const LightValues& values)
{
    if (node >= scene_.nodes.size() || !scene_.nodes[node].inScene ||
        scene_.lights.size() >= kMaxLightTable) {
        return false;
    }
    glm::mat4 world = scene_.nodes[node].worldTransform;
    if (node < animationPose_.world.size()) {
        world = animationPose_.world[node];
    }
    const glm::vec3 position(world[3]);
    const glm::vec3 axis(world[2]);
    const float axisLength = glm::length(axis);
    if (!std::isfinite(axisLength) || axisLength < 1.0e-8f) {
        return false;
    }
    asset::PunctualLight light;
    light.type = type;
    light.color = values.color;
    light.intensity = values.intensity;
    light.range = values.range;
    light.innerConeCos = values.innerConeCos;
    light.outerConeCos = values.outerConeCos;
    light.position = position;
    light.direction = -axis / axisLength;
    light.node = static_cast<int>(node);
    scene_.lights.push_back(light);
    lightsDirty_ = true;
    return true;
}

// Runtime light remove (M7-05). The imported prefix is read-only, so the key
// light (and with it the shadow map and the environment) always has an owner.
// The runtime suffix compacts: an index above the removed one shifts down one,
// which is why the header tells the host to re-read the table.
bool Renderer::removeLight(std::size_t light)
{
    if (light >= scene_.lights.size() || light < importedLightCount_) {
        return false;
    }
    scene_.lights.erase(scene_.lights.begin() + static_cast<std::ptrdiff_t>(light));
    lightsDirty_ = true;
    return true;
}

// The frame's visibility answer: the node's own switch and every ancestor's.
// The walk is bounded by the node count so a malformed parent chain cannot spin.
bool Renderer::nodeVisibleEffective(std::size_t node) const
{
    std::size_t depth = 0;
    std::size_t current = node;
    while (current < scene_.nodes.size() && depth++ <= scene_.nodes.size()) {
        const asset::SceneNode& entry = scene_.nodes[current];
        if (!entry.visible) {
            return false;
        }
        if (entry.parent < 0) {
            break;
        }
        current = static_cast<std::size_t>(entry.parent);
    }
    return true;
}

bool Renderer::nodeSnapshot(std::size_t node, NodeSnapshot& out) const
{
    if (node >= scene_.nodes.size()) {
        return false;
    }

    const std::size_t nodeCount = scene_.nodes.size();
    const asset::SceneNode& entry = scene_.nodes[node];
    // The animated fill sizes every array together; resetPoseToBind fills only
    // `world` on a scene without a clip, so all five must agree before the pose
    // table can answer for the node's own TRS.
    const bool posed = animationPose_.translations.size() == nodeCount &&
        animationPose_.rotations.size() == nodeCount &&
        animationPose_.scales.size() == nodeCount &&
        animationPose_.world.size() == nodeCount;
    if (posed) {
        out.translation = animationPose_.translations[node];
        out.rotation = animationPose_.rotations[node];
        out.scale = animationPose_.scales[node];
        out.world = animationPose_.world[node];
    } else {
        out.translation = entry.translation;
        out.rotation = entry.rotation;
        out.scale = entry.scale;
        out.world = entry.worldTransform;
    }

    // The world box is the union over the node's subtree. Primitive bounds are
    // already in world space (applyPoseDerivedState refreshes them with the
    // pose), so the parent links alone decide which node the box belongs to.
    bool hasBounds = false;
    for (const asset::Primitive& primitive : scene_.primitives) {
        if (!primitive.enabled || primitive.node < 0) {
            continue;
        }
        std::size_t owner = static_cast<std::size_t>(primitive.node);
        std::size_t guard = 0;
        while (owner != node && owner < nodeCount && guard++ <= nodeCount) {
            const int parent = scene_.nodes[owner].parent;
            if (parent < 0) {
                owner = nodeCount;
                break;
            }
            owner = static_cast<std::size_t>(parent);
        }
        if (owner != node) {
            continue;
        }
        if (!hasBounds) {
            out.boundsMin = primitive.boundsMin;
            out.boundsMax = primitive.boundsMax;
            hasBounds = true;
        } else {
            out.boundsMin = glm::min(out.boundsMin, primitive.boundsMin);
            out.boundsMax = glm::max(out.boundsMax, primitive.boundsMax);
        }
    }
    if (!hasBounds) {
        out.boundsMin = glm::vec3(out.world[3]);
        out.boundsMax = out.boundsMin;
    }
    return true;
}

bool Renderer::setEntityTransform(std::size_t entity, const EntityTransform& transform)
{
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        return false;
    }
    const float rotationLengthSquared = glm::dot(transform.rotation, transform.rotation);
    if (!std::isfinite(rotationLengthSquared) || rotationLengthSquared <= 1.0e-12f) {
        return false;
    }
    asset::SceneNode& node = scene_.nodes[entity];
    node.translation = transform.translation;
    node.rotation = transform.rotation / std::sqrt(rotationLengthSquared);
    node.scale = transform.scale;
    // The matrix form was one way to author the same local TRS; once a host
    // writes the TRS, that is the only authority left.
    node.hasMatrix = false;
    markEntityTransformsDirty();
    return true;
}

void Renderer::markEntityTransformsDirty()
{
    entityTransformsDirty_ = true;
}

bool Renderer::beginRuntimePose(std::string& error)
{
    if (runtimePoseActive_) {
        error = "runtime pose layer is already active.";
        return false;
    }
    runtimeOverrides_.clear();
    runtimePoseActive_ = true;
    // v1.6 per-viewport pose: the edited pose freezes its clip time here, so
    // the edited-pose viewport holds the scrub position the editor had at
    // Play start while the simulation clock keeps advancing for the rest.
    editedAnimationTime_ = animationTime_;
    editedSlotTimes_.clear();
    for (const AnimationSlot& slot : animationSlots_)
        editedSlotTimes_.push_back(slot.time);
    logInfo("Pose: runtime layer on (edited TRS stays authoritative for the editor)");
    return true;
}

bool Renderer::endRuntimePose()
{
    if (!runtimePoseActive_) {
        return false;
    }
    runtimeOverrides_.clear();
    runtimePoseActive_ = false;
    lastFoldedEditedPose_ = false;
    // The edited node table never changed under the layer, so clearing it IS
    // the restore -- one dirty flag brings the next fold back to the edited
    // pose by construction.
    markEntityTransformsDirty();
    logInfo("Pose: runtime layer off (edited pose is the drawn pose again)");
    return true;
}

// v1.6.1 Play 编辑解锁: fold the edited baseline into the shared pose table
// (no runtime overrides, clips frozen at the layer's entry time) so the Scene
// view's picking and gizmo read what the frozen viewport draws. No-op while
// the layer is inactive; does NOT mark dirty -- the fold is the point.
// The fold carries the same tail as flushEntityTransforms() (scene bounds,
// then the shadow fit that reads them): lastFoldedEditedPose_ then claims
// the full edited-mode draw state truthfully, so a Scene viewport that renders
// next on a frame without a fixed-step tick skips the dirty fold and still
// draws the edited pose under its own shadow fit instead of the live pose's.
void Renderer::foldEditedPose()
{
    if (!runtimePoseActive_)
        return;
    applyMixerPose(editedAnimationTime_, true);
    applyPoseDerivedState(false);
    if (animationIndex_ >= 0) {
        for (const asset::Primitive& primitive : scene_.primitives) {
            scene_.boundsMin = glm::min(scene_.boundsMin, primitive.boundsMin);
            scene_.boundsMax = glm::max(scene_.boundsMax, primitive.boundsMax);
        }
    } else {
        recomputeSceneBounds();
    }
    updateShadowMatrix(false);
    lastFoldedEditedPose_ = true;
}

bool Renderer::setEntityRuntimeTransform(std::size_t entity, const EntityTransform& transform)
{
    if (!runtimePoseActive_) {
        return false;
    }
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        return false;
    }
    const float rotationLengthSquared = glm::dot(transform.rotation, transform.rotation);
    if (!std::isfinite(rotationLengthSquared) || rotationLengthSquared <= 1.0e-12f) {
        return false;
    }
    if (!std::isfinite(transform.translation.x) ||
        !std::isfinite(transform.translation.y) ||
        !std::isfinite(transform.translation.z) ||
        !std::isfinite(transform.scale.x) ||
        !std::isfinite(transform.scale.y) ||
        !std::isfinite(transform.scale.z) ||
        !std::isfinite(transform.rotation.x) ||
        !std::isfinite(transform.rotation.y) ||
        !std::isfinite(transform.rotation.z) ||
        !std::isfinite(transform.rotation.w)) {
        return false;
    }

    for (asset::PoseOverride& override : runtimeOverrides_) {
        if (override.node == entity) {
            override.translation = transform.translation;
            override.rotation = transform.rotation / std::sqrt(rotationLengthSquared);
            override.scale = transform.scale;
            markEntityTransformsDirty();
            return true;
        }
    }
    asset::PoseOverride record;
    record.node = entity;
    record.translation = transform.translation;
    record.rotation = transform.rotation / std::sqrt(rotationLengthSquared);
    record.scale = transform.scale;
    runtimeOverrides_.push_back(record);
    markEntityTransformsDirty();
    return true;
}

void Renderer::syncPrimitiveMaterialBaseline()
{
    primitiveLoadMaterial_.resize(scene_.primitives.size());
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        primitiveLoadMaterial_[index] = scene_.primitives[index].material;
    }
}

bool Renderer::setPrimitiveMaterial(std::size_t primitive, std::size_t material)
{
    if (primitive >= scene_.primitives.size() || material >= scene_.materials.size() ||
        primitiveLoadMaterial_.size() != scene_.primitives.size()) {
        return false;
    }
    if (material == primitiveLoadMaterial_[primitive]) {
        return resetPrimitiveMaterial(primitive);
    }
    asset::Primitive& entry = scene_.primitives[primitive];
    const asset::Material& target = scene_.materials[material];
    if (entry.material == static_cast<std::uint32_t>(material) &&
        entry.alphaMode == target.alphaMode &&
        entry.doubleSided == target.doubleSided) {
        return true;
    }
    entry.material = static_cast<std::uint32_t>(material);
    entry.alphaMode = target.alphaMode;
    entry.doubleSided = target.doubleSided;
    // Bucket keys, sort keys and the transmission predicate all read these
    // fields, so the cached draw list is stale from the next frame on.
    ++drawListVersion_;
    return true;
}

bool Renderer::resetPrimitiveMaterial(std::size_t primitive)
{
    if (primitive >= scene_.primitives.size() ||
        primitiveLoadMaterial_.size() != scene_.primitives.size()) {
        return false;
    }
    const std::uint32_t load = primitiveLoadMaterial_[primitive];
    if (static_cast<std::size_t>(load) >= scene_.materials.size()) {
        return false;
    }
    asset::Primitive& entry = scene_.primitives[primitive];
    const asset::Material& source = scene_.materials[load];
    if (entry.material == load &&
        entry.alphaMode == source.alphaMode &&
        entry.doubleSided == source.doubleSided) {
        return true;
    }
    entry.material = load;
    entry.alphaMode = source.alphaMode;
    entry.doubleSided = source.doubleSided;
    ++drawListVersion_;
    return true;
}

bool Renderer::primitiveMaterialOverridden(std::size_t primitive) const
{
    return primitive < scene_.primitives.size() &&
        primitiveLoadMaterial_.size() == scene_.primitives.size() &&
        scene_.primitives[primitive].material != primitiveLoadMaterial_[primitive];
}

bool Renderer::primitiveMaterialNeedsMissingTransmission(std::size_t material) const
{
    if (material >= scene_.materials.size()) {
        return false;
    }
    const asset::Material& target = scene_.materials[material];
    const bool needs = materialTransmissive(target) || materialDiffuseTransmissive(target);
    // The load builds the transmission family only when the channel is on and
    // some material was effectively transmissive at install time. A factor
    // write can turn a zero into an effective one without building it, so the
    // question is asked at the write, not inferred from the target alone.
    return needs && !(transmissionEnabled_ && transmissionNeeded_);
}

void Renderer::setAnimationPaused(bool paused)
{
    if (animationIndex_ < 0 || animationPaused_ == paused) {
        return;
    }
    animationPaused_ = paused;
    logInfo("Animation: %s at %.3f s (clip '%s')",
        paused ? "paused" : "resumed",
        animationTime_,
        animationName_.c_str());
}

void Renderer::toggleAnimationPaused()
{
    setAnimationPaused(!animationPaused_);
}

void Renderer::setAnimationLoop(bool loop)
{
    if (animationIndex_ < 0 || animationLoop_ == loop) {
        return;
    }
    animationLoop_ = loop;
    logInfo("Animation: loop %s (clip '%s' at %.3f s)",
        loop ? "on" : "off",
        animationName_.c_str(),
        animationTime_);
}

void Renderer::toggleAnimationLoop()
{
    setAnimationLoop(!animationLoop_);
}

void Renderer::seekAnimation(float time)
{
    if (animationIndex_ < 0) {
        return;
    }
    animationTime_ = asset::wrapAnimationTime(time, animationDuration_, animationLoop_);
    applyAnimationTime(animationTime_);
    logInfo("Animation: seek %.3f s (clip '%s', %s)",
        animationTime_,
        animationName_.c_str(),
        animationPaused_ ? "paused" : "playing");
}

void Renderer::resetAnimation()
{
    seekAnimation(0.0f);
}

// ---- v1.2：逐实体动画绑定（槽）------------------------------------------

Renderer::AnimationSlot* Renderer::findSlot(std::size_t entity)
{
    for (AnimationSlot& slot : animationSlots_) {
        if (slot.node == entity) {
            return &slot;
        }
    }
    return nullptr;
}

bool Renderer::bindEntityClip(std::size_t entity, std::size_t clip)
{
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene
        || clip >= scene_.animations.size()) {
        return false;
    }
    if (AnimationSlot* slot = findSlot(entity)) {
        slot->clip = clip;
        slot->time = 0.0f;
    } else {
        animationSlots_.push_back(AnimationSlot{entity, clip, 0.0f, 1.0f, false, true});
    }
    animationLayers_.clearLayer(static_cast<std::uint32_t>(entity),
        std::numeric_limits<std::uint32_t>::max());
    applyMixerPose(animationTime_);
    applyPoseDerivedState(true);
    return true;
}

bool Renderer::unbindEntityClip(std::size_t entity)
{
    const auto it = std::find_if(animationSlots_.begin(), animationSlots_.end(),
        [entity](const AnimationSlot& slot) { return slot.node == entity; });
    if (it == animationSlots_.end()) {
        return false;
    }
    animationSlots_.erase(it);
    animationLayers_.clearLayer(static_cast<std::uint32_t>(entity),
        std::numeric_limits<std::uint32_t>::max());
    applyAnimationTime(animationTime_);
    return true;
}

bool Renderer::seekEntityClip(std::size_t entity, float time)
{
    AnimationSlot* slot = findSlot(entity);
    if (!slot || slot->clip >= scene_.animations.size()) {
        return false;
    }
    const float duration = scene_.animations[slot->clip].duration;
    slot->time = asset::wrapAnimationTime(time, duration, slot->loop);
    applyMixerPose(animationTime_);
    applyPoseDerivedState(true);
    return true;
}

bool Renderer::setEntityClipPlayback(std::size_t entity, float speed, bool paused,
    bool loop)
{
    AnimationSlot* slot = findSlot(entity);
    if (!slot) {
        return false;
    }
    slot->speed = std::clamp(speed, 0.0f, 10.0f);
    slot->paused = paused;
    slot->loop = loop;
    return true;
}

bool Renderer::entityClipBound(std::size_t entity, std::size_t& outClip) const
{
    for (const AnimationSlot& slot : animationSlots_) {
        if (slot.node == entity) {
            outClip = slot.clip;
            return true;
        }
    }
    return false;
}

bool Renderer::entityClipTime(std::size_t entity, float& outTime) const
{
    for (const AnimationSlot& slot : animationSlots_) {
        if (slot.node == entity) {
            outTime = slot.time;
            return true;
        }
    }
    return false;
}

bool Renderer::entityClipPlayback(std::size_t entity, float& outSpeed,
    bool& outPaused, bool& outLoop) const
{
    for (const AnimationSlot& slot : animationSlots_) {
        if (slot.node == entity) {
            outSpeed = slot.speed;
            outPaused = slot.paused;
            outLoop = slot.loop;
            return true;
        }
    }
    return false;
}

std::vector<std::size_t> Renderer::entityTouchingClips(std::size_t entity) const
{
    std::vector<std::size_t> out;
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        return out;
    }
    std::vector<std::size_t> subtree;
    collectSubtreeNodes(entity, subtree);
    // M25-02: a duplicated skeleton resolves its prototype's channel nodes
    // onto its own joints, so it reports the same touching clips as its source.
    const std::unordered_map<int, int>* nodeRemap = duplicateNodeMapFor(entity);
    for (std::size_t clip = 0; clip < scene_.animations.size(); ++clip) {
        const bool touches = std::any_of(
            scene_.animations[clip].channels.begin(),
            scene_.animations[clip].channels.end(),
            [&subtree, nodeRemap](const asset::AnimationChannel& channel) {
                int node = channel.node;
                if (nodeRemap != nullptr) {
                    const auto found = nodeRemap->find(node);
                    if (found != nodeRemap->end()) {
                        node = found->second;
                    }
                }
                return node >= 0 && std::find(subtree.begin(),
                    subtree.end(), static_cast<std::size_t>(node))
                    != subtree.end();
            });
        if (touches) {
            out.push_back(clip);
        }
    }
    return out;
}

// ---- M24: TAA resolve knobs, clip layers and FIFO clip events -------------

bool Renderer::setTaaParams(float historyWeight, float sharpening,
    std::string& error)
{
    if (!taaEnabled_) {
        error = "TAA parameters require TAA to be enabled.";
        return false;
    }
    if (!std::isfinite(historyWeight) || !std::isfinite(sharpening)) {
        error = "TAA parameters must be finite.";
        return false;
    }
    taaHistoryWeight_ = std::clamp(historyWeight, 0.0f, 0.98f);
    taaSharpening_ = std::clamp(sharpening, 0.0f, 1.0f);
    return true;
}

bool Renderer::getTaaParams(float& historyWeight, float& sharpening) const
{
    if (!taaEnabled_) {
        return false;
    }
    historyWeight = taaHistoryWeight_;
    sharpening = taaSharpening_;
    return true;
}

bool Renderer::setEntityClipLayer(std::size_t entity,
    const animation::LayerParams& params, std::string& error)
{
    if (!sceneReady_ || pendingLoad() || scene_.animations.empty()) {
        error = "clip layers require a ready scene with animation clips.";
        return false;
    }
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        error = "entity is not part of the scene.";
        return false;
    }
    if (!animationLayers_.setLayer(static_cast<std::uint32_t>(entity), params,
            scene_.animations.size(), error)) {
        return false;
    }
    // First successful layer set clears the legacy single-clip binding.
    unbindEntityClip(entity);
    applyMixerPose(animationTime_);
    applyPoseDerivedState(true);
    return true;
}

bool Renderer::clearEntityClipLayer(std::size_t entity, std::uint32_t layer,
    std::string& error)
{
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        error = "entity is not part of the scene.";
        return false;
    }
    if (!animationLayers_.clearLayer(static_cast<std::uint32_t>(entity), layer,
            error)) {
        return false;
    }
    applyMixerPose(animationTime_);
    applyPoseDerivedState(true);
    return true;
}

bool Renderer::crossfadeEntityClip(std::size_t entity, std::uint32_t clip,
    std::uint32_t flags, float startTime, float speed, float duration,
    std::string& error)
{
    if (!sceneReady_ || pendingLoad() || scene_.animations.empty()) {
        error = "crossfade requires a ready scene with animation clips.";
        return false;
    }
    if (entity >= scene_.nodes.size() || !scene_.nodes[entity].inScene) {
        error = "entity is not part of the scene.";
        return false;
    }
    if (!animationLayers_.crossfade(static_cast<std::uint32_t>(entity), clip,
            flags, startTime, speed, duration, scene_.animations.size(), error)) {
        return false;
    }
    unbindEntityClip(entity);
    applyMixerPose(animationTime_);
    applyPoseDerivedState(true);
    return true;
}

bool Renderer::addClipEvent(const animation::EventDesc& desc,
    std::string& error)
{
    if (!sceneReady_ || pendingLoad() ||
        desc.clip >= scene_.animations.size()) {
        error = "clip_index is out of range or the scene is not ready.";
        return false;
    }
    return animationLayers_.addEvent(desc,
        scene_.animations[desc.clip].duration, error);
}

bool Renderer::pollClipEvents(std::uint32_t entity,
    animation::EventTrigger* out, std::uint32_t capacity,
    std::uint32_t& outCount)
{
    return animationLayers_.pollEvents(entity, out, capacity, outCount);
}

bool Renderer::advanceSlots(float deltaSeconds)
{
    bool moved = false;
    for (AnimationSlot& slot : animationSlots_) {
        if (slot.paused || slot.speed <= 0.0f
            || slot.clip >= scene_.animations.size()) {
            continue;
        }
        const float duration =
            scene_.animations[slot.clip].duration;
        const float next = asset::advanceAnimationTime(
            slot.time, duration, deltaSeconds, slot.speed, slot.loop);
        if (next != slot.time) {
            slot.time = next;
            moved = true;
        }
    }
    return moved;
}

void Renderer::advanceAnimation(float deltaSeconds)
{
    // M24: advance the layer table once per fixed tick and emit forward
    // crossing events (layer ascending, event time ascending).
    const bool hasLayers = animationLayers_.entityCount() > 0u;
    const bool hasEvents = animationLayers_.eventCount() > 0u;
    if (hasLayers || hasEvents) {
        std::vector<float> clipDurations;
        clipDurations.reserve(scene_.animations.size());
        for (const asset::Animation& clip : scene_.animations) {
            clipDurations.push_back(clip.duration);
        }
        animationLayers_.advance(deltaSeconds, clipDurations);
        if (deltaSeconds > 0.0f && animationLayers_.eventCount() > 0u) {
            for (const AnimationSlot& slot : animationSlots_) {
                if (slot.paused || slot.speed <= 0.0f ||
                    animationLayers_.hasLayers(static_cast<std::uint32_t>(slot.node)) ||
                    slot.clip >= clipDurations.size()) {
                    continue;
                }
                const float duration = clipDurations[slot.clip];
                if (!(duration > 0.0f)) {
                    continue;
                }
                const float next = asset::advanceAnimationTime(
                    slot.time, duration, deltaSeconds, slot.speed, slot.loop);
                for (const animation::EventDesc& desc :
                    animationLayers_.eventsForClip(static_cast<std::uint32_t>(slot.clip))) {
                    if (animation::crossedEventTime(
                            slot.time, next, desc.time, duration, slot.loop)) {
                        animationLayers_.pushLegacyEvent(
                            static_cast<std::uint32_t>(slot.node),
                            animation::EventTrigger{
                                static_cast<std::uint32_t>(slot.clip),
                                desc.event_id, 0u, desc.time });
                    }
                }
            }
        }
    }
    // 槽先推进（各自 speed/paused/loop），随后全局时钟的一次 mixer 应用
    // 连带把新槽时间画出来；全局停走时槽移动仍需一次应用。
    const bool slotsMoved = advanceSlots(deltaSeconds);
    if (animationIndex_ < 0 || animationPaused_ || animationSpeed_ <= 0.0f ||
        animationDuration_ <= 0.0f) {
        if (hasLayers || slotsMoved) {
            applyMixerPose(animationTime_);
            applyPoseDerivedState(true);
        }
        return;
    }
    const float next = asset::advanceAnimationTime(
        animationTime_,
        animationDuration_,
        deltaSeconds,
        animationSpeed_,
        animationLoop_);
    if (next == animationTime_ && !slotsMoved && !hasLayers) {
        return;
    }
    animationTime_ = next;
    applyAnimationTime(animationTime_);
}

// Tier A runtime tunables (M8-00). Each one stores into config_ and re-derives
// the member the frame path reads, with the expression initialize uses, so the
// next load tail restores the host's value rather than the startup one. Log lines
// mark a change that actually happened; an unchanged write is silent.
void Renderer::applyShadowSwitches()
{
    shadowsEnabled_ = config_.shadows || config_.shadowDebug ||
        config_.shadowMapDebug || config_.shadowFrustumDebug;
}

void Renderer::setCameraMode(CameraMode mode)
{
    if (config_.cameraMode == mode && camera_.mode() == mode) {
        return;
    }
    config_.cameraMode = mode;
    camera_.setMode(mode, window_);
    logInfo("Knob: camera mode %s", camera_.modeName());
}

void Renderer::setCameraView(
    const glm::vec3& position,
    const glm::vec3& target,
    const glm::vec3& up)
{
    camera_.setPoseOverride(position, target, up);
}

void Renderer::cameraView(glm::vec3& position, glm::vec3& target, glm::vec3& up) const
{
    if (camera_.hasPoseOverride()) {
        camera_.poseOverride(position, target, up);
        return;
    }
    position = camera_.position();
    target = position + camera_.forward();
    up = glm::vec3(0.0f, 1.0f, 0.0f);
}

void Renderer::resetCameraView()
{
    if (!camera_.hasPoseOverride()) {
        return;
    }
    camera_.clearPoseOverride();
    if (!sceneReady_) {
        return;
    }
    const float aspect =
        targetWidth_ > 0 && targetHeight_ > 0
        ? static_cast<float>(targetWidth_) / static_cast<float>(targetHeight_)
        : 16.0f / 9.0f;
    camera_.frame(scene_.boundsMin, scene_.boundsMax, config_.cameraMode, aspect);
}

void Renderer::setBloomThreshold(float threshold)
{
    const float stored = std::max(threshold, 0.0f);
    if (config_.bloomThreshold == threshold && bloomThreshold_ == stored) {
        return;
    }
    config_.bloomThreshold = threshold;
    bloomThreshold_ = stored;
    logInfo("Knob: bloom threshold %.3f", bloomThreshold_);
}

void Renderer::setBloomIntensity(float intensity)
{
    const float stored = std::max(intensity, 0.0f);
    if (config_.bloomIntensity == intensity && bloomIntensity_ == stored) {
        return;
    }
    config_.bloomIntensity = intensity;
    bloomIntensity_ = stored;
    logInfo("Knob: bloom intensity %.3f", bloomIntensity_);
}

void Renderer::setShadowsEnabled(bool enabled)
{
    if (config_.shadows == enabled) {
        return;
    }
    config_.shadows = enabled;
    applyShadowSwitches();
    logInfo("Knob: shadows %s", shadowsEnabled_ ? "on" : "off");
}

void Renderer::setShadowDebug(bool enabled)
{
    if (config_.shadowDebug == enabled) {
        return;
    }
    config_.shadowDebug = enabled;
    applyShadowSwitches();
    logInfo("Knob: shadow debug %s (shadow pass %s)",
        enabled ? "on" : "off",
        shadowsEnabled_ ? "on" : "off");
}

void Renderer::setShadowMapDebug(bool enabled)
{
    if (config_.shadowMapDebug == enabled) {
        return;
    }
    config_.shadowMapDebug = enabled;
    applyShadowSwitches();
    // The same suppression initialize applies: the shadow map view replaces whole
    // pixels, so the transmission channel has to leave the frame with them.
    transmissionEnabled_ = config_.transmission &&
        !(debugShading(config_.debugView) || enabled);
    logInfo("Knob: shadow map view %s (shadow pass %s, transmission %s)",
        enabled ? "on" : "off",
        shadowsEnabled_ ? "on" : "off",
        transmissionEnabled_ ? "on" : "off");
}

void Renderer::setShadowBias(float bias)
{
    const float stored = std::max(bias, 0.0f);
    if (config_.shadowBias == bias && shadowBias_ == stored) {
        return;
    }
    config_.shadowBias = bias;
    shadowBias_ = stored;
    logInfo("Knob: shadow bias %.5f", shadowBias_);
}

void Renderer::setShadowNormalOffsetTexels(float texels)
{
    const float stored = std::max(texels, 0.0f);
    if (config_.shadowNormalOffsetTexels == texels &&
        shadowNormalOffsetTexels_ == stored) {
        return;
    }
    config_.shadowNormalOffsetTexels = texels;
    shadowNormalOffsetTexels_ = stored;
    logInfo("Knob: shadow normal offset %.3f texels", shadowNormalOffsetTexels_);
}

void Renderer::setShadowPcfRadius(float radius)
{
    const float stored = std::max(radius, 0.0f);
    if (config_.shadowPcfRadius == radius && shadowPcfRadius_ == stored) {
        return;
    }
    config_.shadowPcfRadius = radius;
    shadowPcfRadius_ = stored;
    logInfo("Knob: shadow PCF radius %.3f texels", shadowPcfRadius_);
}

void Renderer::setShadowCascadeLambda(float lambda)
{
    const float stored = shadow::sanitizeLambda(lambda);
    if (config_.shadowCascadeLambda == lambda && shadowCascadeLambda_ == stored) {
        return;
    }
    config_.shadowCascadeLambda = lambda;
    shadowCascadeLambda_ = stored;
    logInfo("Knob: shadow cascade lambda %.3f", shadowCascadeLambda_);
}

void Renderer::setShadowCascadeMaxDistance(float distance)
{
    const float stored = std::isfinite(distance) ? std::max(distance, 0.0f) : 0.0f;
    if (config_.shadowCascadeMaxDistance == distance && shadowCascadeMaxDistance_ == stored) {
        return;
    }
    config_.shadowCascadeMaxDistance = distance;
    shadowCascadeMaxDistance_ = stored;
    logInfo("Knob: shadow cascade max distance %.3f world units", shadowCascadeMaxDistance_);
}

void Renderer::setShadowCascadeBlend(float blend)
{
    const float stored = shadow::sanitizeBlend(blend);
    if (config_.shadowCascadeBlend == blend && shadowCascadeBlend_ == stored) {
        return;
    }
    config_.shadowCascadeBlend = blend;
    shadowCascadeBlend_ = stored;
    logInfo("Knob: shadow cascade blend %.3f", shadowCascadeBlend_);
}

void Renderer::setAoIntensity(float intensity)
{
    if (config_.aoIntensity == intensity) {
        return;
    }
    config_.aoIntensity = intensity;
    logInfo("Knob: AO intensity %.3f", config_.aoIntensity);
}

void Renderer::setAoRadius(float radius)
{
    if (config_.aoRadius == radius) {
        return;
    }
    config_.aoRadius = radius;
    logInfo("Knob: AO radius %.3f view units", config_.aoRadius);
}

void Renderer::setInstancingEnabled(bool enabled)
{
    if (config_.instancing == enabled) {
        return;
    }
    config_.instancing = enabled;
    instancingEnabled_ = enabled;
    logInfo("Knob: instancing %s", instancingEnabled_ ? "on" : "off");
}

void Renderer::setLodEnabled(bool enabled)
{
    if (config_.lod == enabled) {
        return;
    }
    config_.lod = enabled;
    lodEnabled_ = enabled;
    logInfo("Knob: LOD %s", lodEnabled_ ? "on" : "off");
}

void Renderer::setLodMaxLevel(int level)
{
    const std::uint32_t stored = static_cast<std::uint32_t>(
        std::clamp(level, 0, static_cast<int>(lod::kMaxLevels) - 1));
    if (config_.lodMaxLevel == level && lodMaxLevel_ == stored) {
        return;
    }
    config_.lodMaxLevel = level;
    lodMaxLevel_ = stored;
    logInfo("Knob: LOD max level %u", lodMaxLevel_);
}

void Renderer::setAnimationSpeed(float speed)
{
    const float stored = std::clamp(speed, 0.0f, 10.0f);
    if (config_.animationSpeed == speed && animationSpeed_ == stored) {
        return;
    }
    config_.animationSpeed = speed;
    animationSpeed_ = stored;
    logInfo("Knob: animation speed %.3f", animationSpeed_);
}

void Renderer::setPassTimingsEnabled(bool enabled)
{
    if (config_.passTimings == enabled) {
        return;
    }
    config_.passTimings = enabled;
    passTimingsEnabled_ = enabled;
    logInfo("Knob: pass timings %s", passTimingsEnabled_ ? "on" : "off");
}

void Renderer::setLoadBudgetKib(std::uint32_t kib)
{
    if (config_.loadBudgetKib == kib) {
        return;
    }
    config_.loadBudgetKib = kib;
    logInfo("Knob: load budget %u KiB per frame (clamped 64-262144 at use)", kib);
}

void Renderer::setLoadTimeSliceMs(std::uint32_t ms)
{
    if (config_.loadTimeSliceMs == ms) {
        return;
    }
    config_.loadTimeSliceMs = ms;
    logInfo("Knob: load time slice %u ms per frame (clamped 1-500 at use)", ms);
}

// Tier B behind the libmr C ABI (M8-00 batch E3). The six writes below that touch
// a member do it because the frame path reads that member and nothing else would
// carry the request; the eight that touch only config_ are read again by the next
// load tail, which is where initializeSkinning, initializeMorph, initializeAnimation,
// prepareLights and the two B-2 rebuilds consume them. Both shapes replay the two
// couplings initialize applies, so a runtime write cannot produce a frame that the
// command line could not have started with.
void Renderer::setBloomEnabled(bool enabled)
{
    if (config_.bloom == enabled) {
        return;
    }
    config_.bloom = enabled;
    // The debug views that replace lighting also replace the pixels bloom works
    // on, so they keep it out of the frame whatever the request says.
    bloomEnabled_ = enabled && !debugShading(config_.debugView);
    logInfo("Knob: bloom request %s (pass %s)",
        enabled ? "on" : "off",
        bloomEnabled_ ? "on" : "off");
}

void Renderer::setFxaaEnabled(bool enabled)
{
    if (config_.fxaa == enabled) {
        return;
    }
    config_.fxaa = enabled;
    fxaaEnabled_ = enabled && !debugShading(config_.debugView);
    logInfo("Knob: FXAA request %s (pass %s)",
        enabled ? "on" : "off",
        fxaaEnabled_ ? "on" : "off");
}

void Renderer::setOitEnabled(bool enabled)
{
    if (config_.oit == enabled) {
        return;
    }
    config_.oit = enabled;
    oitEnabled_ = enabled && !debugShading(config_.debugView);
    // The OIT weight target only exists while this is on, and MSAA was probed
    // against the state initialize found; a reprobe is not part of this channel.
    logInfo("Knob: OIT request %s (pass %s)",
        enabled ? "on" : "off",
        oitEnabled_ ? "on" : "off");
}

void Renderer::setTransmissionEnabled(bool enabled)
{
    if (config_.transmission == enabled) {
        return;
    }
    config_.transmission = enabled;
    transmissionEnabled_ = enabled &&
        !(debugShading(config_.debugView) || config_.shadowMapDebug);
    logInfo("Knob: transmission request %s (pass %s)",
        enabled ? "on" : "off",
        transmissionEnabled_ ? "on" : "off");
}

void Renderer::setTaaEnabled(bool enabled)
{
    if (config_.taa == enabled) {
        return;
    }
    config_.taa = enabled;
    // The resolve needs a single-sample depth buffer to reproject through; a
    // renderer created with MSAA 2/4/8 keeps the request but never the pass.
    const bool refused = enabled && msaaSamples_ != 1;
    taaEnabled_ = enabled && !refused && !debugShading(config_.debugView);
    taaPhase_ = 0;
    for (FrameResources& frame : frames_) {
        frame.taaIndex = 0;
        frame.taaHistoryValid = false;
        frame.taaPrevViewProjection = glm::mat4(1.0f);
    }
    if (!taaEnabled_) {
        // The pair only exists while the pass is on: leaving it resident would
        // hold 16 B/px with nothing writing it, and a re-enable has to rebuild
        // the depth target with SAMPLER anyway.
        std::vector<gpu::Texture> retiredTextures;
        std::vector<gpu::Buffer> retiredBuffers;
        std::vector<gpu::TransferBuffer> retiredTransfers;
        retiredTextures.reserve(frames_.size() * 3);
        for (FrameResources& frame : frames_) {
            retiredTextures.push_back(std::move(frame.taaColor[0]));
            retiredTextures.push_back(std::move(frame.taaColor[1]));
            retiredTextures.push_back(std::move(frame.motionTarget));
            retiredBuffers.push_back(std::move(frame.motionDrawBuffer));
            retiredBuffers.push_back(std::move(frame.prevSkinPaletteBuffer));
            retiredBuffers.push_back(std::move(frame.prevMorphStateBuffer));
            retiredTransfers.push_back(std::move(frame.motionDrawTransfer));
        }
        retireTargets(std::move(retiredTextures), std::move(retiredBuffers),
            std::move(retiredTransfers));
    }
    logInfo("Knob: TAA request %s (pass %s)%s",
        enabled ? "on" : "off",
        taaEnabled_ ? "on" : "off",
        refused ? "; msaa must be 1" : "");
}

void Renderer::setSkinningEnabled(bool enabled)
{
    if (config_.skinning == enabled) {
        return;
    }
    config_.skinning = enabled;
    logInfo("Knob: skinning request %s (applies on the next scene load)",
        enabled ? "on" : "off");
}

void Renderer::setMorphEnabled(bool enabled)
{
    if (config_.morph == enabled) {
        return;
    }
    config_.morph = enabled;
    logInfo("Knob: morph request %s (applies on the next scene load)",
        enabled ? "on" : "off");
}

void Renderer::setIblEnabled(bool enabled)
{
    if (config_.ibl == enabled) {
        return;
    }
    config_.ibl = enabled;
    logInfo("Knob: image-based lighting request %s (rebuilt on the next scene load)",
        enabled ? "on" : "off");
}

void Renderer::setShadowMapSize(int size)
{
    if (config_.shadowMapSize == size) {
        return;
    }
    config_.shadowMapSize = size;
    logInfo("Knob: shadow map size request %d (clamped 256-4096 and rebuilt on the next scene load)",
        size);
}

void Renderer::setShadowCascades(std::uint32_t cascades)
{
    if (config_.shadowCascades == cascades) {
        return;
    }
    config_.shadowCascades = cascades;
    logInfo("Knob: shadow cascade count request %u (clamped 1-4 and rebuilt on the next scene load)",
        static_cast<unsigned>(cascades));
}

void Renderer::setAnimationEnabled(bool enabled)
{
    if (config_.animation == enabled) {
        return;
    }
    config_.animation = enabled;
    logInfo("Knob: animation request %s (applies on the next scene load)",
        enabled ? "on" : "off");
}

void Renderer::setAnimationSelection(const std::string& selection)
{
    if (config_.animationSelection == selection) {
        return;
    }
    config_.animationSelection = selection;
    logInfo("Knob: animation clip request '%s' (applies on the next scene load)",
        selection.empty() ? "<default>" : selection.c_str());
}

void Renderer::setLodDebug(bool enabled)
{
    if (config_.lodDebug == enabled) {
        return;
    }
    config_.lodDebug = enabled;
    logInfo("Knob: LOD overlay request %s (its buffers are built on the next scene load)",
        enabled ? "on" : "off");
}

void Renderer::setDebugView(DebugView view)
{
    if (config_.debugView == view) {
        return;
    }
    config_.debugView = view;
    // The same two couplings initialize applies, replayed for the view that is
    // now current: a shading-replacing view bypasses three post passes and the
    // transmission channel, and leaving it restores what each request asked for.
    const bool taaWasEnabled = taaEnabled_;
    if (debugShading(view)) {
        oitEnabled_ = false;
        bloomEnabled_ = false;
        fxaaEnabled_ = false;
        // M16-05: a debug view must show the raw value, never a temporally
        // blended one; the request stays in config_ and returns with the view.
        taaEnabled_ = false;
    } else {
        oitEnabled_ = config_.oit;
        bloomEnabled_ = config_.bloom;
        fxaaEnabled_ = config_.fxaa;
        taaEnabled_ = config_.taa && msaaSamples_ == 1;
    }
    if (taaEnabled_ != taaWasEnabled) {
        // The frames the bypass drew never updated the history, so the first
        // frame after the view flips starts a fresh cycle.
        resetTaaHistory();
    }
    transmissionEnabled_ = config_.transmission &&
        !(debugShading(view) || config_.shadowMapDebug);
    logInfo("Knob: debug view %s (OIT %s, bloom %s, FXAA %s, transmission %s)",
        debugViewName(view),
        oitEnabled_ ? "on" : "off",
        bloomEnabled_ ? "on" : "off",
        fxaaEnabled_ ? "on" : "off",
        transmissionEnabled_ ? "on" : "off");
}

void Renderer::setShadowFrustumDebug(bool enabled)
{
    if (config_.shadowFrustumDebug == enabled) {
        return;
    }
    config_.shadowFrustumDebug = enabled;
    // Like the other three shadow views this one ORs the shadow pass open, and
    // only the tail fills the line buffer the view draws from.
    applyShadowSwitches();
    logInfo("Knob: shadow frustum view %s (shadow pass %s, lines on the next scene load)",
        enabled ? "on" : "off",
        shadowsEnabled_ ? "on" : "off");
}

// Host line list (M11-05 E5). The array is read here and nowhere else: the
// library keeps its own copy, so the host may free or rewrite it the moment
// mr_overlay_set_lines returns. Nothing is recorded on the command list from
// this call -- the draw that first needs the new generation uploads it -- which
// is what keeps a write outside the frame path cheap and safe. The count is
// already capped by the facade; an empty list also releases the device pair so
// a session that clears its gizmo stops owning 32 MiB it cannot draw with.
void Renderer::setHostLines(const LineVertex* vertices, std::uint32_t count,
    bool depthTested)
{
    if (count == 0) {
        hostLines_.clear();
    } else {
        hostLines_.assign(vertices, vertices + count);
    }
    hostLinesDepthTested_ = depthTested;
    ++hostLineGeneration_;
    if (hostLines_.empty()) {
        releaseHostLineBuffers();
    }
}

void Renderer::setLightScale(float scale)
{
    if (config_.lightScale == scale) {
        return;
    }
    config_.lightScale = scale;
    logInfo("Knob: light scale request %.3f (the key light is baked on the next scene load)",
        scale);
}

// The four tier-C requests of M8-00 batch E4. Each one is stored and reported
// here, and the load tail is what turns it into stages and pipelines: the AO
// twins and the prepass at ensureSceneShaders' screenAo block, the narrow
// material stages behind the tier count of the opaque pipelines, the shading
// family through prepareLights and the null-slot half of
// ensureVariantPipelines. None of them releases anything, which is why the C
// facade gates the write to a load window instead of letting a frame start
// selecting stages that were never built.
void Renderer::setScreenAoEnabled(bool enabled)
{
    if (config_.screenAo == enabled) {
        return;
    }
    config_.screenAo = enabled;
    logInfo("Knob: screen-space AO request %s (AO stages, prepass and targets on the next load tail)",
        enabled ? "on" : "off");
}

void Renderer::setMaterialTierEnabled(bool enabled)
{
    if (config_.materialTier == enabled) {
        return;
    }
    config_.materialTier = enabled;
    logInfo("Knob: narrow material tiers request %s (two extra stages and their pipelines on the next load tail)",
        enabled ? "on" : "off");
}

void Renderer::setForwardPlusMode(cluster::ForwardPlusMode mode)
{
    if (config_.forwardPlus == mode) {
        return;
    }
    config_.forwardPlus = mode;
    const char* name = mode == cluster::ForwardPlusMode::On
        ? "forced on"
        : (mode == cluster::ForwardPlusMode::Off ? "forced off" : "auto");
    logInfo("Knob: forward-plus mode request %s (the stage family is chosen by the next load tail)",
        name);
}

void Renderer::setGltfLightsEnabled(bool enabled)
{
    if (config_.gltfLights == enabled) {
        return;
    }
    config_.gltfLights = enabled;
    logInfo("Knob: imported lights request %s (the light bake and the family it picks land on the next load tail)",
        enabled ? "on" : "off");
}

bool Renderer::rebuildStaleResources(std::string& error)
{
    const int requestedShadowMapSize = std::clamp(config_.shadowMapSize, 256, 4096);
    const std::uint32_t requestedCascades = shadow::sanitizeCascadeCount(config_.shadowCascades);
    if (requestedShadowMapSize != shadowMapSize_ || requestedCascades != shadowCascadeCount_) {
        // The tail's caller has waited every frame fence, which is what makes
        // dropping the live map here as safe as the scratch streams above it.
        shadowMapSize_ = requestedShadowMapSize;
        shadowCascadeCount_ = requestedCascades;
        shadowMap_.reset();
        shadowSampler_.reset();
        if (!createShadowResources(error)) {
            error = "Shadow map rebuild: " + error;
            return false;
        }
        logInfo("Knob: shadow map rebuilt at %dx%d x %u cascade(s)",
            shadowMapSize_, shadowMapSize_, shadowCascadeCount_);
    }

    if (config_.ibl != iblResourcesRequested_) {
        releaseIblResources();
        if (!createIblResources(error)) {
            error = "IBL rebuild: " + error;
            return false;
        }
        if (sky_.mode == SkyMode::Runtime) {
            legacyIblEnabled_ = iblEnabled_;
        }
        logInfo("Knob: image-based lighting rebuilt for request %s",
            config_.ibl ? "on" : "off");
    }
    return true;
}

// Loads the stages a scene draw needs: one vertex shader per variant the scene
// actually draws with plus the three shared fragment stages. Anything already
// loaded is kept, so a swap only builds the variants the new scene adds.
bool Renderer::ensureSceneShaders(std::string& error)
{
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }

    static constexpr std::array<const char*, kVertexVariants> kSceneVertexFiles = {
        "scene", "scene_morph", "scene_skin", "scene_skin_morph" };
    static constexpr std::array<const char*, kVertexVariants> kShadowVertexFiles = {
        "shadow", "shadow_morph", "shadow_skin", "shadow_skin_morph" };
    // Vertex storage binds densely from slot 0, so the count is whatever the
    // variant declares: the palette, then the deltas and the per-draw state.
    static constexpr std::array<Uint32, kVertexVariants> kVariantStorageBuffers = {
        0, 2, 1, 3 };

    for (std::size_t index = 0; index < kVertexVariants; ++index) {
        if ((neededVariants_ & variantBit(static_cast<VertexVariant>(index))) == 0) {
            continue;
        }
        if (sceneVertexShaders_[index] && shadowVertexShaders_[index]) {
            continue;
        }
        const Uint32 storageBuffers = kVariantStorageBuffers[index];
        const std::string sceneVertexPath = joinPath(
            config_.shaderDir,
            std::string(kSceneVertexFiles[index]) + ".vert." + extension);
        const std::string shadowVertexPath = joinPath(
            config_.shaderDir,
            std::string(kShadowVertexFiles[index]) + ".vert." + extension);
        if (!device_->createShader(
                sceneVertexPath,
                SDL_GPU_SHADERSTAGE_VERTEX,
                "VSMain",
                0,
                1,
                sceneVertexShaders_[index],
                error,
                storageBuffers)
            || !device_->createShader(
                shadowVertexPath,
                SDL_GPU_SHADERSTAGE_VERTEX,
                "VSMain",
                0,
                1,
                shadowVertexShaders_[index],
                error,
                storageBuffers)) {
            return false;
        }
    }

    if (!sceneFragmentShader_ && !device_->createShader(
        joinPath(config_.shaderDir, "scene.frag." + extension),
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        "PSMain",
        shader::kSceneFragmentSamplersFull,
        3,
        sceneFragmentShader_,
        error)) {
        return false;
    }
    // The M6-04 narrow stages are the same entry compiled over a shorter
    // material prefix, so each one is created with the sampler count its own
    // declaration block ends up with. They only exist while the switch is on,
    // and only the opaque pipelines of the legacy family ever bind them.
    if (config_.materialTier) {
        static constexpr std::array<const char*, shader::kMaterialTierCount - 1u>
            kTierShaderNames = { "scene_mat1.frag.", "scene_mat0.frag." };
        for (std::size_t index = 0; index < sceneTierFragmentShaders_.size(); ++index) {
            const shader::MaterialTier tier =
                static_cast<shader::MaterialTier>(index + 1u);
            if (!sceneTierFragmentShaders_[index] && !device_->createShader(
                joinPath(config_.shaderDir, kTierShaderNames[index] + extension),
                SDL_GPU_SHADERSTAGE_FRAGMENT,
                "PSMain",
                shader::kSceneFragmentSamplers[static_cast<std::size_t>(tier)],
                3,
                sceneTierFragmentShaders_[index],
                error)) {
                return false;
            }
        }
    }
    if (!oitFragmentShader_ && !device_->createShader(
        joinPath(config_.shaderDir, "oit.frag." + extension),
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        "PSMain",
        shader::kSceneFragmentSamplersFull,
        3,
        oitFragmentShader_,
        error)) {
        return false;
    }
    if (transmissionNeeded_ && !transmissionFragmentShader_ && !device_->createShader(
        joinPath(config_.shaderDir, "transmission.frag." + extension),
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        "PSMain",
        shader::kTransmissionFragmentSamplers,
        4,
        transmissionFragmentShader_,
        error)) {
        return false;
    }
    // The Forward+ family keeps the same sampler and uniform counts and adds
    // the four cluster storage buffers, so the material bindings above stay
    // untouched. Only the active family's stages are created; the narrow tiers
    // have no Forward+ twin, so its opaque stage stays the twelve-map entry.
    if (forwardPlusActive_ && !sceneFpFragmentShader_ && !device_->createShader(
        joinPath(config_.shaderDir, "scene_fp.frag." + extension),
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        "PSMain",
        shader::kSceneFragmentSamplersFull,
        3,
        sceneFpFragmentShader_,
        error,
        4)) {
        return false;
    }
    if (forwardPlusActive_ && !oitFpFragmentShader_ && !device_->createShader(
        joinPath(config_.shaderDir, "oit_fp.frag." + extension),
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        "PSMain",
        shader::kSceneFragmentSamplersFull,
        3,
        oitFpFragmentShader_,
        error,
        4)) {
        return false;
    }
    if (forwardPlusActive_ && transmissionNeeded_ && !transmissionFpFragmentShader_ &&
        !device_->createShader(
            joinPath(config_.shaderDir, "transmission_fp.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            shader::kTransmissionFragmentSamplers,
            4,
            transmissionFpFragmentShader_,
            error,
            4)) {
        return false;
    }
    // The M6-03 AO twins. Each one is the entry above with MR_SCREEN_AO defined,
    // which adds exactly one read-only storage buffer on top of the family's
    // storage range: the legacy stages put the AO term at slot 0 and Forward+
    // appends it after the four cluster buffers.
    if (config_.screenAo) {
        const Uint32 aoStorageLegacy =
            shader::kAoStorageSlotLegacy + shader::kAoFragmentStorageCount;
        const Uint32 aoStorageForwardPlus =
            shader::kAoStorageSlotForwardPlus + shader::kAoFragmentStorageCount;
        if (!sceneAoFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "scene_ao.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            shader::kSceneFragmentSamplersFull,
            3,
            sceneAoFragmentShader_,
            error,
            aoStorageLegacy)) {
            return false;
        }
        if (!oitAoFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "oit_ao.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            shader::kSceneFragmentSamplersFull,
            3,
            oitAoFragmentShader_,
            error,
            aoStorageLegacy)) {
            return false;
        }
        if (transmissionNeeded_ && !transmissionAoFragmentShader_ &&
            !device_->createShader(
                joinPath(config_.shaderDir, "transmission_ao.frag." + extension),
                SDL_GPU_SHADERSTAGE_FRAGMENT,
                "PSMain",
                shader::kTransmissionFragmentSamplers,
                4,
                transmissionAoFragmentShader_,
                error,
                aoStorageLegacy)) {
            return false;
        }
        if (forwardPlusActive_ && !sceneFpAoFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "scene_fp_ao.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            shader::kSceneFragmentSamplersFull,
            3,
            sceneFpAoFragmentShader_,
            error,
            aoStorageForwardPlus)) {
            return false;
        }
        if (forwardPlusActive_ && !oitFpAoFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "oit_fp_ao.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            shader::kSceneFragmentSamplersFull,
            3,
            oitFpAoFragmentShader_,
            error,
            aoStorageForwardPlus)) {
            return false;
        }
        if (forwardPlusActive_ && transmissionNeeded_ &&
            !transmissionFpAoFragmentShader_ && !device_->createShader(
                joinPath(config_.shaderDir, "transmission_fp_ao.frag." + extension),
                SDL_GPU_SHADERSTAGE_FRAGMENT,
                "PSMain",
                shader::kTransmissionFragmentSamplers,
                4,
                transmissionFpAoFragmentShader_,
                error,
                aoStorageForwardPlus)) {
            return false;
        }
        // The depth-normal prepass is fragment-only and reuses the scene vertex
        // shaders above: one sampler for the MASK cutout and two uniform
        // buffers, the view matrix and the material factors.
        if (!prepassFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "prepass.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            shader::kPrepassFragmentSamplers,
            shader::kPrepassFragmentUniformBuffers,
            prepassFragmentShader_,
            error)) {
            return false;
        }
    }
    if (!shadowFragmentShader_ && !device_->createShader(
        joinPath(config_.shaderDir, "shadow.frag." + extension),
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        "PSMain",
        1,
        1,
        shadowFragmentShader_,
        error)) {
        return false;
    }
    return true;
}

bool Renderer::loadShaders(std::string& error)
{
    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }

    if (!ensureSceneShaders(error)) {
        return false;
    }

    const std::string skyVertexPath = joinPath(config_.shaderDir, "sky.vert." + extension);
    const std::string skyFragmentPath = joinPath(config_.shaderDir, "sky.frag." + extension);
    const std::string tonemapVertexPath = joinPath(config_.shaderDir, "tonemap.vert." + extension);
    const std::string tonemapFragmentPath = joinPath(config_.shaderDir, "tonemap.frag." + extension);
    const std::string shadowMapDebugVertexPath =
        joinPath(config_.shaderDir, "shadowmap_debug.vert." + extension);
    const std::string shadowMapDebugFragmentPath =
        joinPath(config_.shaderDir, "shadowmap_debug.frag." + extension);
    const std::string overlayLineVertexPath =
        joinPath(config_.shaderDir, "overlay_line.vert." + extension);
    const std::string overlayLineFragmentPath =
        joinPath(config_.shaderDir, "overlay_line.frag." + extension);
    const std::string spriteVertexPath =
        joinPath(config_.shaderDir, "sprite.vert." + extension);
    const std::string spriteFragmentPath =
        joinPath(config_.shaderDir, "sprite.frag." + extension);
    const std::string vegetationVertexPath =
        joinPath(config_.shaderDir, "vegetation.vert." + extension);
    const std::string vegetationFragmentPath =
        joinPath(config_.shaderDir, "vegetation.frag." + extension);
    const std::string skyCubeVertexPath =
        joinPath(config_.shaderDir, "sky_cube.vert." + extension);
    const std::string skyCubeFragmentPath =
        joinPath(config_.shaderDir, "sky_cube.frag." + extension);
    const std::string iblFilterVertexPath =
        joinPath(config_.shaderDir, "ibl_filter.vert." + extension);
    const std::string iblFilterFragmentPath =
        joinPath(config_.shaderDir, "ibl_filter.frag." + extension);
    const std::string brdfLutVertexPath = joinPath(config_.shaderDir, "brdf_lut.vert." + extension);
    const std::string brdfLutFragmentPath =
        joinPath(config_.shaderDir, "brdf_lut.frag." + extension);
    const std::string bloomPrefilterVertexPath =
        joinPath(config_.shaderDir, "bloom_prefilter.vert." + extension);
    const std::string bloomPrefilterFragmentPath =
        joinPath(config_.shaderDir, "bloom_prefilter.frag." + extension);
    const std::string bloomDownsampleVertexPath =
        joinPath(config_.shaderDir, "bloom_downsample.vert." + extension);
    const std::string bloomDownsampleFragmentPath =
        joinPath(config_.shaderDir, "bloom_downsample.frag." + extension);
    const std::string bloomUpsampleVertexPath =
        joinPath(config_.shaderDir, "bloom_upsample.vert." + extension);
    const std::string bloomUpsampleFragmentPath =
        joinPath(config_.shaderDir, "bloom_upsample.frag." + extension);
    const std::string fxaaVertexPath = joinPath(config_.shaderDir, "fxaa.vert." + extension);
    const std::string fxaaFragmentPath = joinPath(config_.shaderDir, "fxaa.frag." + extension);
    const std::string taaVertexPath = joinPath(config_.shaderDir, "taa.vert." + extension);
    const std::string taaFragmentPath = joinPath(config_.shaderDir, "taa.frag." + extension);

    return device_->createShader(
               skyVertexPath,
               SDL_GPU_SHADERSTAGE_VERTEX,
               "VSMain",
               0,
               0,
               skyVertexShader_,
               error)
        && device_->createShader(
            skyFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            skyFragmentShader_,
            error)
        && device_->createShader(
            tonemapVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            tonemapVertexShader_,
            error)
        && device_->createShader(
            tonemapFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            5,
            1,
            tonemapFragmentShader_,
            error)
        && device_->createShader(
            shadowMapDebugVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            shadowMapDebugVertexShader_,
            error)
        && device_->createShader(
            shadowMapDebugFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            shadowMapDebugFragmentShader_,
            error)
        && device_->createShader(
            overlayLineVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            1,
            overlayLineVertexShader_,
            error)
        && device_->createShader(
            overlayLineFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            0,
            0,
            overlayLineFragmentShader_,
            error)
        && device_->createShader(
            spriteVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            1,
            spriteVertexShader_,
            error)
        && device_->createShader(
            spriteFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            0,
            spriteFragmentShader_,
            error)
        && device_->createShader(
            vegetationVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            1,
            vegetationVertexShader_,
            error)
        && device_->createShader(
            vegetationFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            2,
            1,
            vegetationFragmentShader_,
            error)
        && device_->createShader(
            skyCubeVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            skyCubeVertexShader_,
            error)
        && device_->createShader(
            skyCubeFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            0,
            1,
            skyCubeFragmentShader_,
            error)
        && device_->createShader(
            iblFilterVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            iblFilterVertexShader_,
            error)
        && device_->createShader(
            iblFilterFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            iblFilterFragmentShader_,
            error)
        && device_->createShader(
            brdfLutVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            brdfLutVertexShader_,
            error)
        && device_->createShader(
            brdfLutFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            0,
            0,
            brdfLutFragmentShader_,
            error)
        && device_->createShader(
            bloomPrefilterVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            bloomPrefilterVertexShader_,
            error)
        && device_->createShader(
            bloomPrefilterFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            4,
            1,
            bloomPrefilterFragmentShader_,
            error)
        && device_->createShader(
            bloomDownsampleVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            bloomDownsampleVertexShader_,
            error)
        && device_->createShader(
            bloomDownsampleFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            bloomDownsampleFragmentShader_,
            error)
        && device_->createShader(
            bloomUpsampleVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            bloomUpsampleVertexShader_,
            error)
        && device_->createShader(
            bloomUpsampleFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            bloomUpsampleFragmentShader_,
            error)
        && device_->createShader(
            fxaaVertexPath,
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            fxaaVertexShader_,
            error)
        && device_->createShader(
            fxaaFragmentPath,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            1,
            1,
            fxaaFragmentShader_,
            error)
        // M16-01: loaded only when the pass is on, so the default run keeps the
        // exact shader and pipeline set every historical gate measured.
        && (!taaEnabled_
            || (device_->createShader(
                    taaVertexPath,
                    SDL_GPU_SHADERSTAGE_VERTEX,
                    "VSMain",
                    0,
                    0,
                    taaVertexShader_,
                    error)
                && device_->createShader(
                    taaFragmentPath,
                    SDL_GPU_SHADERSTAGE_FRAGMENT,
                    "PSMain",
                    4,
                    1,
                    taaFragmentShader_,
                    error)));
}

// Builds the scene and depth-only pipelines of every needed variant whose slots
// are still empty. Pipelines are a variant cache shared by every slot, so a
// swap adds variants without ever destroying the ones already compiled.
bool Renderer::ensureVariantPipelines(
    std::string& error,
    std::uint32_t* createdScene,
    std::uint32_t* createdShadow,
    std::uint32_t* createdPrepass)
{
    static constexpr std::array<const char*, kBatchPipelines> kBatchNames = {
        "opaque", "blend", "oit", "transmission" };

    Uint32 scenePipelineCount = 0;
    Uint32 shadowPipelineCount = 0;
    Uint32 prepassPipelineCount = 0;
    for (std::size_t index = 0; index < kVertexVariants; ++index) {
        const VertexVariant variant = static_cast<VertexVariant>(index);
        if ((neededVariants_ & variantBit(variant)) == 0) {
            continue;
        }
        const std::string suffix = variantSuffix(variant);
        if (!shadowPipelines_[index]) {
            if (!createShadowPipeline(
                    ("shadow" + suffix).c_str(),
                    variant,
                    shadowPipelines_[index],
                    error)) {
                return false;
            }
            ++shadowPipelineCount;
        }

        for (std::size_t kind = 0; kind < kBatchPipelines; ++kind) {
            const BatchPipeline batch = static_cast<BatchPipeline>(kind);
            if (batch == BatchPipeline::Transmission && !transmissionNeeded_) {
                continue;
            }
            for (std::size_t family = 0; family < 2; ++family) {
                // Only the active shading family exists at runtime; the other
                // family's 32 slots stay null so a swap cannot draw through a
                // pipeline whose fragment stage was never created.
                const bool forwardPlus = family != 0u;
                if (forwardPlus != forwardPlusActive_) {
                    continue;
                }
                // Narrow material tiers are opaque pipelines of the legacy
                // family, and only while the switch is on; everything else
                // keeps its single twelve-map block.
                const std::size_t tierCount =
                    batch == BatchPipeline::Opaque && !forwardPlus && config_.materialTier
                        ? shader::kMaterialTierCount
                        : 1u;
                for (std::size_t tierIndex = 0; tierIndex < tierCount; ++tierIndex) {
                    const shader::MaterialTier tier =
                        static_cast<shader::MaterialTier>(tierIndex);
                    // The AO twins sit one block deeper, and only for the
                    // twelve-map entry: a narrow stage has no AO product.
                    const std::size_t aoCount =
                        config_.screenAo && tierIndex == 0u ? 2u : 1u;
                    for (std::size_t aoIndex = 0; aoIndex < aoCount; ++aoIndex) {
                        const bool screenAo = aoIndex != 0u;
                        for (Uint32 side = 0; side < 2; ++side) {
                            SDL_GPUGraphicsPipeline*& slot = scenePipelines_[
                                scenePipelineSlot(
                                    variant, batch, forwardPlus, tier, screenAo) + side];
                            if (slot) {
                                continue;
                            }
                            const std::string debugName =
                                std::string("scene-") + kBatchNames[kind] +
                                tierSuffix(tier) +
                                (side ? "-cull-none" : "-cull-back") + suffix +
                                (forwardPlus ? "-fp" : "") +
                                (screenAo ? "-ao" : "");
                            if (!createScenePipeline(
                                    debugName.c_str(),
                                    batch,
                                    side != 0,
                                    variant,
                                    forwardPlus,
                                    tier,
                                    screenAo,
                                    slot,
                                    error)) {
                                return false;
                            }
                            ++scenePipelineCount;
                        }
                    }
                }
            }
        }

        // The prepass draws the same vertex stage, so its two pipelines belong
        // to this variant's lazy block: an asset that never skins also never
        // compiles a skinned prepass.
        if (config_.screenAo) {
            for (Uint32 side = 0; side < 2; ++side) {
                SDL_GPUGraphicsPipeline*& slot =
                    prepassPipelines_[index * 2u + side];
                if (slot) {
                    continue;
                }
                const std::string debugName =
                    std::string("prepass") + (side ? "-cull-none" : "-cull-back") + suffix;
                if (!createPrepassPipeline(
                        debugName.c_str(),
                        side != 0,
                        variant,
                        slot,
                        error)) {
                    return false;
                }
                ++prepassPipelineCount;
            }
        }
    }

    // The cluster compute pipeline belongs to the active family like the
    // fragment stages above; an inactive scene never creates it.
    if (forwardPlusActive_ && !ensureClusterPipeline(error)) {
        return false;
    }
    // Same laziness for the two AO stages: only an --ssao run compiles them.
    if (config_.screenAo && !ensureAoPipelines(error)) {
        return false;
    }

    if (createdScene) {
        *createdScene = scenePipelineCount;
    }
    if (createdShadow) {
        *createdShadow = shadowPipelineCount;
    }
    if (createdPrepass) {
        *createdPrepass = prepassPipelineCount;
    }
    return true;
}

bool Renderer::createPipelines(std::string& error)
{
    Uint32 scenePipelineCount = 0;
    Uint32 shadowPipelineCount = 0;
    Uint32 prepassPipelineCount = 0;
    if (!ensureVariantPipelines(
            error,
            &scenePipelineCount,
            &shadowPipelineCount,
            &prepassPipelineCount)
        || !createSkyPipeline(error)
        || !createFullscreenPipeline(
            tonemapVertexShader_.get(),
            tonemapFragmentShader_.get(),
            device_->swapchainFormat(),
            "tonemap-swapchain",
            tonemapSwapchainPipeline_,
            error)
        || !createFullscreenPipeline(
            tonemapVertexShader_.get(),
            tonemapFragmentShader_.get(),
            kScreenshotFormat,
            "tonemap-screenshot",
            tonemapScreenshotPipeline_,
            error)
        || !createFullscreenPipeline(
            shadowMapDebugVertexShader_.get(),
            shadowMapDebugFragmentShader_.get(),
            device_->swapchainFormat(),
            "shadowmap-debug-swapchain",
            shadowMapDebugSwapchainPipeline_,
            error)
        || !createFullscreenPipeline(
            shadowMapDebugVertexShader_.get(),
            shadowMapDebugFragmentShader_.get(),
            kScreenshotFormat,
            "shadowmap-debug-screenshot",
            shadowMapDebugScreenshotPipeline_,
            error)
        || !createFullscreenPipeline(
            bloomPrefilterVertexShader_.get(),
            bloomPrefilterFragmentShader_.get(),
            kHdrFormat,
            "bloom-prefilter",
            bloomPrefilterPipeline_,
            error)
        || !createFullscreenPipeline(
            bloomDownsampleVertexShader_.get(),
            bloomDownsampleFragmentShader_.get(),
            kHdrFormat,
            "bloom-downsample",
            bloomDownsamplePipeline_,
            error)
        || !createFullscreenPipeline(
            bloomUpsampleVertexShader_.get(),
            bloomUpsampleFragmentShader_.get(),
            kHdrFormat,
            "bloom-upsample",
            bloomUpsamplePipeline_,
            error,
            true)
        || !createFullscreenPipeline(
            fxaaVertexShader_.get(),
            fxaaFragmentShader_.get(),
            device_->swapchainFormat(),
            "fxaa-swapchain",
            fxaaSwapchainPipeline_,
            error)
        || !createFullscreenPipeline(
            fxaaVertexShader_.get(),
            fxaaFragmentShader_.get(),
            kScreenshotFormat,
            "fxaa-screenshot",
            fxaaScreenshotPipeline_,
            error)
        || (taaEnabled_ && !createFullscreenPipeline(
            taaVertexShader_.get(),
            taaFragmentShader_.get(),
            kHdrFormat,
            "taa",
            taaPipeline_,
            error))
        || !createOverlayLinePipeline(error, false, overlayLinePipeline_)
        || !createOverlayLinePipeline(error, true, hostLineDepthPipeline_)
        || !createSpriteResources(error)) {
        return false;
    }
    if (taaEnabled_) {
        logInfo("TAA pipeline: 1 resolve");
    }

    logInfo("Pipelines created: %u scene, %u shadow, sky, 2 tonemap, 2 shadow-map debug, "
            "3 bloom, 2 fxaa, 2 overlay line, sprite",
        scenePipelineCount,
        shadowPipelineCount);
    if (config_.screenAo) {
        logInfo("AO pipelines created: %u prepass, 2 compute", prepassPipelineCount);
    }
    logInfo("Pipeline cache: %zu miss(es), %zu hit(s), %zu live",
        pipelineCache_.misses(),
        pipelineCache_.hits(),
        pipelineCache_.size());
    return true;
}

// The scene vertex family's input table: the geometry stream, the instance
// payload and whatever attributes a variant adds on top. The shading pipelines
// and the M6-03 depth-normal prepass bind the same two buffers with the same
// layout, so both build their state here and cannot drift apart.
Uint32 fillSceneVertexInput(
    Renderer::VertexVariant variant,
    SDL_GPUVertexBufferDescription* vertexBuffers,
    SDL_GPUVertexAttribute* attributes,
    bool includeColor = false)
{
    const bool skinned = Renderer::variantSkinned(variant);
    const bool morphed = Renderer::variantMorphed(variant);

    vertexBuffers[0].slot = 0;
    vertexBuffers[0].pitch = sizeof(asset::Vertex);
    vertexBuffers[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    vertexBuffers[1].slot = 1;
    vertexBuffers[1].pitch = sizeof(shader::SceneDrawVS);
    // SDL_GPU validates instance_step_rate == 0 and steps instances by one
    // unconditionally, so the field is left at its zero-initialised value.
    vertexBuffers[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;

    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset = static_cast<Uint32>(offsetof(asset::Vertex, position));

    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[1].offset = static_cast<Uint32>(offsetof(asset::Vertex, normal));

    attributes[2].location = 2;
    attributes[2].buffer_slot = 0;
    attributes[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[2].offset = static_cast<Uint32>(offsetof(asset::Vertex, uv));

    attributes[3].location = 3;
    attributes[3].buffer_slot = 0;
    attributes[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[3].offset = static_cast<Uint32>(offsetof(asset::Vertex, tangent));

    attributes[4].location = 4;
    attributes[4].buffer_slot = 0;
    attributes[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[4].offset = static_cast<Uint32>(offsetof(asset::Vertex, color));

    Uint32 attributeCount = 5;
    if (skinned) {
        attributes[5].location = 5;
        attributes[5].buffer_slot = 0;
        attributes[5].format = SDL_GPU_VERTEXELEMENTFORMAT_UINT4;
        attributes[5].offset = static_cast<Uint32>(offsetof(asset::Vertex, joints));

        attributes[6].location = 6;
        attributes[6].buffer_slot = 0;
        attributes[6].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
        attributes[6].offset = static_cast<Uint32>(offsetof(asset::Vertex, weights));

        attributeCount = 7;
        if (!morphed) {
            // The skinned vertex shader reads only the palette offset from the
            // shared instance payload; the model and normal matrices are ignored.
            attributes[7].location = 7;
            attributes[7].buffer_slot = 1;
            attributes[7].format = SDL_GPU_VERTEXELEMENTFORMAT_UINT;
            attributes[7].offset = static_cast<Uint32>(
                offsetof(shader::SceneDrawVS, skinOffset));
            attributeCount = 8;
        }
    } else {
        // Locations 5..12 are the instance-rate matrix columns read by scene.slang.
        for (int column = 0; column < 4; ++column) {
            SDL_GPUVertexAttribute& attribute = attributes[5 + column];
            attribute.location = static_cast<Uint32>(5 + column);
            attribute.buffer_slot = 1;
            attribute.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
            attribute.offset = static_cast<Uint32>(
                offsetof(shader::SceneDrawVS, model) + column * sizeof(glm::vec4));
        }
        for (int column = 0; column < 4; ++column) {
            SDL_GPUVertexAttribute& attribute = attributes[9 + column];
            attribute.location = static_cast<Uint32>(9 + column);
            attribute.buffer_slot = 1;
            attribute.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
            attribute.offset = static_cast<Uint32>(
                offsetof(shader::SceneDrawVS, normalMatrix) + column * sizeof(glm::vec4));
        }
        attributeCount = 13;
    }
    if (morphed) {
        // skinOffset and morphOffset are adjacent uint fields of the instance
        // payload, so one uint2 feeds the morph shader its whole block index.
        SDL_GPUVertexAttribute& attribute = attributes[attributeCount];
        attribute.location = 13;
        attribute.buffer_slot = 1;
        attribute.format = SDL_GPU_VERTEXELEMENTFORMAT_UINT2;
        attribute.offset = static_cast<Uint32>(
            offsetof(shader::SceneDrawVS, skinOffset));
        ++attributeCount;
    }
    if (includeColor) {
        // Only the shading pipelines declare location 14; prepass, shadow and
        // motion keep their shorter input signatures.
        SDL_GPUVertexAttribute& attribute = attributes[attributeCount];
        attribute.location = 14;
        attribute.buffer_slot = 1;
        attribute.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
        attribute.offset = static_cast<Uint32>(offsetof(shader::SceneDrawVS, color));
        ++attributeCount;
    }
    return attributeCount;
}

bool Renderer::createScenePipeline(
    const char* debugName,
    BatchPipeline kind,
    bool doubleSided,
    VertexVariant variant,
    bool forwardPlus,
    shader::MaterialTier tier,
    bool screenAo,
    SDL_GPUGraphicsPipeline*& pipeline,
    std::string& error)
{
    const bool blend = batchBlends(kind);
    const bool oitTargets = batchUsesOitTargets(kind);

    SDL_GPUVertexBufferDescription vertexBuffers[2]{};
    SDL_GPUVertexAttribute attributes[15]{};
    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = vertexBuffers;
    vertexInputState.num_vertex_buffers = 2;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes =
        fillSceneVertexInput(variant, vertexBuffers, attributes, true);

    SDL_GPUColorTargetDescription colorTargets[2]{};
    colorTargets[0].format = kHdrFormat;
    if (blend) {
        colorTargets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        colorTargets[0].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        colorTargets[0].blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        colorTargets[0].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        colorTargets[0].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        colorTargets[0].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        colorTargets[0].blend_state.enable_blend = true;
    }

    Uint32 numColorTargets = 1;
    if (oitTargets) {
        // Accumulation is additive on both targets, which is what removes the
        // draw-order dependency: layer sums do not care which order they arrive
        // in. The second target carries the weight sum and the summed ln(1 - alpha).
        numColorTargets = 2;
        colorTargets[1].format = kOitWeightsFormat;
        for (SDL_GPUColorTargetDescription& target : colorTargets) {
            target.blend_state.enable_blend = true;
            target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
    }

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = colorTargets;
    targetInfo.num_color_targets = numColorTargets;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = sceneVertexShaders_[static_cast<std::size_t>(variant)].get();
    // The AO twins are the entries above recompiled with MR_SCREEN_AO defined,
    // so the batch and the family pick the object and `screenAo` picks the twin.
    // A narrow tier never reaches here with AO on: `opaqueTier` pins it to Full.
    const gpu::Shader& fragmentShader = oitTargets
        ? (screenAo
                ? (forwardPlus ? oitFpAoFragmentShader_ : oitAoFragmentShader_)
                : (forwardPlus ? oitFpFragmentShader_ : oitFragmentShader_))
        : (kind == BatchPipeline::Transmission
                ? (screenAo
                        ? (forwardPlus
                                ? transmissionFpAoFragmentShader_
                                : transmissionAoFragmentShader_)
                        : (forwardPlus
                                ? transmissionFpFragmentShader_
                                : transmissionFragmentShader_))
                : (screenAo
                        ? (forwardPlus
                                ? sceneFpAoFragmentShader_
                                : sceneAoFragmentShader_)
                        : (forwardPlus
                                ? sceneFpFragmentShader_
                                : opaqueFragmentShaderFor(tier))));
    pipelineInfo.fragment_shader = fragmentShader.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode =
        doubleSided ? SDL_GPU_CULLMODE_NONE : SDL_GPU_CULLMODE_BACK;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = sampleCount_;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = batchWritesDepth(kind);
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties(debugName);
    pipelineInfo.props = properties;

    gpu::GraphicsPipelineKey key{};
    key.vertexShader = pipelineInfo.vertex_shader;
    key.fragmentShader = pipelineInfo.fragment_shader;
    key.vertexLayout = static_cast<std::uint8_t>(variant);
    key.kind = pipelineKindFor(kind);
    key.doubleSided =
        pipelineInfo.rasterizer_state.cull_mode == SDL_GPU_CULLMODE_NONE;
    key.colorTargetCount = static_cast<std::uint8_t>(numColorTargets);
    for (Uint32 index = 0; index < numColorTargets; ++index) {
        key.colorFormats[index] = colorTargets[index].format;
    }
    key.depthFormat = targetInfo.depth_stencil_format;
    key.depthCompare = pipelineInfo.depth_stencil_state.compare_op;
    key.depthWrite = pipelineInfo.depth_stencil_state.enable_depth_write;
    key.depthTest = pipelineInfo.depth_stencil_state.enable_depth_test;
    key.sampleCount = pipelineInfo.multisample_state.sample_count;

    std::string factoryError;
    gpu::GraphicsPipeline& cached = pipelineCache_.acquire(key, [&] {
        SDL_GPUGraphicsPipeline* handle =
            SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
        if (!handle) {
            factoryError = std::string("SDL_CreateGPUGraphicsPipeline failed for ")
                + debugName + ": " + SDL_GetError();
            return gpu::GraphicsPipeline{};
        }
        return gpu::GraphicsPipeline(device_->handle(), handle);
    });
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!cached) {
        error = factoryError;
        return false;
    }

    pipeline = cached.get();
    return true;
}

bool Renderer::createSkyPipeline(std::string& error)
{
    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = skyVertexShader_.get();
    pipelineInfo.fragment_shader = skyFragmentShader_.get();
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.multisample_state.sample_count = sampleCount_;
    // The fullscreen triangle is emitted on the far plane and drawn as the first
    // geometry of the HDR pass. Depth writes stay off, so it acts as a background
    // that every later opaque or blended draw composites over.
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = false;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties("sky");
    pipelineInfo.props = properties;
    SDL_GPUGraphicsPipeline* handle =
        SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for sky: ") + SDL_GetError();
        return false;
    }

    skyPipeline_ = gpu::GraphicsPipeline(device_->handle(), handle);
    return true;
}

bool Renderer::createShadowPipeline(
    const char* debugName,
    VertexVariant variant,
    SDL_GPUGraphicsPipeline*& pipeline,
    std::string& error)
{
    const bool skinned = variantSkinned(variant);
    const bool morphed = variantMorphed(variant);

    SDL_GPUVertexBufferDescription vertexBuffers[2]{};
    vertexBuffers[0].slot = 0;
    vertexBuffers[0].pitch = sizeof(asset::Vertex);
    vertexBuffers[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    vertexBuffers[1].slot = 1;
    vertexBuffers[1].pitch = sizeof(shader::SceneDrawVS);
    // SDL_GPU validates instance_step_rate == 0 and steps instances by one
    // unconditionally, so the field is left at its zero-initialised value.
    vertexBuffers[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;

    SDL_GPUVertexAttribute attributes[8]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset = static_cast<Uint32>(offsetof(asset::Vertex, position));

    attributes[1].location = 2;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[1].offset = static_cast<Uint32>(offsetof(asset::Vertex, uv));

    attributes[2].location = 4;
    attributes[2].buffer_slot = 0;
    attributes[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[2].offset = static_cast<Uint32>(offsetof(asset::Vertex, color));

    Uint32 attributeCount = 3;
    if (skinned) {
        attributes[3].location = 5;
        attributes[3].buffer_slot = 0;
        attributes[3].format = SDL_GPU_VERTEXELEMENTFORMAT_UINT4;
        attributes[3].offset = static_cast<Uint32>(offsetof(asset::Vertex, joints));

        attributes[4].location = 6;
        attributes[4].buffer_slot = 0;
        attributes[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
        attributes[4].offset = static_cast<Uint32>(offsetof(asset::Vertex, weights));

        attributeCount = 5;
        if (!morphed) {
            attributes[5].location = 7;
            attributes[5].buffer_slot = 1;
            attributes[5].format = SDL_GPU_VERTEXELEMENTFORMAT_UINT;
            attributes[5].offset = static_cast<Uint32>(
                offsetof(shader::SceneDrawVS, skinOffset));
            attributeCount = 6;
        }
    } else {
        // Depth-only shading needs the model columns only, but it reads the same
        // instance buffer as the scene pipelines, so the pitch stays shared.
        for (int column = 0; column < 4; ++column) {
            SDL_GPUVertexAttribute& attribute = attributes[3 + column];
            attribute.location = static_cast<Uint32>(5 + column);
            attribute.buffer_slot = 1;
            attribute.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
            attribute.offset = static_cast<Uint32>(
                offsetof(shader::SceneDrawVS, model) + column * sizeof(glm::vec4));
        }
        attributeCount = 7;
    }
    if (morphed) {
        SDL_GPUVertexAttribute& attribute = attributes[attributeCount];
        attribute.location = 13;
        attribute.buffer_slot = 1;
        attribute.format = SDL_GPU_VERTEXELEMENTFORMAT_UINT2;
        attribute.offset = static_cast<Uint32>(
            offsetof(shader::SceneDrawVS, skinOffset));
        ++attributeCount;
    }

    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = vertexBuffers;
    vertexInputState.num_vertex_buffers = 2;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes = attributeCount;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = nullptr;
    targetInfo.num_color_targets = 0;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = shadowVertexShaders_[static_cast<std::size_t>(variant)].get();
    pipelineInfo.fragment_shader = shadowFragmentShader_.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = true;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties(debugName);
    pipelineInfo.props = properties;

    gpu::GraphicsPipelineKey key{};
    key.vertexShader = pipelineInfo.vertex_shader;
    key.fragmentShader = pipelineInfo.fragment_shader;
    key.vertexLayout = static_cast<std::uint8_t>(variant);
    key.kind = gpu::PipelineKind::Shadow;
    key.doubleSided =
        pipelineInfo.rasterizer_state.cull_mode == SDL_GPU_CULLMODE_NONE;
    key.colorTargetCount = 0;
    key.depthFormat = targetInfo.depth_stencil_format;
    key.depthCompare = pipelineInfo.depth_stencil_state.compare_op;
    key.depthWrite = pipelineInfo.depth_stencil_state.enable_depth_write;
    key.depthTest = pipelineInfo.depth_stencil_state.enable_depth_test;
    key.sampleCount = pipelineInfo.multisample_state.sample_count;

    std::string factoryError;
    gpu::GraphicsPipeline& cached = pipelineCache_.acquire(key, [&] {
        SDL_GPUGraphicsPipeline* handle =
            SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
        if (!handle) {
            factoryError = std::string("SDL_CreateGPUGraphicsPipeline failed for ")
                + debugName + ": " + SDL_GetError();
            return gpu::GraphicsPipeline{};
        }
        return gpu::GraphicsPipeline(device_->handle(), handle);
    });
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!cached) {
        error = factoryError;
        return false;
    }

    pipeline = cached.get();
    return true;
}

// The M6-03 depth-normal prepass: the scene vertex stage over a fragment stage
// that writes view distance and view normal into one RGBA16F target. It always
// renders single-sample, even while the shading pass uses MSAA, because the AO
// compute stage reads gbuffer texels by index; the depth that goes with it is
// written and never sampled, so it lives on its own rather than sharing the
// multisample shading depth.
bool Renderer::createPrepassPipeline(
    const char* debugName,
    bool doubleSided,
    VertexVariant variant,
    SDL_GPUGraphicsPipeline*& pipeline,
    std::string& error)
{
    SDL_GPUVertexBufferDescription vertexBuffers[2]{};
    SDL_GPUVertexAttribute attributes[14]{};
    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = vertexBuffers;
    vertexInputState.num_vertex_buffers = 2;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes =
        fillSceneVertexInput(variant, vertexBuffers, attributes);

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader =
        sceneVertexShaders_[static_cast<std::size_t>(variant)].get();
    pipelineInfo.fragment_shader = prepassFragmentShader_.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode =
        doubleSided ? SDL_GPU_CULLMODE_NONE : SDL_GPU_CULLMODE_BACK;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = true;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties(debugName);
    pipelineInfo.props = properties;

    gpu::GraphicsPipelineKey key{};
    key.vertexShader = pipelineInfo.vertex_shader;
    key.fragmentShader = pipelineInfo.fragment_shader;
    key.vertexLayout = static_cast<std::uint8_t>(variant);
    key.kind = gpu::PipelineKind::Prepass;
    key.doubleSided =
        pipelineInfo.rasterizer_state.cull_mode == SDL_GPU_CULLMODE_NONE;
    key.colorTargetCount = 1;
    key.colorFormats[0] = colorTarget.format;
    key.depthFormat = targetInfo.depth_stencil_format;
    key.depthCompare = pipelineInfo.depth_stencil_state.compare_op;
    key.depthWrite = pipelineInfo.depth_stencil_state.enable_depth_write;
    key.depthTest = pipelineInfo.depth_stencil_state.enable_depth_test;
    key.sampleCount = pipelineInfo.multisample_state.sample_count;

    std::string factoryError;
    gpu::GraphicsPipeline& cached = pipelineCache_.acquire(key, [&] {
        SDL_GPUGraphicsPipeline* handle =
            SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
        if (!handle) {
            factoryError = std::string("SDL_CreateGPUGraphicsPipeline failed for ")
                + debugName + ": " + SDL_GetError();
            return gpu::GraphicsPipeline{};
        }
        return gpu::GraphicsPipeline(device_->handle(), handle);
    });
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!cached) {
        error = factoryError;
        return false;
    }

    pipeline = cached.get();
    return true;
}

bool Renderer::createFullscreenPipeline(
    SDL_GPUShader* vertexShader,
    SDL_GPUShader* fragmentShader,
    SDL_GPUTextureFormat format,
    const char* debugName,
    gpu::GraphicsPipeline& pipeline,
    std::string& error,
    bool additiveBlend)
{
    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = format;
    if (additiveBlend) {
        colorTarget.blend_state.enable_blend = true;
        colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    }

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    targetInfo.has_depth_stencil_target = false;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = vertexShader;
    pipelineInfo.fragment_shader = fragmentShader;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties(debugName);
    pipelineInfo.props = properties;
    SDL_GPUGraphicsPipeline* handle =
        SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }

    if (!handle) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") + debugName + ": " +
            SDL_GetError();
        return false;
    }

    pipeline = gpu::GraphicsPipeline(device_->handle(), handle);
    return true;
}

bool Renderer::ensureVegetationPipeline(std::string& error)
{
    static_assert(sizeof(VegetationVertex) == 80, "VegetationVertex drifted from 80 B");
    if (vegetationPipeline_) {
        return true;
    }
    if (!vegetationVertexShader_ || !vegetationFragmentShader_) {
        error = "The vegetation shaders were not loaded.";
        return false;
    }

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    samplerInfo.min_lod = 0.0f;
    samplerInfo.max_lod = 0.0f;
    SDL_GPUSampler* samplerHandle = SDL_CreateGPUSampler(device_->handle(), &samplerInfo);
    if (!samplerHandle) {
        error = "SDL_CreateGPUSampler failed for vegetation-bark: " + std::string(SDL_GetError());
        return false;
    }
    vegetationSampler_ = gpu::Sampler(device_->handle(), samplerHandle);

    SDL_GPUVertexBufferDescription bufferDescription{};
    bufferDescription.slot = 0;
    bufferDescription.pitch = sizeof(VegetationVertex);
    bufferDescription.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attributes[6]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset = static_cast<Uint32>(offsetof(VegetationVertex, position));
    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[1].offset = static_cast<Uint32>(offsetof(VegetationVertex, normal));
    attributes[2].location = 2;
    attributes[2].buffer_slot = 0;
    attributes[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[2].offset = static_cast<Uint32>(offsetof(VegetationVertex, color));
    attributes[3].location = 3;
    attributes[3].buffer_slot = 0;
    attributes[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[3].offset = static_cast<Uint32>(offsetof(VegetationVertex, uv));
    attributes[4].location = 4;
    attributes[4].buffer_slot = 0;
    attributes[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[4].offset = static_cast<Uint32>(offsetof(VegetationVertex, wind));
    attributes[5].location = 5;
    attributes[5].buffer_slot = 0;
    attributes[5].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[5].offset = static_cast<Uint32>(offsetof(VegetationVertex, hang));

    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = &bufferDescription;
    vertexInputState.num_vertex_buffers = 1;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes = 6;

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;
    colorTarget.blend_state.enable_blend = false;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = vegetationVertexShader_.get();
    pipelineInfo.fragment_shader = vegetationFragmentShader_.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = sampleCount_;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = true;
    pipelineInfo.target_info = targetInfo;
    pipelineInfo.props = createPipelineProperties("treegen-vegetation");
    SDL_GPUGraphicsPipeline* handle =
        SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (pipelineInfo.props) {
        SDL_DestroyProperties(pipelineInfo.props);
    }
    if (!handle) {
        error = "SDL_CreateGPUGraphicsPipeline failed for treegen-vegetation: " +
            std::string(SDL_GetError());
        return false;
    }
    vegetationPipeline_ = gpu::GraphicsPipeline(device_->handle(), handle);
    return true;
}

bool Renderer::setVegetationMesh(const VegetationMesh& mesh, std::string& error)
{
    if (!device_) {
        error = "Device is not initialized.";
        return false;
    }
    if (!ensureVegetationPipeline(error)) {
        return false;
    }
    clearVegetationMesh();
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return true;
    }
    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_VERTEX,
            mesh.vertices.data(),
            static_cast<Uint32>(mesh.vertices.size() * sizeof(VegetationVertex)),
            vegetationVertexBuffer_,
            error) ||
        !device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_INDEX,
            mesh.indices.data(),
            static_cast<Uint32>(mesh.indices.size() * sizeof(std::uint32_t)),
            vegetationIndexBuffer_,
            error)) {
        clearVegetationMesh();
        return false;
    }
    // Three-band atlas: band 0 leaf / plant atlas (or the 25-view 204 px impostor
    // cells), band 1 bark albedo (+ POM height in alpha), band 2 cut-end ring
    // pictures. Companion aux atlas keeps bark normal.xy / roughness / AO in band
    // 1; the other bands stay neutral. Regular meshes keep 512² bands so per-edit
    // uploads stay cheap; the impostor widens all bands to 1024² for its 204 px
    // captured views.
    constexpr Uint32 kBandCount = 3;
    constexpr Uint32 kImpostorBand = 1024;
    const bool hasImpostorAtlas =
        mesh.impostorPigment.size() == static_cast<size_t>(kImpostorBand) * kImpostorBand * 4u &&
        mesh.impostorDetails.size() == static_cast<size_t>(kImpostorBand) * kImpostorBand * 4u;
    const Uint32 kBand = hasImpostorAtlas ? kImpostorBand : 512u;
    const Uint32 kAtlasH = kBand * kBandCount;
    if (hasImpostorAtlas || (mesh.barkWidth && mesh.barkHeight) || (mesh.leafWidth && mesh.leafHeight) ||
        (mesh.cutWidth && mesh.cutHeight)) {
        std::vector<std::uint8_t> atlas(static_cast<std::size_t>(kBand) * kAtlasH * 4u, 255);
        // Bilinear resample into one 512x512 band so 128/256/1024/2048 sources
        // keep their 0..1 UV mapping instead of being cropped.
        auto blitBand = [&](std::vector<std::uint8_t>& dst, const std::vector<std::uint8_t>& src,
                            Uint32 sw, Uint32 sh, Uint32 band) {
            if (!sw || !sh || src.size() < static_cast<std::size_t>(sw) * sh * 4u) return;
            const std::size_t base = static_cast<std::size_t>(band) * kBand * kBand * 4u;
            if (sw == kBand && sh == kBand) {
                std::memcpy(dst.data() + base, src.data(), static_cast<std::size_t>(kBand) * kBand * 4u);
                return;
            }
            for (Uint32 y = 0; y < kBand; ++y) {
                const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(sh) / kBand - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, static_cast<int>(sh) - 1);
                const int y1 = std::min(y0 + 1, static_cast<int>(sh) - 1);
                const float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
                for (Uint32 x = 0; x < kBand; ++x) {
                    const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(sw) / kBand - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, static_cast<int>(sw) - 1);
                    const int x1 = std::min(x0 + 1, static_cast<int>(sw) - 1);
                    const float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);
                    const std::uint8_t* p00 = src.data() + (static_cast<std::size_t>(y0) * sw + x0) * 4u;
                    const std::uint8_t* p10 = src.data() + (static_cast<std::size_t>(y0) * sw + x1) * 4u;
                    const std::uint8_t* p01 = src.data() + (static_cast<std::size_t>(y1) * sw + x0) * 4u;
                    const std::uint8_t* p11 = src.data() + (static_cast<std::size_t>(y1) * sw + x1) * 4u;
                    std::uint8_t* o = dst.data() + base + (static_cast<std::size_t>(y) * kBand + x) * 4u;
                    for (int c = 0; c < 4; ++c) {
                        const float top = static_cast<float>(p00[c]) +
                                          (static_cast<float>(p10[c]) - p00[c]) * fx;
                        const float bot = static_cast<float>(p01[c]) +
                                          (static_cast<float>(p11[c]) - p01[c]) * fx;
                        o[c] = static_cast<std::uint8_t>(
                            std::clamp(top + (bot - top) * fy + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
        };
        if (hasImpostorAtlas) {
            std::memcpy(atlas.data(), mesh.impostorPigment.data(),
                        static_cast<size_t>(kBand) * kBand * 4u);
        } else {
            blitBand(atlas, mesh.leafTex, mesh.leafWidth, mesh.leafHeight, 0);
        }
        blitBand(atlas, mesh.barkTex, mesh.barkWidth, mesh.barkHeight, 1);
        blitBand(atlas, mesh.cutTex, mesh.cutWidth, mesh.cutHeight, 2);
        // POM height rides in the bark band's alpha channel (unused once alphaTest=0).
        if (!mesh.barkHeightTex.empty() && mesh.barkWidth && mesh.barkHeight &&
            mesh.barkHeightTex.size() >= static_cast<std::size_t>(mesh.barkWidth) * mesh.barkHeight) {
            const Uint32 sw = mesh.barkWidth, sh = mesh.barkHeight;
            for (Uint32 y = 0; y < kBand; ++y) {
                const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(sh) / kBand - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, static_cast<int>(sh) - 1);
                const int y1 = std::min(y0 + 1, static_cast<int>(sh) - 1);
                const float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
                for (Uint32 x = 0; x < kBand; ++x) {
                    const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(sw) / kBand - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, static_cast<int>(sw) - 1);
                    const int x1 = std::min(x0 + 1, static_cast<int>(sw) - 1);
                    const float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);
                    const float h00 = mesh.barkHeightTex[static_cast<std::size_t>(y0) * sw + x0];
                    const float h10 = mesh.barkHeightTex[static_cast<std::size_t>(y0) * sw + x1];
                    const float h01 = mesh.barkHeightTex[static_cast<std::size_t>(y1) * sw + x0];
                    const float h11 = mesh.barkHeightTex[static_cast<std::size_t>(y1) * sw + x1];
                    const float top = h00 + (h10 - h00) * fx;
                    const float bot = h01 + (h11 - h01) * fx;
                    const float h = std::clamp(top + (bot - top) * fy + 0.5f, 0.0f, 255.0f);
                    atlas[((static_cast<std::size_t>(kBand + y) * kBand) + x) * 4u + 3u] =
                        static_cast<std::uint8_t>(h);
                }
            }
        }
        if (!device_->createTextureWithPixels(
                SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                SDL_GPU_TEXTUREUSAGE_SAMPLER,
                kBand,
                kAtlasH,
                atlas.data(),
                vegetationAtlas_,
                error)) {
            clearVegetationMesh();
            return false;
        }
        // Companion atlas: band 1 = bark aux (normal.xy, roughness, AO); the
        // leaf and cut bands stay a neutral flat normal.
        std::vector<std::uint8_t> auxAtlas(static_cast<std::size_t>(kBand) * kAtlasH * 4u, 255);
        for (std::size_t p = 0; p < auxAtlas.size(); p += 4u) {
            auxAtlas[p] = 128u; auxAtlas[p + 1] = 128u; auxAtlas[p + 2] = 255u; auxAtlas[p + 3] = 255u;
        }
        if (hasImpostorAtlas) {
            std::memcpy(auxAtlas.data(), mesh.impostorDetails.data(),
                        static_cast<size_t>(kBand) * kBand * 4u);
        } else {
            blitBand(auxAtlas, mesh.barkAuxTex, mesh.barkWidth, mesh.barkHeight, 1);
        }
        if (!device_->createTextureWithPixels(
                SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                SDL_GPU_TEXTUREUSAGE_SAMPLER,
                kBand,
                kAtlasH,
                auxAtlas.data(),
                vegetationAux_,
                error)) {
            clearVegetationMesh();
            return false;
        }
    }
    vegetationUnderside_ = mesh.underside;
    vegetationMaterial_ = mesh.material;
    vegetationVertexCount_ = static_cast<std::uint32_t>(mesh.vertices.size());
    vegetationIndexCount_ = static_cast<std::uint32_t>(mesh.indices.size());
    vegetationDraws_ = mesh.draws;
    vegetationHeight_ = mesh.height > 0.0f ? mesh.height : 1.0f;
    return true;
}

void Renderer::clearVegetationMesh()
{
    vegetationVertexBuffer_.reset();
    vegetationIndexBuffer_.reset();
    vegetationAtlas_.reset();
    vegetationAux_.reset();
    vegetationUnderside_ = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
    vegetationMaterial_ = glm::vec4(1.0f, 0.57f, 1.26f, 0.88f);
    vegetationVertexCount_ = 0;
    vegetationIndexCount_ = 0;
    vegetationDraws_.clear();
}

void Renderer::setVegetationWind(float time, float force, glm::vec2 breeze,
    float flutter, float flutterHz)
{
    vegetationTime_ = time;
    vegetationForce_ = force;
    vegetationBreeze_ = breeze;
    vegetationFlutter_ = flutter;
    vegetationFlutterHz_ = flutterHz;
}

void Renderer::setVegetationTransform(const glm::mat4& model)
{
    vegetationModel_ = model;
}

void Renderer::setVegetationLighting(glm::vec3 sunDir, glm::vec3 sunColor,
    glm::vec3 skyColor, glm::vec3 groundColor, glm::vec3 fogColor, float fogDensity)
{
    vegetationSunDir_ = sunDir;
    vegetationSunColor_ = sunColor;
    vegetationSkyColor_ = skyColor;
    vegetationGroundColor_ = groundColor;
    vegetationFogColor_ = fogColor;
    vegetationFogDensity_ = fogDensity;
}

void Renderer::drawVegetation(SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass, const shader::VegetationFrameVS& frameVS)
{
    if (!vegetationReady() || !vegetationPipeline_) {
        return;
    }
    SDL_BindGPUGraphicsPipeline(renderPass, vegetationPipeline_.get());
    SDL_GPUBufferBinding vertexBinding{ vegetationVertexBuffer_.get(), 0 };
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);
    SDL_GPUBufferBinding indexBinding{ vegetationIndexBuffer_.get(), 0 };
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_GPUTextureSamplerBinding textureBindings[2]{
        { vegetationAtlas_ ? vegetationAtlas_.get() : defaultWhiteSrgb_.get(), vegetationSampler_.get() },
        { vegetationAux_ ? vegetationAux_.get() : defaultWhiteSrgb_.get(), vegetationSampler_.get() } };
    SDL_BindGPUFragmentSamplers(renderPass, 0, textureBindings, 2);

    for (const VegetationDraw& draw : vegetationDraws_) {
        if (!draw.indexCount) {
            continue;
        }
        // A sole 4-vertex / 2-triangle leaf draw is the 25-view hemisphere
        // impostor uploaded by TreeGenStudio's LOD chain.
        const bool impostor = vegetationVertexCount_ == 4 && vegetationDraws_.size() == 1 &&
            draw.indexCount == 6 && draw.useLeaf && !draw.useBark && !draw.useCut;
        shader::VegetationFrameVS uniforms = frameVS;
        uniforms.windParams.w = draw.isLeaf ? 1.0f : 0.0f;
        uniforms.fogParams.z = impostor ? vegetationHeight_ * 0.5f : 0.0f;
        uniforms.fogParams.w = impostor ? 1.0f : 0.0f;
        uniforms.modelColumn0 = glm::vec4(vegetationModel_[0]);
        uniforms.modelColumn1 = glm::vec4(vegetationModel_[1]);
        uniforms.modelColumn2 = glm::vec4(vegetationModel_[2]);
        uniforms.modelColumn3 = glm::vec4(vegetationModel_[3]);
        shader::VegetationFramePS uniformsPS;
        uniformsPS.sunDir = glm::vec4(glm::normalize(vegetationSunDir_), 0.0f);
        uniformsPS.sunColor = glm::vec4(vegetationSunColor_, 1.0f);
        uniformsPS.skyColor = glm::vec4(vegetationSkyColor_, 1.0f);
        uniformsPS.groundColor = glm::vec4(vegetationGroundColor_, 1.0f);
        uniformsPS.fogColor = glm::vec4(vegetationFogColor_, 1.0f);
        uniformsPS.fogParams = glm::vec4(vegetationFogDensity_,
            draw.useBark && vegetationAtlas_ ? 1.0f : 0.0f,
            draw.useLeaf && vegetationAtlas_ ? 1.0f : 0.0f,
            draw.isLeaf ? 1.0f : 0.0f);
        uniformsPS.cameraPosition = frameVS.cameraPosition;
        uniformsPS.underColour = vegetationUnderside_;
        uniformsPS.materialParams = vegetationMaterial_;
        uniformsPS.channelFlags = glm::vec4(
            draw.useCut && vegetationAtlas_ ? 1.0f : 0.0f, impostor ? 1.0f : 0.0f, 0.0f, 0.0f);
        uniformsPS.viewProjection = frameVS.viewProjection;
        SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
        SDL_PushGPUFragmentUniformData(command, 0, &uniformsPS, sizeof(uniformsPS));
        SDL_DrawGPUIndexedPrimitives(renderPass, draw.indexCount, 1, draw.indexOffset, 0, 0);
        ++lastDrawCalls_;
    }
}

bool Renderer::createOverlayLinePipeline(std::string& error, bool depthTested,
    gpu::GraphicsPipeline& outPipeline)
{
    SDL_GPUVertexBufferDescription vertexBufferDescription{};
    vertexBufferDescription.slot = 0;
    vertexBufferDescription.pitch = sizeof(OverlayVertex);
    vertexBufferDescription.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attributes[2]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[0].offset = static_cast<Uint32>(offsetof(OverlayVertex, position));

    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[1].offset = static_cast<Uint32>(offsetof(OverlayVertex, color));

    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = &vertexBufferDescription;
    vertexInputState.num_vertex_buffers = 1;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes = 2;

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;
    colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.enable_blend = true;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = overlayLineVertexShader_.get();
    pipelineInfo.fragment_shader = overlayLineFragmentShader_.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_LINELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = sampleCount_;
    pipelineInfo.depth_stencil_state.compare_op = depthTested
        ? SDL_GPU_COMPAREOP_LESS_OR_EQUAL : SDL_GPU_COMPAREOP_ALWAYS;
    pipelineInfo.depth_stencil_state.enable_depth_test = depthTested;
    pipelineInfo.depth_stencil_state.enable_depth_write = false;
    pipelineInfo.target_info = targetInfo;

    const char* name = depthTested ? "host-line-depth" : "shadow-debug-overlay";
    SDL_PropertiesID properties = createPipelineProperties(name);
    pipelineInfo.props = properties;
    SDL_GPUGraphicsPipeline* handle =
        SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUGraphicsPipeline failed for ") + name + ": " +
            SDL_GetError();
        return false;
    }

    outPipeline = gpu::GraphicsPipeline(device_->handle(), handle);
    return true;
}

bool Renderer::createSpriteResources(std::string& error)
{
    static_assert(sizeof(SpriteInstance) == 56, "SpriteInstance drifted from 56 B");
    static_assert(
        offsetof(SpriteInstance, uvRect) == 40,
        "SpriteInstance.uvRect drifted from offset 40");

    if (!spriteVertexShader_ || !spriteFragmentShader_) {
        error = "The sprite shaders were not loaded.";
        return false;
    }

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.max_anisotropy = 1.0f;
    samplerInfo.min_lod = 0.0f;
    samplerInfo.max_lod = 1000.0f;

    SDL_PropertiesID samplerProperties = SDL_CreateProperties();
    if (samplerProperties) {
        SDL_SetStringProperty(
            samplerProperties,
            SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
            "sprite-linear");
        samplerInfo.props = samplerProperties;
    }
    SDL_GPUSampler* samplerHandle = SDL_CreateGPUSampler(device_->handle(), &samplerInfo);
    if (samplerProperties) {
        SDL_DestroyProperties(samplerProperties);
    }
    if (!samplerHandle) {
        error = "SDL_CreateGPUSampler failed for sprite-linear: " + std::string(SDL_GetError());
        return false;
    }
    spriteSampler_ = gpu::Sampler(device_->handle(), samplerHandle);

    SDL_GPUVertexBufferDescription bufferDescription{};
    bufferDescription.slot = 0;
    bufferDescription.pitch = sizeof(SpriteInstance);
    bufferDescription.input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;

    SDL_GPUVertexAttribute attributes[5]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset = static_cast<Uint32>(offsetof(SpriteInstance, position));
    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[1].offset = static_cast<Uint32>(offsetof(SpriteInstance, size));
    attributes[2].location = 2;
    attributes[2].buffer_slot = 0;
    attributes[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
    attributes[2].offset = static_cast<Uint32>(offsetof(SpriteInstance, rotation));
    attributes[3].location = 3;
    attributes[3].buffer_slot = 0;
    attributes[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[3].offset = static_cast<Uint32>(offsetof(SpriteInstance, color));
    attributes[4].location = 4;
    attributes[4].buffer_slot = 0;
    attributes[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[4].offset = static_cast<Uint32>(offsetof(SpriteInstance, uvRect));

    SDL_GPUVertexInputState vertexInputState{};
    vertexInputState.vertex_buffer_descriptions = &bufferDescription;
    vertexInputState.num_vertex_buffers = 1;
    vertexInputState.vertex_attributes = attributes;
    vertexInputState.num_vertex_attributes = 5;

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = kHdrFormat;
    colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.enable_blend = true;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = kDepthFormat;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = spriteVertexShader_.get();
    pipelineInfo.fragment_shader = spriteFragmentShader_.get();
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipelineInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipelineInfo.rasterizer_state.enable_depth_clip = true;
    pipelineInfo.multisample_state.sample_count = sampleCount_;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pipelineInfo.depth_stencil_state.enable_depth_test = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = false;
    pipelineInfo.target_info = targetInfo;

    SDL_PropertiesID properties = createPipelineProperties("sprite");
    pipelineInfo.props = properties;
    SDL_GPUGraphicsPipeline* handle =
        SDL_CreateGPUGraphicsPipeline(device_->handle(), &pipelineInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = "SDL_CreateGPUGraphicsPipeline failed for sprite: " +
            std::string(SDL_GetError());
        return false;
    }

    spritePipeline_ = gpu::GraphicsPipeline(device_->handle(), handle);
    return true;
}

bool Renderer::uploadGeometry(std::string& error)
{
    if (scene_.vertices.empty() || scene_.indices.empty()) {
        error = "The scene contains no triangle geometry.";
        return false;
    }

    if (scene_.vertices.size() > std::numeric_limits<Uint32>::max() / sizeof(asset::Vertex) ||
        scene_.indices.size() > std::numeric_limits<Uint32>::max() / sizeof(std::uint32_t)) {
        error = "The scene geometry exceeds the 32-bit GPU buffer limits.";
        return false;
    }

    const Uint32 vertexBytes =
        static_cast<Uint32>(scene_.vertices.size() * sizeof(asset::Vertex));
    const Uint32 indexBytes =
        static_cast<Uint32>(scene_.indices.size() * sizeof(std::uint32_t));

    // The entry owns the buffers; the display members are installed from it by
    // installDisplay() once the images are in place too.
    RetainedScene& entry = retainedFor(displayedId_);
    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_VERTEX,
            scene_.vertices.data(),
            vertexBytes,
            entry.vertexBuffer,
            error)) {
        return false;
    }

    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_INDEX,
            scene_.indices.data(),
            indexBytes,
            entry.indexBuffer,
            error)) {
        return false;
    }

    entry.vertexCount = static_cast<std::uint32_t>(scene_.vertices.size());
    entry.indexCount = static_cast<std::uint32_t>(scene_.indices.size());
    entry.vertexBytes = vertexBytes;
    entry.indexBytes = indexBytes;

    uploadedBytes_ += vertexBytes + indexBytes;
    logInfo("Geometry uploaded: %u vertex bytes, %u index bytes",
        vertexBytes,
        indexBytes);
    return true;
}

bool Renderer::createInstanceBuffers(std::string& error)
{
    if (!createInstanceBuffers(scene_.primitives.size(), error)) {
        return false;
    }
    uploadedBytes_ += instanceCapacity_ *
        static_cast<Uint32>(sizeof(shader::SceneDrawVS));
    return true;
}

bool Renderer::createInstanceBuffers(std::size_t primitiveCount, std::string& error)
{
    // Worst case: every primitive is camera-visible and a caster in every
    // cascade layer. The default single cascade keeps the historical 2x.
    const std::uint32_t cascadeLayers = shadow::sanitizeCascadeCount(config_.shadowCascades);
    const std::uint64_t capacity64 =
        static_cast<std::uint64_t>(primitiveCount) * (1u + cascadeLayers);
    const std::uint32_t capacity = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(capacity64, 0x7fffffffu));
    return rebuildInstanceStreams(capacity, error);
}

bool Renderer::rebuildInstanceStreams(std::uint32_t newCapacity, std::string& error)
{
    constexpr Uint32 kStride = static_cast<Uint32>(sizeof(shader::SceneDrawVS));
    const Uint32 staticBytes = newCapacity * kStride;
    // Create the replacement set first so a failed allocation leaves the
    // current streams untouched.
    SDL_GPUBufferCreateInfo bufferInfo{};
    bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufferInfo.size = staticBytes;
    SDL_GPUBuffer* staticBuffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
    if (!staticBuffer) {
        error = std::string("SDL_CreateGPUBuffer failed for the instance stream: ") +
            SDL_GetError();
        return false;
    }
    std::array<SDL_GPUTransferBuffer*, kFramesInFlight> staticTransfers{};
    std::array<SDL_GPUBuffer*, kFramesInFlight> groupBuffers{};
    std::array<SDL_GPUTransferBuffer*, kFramesInFlight> groupTransfers{};
    const std::uint32_t groupBase = newCapacity;
    const std::uint32_t groupTotal = groupBase + groupHighWater_;
    const Uint32 groupBytes = groupTotal * kStride;
    const bool needGroups = groupHighWater_ > 0u;
    bool ok = true;
    for (std::size_t slot = 0; slot < kFramesInFlight && ok; ++slot) {
        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = staticBytes;
        staticTransfers[slot] =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!staticTransfers[slot]) {
            error = std::string("SDL_CreateGPUTransferBuffer failed for the instance stream: ") +
                SDL_GetError();
            ok = false;
            break;
        }
        if (needGroups) {
            SDL_GPUBufferCreateInfo groupInfo{};
            groupInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
            groupInfo.size = groupBytes;
            groupBuffers[slot] = SDL_CreateGPUBuffer(device_->handle(), &groupInfo);
            if (!groupBuffers[slot]) {
                error = std::string("SDL_CreateGPUBuffer failed for the instance ring: ") +
                    SDL_GetError();
                ok = false;
                break;
            }
            transferInfo.size = groupBytes;
            groupTransfers[slot] =
                SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
            if (!groupTransfers[slot]) {
                error = std::string("SDL_CreateGPUTransferBuffer failed for the instance ring: ") +
                    SDL_GetError();
                ok = false;
                break;
            }
        }
    }
    if (!ok) {
        SDL_ReleaseGPUBuffer(device_->handle(), staticBuffer);
        for (std::size_t slot = 0; slot < kFramesInFlight; ++slot) {
            if (staticTransfers[slot]) {
                SDL_ReleaseGPUTransferBuffer(device_->handle(), staticTransfers[slot]);
            }
            if (groupBuffers[slot]) {
                SDL_ReleaseGPUBuffer(device_->handle(), groupBuffers[slot]);
            }
            if (groupTransfers[slot]) {
                SDL_ReleaseGPUTransferBuffer(device_->handle(), groupTransfers[slot]);
            }
        }
        return false;
    }
    // Swap in and retire the previous set through the fence-aware queue; the
    // static stream is a single shared buffer while the group ring is per slot.
    std::vector<gpu::Buffer> oldBuffers;
    std::vector<gpu::TransferBuffer> oldTransfers;
    if (sceneInstances_.buffer) {
        oldBuffers.push_back(std::move(sceneInstances_.buffer));
    }
    sceneInstances_.buffer = gpu::Buffer(device_->handle(), staticBuffer);
    sceneInstances_.shadow.clear();
    for (std::size_t slot = 0; slot < kFramesInFlight; ++slot) {
        FrameResources& frame = frames_[slot];
        if (frame.instanceTransfer) {
            oldTransfers.push_back(std::move(frame.instanceTransfer));
        }
        frame.instanceTransfer = gpu::TransferBuffer(device_->handle(), staticTransfers[slot]);
        if (frame.groupInstanceBuffer) {
            oldBuffers.push_back(std::move(frame.groupInstanceBuffer));
        }
        if (frame.groupInstanceTransfer) {
            oldTransfers.push_back(std::move(frame.groupInstanceTransfer));
        }
        if (needGroups) {
            frame.groupInstanceBuffer = gpu::Buffer(device_->handle(), groupBuffers[slot]);
            frame.groupInstanceTransfer =
                gpu::TransferBuffer(device_->handle(), groupTransfers[slot]);
            frame.groupInstanceCapacity = groupTotal;
        } else {
            frame.groupInstanceCapacity = 0u;
        }
    }
    retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));

    // Instance-group regions are addressed relative to the shared prefix, so a
    // capacity change slides every base by the same amount. The replacement
    // ring slots start empty and every group re-uploads in full.
    const std::uint32_t oldBase = groupBufferBase_;
    for (const auto& entry : instanceGroups_.groups()) {
        instances::Group* group = instanceGroups_.find(entry.first);
        if (!group) {
            continue;
        }
        if (group->base != instances::kNoGroupBase) {
            const std::uint32_t offset =
                group->base >= oldBase ? group->base - oldBase : 0u;
            group->base = groupBase + offset;
        }
        const std::uint32_t count =
            static_cast<std::uint32_t>(group->transforms.size());
        for (instances::SlotResidency& slot : group->slots) {
            slot.resident = 0u;
            slot.dirty.clear();
            slot.dirty.setAll(count);
        }
    }
    groupBufferBase_ = groupBase;
    instanceCapacity_ = newCapacity;
    // The shared prefix moved every group base baked into cached batches.
    ++drawListVersion_;
    drawListCacheValid_ = false;
    lastStaticInstanceUploadBytes_ = 0u;
    lastStaticInstanceUploadRanges_ = 0u;
    if (!ensureMotionDrawBuffers(error)) {
        return false;
    }
    return true;
}

bool Renderer::uploadInstanceData(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    if (!uploadStaticInstanceData(command, frame)) {
        return false;
    }
    if (!uploadGroupInstanceData(command, frame)) {
        return false;
    }
    std::string error;
    if (!ensureMotionDrawBuffers(error)) {
        logError("%s", error.c_str());
        return false;
    }
    return true;
}

bool Renderer::createSkinPaletteBuffers(std::string& error)
{
    if (!skinningEnabled_ || skinPaletteMatrixCount_ == 0) {
        return true;
    }

    const Uint32 byteSize =
        skinPaletteMatrixCount_ * static_cast<Uint32>(sizeof(glm::mat4));
    for (FrameResources& frame : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        bufferInfo.size = byteSize;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the skin palette: ") +
                SDL_GetError();
            return false;
        }
        frame.skinPaletteBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = byteSize;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string(
                "SDL_CreateGPUTransferBuffer failed for the skin palette: ") + SDL_GetError();
            return false;
        }
        frame.skinPaletteTransfer = gpu::TransferBuffer(device_->handle(), transfer);
        if (taaEnabled_) {
            SDL_GPUBuffer* prevBuffer = SDL_CreateGPUBuffer(
                device_->handle(), &bufferInfo);
            if (!prevBuffer) {
                error = "SDL_CreateGPUBuffer failed for the previous skin palette: " +
                    std::string(SDL_GetError());
                return false;
            }
            frame.prevSkinPaletteBuffer = gpu::Buffer(device_->handle(), prevBuffer);
            uploadedBytes_ += byteSize;
        }
    }

    uploadedBytes_ += byteSize * static_cast<Uint32>(frames_.size());
    // Fresh GPU buffers have undefined contents: every frame slot owes a full
    // upload before it draws through the palette again.
    markAllSkinPaletteDirty();
    return true;
}

bool Renderer::uploadSkinPaletteData(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    if (!frame.skinPaletteBuffer || skinPaletteScratch_.empty()) {
        return true;
    }
    const std::size_t slot = static_cast<std::size_t>(&frame - frames_.data());
    SkinPaletteDirty& dirty = skinPaletteDirty_[
        slot < skinPaletteDirty_.size() ? slot : skinPaletteDirty_.size() - 1];
    if (dirty.empty()) {
        // M25-02: an idle frame (nothing moved, or no entity changed) sends no
        // palette bytes at all; log the transition once.
        if (lastSkinPaletteUploadBytes_ != 0) {
            logInfo("Skinning: palette upload idle (0 B of %zu matrix/matrices cached)",
                skinPaletteScratch_.size());
            lastSkinPaletteUploadBytes_ = 0;
        }
        return true;
    }
    dirty.clampTo(static_cast<std::uint32_t>(skinPaletteScratch_.size()));
    if (dirty.empty()) {
        dirty.clear();
        return true;
    }
    const std::uint32_t spanCount = dirty.spanCount();
    std::array<SkinPaletteDirty::Span, SkinPaletteDirty::kMaxSpans> spans{};
    for (std::uint32_t i = 0; i < spanCount; ++i) {
        spans[i] = dirty.spanAt(i);
    }
    const Uint32 matrixBytes = static_cast<Uint32>(sizeof(glm::mat4));
    Uint32 totalBytes = 0;
    for (std::uint32_t i = 0; i < spanCount; ++i) {
        totalBytes += (spans[i].end - spans[i].first) * matrixBytes;
    }
    if (totalBytes == 0) {
        dirty.clear();
        return true;
    }
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.skinPaletteTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the skin palette: %s", SDL_GetError());
        return false;
    }
    Uint32 transferOffset = 0;
    for (std::uint32_t i = 0; i < spanCount; ++i) {
        const Uint32 bytes = (spans[i].end - spans[i].first) * matrixBytes;
        std::memcpy(
            static_cast<std::uint8_t*>(mapped) + transferOffset,
            skinPaletteScratch_.data() + spans[i].first,
            bytes);
        transferOffset += bytes;
    }
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.skinPaletteTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the skin palette: %s", SDL_GetError());
        return false;
    }

    Uint32 sourceOffset = 0;
    for (std::uint32_t i = 0; i < spanCount; ++i) {
        const Uint32 bytes = (spans[i].end - spans[i].first) * matrixBytes;
        SDL_GPUTransferBufferLocation source{};
        source.transfer_buffer = frame.skinPaletteTransfer.get();
        source.offset = sourceOffset;
        SDL_GPUBufferRegion destination{};
        destination.buffer = frame.skinPaletteBuffer.get();
        destination.offset = spans[i].first * matrixBytes;
        destination.size = bytes;
        SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
        sourceOffset += bytes;
    }
    SDL_EndGPUCopyPass(copyPass);
    dirty.clear();
    const Uint32 fullBytes =
        static_cast<Uint32>(skinPaletteScratch_.size() * sizeof(glm::mat4));
    if (totalBytes != lastSkinPaletteUploadBytes_) {
        if (totalBytes >= fullBytes) {
            logInfo("Skinning: palette upload %u B (all %zu matrix/matrices)",
                totalBytes, skinPaletteScratch_.size());
        } else if (spanCount > 1) {
            logInfo("Skinning: palette upload %u B (dirty range of %zu matrix/matrices) in %u ranges",
                totalBytes, skinPaletteScratch_.size(), spanCount);
        } else {
            logInfo("Skinning: palette upload %u B (dirty range of %zu matrix/matrices)",
                totalBytes, skinPaletteScratch_.size());
        }
        lastSkinPaletteUploadBytes_ = totalBytes;
    }
    return true;
}

// Blocking upload of the concatenated delta buffer, used by the synchronous
// path and by a swap that adopted a slot without the amortised upload.
bool Renderer::uploadMorphDeltas(std::string& error)
{
    RetainedScene& entry = retainedFor(displayedId_);
    if (entry.morphDeltasBuffer || morphDeltaScratch_.empty()) {
        return true;
    }

    const Uint32 deltaBytes =
        static_cast<Uint32>(morphDeltaScratch_.size() * sizeof(glm::vec4));
    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
            morphDeltaScratch_.data(),
            deltaBytes,
            entry.morphDeltasBuffer,
            error)) {
        return false;
    }
    entry.deltaBytes = deltaBytes;
    uploadedBytes_ += deltaBytes;
    return true;
}

bool Renderer::createMorphStateBuffers(std::string& error)
{
    if (!morphEnabled_ || morphDrawCount_ == 0) {
        return true;
    }

    const Uint32 stateBytes =
        morphStateFloat4Count_ * static_cast<Uint32>(sizeof(glm::vec4));
    for (FrameResources& frame : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        bufferInfo.size = stateBytes;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the morph state: ") +
                SDL_GetError();
            return false;
        }
        frame.morphStateBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = stateBytes;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string(
                "SDL_CreateGPUTransferBuffer failed for the morph state: ") + SDL_GetError();
            return false;
        }
        frame.morphStateTransfer = gpu::TransferBuffer(device_->handle(), transfer);
        if (taaEnabled_ && !frame.prevMorphStateBuffer) {
            SDL_GPUBuffer* prevBuffer = SDL_CreateGPUBuffer(
                device_->handle(), &bufferInfo);
            if (!prevBuffer) {
                error = "SDL_CreateGPUBuffer failed for the previous morph state: " +
                    std::string(SDL_GetError());
                return false;
            }
            frame.prevMorphStateBuffer = gpu::Buffer(device_->handle(), prevBuffer);
            uploadedBytes_ += stateBytes;
        }
    }

    uploadedBytes_ += stateBytes * static_cast<Uint32>(frames_.size());
    return true;
}

bool Renderer::createMorphBuffers(std::string& error)
{
    if (!morphEnabled_ || morphDrawCount_ == 0) {
        return true;
    }
    return uploadMorphDeltas(error) && createMorphStateBuffers(error);
}

bool Renderer::uploadMorphData(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    if (!frame.morphStateBuffer || morphStateScratch_.empty()) {
        return true;
    }

    const Uint32 byteSize =
        static_cast<Uint32>(morphStateScratch_.size() * sizeof(glm::vec4));
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.morphStateTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the morph state: %s", SDL_GetError());
        return false;
    }
    std::memcpy(mapped, morphStateScratch_.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.morphStateTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the morph state: %s", SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = frame.morphStateTransfer.get();
    source.offset = 0;
    SDL_GPUBufferRegion destination{};
    destination.buffer = frame.morphStateBuffer.get();
    destination.offset = 0;
    destination.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    return true;
}

bool Renderer::createDefaultTextures(std::string& error)
{
    constexpr std::array<std::uint8_t, 4> white{ 255, 255, 255, 255 };
    constexpr std::array<std::uint8_t, 4> black{ 0, 0, 0, 255 };
    constexpr std::array<std::uint8_t, 4> flatNormal{ 128, 128, 255, 255 };

    if (!createSolidTexture(
            *device_,
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
            white,
            defaultWhiteSrgb_,
            error,
            "white-srgb")
        || !createSolidTexture(
            *device_,
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
            black,
            defaultBlackSrgb_,
            error,
            "black-srgb")
        || !createSolidTexture(
            *device_,
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            white,
            defaultWhiteLinear_,
            error,
            "white-linear")
        || !createSolidTexture(
            *device_,
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            flatNormal,
            defaultFlatNormalLinear_,
            error,
            "flat-normal")) {
        return false;
    }

    uploadedBytes_ += 4 * 4;
    return true;
}

std::size_t Renderer::ensureSampler(
    const asset::SamplerDesc& description,
    std::string& error)
{
    for (std::size_t index = 0; index < samplerEntries_.size(); ++index) {
        if (samplerEntries_[index].description == description) {
            return index;
        }
    }

    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = gltfFilter(description.minFilter);
    info.mag_filter = gltfFilter(description.magFilter);
    info.mipmap_mode = gltfMipmapMode(description.minFilter);
    info.address_mode_u = gltfAddressMode(description.wrapS);
    info.address_mode_v = gltfAddressMode(description.wrapT);
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    info.min_lod = 0.0f;
    info.max_lod = filterUsesMips(description.minFilter) ? 1000.0f : 0.0f;
    info.enable_anisotropy = filterUsesMips(description.minFilter);
    info.max_anisotropy = 4.0f;

    SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
    if (!handle) {
        error = std::string("SDL_CreateGPUSampler failed: ") + SDL_GetError();
        return std::numeric_limits<std::size_t>::max();
    }

    SamplerEntry entry;
    entry.description = description;
    entry.sampler = gpu::Sampler(device_->handle(), handle);
    samplerEntries_.push_back(std::move(entry));
    return samplerEntries_.size() - 1;
}

bool Renderer::createSamplers(std::string& error)
{
    samplerEntries_.reserve(scene_.samplers.size() + 1);
    samplerRemap_.resize(scene_.samplers.size());

    defaultSamplerIndex_ = ensureSampler(asset::SamplerDesc{}, error);
    if (defaultSamplerIndex_ == std::numeric_limits<std::size_t>::max()) {
        return false;
    }

    for (std::size_t index = 0; index < scene_.samplers.size(); ++index) {
        const std::size_t remapped = ensureSampler(scene_.samplers[index], error);
        if (remapped == std::numeric_limits<std::size_t>::max()) {
            return false;
        }
        samplerRemap_[index] = remapped;
    }

    logInfo("GPU samplers created: %zu (including the default)", samplerEntries_.size());
    return true;
}

bool Renderer::initializeMipGenerator(std::string& error)
{
    if (!config_.gpuMip) {
        logInfo("GPU mip generation disabled; mip levels come from the CPU box filter");
        return true;
    }

    const std::string path = joinPath(
        config_.shaderDir,
        "mip_filter.compute." + std::string(device_->shaderExtension()));
    if (!mipGenerator_.initialize(*device_, path, error)) {
        error = "GPU mip generation: " + error;
        return false;
    }
    logInfo("GPU mip generation enabled: compute shader %s", path.c_str());
    return true;
}

bool Renderer::createGpuImageTexture(
    const asset::ImageData& image,
    SDL_GPUTextureFormat format,
    bool normalMap,
    std::uint32_t levels,
    gpu::Texture& texture,
    gpu::PendingUpload& levelZero,
    gpu::PendingUpload& generation,
    std::string& error) const
{
    if (!device_->createTextureWithMipLevels(
            format,
            SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
            image.width,
            image.height,
            levels,
            texture,
            error)) {
        return false;
    }

    const gpu::Device::TextureMipData level{ image.rgba.data(), image.width, image.height };
    if (!device_->uploadTextureMipLevels(texture, &level, 0u, 1u, levelZero, error)) {
        texture.reset();
        return false;
    }

    if (!mipGenerator_.generate(
            texture,
            format,
            image.width,
            image.height,
            levels,
            normalMap,
            generation,
            error)) {
        // The level-0 copy is already submitted against this texture, so it
        // has to finish before the fallback can replace the texture.
        std::string ignored;
        device_->releaseUpload(levelZero, ignored);
        generation = gpu::PendingUpload{};
        texture.reset();
        return false;
    }
    return true;
}

// Which GPU views an image needs: bit 1 is an sRGB view, bit 2 a linear one and
// bit 4 marks a linear view whose mips must be re-normalised because it is a
// normal map. Shared by the whole-texture upload and the amortised one.
void Renderer::collectImageUsage(
    const asset::Scene& scene,
    std::vector<std::uint8_t>& flags)
{
    flags.assign(scene.images.size(), 0);

    auto mark = [&flags](std::size_t image, std::uint8_t bits) {
        if (image < flags.size()) {
            flags[image] |= bits;
        }
    };
    auto markRef = [&mark](const asset::TextureRef& reference, std::uint8_t bits) {
        if (reference && reference.image >= 0) {
            mark(static_cast<std::size_t>(reference.image), bits);
        }
    };

    for (const asset::Material& material : scene.materials) {
        markRef(material.baseColorTexture, 1);
        markRef(material.emissiveTexture, 1);
        markRef(material.metallicRoughnessTexture, 2);
        markRef(material.occlusionTexture, 2);
        markRef(material.normalTexture, 2 | 4);
        markRef(material.specularTexture, 2);
        markRef(material.specularColorTexture, 1);
        markRef(material.clearcoatTexture, 2);
        markRef(material.clearcoatNormalTexture, 2 | 4);
        markRef(material.sheenColorTexture, 1);
        markRef(material.anisotropyTexture, 2);
        markRef(material.iridescenceThicknessTexture, 2);
        markRef(material.transmissionTexture, 2);
        markRef(material.thicknessTexture, 2);
        markRef(material.diffuseTransmissionTexture, 2);
        markRef(material.diffuseTransmissionColorTexture, 1);
    }
}

bool Renderer::createImageTextures(std::string& error)
{
    const std::size_t imageCount = scene_.images.size();
    std::vector<std::uint8_t> usage;
    collectImageUsage(scene_, usage);

    // The entry names every view it holds by its shared token; the display
    // members are installed from it by installDisplay() once this returns.
    RetainedScene& entry = retainedFor(displayedId_);
    entry.images.assign(imageCount, RetainedScene::Views{});

    std::size_t createdTextures = 0;
    std::size_t totalMips = 0;
    std::size_t mipViews = 0;
    std::size_t mipLevels = 0;
    std::size_t mipStaged = 0;
    std::size_t mipGenerated = 0;

    for (std::size_t index = 0; index < imageCount; ++index) {
        const bool useSrgb = (usage[index] & 1u) != 0;
        const bool useLinear = (usage[index] & 2u) != 0;
        const bool useNormal = (usage[index] & 4u) != 0;
        const asset::ImageData& image = scene_.images[index];
        if (!image.valid()) {
            if (useSrgb || useLinear) {
                error = "image[" + std::to_string(index) + "] was not decoded.";
                return false;
            }
            continue;
        }

        const std::string label = "image[" + std::to_string(index) + "]";

        auto record = [&entry, index](bool srgbChannel, const std::string& token,
            std::size_t bytes) {
            if (srgbChannel) {
                entry.images[index].srgb = token;
                entry.images[index].srgbBytes = bytes;
            } else {
                entry.images[index].linear = token;
                entry.images[index].linearBytes = bytes;
            }
        };

        if (image.format == asset::ImageFormat::Bc7) {
            auto createView = [&](bool srgbChannel) {
                const std::size_t bytes = image.byteSize();
                const std::string token =
                    imageToken(scene_, index, srgbChannel, false, 'k');
                ViewLookup view = lookupView(token);
                if (view.resident) {
                    record(srgbChannel, token, bytes);
                    return true;
                }

                std::vector<gpu::Device::TextureMipData> mips;
                mips.reserve(image.mips.size());
                for (const asset::ImageMip& mip : image.mips) {
                    mips.push_back(gpu::Device::TextureMipData{
                        mip.bytes.data(),
                        mip.width,
                        mip.height,
                        static_cast<Uint32>(mip.bytes.size()),
                    });
                }
                if (!device_->createTextureWithRgba8Mips(
                        imageViewFormat(image, srgbChannel),
                        SDL_GPU_TEXTUREUSAGE_SAMPLER,
                        mips.data(),
                        static_cast<Uint32>(mips.size()),
                        *view.slot,
                        error)) {
                    error = "Texture '" + label +
                        (srgbChannel ? " srgb" : " linear") + "': " + error;
                    return false;
                }
                record(srgbChannel, token, bytes);
                uploadedBytes_ += bytes;
                totalMips += image.mips.size();
                ++createdTextures;
                return true;
            };
            if (useSrgb && !createView(true)) {
                return false;
            }
            if (useLinear && !createView(false)) {
                return false;
            }
            continue;
        }

        auto createView = [&](bool srgbChannel) {
            const SDL_GPUTextureFormat format = imageViewFormat(image, srgbChannel);
            const bool normalMap = !srgbChannel && useNormal;
            const std::uint32_t levels = mipLevelCount(image.width, image.height);
            const std::size_t chainBytes = mipChainByteCount(image.width, image.height);
            const std::size_t levelZeroBytes =
                static_cast<std::size_t>(image.width) * image.height * 4u;

            auto installCpuChain = [&](const std::string& token, ViewLookup& view) {
                const std::vector<MipLevel> mips = buildMipChain(image, srgbChannel, normalMap);
                const std::size_t mipsBytes = mipChainBytes(mips);
                if (!createTextureFromMips(
                        *device_,
                        format,
                        mips,
                        *view.slot,
                        error,
                        label + (srgbChannel ? " srgb" : " linear"))) {
                    return false;
                }
                record(srgbChannel, token, mipsBytes);
                uploadedBytes_ += mipsBytes;
                totalMips += mips.size();
                ++createdTextures;
                return true;
            };

            if (!mipGenerator_.ready() || levels <= 1) {
                const std::string token =
                    imageToken(scene_, index, srgbChannel, normalMap, 'c');
                ViewLookup view = lookupView(token);
                if (view.resident) {
                    record(srgbChannel, token, chainBytes);
                    return true;
                }
                return installCpuChain(token, view);
            }

            std::string token = imageToken(scene_, index, srgbChannel, normalMap, 'g');
            ViewLookup view = lookupView(token);
            if (view.resident) {
                record(srgbChannel, token, chainBytes);
                return true;
            }

            gpu::PendingUpload levelZero;
            gpu::PendingUpload generation;
            std::string gpuError;
            if (createGpuImageTexture(
                    image,
                    format,
                    normalMap,
                    levels,
                    *view.slot,
                    levelZero,
                    generation,
                    gpuError)) {
                if (!device_->releaseUpload(levelZero, error) ||
                    !device_->releaseUpload(generation, error)) {
                    error = "Texture '" + label +
                        (srgbChannel ? " srgb" : " linear") + "': " + error;
                    return false;
                }
                record(srgbChannel, token, chainBytes);
                uploadedBytes_ += chainBytes;
                totalMips += levels;
                ++createdTextures;
                ++mipViews;
                mipLevels += levels - 1u;
                mipStaged += levelZeroBytes;
                mipGenerated += chainBytes - levelZeroBytes;
                return true;
            }

            logWarn("%s %s: GPU mip generation failed (%s); filtering on the CPU",
                label.c_str(),
                srgbChannel ? "srgb" : "linear",
                gpuError.c_str());
            // The helper left no texture behind, so the token it was reserved for
            // has to go back before the CPU chain asks for one of its own.
            viewCache_.erase(token);
            token = imageToken(scene_, index, srgbChannel, normalMap, 'c');
            view = lookupView(token);
            if (view.resident) {
                record(srgbChannel, token, chainBytes);
                return true;
            }
            return installCpuChain(token, view);
        };

        if (useSrgb && !createView(true)) {
            return false;
        }
        if (useLinear && !createView(false)) {
            return false;
        }
    }

    logInfo("GPU textures created: %zu for %zu images, %zu mip levels",
        createdTextures,
        imageCount,
        totalMips);
    if (mipViews > 0) {
        logInfo("GPU mips: %zu view(s), %zu level(s), %.2f MiB generated from %.2f MiB staged in %zu job(s)",
            mipViews,
            mipLevels,
            static_cast<double>(mipGenerated) / (1024.0 * 1024.0),
            static_cast<double>(mipStaged) / (1024.0 * 1024.0),
            mipViews);
    }
    return true;
}

bool Renderer::createMaterialBindings(std::string& error)
{
    (void)error;
    materialBindings_.resize(scene_.materials.size());
    for (std::size_t index = 0; index < scene_.materials.size(); ++index) {
        const asset::Material& material = scene_.materials[index];
        MaterialBinding& binding = materialBindings_[index];
        binding.tier = materialTierOf(material);

        binding.slots[0] = TextureSlot{
            resolveTexture(material.baseColorTexture, true, defaultWhiteSrgb_.get()),
            resolveSampler(material.baseColorTexture),
        };
        binding.slots[1] = TextureSlot{
            resolveTexture(material.metallicRoughnessTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.metallicRoughnessTexture),
        };
        binding.slots[2] = TextureSlot{
            resolveTexture(material.normalTexture, false, defaultFlatNormalLinear_.get()),
            resolveSampler(material.normalTexture),
        };
        binding.slots[3] = TextureSlot{
            resolveTexture(material.occlusionTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.occlusionTexture),
        };
        binding.slots[4] = TextureSlot{
            resolveTexture(material.emissiveTexture, true, defaultBlackSrgb_.get()),
            resolveSampler(material.emissiveTexture),
        };
        binding.slots[5] = TextureSlot{
            resolveTexture(material.specularTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.specularTexture),
        };
        binding.slots[6] = TextureSlot{
            resolveTexture(material.specularColorTexture, true, defaultWhiteSrgb_.get()),
            resolveSampler(material.specularColorTexture),
        };
        // The anisotropy fallback is the flat normal map: (0.5, 0.5, 1) decodes
        // to the +U direction with full strength, which is the no-map semantics.
        binding.slots[shader::kMaterialSlotClearcoat] = TextureSlot{
            resolveTexture(material.clearcoatTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.clearcoatTexture),
        };
        binding.slots[shader::kMaterialSlotClearcoatNormal] = TextureSlot{
            resolveTexture(material.clearcoatNormalTexture, false, defaultFlatNormalLinear_.get()),
            resolveSampler(material.clearcoatNormalTexture),
        };
        binding.slots[shader::kMaterialSlotSheenColor] = TextureSlot{
            resolveTexture(material.sheenColorTexture, true, defaultWhiteSrgb_.get()),
            resolveSampler(material.sheenColorTexture),
        };
        binding.slots[shader::kMaterialSlotAnisotropy] = TextureSlot{
            resolveTexture(material.anisotropyTexture, false, defaultFlatNormalLinear_.get()),
            resolveSampler(material.anisotropyTexture),
        };
        binding.slots[shader::kMaterialSlotIridescenceThickness] = TextureSlot{
            resolveTexture(
                material.iridescenceThicknessTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.iridescenceThicknessTexture),
        };
        // White linear 1x1 keeps the shader's factor-only semantics when the
        // material declares no mask: transmission reads .r and thickness .g.
        binding.slots[shader::kMaterialBindingTransmission] = TextureSlot{
            resolveTexture(material.transmissionTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.transmissionTexture),
        };
        binding.slots[shader::kMaterialBindingThickness] = TextureSlot{
            resolveTexture(material.thicknessTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.thicknessTexture),
        };
        // Diffuse transmission reads mask.a and the colour map's RGB, so both
        // white 1x1 fallbacks preserve the factor-only semantics.
        binding.slots[shader::kMaterialBindingDiffuseTransmission] = TextureSlot{
            resolveTexture(
                material.diffuseTransmissionTexture, false, defaultWhiteLinear_.get()),
            resolveSampler(material.diffuseTransmissionTexture),
        };
        binding.slots[shader::kMaterialBindingDiffuseTransmissionColor] = TextureSlot{
            resolveTexture(
                material.diffuseTransmissionColorTexture, true, defaultWhiteSrgb_.get()),
            resolveSampler(material.diffuseTransmissionColorTexture),
        };
    }
    return true;
}

// ---------------------------------------------------------------------------
// Asynchronous loading
// ---------------------------------------------------------------------------

std::uint32_t Renderer::loadBudgetBytes() const
{
    // The floor keeps a slot moving, the ceiling stops one frame from staging
    // the whole world because a caller asked for an absurd budget.
    const std::uint32_t kib = std::clamp(config_.loadBudgetKib, 64u, 256u * 1024u);
    return kib * 1024u;
}

std::uint64_t Renderer::loadTimeSliceNs() const
{
    // A slice smaller than one band of filtering still has to let a frame do
    // something, and a huge one is the old synchronous spike with extra steps.
    const std::uint32_t ms = std::clamp(config_.loadTimeSliceMs, 1u, 500u);
    return static_cast<std::uint64_t>(ms) * 1'000'000ull;
}

// ---------------------------------------------------------------------------
// Asset registry
// ---------------------------------------------------------------------------

std::vector<std::string> Renderer::requestedPaths() const
{
    if (!config_.modelPaths.empty()) {
        return config_.modelPaths;
    }
    return { config_.modelPath };
}

asset::AssetKey Renderer::makeSceneKey(const std::string& path, int sceneIndex) const
{
    if (!registryEnabled_) {
        return asset::AssetKey{};
    }
    return asset::makeAssetKey(
        path, sceneIndex, asset::LoadOptions{ config_.ktx2, config_.draco, config_.variant });
}

std::string Renderer::imageToken(
    const asset::Scene& scene,
    std::size_t image,
    bool srgbChannel,
    bool normalMap,
    char mipMode)
{
    const asset::ImageData& data = scene.images[image];
    std::string token;
    if (!registryEnabled_) {
        // A serial instead of the source key means no two bypass views can ever
        // collide, so every image keeps getting its own texture and its own
        // retirement exactly as it did before the cache existed.
        token = std::to_string(++bypassViewSerial_);
    } else {
        // An image the importer could not name falls back to the scene path plus
        // its index: no real file can produce that key, and it stays stable for
        // this entry's own reloads.
        token = !data.sourceKey.empty()
            ? data.sourceKey
            : scene.path + "#image/" + std::to_string(image);
    }

    const std::uint32_t levels = data.format == asset::ImageFormat::Bc7
        ? static_cast<std::uint32_t>(data.mips.size())
        : mipLevelCount(data.width, data.height);
    token += '|';
    // Format, channel, normal-map flag, mip mode, extent and level count: every
    // one of them can change what a sampler reads out of the same bytes.
    token += data.format == asset::ImageFormat::Bc7 ? 'b' : 'r';
    token += srgbChannel ? 's' : 'l';
    token += normalMap ? 'n' : '-';
    token += mipMode;
    token += '|';
    token += std::to_string(data.width);
    token += 'x';
    token += std::to_string(data.height);
    token += '|';
    token += std::to_string(levels);
    return token;
}

Renderer::ViewLookup Renderer::lookupView(const std::string& token)
{
    const auto found = viewCache_.find(token);
    if (found != viewCache_.end()) {
        return ViewLookup{ found->second.get(), &found->second };
    }
    // The slot is reserved here so the creator can hand its handle straight to
    // the device. Rehashing an unordered_map never invalidates a reference to an
    // element, so the pointer stays usable for as long as the token does.
    const auto inserted = viewCache_.try_emplace(token);
    MR_ASSERT_MSG(inserted.second, "image view token reserved twice");
    return ViewLookup{ nullptr, &inserted.first->second };
}

SDL_GPUTexture* Renderer::viewObject(const std::string& token)
{
    if (token.empty()) {
        return nullptr;
    }
    const auto found = viewCache_.find(token);
    MR_ASSERT_MSG(found != viewCache_.end(), "image view token has no cache entry");
    return found == viewCache_.end() ? nullptr : found->second.get();
}

Renderer::RetainedScene& Renderer::retainedFor(const std::string& id)
{
    return retained_[id];
}

void Renderer::installDisplay(const std::string& id)
{
    RetainedScene& entry = retainedFor(id);
    vertexBuffer_ = entry.vertexBuffer.get();
    indexBuffer_ = entry.indexBuffer.get();
    morphDeltasBuffer_ = entry.morphDeltasBuffer.get();

    imageTextures_.assign(scene_.images.size(), ImageTextures{});
    const std::size_t views = std::min(imageTextures_.size(), entry.images.size());
    for (std::size_t index = 0; index < views; ++index) {
        imageTextures_[index].srgb = viewObject(entry.images[index].srgb);
        imageTextures_[index].linear = viewObject(entry.images[index].linear);
    }

    // The ledger describes the displayed scene whether its bytes arrived in this
    // swap or in the one that first uploaded them.
    residentVertexCount_ = entry.vertexCount;
    residentIndexCount_ = entry.indexCount;
    residentGeometryBytes_ = entry.vertexBytes;
    residentIndexBytes_ = entry.indexBytes;
    residentImageBytes_ = entry.viewBytes;
    displayedId_ = id;
}

std::vector<asset::AssetRegistry::ViewRef> Renderer::collectViews(RetainedScene& entry)
{
    std::vector<asset::AssetRegistry::ViewRef> views;
    entry.viewBytes = 0;

    auto add = [&views, &entry](const std::string& token, std::size_t bytes) {
        if (token.empty()) {
            return;
        }
        // Two image indices of one file name one token, and the device holds one
        // texture for them, so the entry is charged once.
        const auto duplicate = std::find_if(
            views.begin(),
            views.end(),
            [&token](const asset::AssetRegistry::ViewRef& view) {
                return view.token == token;
            });
        if (duplicate != views.end()) {
            return;
        }
        entry.viewBytes += bytes;
        views.push_back(asset::AssetRegistry::ViewRef{ token, bytes });
    };

    for (const RetainedScene::Views& image : entry.images) {
        add(image.srgb, image.srgbBytes);
        add(image.linear, image.linearBytes);
    }
    return views;
}

void Renderer::retainEntry(
    const asset::AssetKey& key,
    asset::SceneMetadata&& metadata,
    RetainedScene& entry,
    std::vector<asset::AssetRegistry::ViewRef>&& views)
{
    if (!registryEnabled_ || !key.valid()) {
        return;
    }
    const std::uint64_t installClock = registryClock_ + 1;
    [[maybe_unused]] asset::AssetRegistry::Entry* inserted = registry_.insert(
        key,
        std::move(metadata),
        entry.geometryTotal(),
        std::move(views),
        installClock);
    MR_ASSERT_MSG(inserted != nullptr, "a registry entry was inserted twice");
    registryClock_ = installClock;
    registry_.use(key, registryClock_);
}

void Renderer::dropView(const std::string& token, std::vector<gpu::Texture>& textures)
{
    if (token.empty()) {
        return;
    }
    const auto found = viewCache_.find(token);
    if (found == viewCache_.end()) {
        return;
    }
    if (registryEnabled_ && registry_.viewRefs(token) > 0u) {
        // Another entry still samples through it; the count reached zero only
        // for the holders `retireAfterSwap()` dropped.
        return;
    }
    textures.push_back(std::move(found->second));
    viewCache_.erase(found);
}

void Renderer::retireAfterSwap(const std::string& displayed)
{
    // Both swap paths have drained the frame fences. Once the registry reports
    // a victim, remove its GPU entry and last views without allocating.
    MR_ASSERT(!pending_ || pending_->phase == PendingScene::Phase::Done);
    MR_ASSERT(!hostFence_);
    MR_ASSERT(std::none_of(frames_.begin(), frames_.end(),
        [](const FrameResources& frame) { return bool(frame.fence); }));
    const auto releaseView = [this](const std::string& token) {
        if (!token.empty() && (!registryEnabled_ || registry_.viewRefs(token) == 0)) {
            viewCache_.erase(token);
        }
    };
    const auto releaseEntryViews = [&releaseView](const RetainedScene& entry) {
        for (const RetainedScene::Views& views : entry.images) {
            releaseView(views.srgb);
            releaseView(views.linear);
        }
    };

    if (!registryEnabled_ || !displayedKey_.valid()) {
        for (auto it = retained_.begin(); it != retained_.end();) {
            if (it->first == displayed) {
                ++it;
                continue;
            }
            releaseEntryViews(it->second);
            it = retained_.erase(it);
        }
        return;
    }

    const asset::AssetRegistry::Eviction eviction = registry_.evict(displayedKey_);
    for (const asset::AssetRegistry::Entry& dropped : eviction.dropped) {
        MR_ASSERT_MSG(
            !(dropped.key == displayedKey_), "the displayed entry was evicted");
        const auto found = retained_.find(dropped.key.id);
        if (found == retained_.end()) {
            continue;
        }
        // The registry already released this entry's refs, so a view that no
        // other holder names is freed here and a shared one stays.
        releaseEntryViews(found->second);
        retained_.erase(found);
    }
}

void Renderer::logRegistrySwap(const asset::AssetKey& key, bool hit, double metadataCopyMs)
{
    if (!registryEnabled_ || !key.valid()) {
        return;
    }
    const asset::AssetRegistry::Entry* entry = registry_.find(key);
    if (!entry) {
        return;
    }
    const RetainedScene& retained = retainedFor(key.id);
    std::size_t shared = 0;
    for (const asset::AssetRegistry::ViewRef& view : entry->views) {
        if (registry_.viewRefs(view.token) > 1u) {
            ++shared;
        }
    }

    if (hit) {
        logInfo(
            "Asset registry: hit %s | decode skipped %.2f ms | upload skipped %.2f MiB"
            " | metadata copy %.2f ms | shared image view(s) %zu",
            key.label().c_str(),
            entry->metadata.decodeMs,
            mibOf(retained.geometryTotal() + retained.viewBytes),
            metadataCopyMs,
            shared);
    } else {
        logInfo(
            "Asset registry: insert %s | metadata copy %.2f ms / %.2f MiB"
            " | geometry %.2f MiB | %zu image view(s), %zu shared",
            key.label().c_str(),
            metadataCopyMs,
            mibOf(entry->metadata.bytes),
            mibOf(retained.geometryTotal()),
            entry->views.size(),
            shared);
    }

    // The resident ledger keeps describing the displayed scene alone, so what the
    // registry holds on top of it has to be readable as its own row.
    const std::size_t displayedBytes =
        entry->metadata.bytes + entry->geometryBytes + retained.viewBytes;
    const std::size_t retainedBytes = registry_.retainedBytes();
    logInfo("Asset registry: %zu entry(s), %.2f MiB retained beyond the displayed scene",
        registry_.entryCount(),
        mibOf(retainedBytes > displayedBytes ? retainedBytes - displayedBytes : 0));
}

void Renderer::logRegistryStats()
{
    if (!registryEnabled_) {
        return;
    }
    const asset::AssetRegistry::Stats& stats = registry_.stats();
    if (stats.hits == 0 && stats.misses == 0 && stats.insertions == 0) {
        return;
    }
    logInfo(
        "Asset registry: %zu entry(s), %zu hit(s), %zu miss(s)"
        " | decoded %.2f MiB skipped, uploaded %.2f MiB skipped"
        " | evictions %zu | retained %.2f MiB",
        registry_.entryCount(),
        stats.hits,
        stats.misses,
        mibOf(stats.decodedBytes),
        mibOf(stats.uploadedBytes),
        stats.evictions,
        mibOf(registry_.retainedBytes()));
}

bool Renderer::requestModelLoad(const std::string& path, int sceneIndex)
{
    return requestModelLoad(std::vector<std::string>{ path }, sceneIndex);
}

bool Renderer::requestModelLoad(const std::vector<std::string>& paths, int sceneIndex)
{
    return requestModelLoadInternal(initialWorldSources(paths, sceneIndex), true);
}

bool Renderer::requestModelLoadInternal(
    std::vector<WorldSource> sources,
    bool resetSourceIds)
{
    if (!loader_ || sources.empty()) {
        return false;
    }
    std::vector<asset::SceneInput> inputs;
    inputs.reserve(sources.size());
    for (const WorldSource& source : sources) {
        if (source.input.path.empty()) {
            return false;
        }
        inputs.push_back(source.input);
    }
    LoadRequest request;
    request.sources = std::move(sources);
    request.resetSourceIds = resetSourceIds;
    if (registryEnabled_) {
        request.key = asset::makeSceneRequestKey(inputs,
            asset::LoadOptions{ config_.ktx2, config_.draco, config_.variant });
    }
    // Retained picking needs the CPU copies, which a snapshot does not keep, so a
    // resident entry is not usable here and the decode is asked for again. Only
    // the opt-in path changes; the default still takes hits.
    request.cached = request.key.valid() && !config_.retainGeometry && registry_.find(request.key);
    if (!request.cached) {
        request.workerId = loader_->request(std::move(inputs));
        if (request.workerId == 0) {
            return false;
        }
    }
    request.queuedAt = std::chrono::steady_clock::now();
    const std::uint64_t oldId = loadRequest_ ? loadRequest_->workerId : 0;
    // Publishing the request must not be able to fail once the loader accepted
    // it. The optional is rebuilt in place because libc++'s value-assignment
    // overload is not noexcept, so the guarantee rests on moving and destroying
    // a LoadRequest alone.
    static_assert(std::is_nothrow_move_constructible_v<LoadRequest>);
    static_assert(std::is_nothrow_destructible_v<LoadRequest>);
    loadRequest_.emplace(std::move(request));
    if (oldId != 0) {
        // Cancellation saves work; identity checks on the frame path are what
        // prevent a result that already arrived from ever installing.
        try {
            loader_->cancel(oldId);
        } catch (const std::bad_alloc&) {
            logWarn("Could not cancel the superseded decode; its result will be dropped.");
        }
    }
    return true;
}

std::vector<Renderer::WorldSource> Renderer::initialWorldSources(
    const std::vector<std::string>& paths, int sceneIndex)
{
    std::vector<WorldSource> sources;
    sources.reserve(paths.size());
    for (std::size_t index = 0; index < paths.size(); ++index) {
        sources.push_back(WorldSource{
            static_cast<std::uint32_t>(index), { paths[index], sceneIndex } });
    }
    return sources;
}

void Renderer::resetWorldSources(const std::vector<std::string>& paths)
{
    worldSources_ = initialWorldSources(paths, config_.sceneIndex);
    nextWorldSourceId_ = static_cast<std::uint32_t>(worldSources_.size());
}

void Renderer::commitWorldSources()
{
    MR_ASSERT(loadRequest_);
    const std::size_t count =
        std::min(scene_.sources.size(), loadRequest_->sources.size());
    for (std::size_t index = 0; index < count; ++index) {
        scene_.sources[index].id = loadRequest_->sources[index].id;
    }
    worldSources_ = std::move(loadRequest_->sources);
    if (loadRequest_->resetSourceIds) {
        nextWorldSourceId_ = static_cast<std::uint32_t>(worldSources_.size());
    }
}

void Renderer::failLoad()
{
    loadRequest_.reset();
    loadFailed_ = !sceneReady_;
    discardPendingSlot();
}

bool Renderer::worldSourceInfo(
    std::uint32_t id,
    std::uint32_t& firstNode,
    std::uint32_t& nodeCount) const
{
    bool found = false;
    for (const WorldSource& source : worldSources_) {
        if (source.id == id) {
            found = true;
            break;
        }
    }
    if (!found) {
        return false;
    }
    if (scene_.sources.empty()) {
        // A single-source load keeps the pre-M7-02 identity: id 0 over the whole
        // node table, with no SceneSource record.
        if (worldSources_.size() != 1) {
            return false;
        }
        firstNode = 0;
        nodeCount = static_cast<std::uint32_t>(scene_.nodes.size());
        return true;
    }
    for (const asset::SceneSource& range : scene_.sources) {
        if (range.id == id) {
            firstNode = range.firstNode;
            nodeCount = range.nodeCount;
            return true;
        }
    }
    return false;
}

bool Renderer::addWorldSource(const std::string& path, std::uint32_t& outId)
{
    return addWorldSource(path, config_.sceneIndex, outId);
}

bool Renderer::addWorldSource(const std::string& path, int sceneIndex, std::uint32_t& outId)
{
    if (!config_.asyncLoad || loadRequest_ || path.empty() ||
        worldSources_.size() >= asset::kMaxMergedSources) {
        return false;
    }
    std::vector<WorldSource> next = worldSources_;
    const std::uint32_t id = nextWorldSourceId_;
    next.push_back(WorldSource{ id, { path, sceneIndex } });
    if (!requestModelLoadInternal(std::move(next), false)) {
        return false;
    }
    ++nextWorldSourceId_;
    outId = id;
    return true;
}

bool Renderer::removeWorldSource(std::uint32_t id)
{
    if (!config_.asyncLoad || loadRequest_ || worldSources_.size() <= 1) {
        return false;
    }
    std::vector<WorldSource> next;
    next.reserve(worldSources_.size() - 1);
    bool found = false;
    for (const WorldSource& source : worldSources_) {
        if (source.id == id) {
            found = true;
            continue;
        }
        next.push_back(source);
    }
    if (!found) {
        return false;
    }
    return requestModelLoadInternal(std::move(next), false);
}

// ---- M20-03: mounted .mrpkg packages --------------------------------------

bool Renderer::mountPack(const std::string& path, std::uint32_t& outId,
    std::string& error)
{
    if (nextPackId_ == 0) {
        error = "package id space exhausted";
        return false;
    }
    MountedPack pack;
    if (!pack.reader.open(path, error))
        return false;
    pack.id = nextPackId_;
    packs_.push_back(std::move(pack));
    outId = nextPackId_++;
    try {
        logInfo("pack mounted: %s (%u entries, id %u)", path.c_str(),
            unsigned(packs_.back().reader.count()), unsigned(outId));
    } catch (...) {
        // Logging cannot turn a committed mount into a failed one.
    }
    return true;
}

bool Renderer::unmountPack(std::uint32_t id, std::string& error)
{
    for (auto it = packs_.begin(); it != packs_.end(); ++it) {
        if (it->id == id) {
            packs_.erase(it);
            return true;
        }
    }
    error = "no mounted pack with id " + std::to_string(id);
    return false;
}

bool Renderer::packEntryCount(std::uint32_t id, std::uint32_t& outCount,
    std::string& error) const
{
    for (const MountedPack& pack : packs_) {
        if (pack.id == id) {
            outCount = pack.reader.count();
            return true;
        }
    }
    error = "no mounted pack with id " + std::to_string(id);
    return false;
}

bool Renderer::packEntryInfo(std::uint32_t id, std::uint32_t index,
    std::string& outName, std::uint32_t& outType, std::uint64_t& outSize,
    std::uint64_t& outHash, std::string& error) const
{
    const MountedPack* found = nullptr;
    for (const MountedPack& pack : packs_) {
        if (pack.id == id)
            found = &pack;
    }
    if (!found) {
        error = "no mounted pack with id " + std::to_string(id);
        return false;
    }
    asset::PackEntryDesc desc;
    if (!found->reader.info(index, desc)) {
        error = "entry index out of range: " + std::to_string(index);
        return false;
    }
    outName = desc.name;
    outType = static_cast<std::uint32_t>(desc.type);
    outSize = desc.size;
    outHash = desc.hash;
    return true;
}

bool Renderer::ensurePackExtracted(std::uint32_t id, std::string& outDirectory,
    std::string& error)
{
    MountedPack* found = nullptr;
    for (MountedPack& pack : packs_) {
        if (pack.id == id)
            found = &pack;
    }
    if (!found) {
        error = "no mounted pack with id " + std::to_string(id);
        return false;
    }
    if (!found->extractDir.empty()) {
        outDirectory = found->extractDir;
        return true;
    }
    PackExtraction extraction(packDirectories_);
    if (!createPackDirectory(extraction, error) ||
        !extractPack(found->reader, extraction, error)) {
        return false;
    }
    auto directory = packPathUtf8(extraction.directory);
    extraction.retain();
    found->extractDir.swap(directory);
    try {
        logInfo("pack %u extracted to %s", unsigned(id), found->extractDir.c_str());
    } catch (...) {
        // The worker already owns this path; logging is only diagnostic.
    }
    outDirectory = found->extractDir;
    return true;
}

bool Renderer::packSourceAdd(std::uint32_t id, const std::string& entryName,
    std::uint32_t& outSourceId, std::string& error)
{
    MountedPack* found = nullptr;
    for (MountedPack& pack : packs_) {
        if (pack.id == id)
            found = &pack;
    }
    if (!found) {
        error = "no mounted pack with id " + std::to_string(id);
        return false;
    }
    std::uint32_t entryIndex = 0;
    if (!found->reader.findEntry(entryName, entryIndex, error))
        return false;
    asset::PackEntryDesc entry;
    found->reader.info(entryIndex, entry);
    if (entry.type != asset::PackEntryType::gltf &&
        entry.type != asset::PackEntryType::scene) {
        error = "entry is not a glTF scene: " + entryName;
        return false;
    }
    if (worldSources_.size() >= asset::kMaxMergedSources) {
        error = "world source limit reached";
        return false;
    }

    const auto queue = [&](const std::string& directory) {
        // A package entry is authored independently of the bootstrap model.
        if (addWorldSource(directory + "/" + entryName, -1, outSourceId)) {
            return true;
        }
        error = "could not queue package scene " + entryName;
        return false;
    };
    if (!found->extractDir.empty()) {
        return queue(found->extractDir);
    }

    // Reuse the file importer, but keep the new directory under rollback
    // until the world request is accepted. Allocate its tracking slot first.
    PackExtraction extraction(packDirectories_);
    if (!createPackDirectory(extraction, error) ||
        !extractPack(found->reader, extraction, error)) {
        return false;
    }
    auto directory = packPathUtf8(extraction.directory);
    if (!queue(directory)) {
        return false;
    }
    extraction.retain();
    found->extractDir.swap(directory);
    try {
        logInfo("pack %u extracted to %s", unsigned(id), found->extractDir.c_str());
    } catch (...) {
        // The worker already owns this path; logging is only diagnostic.
    }
    return true;
}

void Renderer::pumpAsyncLoad() try
{
    // A replacement owns the frame boundary immediately, not only after its
    // decode finishes. Never advance the displaced request's upload slot.
    if (pending_ && (!loadRequest_ || pending_->id != loadRequest_->workerId)) {
        discardPendingSlot();
    }

    // Reap finished copies first: the staging buffers of a slot must not pile
    // up while a long decode is still running. Order is kept, so the compaction
    // moves the copies that are still in flight down.
    if (pending_ && device_) {
        std::vector<gpu::PendingUpload>& uploads = pending_->uploads;
        std::size_t kept = 0;
        for (std::size_t index = 0; index < uploads.size(); ++index) {
            if (device_->uploadComplete(uploads[index])) {
                std::string ignored;
                device_->releaseUpload(uploads[index], ignored);
                continue;
            }
            if (kept != index) {
                uploads[kept] = std::move(uploads[index]);
            }
            ++kept;
        }
        uploads.resize(kept);
    }

    asset::LoadResult result;
    while (loader_ && loader_->poll(result)) {
        if (!loadRequest_ || result.id != loadRequest_->workerId) {
            continue;
        }
        if (result.state == asset::LoadState::Failed) {
            // A merge rejection already carries the frozen
            // "Merge rejected: source[i] '<path>': <error>" shape, so it is
            // printed as-is instead of nested in the single-source line.
            if (result.error.starts_with("Merge rejected:")) {
                logError("%s", result.error.c_str());
            } else {
                logError(
                    "Async load failed: %s | %s",
                    result.path.c_str(),
                    result.error.c_str());
            }
            failLoad();
            continue;
        }
        if (result.state != asset::LoadState::Ready) {
            failLoad();
            continue;
        }
        std::string error;
        if (!adoptLoadResult(result, loadRequest_->key, error)) {
            logError("Async load rejected: %s", error.c_str());
            failLoad();
            continue;
        }
        logInfo(
            "Async decode ready: %s | %.2f ms | uploading in %u KiB frames",
            pending_->path.c_str(),
            pending_->decodeMs,
            loadBudgetBytes() / 1024u);
    }

    if (loadRequest_ && loadRequest_->cached) {
        const asset::AssetKey& key = loadRequest_->key;
        std::string error;
        if (!activateRegistryHit(key, error)) {
            logError("Registry swap failed: %s | %s", key.label().c_str(), error.c_str());
            failLoad();
        } else {
            loadRequest_.reset();
        }
        return;
    }
    if (!pending_) {
        return;
    }

    std::string error;
    const std::size_t uploadedBefore = pending_->uploadedBytes;
    const std::size_t stagedBefore = pending_->stagedBytes;
    const std::uint64_t frameUploadStart = SDL_GetTicksNS();
    pending_->cpuDeadlineNs = frameUploadStart + loadTimeSliceNs();
    if (!advancePendingUpload(loadBudgetBytes(), error)) {
        logError("Chunked upload aborted: %s", error.c_str());
        failLoad();
        return;
    }
    const std::size_t frameBytes = pending_->uploadedBytes - uploadedBefore;
    const std::size_t frameStaged = pending_->stagedBytes - stagedBefore;
    if (mipGenerator_.ready()) {
        // The resident-byte field keeps its position; the staged half is what
        // actually crossed the bus once the device fills in the mip levels.
        logInfo("Upload frame %zu: %.2f MiB in %.2f ms | staged %.2f MiB",
            pending_->uploadFrames + 1u,
            static_cast<double>(frameBytes) / (1024.0 * 1024.0),
            static_cast<double>(SDL_GetTicksNS() - frameUploadStart) / 1'000'000.0,
            static_cast<double>(frameStaged) / (1024.0 * 1024.0));
    } else {
        logInfo("Upload frame %zu: %.2f MiB in %.2f ms",
            pending_->uploadFrames + 1u,
            static_cast<double>(frameBytes) / (1024.0 * 1024.0),
            static_cast<double>(SDL_GetTicksNS() - frameUploadStart) / 1'000'000.0);
    }
    ++pending_->uploadFrames;
    pending_->peakFrameUploadBytes = std::max(pending_->peakFrameUploadBytes, frameBytes);

    if (pending_->phase != PendingScene::Phase::Done) {
        return;
    }
    if (!activatePending(error)) {
        logError("Scene swap failed: %s", error.c_str());
        failLoad();
    } else {
        loadRequest_.reset();
    }
}
catch (...)
{
    failLoad();
    throw;
}

bool Renderer::adoptLoadResult(
    asset::LoadResult& result,
    asset::AssetKey key,
    std::string& error)
{
    auto slot = std::make_unique<PendingScene>();
    slot->id = result.id;
    slot->path = std::move(result.path);
    slot->decodeMs = result.decodeMs;
    slot->scene = std::move(result.scene);
    slot->key = std::move(key);
    slot->entryId = slot->key.valid()
        ? slot->key.id
        : bypassEntryId(++bypassEntrySerial_);

    if (slot->key.valid()) {
        // One decode requested for a key the registry did not hold: that is the
        // miss the exit summary counts, whether or not the upload reaches the end.
        registry_.countMiss();
        // The snapshot is taken here, while the scene is still exactly what the
        // importer described: the upload only reads it, and the derived state that
        // runs at the swap writes into the renderer's own working copy.
        const auto snapshotStart = std::chrono::steady_clock::now();
        slot->metadata = asset::makeSceneMetadata(slot->scene, slot->decodeMs);
        slot->metadataCopyMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - snapshotStart).count();
    }

    if (!beginPendingUpload(*slot, error)) {
        error = "'" + slot->path + "': " + error;
        return false;
    }
    pending_ = std::move(slot);
    return true;
}

bool Renderer::beginPendingUpload(PendingScene& slot, std::string& error)
{
    const asset::Scene& scene = slot.scene;
    if (scene.vertices.empty() || scene.indices.empty()) {
        error = "the scene contains no triangle geometry.";
        return false;
    }
    if (scene.vertices.size() > std::numeric_limits<Uint32>::max() / sizeof(asset::Vertex) ||
        scene.indices.size() > std::numeric_limits<Uint32>::max() / sizeof(std::uint32_t)) {
        error = "the scene geometry exceeds the 32-bit GPU buffer limits.";
        return false;
    }

    slot.vertexBytes = static_cast<Uint32>(scene.vertices.size() * sizeof(asset::Vertex));
    slot.indexBytes = static_cast<Uint32>(scene.indices.size() * sizeof(std::uint32_t));
    slot.retained.vertexCount = static_cast<std::uint32_t>(scene.vertices.size());
    slot.retained.indexCount = static_cast<std::uint32_t>(scene.indices.size());
    slot.retained.vertexBytes = slot.vertexBytes;
    slot.retained.indexBytes = slot.indexBytes;
    // Allocation is not counted; only the chunked copies below fill
    // slot.uploadedBytes, so buffers and deltas are never reported twice.
    if (!device_->createBuffer(
            SDL_GPU_BUFFERUSAGE_VERTEX,
            slot.vertexBytes,
            slot.retained.vertexBuffer,
            error)) {
        error = "Vertex buffer: " + error;
        return false;
    }
    if (!device_->createBuffer(
            SDL_GPU_BUFFERUSAGE_INDEX,
            slot.indexBytes,
            slot.retained.indexBuffer,
            error)) {
        error = "Index buffer: " + error;
        return false;
    }

    // The concatenated delta buffer is sized from the geometry the import kept,
    // in the same asset order the state headers will address.
    std::uint64_t deltaFloat4s = 0;
    if (config_.morph) {
        slot.deltaBases.assign(scene.morphs.size(), 0);
        for (std::size_t index = 0; index < scene.morphs.size(); ++index) {
            slot.deltaBases[index] = static_cast<std::uint32_t>(deltaFloat4s);
            deltaFloat4s += scene.morphs[index].deltaCount();
        }
        if (deltaFloat4s > 0) {
            if (deltaFloat4s > std::numeric_limits<Uint32>::max() / sizeof(glm::vec4)) {
                error = "the morph deltas exceed the 32-bit GPU buffer limits.";
                return false;
            }
            const Uint32 deltaBytes =
                static_cast<Uint32>(deltaFloat4s * sizeof(glm::vec4));
            if (!device_->createBuffer(
                    SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
                    deltaBytes,
                    slot.retained.morphDeltasBuffer,
                    error)) {
                error = "Morph delta buffer: " + error;
                return false;
            }
            slot.retained.deltaBytes = deltaBytes;
        }
    }

    collectImageUsage(scene, slot.imageUsage);
    slot.retained.images.assign(scene.images.size(), RetainedScene::Views{});
    for (std::size_t index = 0; index < scene.images.size(); ++index) {
        const asset::ImageData& image = scene.images[index];
        if (slot.imageUsage[index] != 0 && !image.valid()) {
            error = "image[" + std::to_string(index) + "] was not decoded.";
            return false;
        }
    }
    return true;
}

bool Renderer::advancePendingUpload(std::uint32_t budgetBytes, std::string& error)
{
    if (!pending_ || pending_->phase == PendingScene::Phase::Done) {
        return true;
    }
    PendingScene& slot = *pending_;
    std::uint32_t remaining = budgetBytes;
    const std::size_t uploadedAtEntry = slot.uploadedBytes;
    const auto sliceExpired = [&slot]
    {
        return SDL_GetTicksNS() >= slot.cpuDeadlineNs;
    };

    if (slot.phase == PendingScene::Phase::Vertices) {
        const std::uint32_t before = slot.vertexCursor;
        if (!uploadPendingChunk(
                slot.retained.vertexBuffer,
                0u,
                slot.vertexCursor,
                slot.vertexBytes,
                static_cast<Uint32>(sizeof(asset::Vertex)),
                remaining,
                slot.scene.vertices.data(),
                error)) {
            return false;
        }
        remaining -= std::min(remaining, slot.vertexCursor - before);
        if (slot.vertexCursor < slot.vertexBytes) {
            return true;
        }
        slot.phase = PendingScene::Phase::Indices;
        if (remaining == 0 || sliceExpired()) {
            return true;
        }
    }

    if (slot.phase == PendingScene::Phase::Indices) {
        const std::uint32_t before = slot.indexCursor;
        if (!uploadPendingChunk(
                slot.retained.indexBuffer,
                0u,
                slot.indexCursor,
                slot.indexBytes,
                static_cast<Uint32>(sizeof(std::uint32_t)),
                remaining,
                slot.scene.indices.data(),
                error)) {
            return false;
        }
        remaining -= std::min(remaining, slot.indexCursor - before);
        if (slot.indexCursor < slot.indexBytes) {
            return true;
        }
        slot.phase = PendingScene::Phase::MorphDeltas;
    }

    if (slot.phase == PendingScene::Phase::MorphDeltas) {
        if (!slot.retained.morphDeltasBuffer) {
            slot.phase = PendingScene::Phase::Images;
        } else {
            while (slot.deltaIndex < slot.scene.morphs.size()) {
                const asset::MorphGeometry& geometry = slot.scene.morphs[slot.deltaIndex];
                const Uint32 regionBytes = static_cast<Uint32>(
                    geometry.deltaCount() * sizeof(glm::vec4));
                if ((remaining == 0 || sliceExpired()) && slot.deltaCursor < regionBytes) {
                    return true;
                }
                if (regionBytes > 0) {
                    const std::uint32_t before = slot.deltaCursor;
                    if (!uploadPendingChunk(
                            slot.retained.morphDeltasBuffer,
                            static_cast<Uint32>(
                                slot.deltaBases[slot.deltaIndex] * sizeof(glm::vec4)),
                            slot.deltaCursor,
                            regionBytes,
                            static_cast<Uint32>(sizeof(glm::vec4)),
                            remaining,
                            geometry.deltas.data(),
                            error)) {
                        return false;
                    }
                    remaining -= std::min(remaining, slot.deltaCursor - before);
                    if (slot.deltaCursor < regionBytes) {
                        return true;
                    }
                }
                slot.deltaCursor = 0;
                ++slot.deltaIndex;
            }
            slot.phase = PendingScene::Phase::Images;
        }
    }

    if (slot.phase == PendingScene::Phase::Images) {
        if (!uploadPendingImageWindow(
                remaining, slot.uploadedBytes != uploadedAtEntry, error)) {
            return false;
        }
        if (slot.imageIndex < slot.scene.images.size()) {
            return true;
        }
        slot.phase = PendingScene::Phase::Done;
    }
    return true;
}

bool Renderer::uploadPendingChunk(
    gpu::Buffer& buffer,
    std::uint32_t destinationBase,
    std::uint32_t& cursor,
    std::uint32_t totalBytes,
    std::uint32_t elementBytes,
    std::uint32_t budgetBytes,
    const void* source,
    std::string& error)
{
    PendingScene& slot = *pending_;
    const std::uint32_t left = totalBytes - cursor;
    if (left == 0 || budgetBytes == 0) {
        return true;
    }

    // Slices stay on an element boundary and on a 16-byte multiple, which is
    // what every backend can copy without a repacked temporary.
    std::uint32_t stride = elementBytes;
    while (stride % 16u != 0) {
        stride += elementBytes;
    }
    std::uint32_t bytes = (budgetBytes / stride) * stride;
    if (bytes == 0) {
        // One element even when it runs past the budget, so a frame with an
        // absurdly small budget still makes progress.
        bytes = stride;
    }
    if (bytes > left) {
        bytes = left;
    }

    gpu::PendingUpload upload;
    if (!device_->uploadBufferRange(
            buffer,
            destinationBase + cursor,
            static_cast<const std::uint8_t*>(source) + cursor,
            bytes,
            upload,
            error)) {
        error = "Buffer upload at offset " + std::to_string(destinationBase + cursor) +
            ": " + error;
        return false;
    }
    slot.uploadedBytes += bytes;
    slot.stagedBytes += bytes;
    ++slot.jobCount;
    slot.uploads.push_back(std::move(upload));
    cursor += bytes;
    return true;
}

bool Renderer::uploadPendingImageWindow(
    std::uint32_t budgetBytes,
    bool frameDidWork,
    std::string& error)
{
    PendingScene& slot = *pending_;
    std::uint32_t remaining = budgetBytes;
    // A level bigger than the budget still goes into a frame that has done
    // nothing else, so the slot can never stick on its own ceiling; a frame that
    // already spent its budget on buffers has to wait instead of overshooting.
    bool progress = frameDidWork;

    while (slot.imageIndex < slot.scene.images.size()) {
        const asset::ImageData& image = slot.scene.images[slot.imageIndex];
        const std::uint8_t usage = slot.imageUsage[slot.imageIndex];
        const bool srgbChannel = slot.imageChannel == 0;
        const std::uint8_t needed = srgbChannel ? 1u : 2u;

        if ((usage & needed) == 0) {
            // The sRGB view of a linear-only image never exists, so the channel
            // has to flip rather than reset or the slot would never advance.
            if (srgbChannel) {
                slot.imageChannel = 1u;
            } else {
                ++slot.imageIndex;
                slot.imageChannel = 0u;
            }
            continue;
        }

        const SDL_GPUTextureFormat viewFormat = imageViewFormat(image, srgbChannel);
        if (slot.imageLevels == 0) {
            slot.imageLevels = image.format == asset::ImageFormat::Bc7
                ? static_cast<std::uint32_t>(image.mips.size())
                : mipLevelCount(image.width, image.height);
        }

        auto finishView = [&slot](bool srgbView) {
            slot.chain.clear();
            slot.chainRows = 0;
            slot.imageLevels = 0;
            slot.imageLevel = 0;
            slot.imageChannel = srgbView ? 1u : 0u;
            if (!srgbView) {
                ++slot.imageIndex;
            }
        };

        // One shared view per image channel. The token names it, and a view an
        // older entry already holds is installed without a single byte crossing
        // the bus. Recording the token as soon as this frame claims the channel is
        // what lets the next frame find the same half-filled texture again, and
        // what the adopted entry owns at the swap.
        const bool normalMap = !srgbChannel && (usage & 4u) != 0;
        std::string& token = srgbChannel
            ? slot.retained.images[slot.imageIndex].srgb
            : slot.retained.images[slot.imageIndex].linear;
        std::size_t& viewByteCount = srgbChannel
            ? slot.retained.images[slot.imageIndex].srgbBytes
            : slot.retained.images[slot.imageIndex].linearBytes;
        const bool channelNew = token.empty();
        if (channelNew) {
            const char mipMode = image.format == asset::ImageFormat::Bc7
                ? 'k'
                : (mipGenerator_.ready() && slot.imageLevels > 1 ? 'g' : 'c');
            token = imageToken(
                slot.scene, slot.imageIndex, srgbChannel, normalMap, mipMode);
        }
        ViewLookup channel = lookupView(token);
        if (channelNew) {
            viewByteCount = image.format == asset::ImageFormat::Bc7
                ? image.byteSize()
                : mipChainByteCount(image.width, image.height);
            if (channel.resident) {
                ++slot.borrowedViews;
                finishView(srgbChannel);
                continue;
            }
            slot.createdTokens.push_back(token);
        }
        // The cache node this channel writes its handle into. It is a pointer, not
        // a reference, because the GPU-mip fallback below re-tokens the channel and
        // the node it reserved a moment ago is already gone.
        gpu::Texture* texture = channel.slot;

        if (image.format == asset::ImageFormat::Bc7) {
            const std::uint32_t level = slot.imageLevel;
            const asset::ImageMip& mip = image.mips[level];
            const std::size_t levelBytes = mip.bytes.size();
            // Levels are already filtered, so each copy is a small job and the
            // budget is charged in compressed bytes.
            if (progress && levelBytes > remaining) {
                return true;
            }

            if (!*texture && !device_->createTextureWithMipLevels(
                    viewFormat,
                    SDL_GPU_TEXTUREUSAGE_SAMPLER,
                    image.width,
                    image.height,
                    slot.imageLevels,
                    *texture,
                    error)) {
                error = "image[" + std::to_string(slot.imageIndex) + "] " +
                    (srgbChannel ? "srgb" : "linear") + ": " + error;
                return false;
            }

            const gpu::Device::TextureMipData data{
                mip.bytes.data(),
                mip.width,
                mip.height,
                static_cast<Uint32>(levelBytes),
            };
            gpu::PendingUpload upload;
            if (!device_->uploadTextureMipLevels(
                    *texture, &data, level, 1u, upload, error)) {
                error = "image[" + std::to_string(slot.imageIndex) + "] level " +
                    std::to_string(level) + ": " + error;
                return false;
            }
            slot.uploadedBytes += levelBytes;
            slot.stagedBytes += levelBytes;
            ++slot.jobCount;
            slot.uploads.push_back(std::move(upload));
            remaining = levelBytes < remaining
                ? remaining - static_cast<Uint32>(levelBytes)
                : 0u;
            slot.imageLevel = level + 1u;
            progress = true;

            if (slot.imageLevel >= slot.imageLevels) {
                finishView(srgbChannel);
            }
            if (SDL_GetTicksNS() >= slot.cpuDeadlineNs) {
                return true;
            }
            continue;
        }

        const std::size_t chainBytes = mipChainByteCount(image.width, image.height);
        if (slot.imageLevel == 0 && mipGenerator_.ready() && slot.imageLevels > 1) {
            const std::size_t levelZeroBytes =
                static_cast<std::size_t>(image.width) * image.height * 4u;
            // The job is accounted by the whole chain it makes resident; the
            // "frame did nothing else" rule still lets one oversized view
            // through, so the slot cannot stick on its own ceiling.
            if (progress && chainBytes > remaining) {
                return true;
            }

            gpu::PendingUpload levelZero;
            gpu::PendingUpload generation;
            std::string gpuError;
            if (createGpuImageTexture(
                    image,
                    viewFormat,
                    normalMap,
                    slot.imageLevels,
                    *texture,
                    levelZero,
                    generation,
                    gpuError)) {
                slot.uploadedBytes += chainBytes;
                slot.stagedBytes += levelZeroBytes;
                slot.mipStagedBytes += levelZeroBytes;
                slot.generatedBytes += chainBytes - levelZeroBytes;
                // The level-0 copy and the generation command buffer are one
                // atomic job: the generation fence also covers the scratch.
                slot.jobCount += 2;
                ++slot.mipJobs;
                ++slot.mipViews;
                slot.mipLevels += slot.imageLevels - 1u;
                slot.uploads.push_back(std::move(levelZero));
                slot.uploads.push_back(std::move(generation));
                remaining = chainBytes < remaining
                    ? remaining - static_cast<Uint32>(chainBytes)
                    : 0u;
                finishView(srgbChannel);
                progress = true;
                // One view is the atomic unit here, so the CPU slice is
                // checked after the dispatch/blit recording rather than inside.
                if (SDL_GetTicksNS() >= slot.cpuDeadlineNs) {
                    return true;
                }
                continue;
            }
            logWarn("image[%zu] %s: GPU mip generation failed (%s); filtering on the CPU",
                slot.imageIndex,
                srgbChannel ? "srgb" : "linear",
                gpuError.c_str());
            // The helper dropped its texture, so the reservation it was created
            // for goes back and the CPU chain claims a view of its own: a
            // generated chain and a filtered one are not the same bytes, so they
            // must not share a token.
            viewCache_.erase(token);
            MR_ASSERT(!slot.createdTokens.empty() && slot.createdTokens.back() == token);
            slot.createdTokens.pop_back();
            token = imageToken(slot.scene, slot.imageIndex, srgbChannel, normalMap, 'c');
            channel = lookupView(token);
            if (channel.resident) {
                finishView(srgbChannel);
                continue;
            }
            slot.createdTokens.push_back(token);
            texture = channel.slot;
        }

        if (!*texture && !device_->createTextureWithMipLevels(
                viewFormat,
                SDL_GPU_TEXTUREUSAGE_SAMPLER,
                image.width,
                image.height,
                slot.imageLevels,
                *texture,
                error)) {
            error = "image[" + std::to_string(slot.imageIndex) + "] " +
                (srgbChannel ? "srgb" : "linear") + ": " + error;
            return false;
        }

        for (;;) {
            const std::uint32_t level = slot.imageLevel;
            const std::uint32_t levelWidth = std::max(1u, image.width >> level);
            const std::uint32_t levelHeight = std::max(1u, image.height >> level);
            const std::size_t levelBytes =
                static_cast<std::size_t>(levelWidth) * levelHeight * 4u;
            // Copying stays whole-level: a level larger than the remaining
            // budget still goes into a frame that has done nothing else, or the
            // slot could never move past it. Filtering, which costs an order of
            // magnitude more per byte than the copy, is what gets banded below.
            if (progress && levelBytes > remaining) {
                return true;
            }

            // Box filtering is the expensive half of a mip chain, so it is paid
            // for by destination rows: one band at a time, and the frame stops
            // as soon as its CPU slice runs out. Every output pixel reads only
            // its own four texels, so banding cannot change a byte.
            for (;;) {
                const bool tailOpen =
                    !slot.chain.empty() && slot.chainRows < slot.chain.back().height;
                if (!tailOpen && slot.chain.size() >= level) {
                    break;
                }
                if (!tailOpen) {
                    const bool fromImage = slot.chain.empty();
                    MipLevel next;
                    next.width = std::max(
                        1u, (fromImage ? image.width : slot.chain.back().width) / 2u);
                    next.height = std::max(
                        1u, (fromImage ? image.height : slot.chain.back().height) / 2u);
                    next.pixels.resize(
                        static_cast<std::size_t>(next.width) * next.height * 4u);
                    slot.chain.push_back(std::move(next));
                    slot.chainRows = 0;
                }
                const std::size_t tail = slot.chain.size() - 1u;
                const bool fromImage = tail == 0;
                MipLevel& destination = slot.chain[tail];
                const std::uint32_t band =
                    std::min(kFilterBandRows, destination.height - slot.chainRows);
                if (!downsampleMipBand(
                        fromImage ? image.rgba.data() : slot.chain[tail - 1u].pixels.data(),
                        fromImage ? image.width : slot.chain[tail - 1u].width,
                        fromImage ? image.height : slot.chain[tail - 1u].height,
                        slot.chainRows,
                        band,
                        srgbChannel,
                        normalMap,
                        destination)) {
                    error = "image[" + std::to_string(slot.imageIndex) + "] mip level " +
                        std::to_string(tail + 1u) +
                        " could not be filtered.";
                    return false;
                }
                slot.chainRows += band;
                if (slot.chainRows < destination.height &&
                    SDL_GetTicksNS() >= slot.cpuDeadlineNs) {
                    return true;
                }
            }

            const MipLevel* previous = level == 0 ? nullptr : &slot.chain[level - 1];
            const gpu::Device::TextureMipData mip{
                level == 0 ? image.rgba.data() : previous->pixels.data(),
                level == 0 ? image.width : previous->width,
                level == 0 ? image.height : previous->height,
            };

            gpu::PendingUpload upload;
            if (!device_->uploadTextureMipLevels(
                    *texture,
                    &mip,
                    level,
                    1u,
                    upload,
                    error)) {
                error = "image[" + std::to_string(slot.imageIndex) + "] level " +
                    std::to_string(level) + ": " + error;
                return false;
            }
            slot.uploadedBytes += levelBytes;
            slot.stagedBytes += levelBytes;
            ++slot.jobCount;
            slot.uploads.push_back(std::move(upload));
            remaining = levelBytes < remaining
                ? remaining - static_cast<Uint32>(levelBytes)
                : 0u;
            slot.imageLevel = level + 1u;
            progress = true;

            if (slot.imageLevel >= slot.imageLevels) {
                finishView(srgbChannel);
                break;
            }
        }
    }
    return true;
}

bool Renderer::drainPendingUploads(PendingScene& slot, std::string& error)
{
    for (gpu::PendingUpload& upload : slot.uploads) {
        if (!device_->releaseUpload(upload, error)) {
            error = "Pending chunk upload: " + error;
            return false;
        }
    }
    slot.uploads.clear();
    return true;
}

void Renderer::discardPendingSlot()
{
    if (!pending_) {
        return;
    }
    if (pending_->jobCount > 0) {
        // Latest-wins dropped a slot that had already put work on the device;
        // the submitted bytes are still counted as uploaded until the swap, so
        // this has to be visible in the log.
        logInfo("Pending slot superseded: %s | %zu job(s), %.2f MiB submitted",
            pending_->path.c_str(),
            pending_->jobCount,
            static_cast<double>(pending_->uploadedBytes) / (1024.0 * 1024.0));
    }
    if (device_) {
        // Waiting is the only way the staging buffers can be released, and a
        // slot that is dropped never needs their contents.
        std::string ignored;
        drainPendingUploads(*pending_, ignored);
    }
    // A view this slot created was never adopted, so no entry retains it and it
    // leaves the cache here. A borrowed view stays with the entry that owns it,
    // which is why only `createdTokens` is walked.
    std::vector<gpu::Texture> textures;
    for (const std::string& token : pending_->createdTokens) {
        dropView(token, textures);
    }
    pending_->createdTokens.clear();
    retireTargets(std::move(textures), {});
    pending_.reset();
}

bool Renderer::activatePending(std::string& error)
{
    if (!pending_ || pending_->phase != PendingScene::Phase::Done) {
        error = "No completed scene is waiting to be adopted.";
        return false;
    }
    PendingScene& slot = *pending_;
    const auto swapStart = std::chrono::steady_clock::now();

    if (!drainPendingUploads(slot, error)) {
        return false;
    }
    const double drainMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - swapStart).count();
    // The objects being replaced may still be bound by the frames in flight.
    // Waiting on those own fences is enough; SDL_WaitForGPUIdle would drain
    // unrelated work as well.
    if (!waitForAllFences(error)) {
        return false;
    }
    const double waitMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - swapStart).count() - drainMs;

    SwapReport report;
    report.drainMs = drainMs;
    report.waitMs = waitMs;
    report.decodeMs = slot.decodeMs;
    report.jobs = slot.jobCount;
    report.deviceBytes = slot.uploadedBytes;
    report.uploadFrames = slot.uploadFrames;
    report.peakFrameBytes = slot.peakFrameUploadBytes;
    report.mipViews = slot.mipViews;
    report.mipLevels = slot.mipLevels;
    report.mipStagedBytes = slot.mipStagedBytes;
    report.mipGeneratedBytes = slot.generatedBytes;
    report.mipJobs = slot.mipJobs;

    const asset::AssetKey key = slot.key;
    const std::string entryId = slot.entryId;
    const double metadataCopyMs = slot.metadataCopyMs;
    // The slot's GPU half becomes the entry that owns it from here on and the
    // display members borrow from that entry, which is what lets the next request
    // for the same key install without putting a byte on the bus.
    MR_ASSERT_MSG(
        retained_.find(entryId) == retained_.end(),
        "a retained entry was adopted twice");
    retained_[entryId] = std::move(slot.retained);
    try {
        if (!prepareSceneInstall(std::move(slot.scene), entryId, report, error)) {
            retained_.erase(entryId);
            return false;
        }
    } catch (...) {
        retained_.erase(entryId);
        throw;
    }
    uploadedBytes_ += slot.uploadedBytes;
    // Released before the retirement pass, which asserts that no slot is still
    // mid-upload when an entry goes away.
    pending_.reset();

    finishSceneInstall(report);
    const auto retireStart = std::chrono::steady_clock::now();
    retireCommittedScene(entryId);
    report.retireMs = elapsedMilliseconds(retireStart);
    logSceneInstall(report);
    logRegistrySwap(key, false, metadataCopyMs);
    return true;
}

// The cache entries and the displayed scene are not retired until the new
// scene is drawable. On failure move the live state back without reallocating
// its GPU streams or replaying its edits.
bool Renderer::prepareSceneInstall(asset::Scene&& scene, const std::string& entryId,
    SwapReport& report, std::string& error)
{
    const auto tailStart = std::chrono::steady_clock::now();
    SceneCheckpoint display(scene_, displayedId_, displayedKey_, modelName_, primitiveLoadMaterial_,
        pickGeometry_, pickGeometryBytes_, vertexBuffer_, indexBuffer_, morphDeltasBuffer_,
        imageTextures_, materialBindings_, samplerRemap_, defaultSamplerIndex_,
        residentVertexCount_, residentIndexCount_, residentGeometryBytes_, residentIndexBytes_,
        residentImageBytes_, camera_, uploadedBytes_);
    SceneCheckpoint pose(animationIndex_, animationName_, animationTime_, animationDuration_,
        animationSpeed_, animationPaused_, animationLoop_, animationPose_, animationSlots_,
        runtimeOverrides_, runtimePoseActive_, primitiveWindingSigns_, skinningEnabled_,
        primitivePaletteOffsets_, skinPaletteRanges_, skinPaletteScratch_, skinPaletteMatrixCount_,
        morphEnabled_, morphBlockRanges_, morphDeltaScratch_, morphStateScratch_, morphDeltaBases_,
        morphDeltaFloat4Count_, morphStateFloat4Count_, morphDrawCount_, morphTargetTotal_,
        windingChangeWarned_, singularNormalWarned_, collapsedLightWarned_, nonFiniteBoundsWarned_);
    SceneCheckpoint lights(keyLightDirection_, keyLightColor_, keyLightIntensity_, lightsPS_,
        importedLightCount_, selectedLightCount_, droppedLightsByRange_, droppedLightsByLimit_,
        keyLightSourceIndex_, selectedLightIndices_, lightScale_, clusterLightSourceIndices_,
        nonKeyCandidateCount_, clusterableCandidateCount_, clusteredLightCount_, clusterDroppedByRange_,
        clusterDroppedByLimit_, forwardPlusActive_, forwardPlusReason_, forwardPlusPending_,
        forwardPlusPendingActive_, forwardPlusPendingReason_, shadowsEnabled_,
        shadowViewProjection_, shadowWorldTexelSize_, lightsDirty_);
    SceneCheckpoint draws(entityTransformsDirty_, visibilityStamp_, visibilityCache_,
        lodEnabled_, lodMaxLevel_, lodChoice_, lodChainLevel0_, lodSpheres_, lodLevelTotal_,
        lodOverlayScratch_, lodOverlayBoxes_, lodOverlayVertexCount_, lodChoiceLevels_,
        lastLodCulledPrimitives_, lastTrianglesDrawn_, lastTrianglesAtLod0_,
        debugOverlayBytes_, debugOverlayBuildLogged_, debugOverlayTruncationLogged_,
        debugFrustumValid_, debugFrustumCorners_, debugFrustumBoundsMin_, debugFrustumBoundsMax_,
        neededVariants_, transmissionNeeded_, instanceCapacity_, overlayLineBuffer_,
        overlayLineVertexCount_);
    auto streams = [this]<std::size_t... Index>(std::index_sequence<Index...>) {
        return SceneCheckpoint(static_cast<SceneStreams&>(frames_[Index])...);
    }(std::make_index_sequence<kFramesInFlight>{});
    SceneCheckpoint instanceStream(sceneInstances_, groupBufferBase_, groupHighWater_,
        groupFreeBlocks_, lastStaticInstanceUploadBytes_, lastStaticInstanceUploadRanges_,
        lastGroupInstanceUploadBytes_, lastGroupInstanceUploadRanges_);

    std::vector<asset::AssetRegistry::ViewRef> views;
    RetainedScene& entry = retainedFor(entryId);
    if (pending_) {
        views = collectViews(entry);
    }
    scene_ = std::move(scene);
    syncPrimitiveMaterialBaseline();
    installDisplay(entryId);
    displayedKey_ = loadRequest_->key;
    const std::size_t separator = scene_.path.find_last_of("/\\");
    modelName_ = separator == std::string::npos
        ? scene_.path
        : scene_.path.substr(separator + 1);

    // A write aimed at the scene being replaced dies with it; a pending flush
    // must not land on the incoming pose.
    entityTransformsDirty_ = false;
    // Visibility is per node and the incoming scene starts all-visible, so the
    // cache is dropped rather than carried across the swap. The draw list is
    // invalidated the same way: new primitive table, new pose, new groups.
    ++visibilityStamp_;
    visibilityCache_.clear();
    ++drawListVersion_;
    drawListCacheValid_ = false;
    // Light writes address the incoming table's predecessors: they die with it,
    // exactly like the entity writes above.
    lightsDirty_ = false;

    debugOverlayBytes_ = 0;
    debugOverlayBuildLogged_ = false;
    debugOverlayTruncationLogged_ = false;
    debugFrustumValid_ = false;

    const bool deltasOnDevice = static_cast<bool>(morphDeltasBuffer_);
    if (!initializeSkinning(error)) {
        return false;
    }
    initializeMorph(deltasOnDevice);
    if (!initializeAnimation(error)) {
        return false;
    }
    initializeLod();
    refreshMorphWeights();
    prepareLights();
    int width = 0;
    int height = 0;
    windowPixelSize(width, height);
    const float aspect =
        width > 0 && height > 0
        ? static_cast<float>(width) / static_cast<float>(height)
        : 16.0f / 9.0f;
    // Automatic framing only while the view is still the automatic one, so
    // reloading the same model cannot steal the user's viewpoint.
    if (!cameraUserAdjusted_) {
        camera_.frame(scene_.boundsMin, scene_.boundsMax, config_.cameraMode, aspect);
    }
    captureDebugFrustum();
    report.derivedMs = elapsedMilliseconds(tailStart);

    selectVertexVariants();
    selectTransmissionNeed();
    if (!ensureSceneShaders(error) ||
        !ensureVariantPipelines(error) ||
        !createInstanceBuffers(error) ||
        !createLodOverlayBuffers(error) ||
        !createDebugOverlayBuffers(error) ||
        !createSkinPaletteBuffers(error) ||
        !createMorphBuffers(error) ||
        !createSamplers(error) ||
        !createMaterialBindings(error)) {
        return false;
    }
    // The matrix and its debug lines can be prepared for the requested size
    // without replacing the frame's live shadow map.
    {
        SceneCheckpoint size(shadowMapSize_);
        shadowMapSize_ = std::clamp(config_.shadowMapSize, 256, 4096);
        updateShadowMatrix(true);
    }
    if (!uploadShadowDebugLines(error)) {
        return false;
    }

    opaqueDraws_.reserve(scene_.primitives.size());
    transparentDraws_.reserve(scene_.primitives.size());
    transmissionDraws_.reserve(scene_.primitives.size());
    shadowDraws_.reserve(scene_.primitives.size());
    instanceScratch_.reserve(instanceCapacity_);
    buildPickGeometry();

    const bool newSky = skyCubeEnabled_ && sky_.mode == SkyMode::Legacy &&
        (keyLightDirection_ != environmentLightDirection_ ||
         keyLightColor_ != environmentLightColor_ ||
         keyLightIntensity_ != environmentLightIntensity_);
    const bool rebuildIbl = config_.ibl != iblResourcesRequested_;
    const bool refilterIbl = newSky && iblEnabled_ && !rebuildIbl;
    const bool rebuildShadow = std::clamp(config_.shadowMapSize, 256, 4096) != shadowMapSize_ ||
        shadow::sanitizeCascadeCount(config_.shadowCascades) != shadowCascadeCount_;
    // Never refilter the old sky in place while the candidate can still fail.
    // Allocate replacements only for resources this swap actually changes.
    auto sky = checkpointIf(newSky, activeEnv_.skyCube, activeEnv_.skyCubeSize,
        activeEnv_.skyCubeMips, environmentLightDirection_,
        environmentLightColor_, environmentLightIntensity_);
    auto ibl = checkpointIf(rebuildIbl || refilterIbl, activeEnv_.irradianceCube,
        activeEnv_.irradianceSize, activeEnv_.prefilteredCube,
        activeEnv_.prefilterSize, activeEnv_.prefilterMips, brdfLut_);
    auto iblState = checkpointIf(rebuildIbl, iblFilterPipeline_, brdfLutPipeline_,
        iblEnabled_, iblResourcesRequested_, iblPrefilterMaxMip_);
    auto shadow = checkpointIf(
        rebuildShadow, shadowMap_, shadowSampler_, shadowMapSize_, shadowCascadeCount_);
    if (newSky) {
        activeEnv_.skyCube = createSkyCubeTexture(error);
        activeEnv_.skyCubeSize = kSkyCubeSize;
        activeEnv_.skyCubeMips = kSkyCubeMipLevels;
        if (!activeEnv_.skyCube || !generateSkyCube(error)) {
            error = "Sky refilter: " + error;
            return false;
        }
    }
    if (refilterIbl && (!createIblTextures(error) || !precomputeIbl(error))) {
        error = "IBL refilter: " + error;
        return false;
    }
    if (!rebuildStaleResources(error)) {
        return false;
    }

    // Register a miss before committing any display checkpoints or retiring
    // old holders of its shared texture views. A hit already has both.
    if (pending_) {
        retainEntry(pending_->key, std::move(pending_->metadata), entry, std::move(views));
    }
    report.prepareMs = elapsedMilliseconds(tailStart);
    report.deviceMs = report.prepareMs - report.derivedMs;
    if (sky) sky->commit();
    if (ibl) ibl->commit();
    if (iblState) iblState->commit();
    if (shadow) shadow->commit();
    display.commit();
    pose.commit();
    lights.commit();
    draws.commit();
    streams.commit();
    instanceStream.commit();
    return true;
}

void Renderer::finishSceneInstall(SwapReport& report)
{
    const auto tailStart = std::chrono::steady_clock::now();
    commitWorldSources();
    sceneReady_ = true;
    loadFailed_ = false;
    // A different scene has no relationship to the retained history or terrain.
    invalidateTerrainForSceneAdopt();
    invalidateWaterForSceneAdopt();
    particleSim_.clearForAdopt();
    retireAllParticleTextures();
    resetTaaHistory();
    ++worldGeneration_;
    logSceneSummary(report.decodeMs);

    // Retention is opt-in, so the byte-identical default path still gives the
    // copies back here and queryRay has nothing to read.
    report.releasedBytes = config_.retainGeometry ? 0u : releaseSceneCpuCopies();
    report.finishMs = elapsedMilliseconds(tailStart);
}

void Renderer::retireCommittedScene(const std::string& id)
{
    try {
        retireAfterSwap(id);
    } catch (const std::bad_alloc&) {
        // The displayed scene has already committed and has valid references.
        // Cache trimming is maintenance, not a reason to abort its request.
        logWarn("The new scene is ready, but the old cache could not be trimmed.");
    }
}

void Renderer::logSceneInstall(const SwapReport& report)
{
    const double tailMs = report.prepareMs + report.finishMs;
    const double swapMs = report.drainMs + report.waitMs + report.retireMs + tailMs;
    // Measured from the request, so a miss carries its decode and every frame its
    // upload was amortized across while a hit carries only the install above.
    const double requestMs = elapsedMilliseconds(loadRequest_->queuedAt);
    logInfo("Scene swap: %.2f ms | %zu upload job(s), %.2f MiB on the device | %zu retired group(s) waiting",
        swapMs,
        report.jobs,
        mibOf(report.deviceBytes),
        retiredTargets_.size());
    logInfo("Upload window: %zu frame(s), %.2f MiB in the heaviest frame",
        report.uploadFrames,
        mibOf(report.peakFrameBytes));
    if (report.mipViews > 0) {
        logInfo("GPU mips: %zu view(s), %zu level(s), %.2f MiB generated from %.2f MiB staged in %zu job(s)",
            report.mipViews,
            report.mipLevels,
            mibOf(report.mipGeneratedBytes),
            mibOf(report.mipStagedBytes),
            report.mipJobs);
    }
    if (report.hit) {
        // Staging is what the upload path pays and a hit pays nothing, so the hit
        // keeps its own row instead of hiding the zero inside the split.
        logInfo("Registry swap: staging 0.00 ms");
    }
    logInfo("Swap split: staging %.2f ms, frame fences %.2f ms, deferred release %.2f ms, "
        "derived state %.2f ms, pipelines and bindings %.2f ms, bookkeeping %.2f ms"
        " | request to ready %.2f ms",
        report.drainMs,
        report.waitMs,
        report.retireMs,
        report.derivedMs,
        report.deviceMs,
        tailMs - report.derivedMs - report.deviceMs,
        requestMs);
    logInfo("CPU copies released: %.2f MiB", mibOf(report.releasedBytes));
}

bool Renderer::activateRegistryHit(const asset::AssetKey& key, std::string& error)
{
    asset::AssetRegistry::Entry* record = registry_.find(key);
    if (!record) {
        error = "'" + key.label() + "' is no longer registered.";
        return false;
    }
    const auto retained = retained_.find(key.id);
    if (retained == retained_.end()) {
        // Metadata without its GPU half is not a hit: the snapshot gave its pixels
        // back, so nothing could be re-uploaded from it.
        error = "'" + key.label() + "' has no retained GPU objects.";
        return false;
    }

    const auto swapStart = std::chrono::steady_clock::now();
    // A hit uploads nothing, but it still replaces every handle the displayed scene
    // owned, so the swap point has to hold the same "all frame fences just passed"
    // invariant the miss path relies on.
    if (!waitForAllFences(error)) {
        return false;
    }

    const auto copyStart = std::chrono::steady_clock::now();
    // The working copy is a fresh deep copy of the snapshot, which is what keeps
    // the per-frame writes to node transforms, bounds and morph weights from
    // reaching the entry a future hit will install.
    asset::Scene scene = record->metadata.scene;
    const double metadataCopyMs = elapsedMilliseconds(copyStart);

    RetainedScene& entry = retained->second;
    SwapReport report;
    report.waitMs = elapsedMilliseconds(swapStart);
    report.decodeMs = record->metadata.decodeMs;
    report.jobs = 0;
    // The entry's own resident bytes are what this swap put on the device, even
    // though they crossed the bus during an earlier one.
    report.deviceBytes = entry.geometryTotal() + entry.viewBytes;
    report.hit = true;

    if (!prepareSceneInstall(std::move(scene), key.id, report, error)) {
        return false;
    }
    finishSceneInstall(report);
    ++registryClock_;
    registry_.use(key, registryClock_);
    registry_.countHit(record->metadata.bytes + record->metadata.releasedBytes,
        report.deviceBytes, record->metadata.decodeMs);
    const auto retireStart = std::chrono::steady_clock::now();
    retireCommittedScene(key.id);
    report.retireMs = elapsedMilliseconds(retireStart);
    logSceneInstall(report);
    logRegistrySwap(key, true, metadataCopyMs);
    return true;
}

// The imported buffers are read once, while the geometry, deltas and images are
// handed to the device, so the swap can give their memory back. Swapping with
// an empty vector releases the capacity instead of just the contents.
std::size_t Renderer::releaseSceneCpuCopies()
{
    std::size_t released = 0;
    released += scene_.vertices.size() * sizeof(asset::Vertex);
    std::vector<asset::Vertex>().swap(scene_.vertices);
    released += scene_.indices.size() * sizeof(std::uint32_t);
    std::vector<std::uint32_t>().swap(scene_.indices);
    for (asset::ImageData& image : scene_.images) {
        released += image.rgba.size();
        std::vector<std::uint8_t>().swap(image.rgba);
        for (asset::ImageMip& mip : image.mips) {
            released += mip.bytes.size();
            std::vector<std::uint8_t>().swap(mip.bytes);
        }
        std::vector<asset::ImageMip>().swap(image.mips);
    }
    for (asset::MorphGeometry& morph : scene_.morphs) {
        released += morph.deltas.size() * sizeof(glm::vec4);
        std::vector<glm::vec4>().swap(morph.deltas);
    }
    return released;
}

// One hierarchy per primitive over the copies retention kept (M11-04 E4). The
// build reads positions only, so the surface a query answers with is the bind
// pose: a morph weight or a skin palette moves what is drawn without moving what
// is hit.
void Renderer::buildPickGeometry()
{
    pickGeometry_.clear();
    pickGeometryBytes_ = 0;
    if (!config_.retainGeometry) {
        return;
    }
    pickGeometryBytes_ =
        scene_.vertices.size() * sizeof(asset::Vertex) +
        scene_.indices.size() * sizeof(std::uint32_t);

    std::size_t triangles = 0;
    pickGeometry_.resize(scene_.primitives.size());
    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        pickGeometry_[index].build(
            scene_.vertices,
            scene_.indices,
            primitive.firstIndex,
            primitive.indexCount);
        triangles += pickGeometry_[index].triangleCount();
    }
    // The host that pays for picking pays in RAM, so the install that asks for it
    // reports what it kept instead of what it gave back.
    logInfo("Picking geometry: %zu hierarchies, %zu triangle(s), %.2f MiB of vertex and index copies kept",
        pickGeometry_.size(),
        triangles,
        mibOf(pickGeometryBytes_));
}

bool Renderer::queryRay(const glm::vec3& origin, const glm::vec3& direction, RayHit& out) const
{
    if (!config_.retainGeometry) {
        return false;
    }
    const float length = glm::length(direction);
    // The published t is a distance along the normalized direction, so the
    // normalization happens here rather than in every caller. A zero or
    // non-finite direction has no forward to search along.
    if (!(length > 0.0f) || !std::isfinite(length)) {
        return false;
    }
    const glm::vec3 unit = direction / length;

    bool found = false;
    for (std::size_t index = 0; index < pickGeometry_.size(); ++index) {
        const pick::Geometry& geometry = pickGeometry_[index];
        if (geometry.empty()) {
            continue;
        }
        const asset::Primitive& primitive = scene_.primitives[index];
        // A tombstoned primitive is not drawn, so it cannot be picked either.
        if (!primitive.enabled) {
            continue;
        }
        // A primitive its LOD chain is not drawing stays out of the answer, on the
        // same predicate buildDrawList culls it with, so a query never reports a
        // surface the frame does not show.
        if (primitive.lod >= 0 &&
            static_cast<std::size_t>(primitive.lod) < lodChoice_.size() &&
            primitive.lodLevel != lodChoice_[static_cast<std::size_t>(primitive.lod)]) {
            continue;
        }
        // A primitive no entity owns cannot be selected.
        if (primitive.node < 0 ||
            static_cast<std::size_t>(primitive.node) >= scene_.nodes.size()) {
            continue;
        }

        // The hierarchy is in the space the importer read the vertices in, so the
        // world ray is mapped into it rather than the vertices mapped out. For a
        // skinned primitive that space is already world space at the bind pose --
        // the palette is joint world times inverse bind, which is the identity
        // there, and which is why the mesh node transform is ignored -- so the map
        // is the identity, matching the skip applyPoseDerivedState makes.
        const bool skinned = skinningEnabled_ && primitive.skin >= 0;
        glm::mat4 toLocal(1.0f);
        if (!skinned) {
            const float determinant = glm::determinant(glm::mat3(primitive.worldTransform));
            if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-8f) {
                // A collapsed transform has no inverse to map through, and a guess
                // would answer for a surface the draw does not have.
                continue;
            }
            toLocal = glm::inverse(primitive.worldTransform);
        }
        // An affine map sends origin + unit * s onto the local ray with the same
        // parameter, so a local t is already a world distance.
        const glm::vec3 localOrigin = glm::vec3(toLocal * glm::vec4(origin, 1.0f));
        const glm::vec3 localDirection = glm::mat3(toLocal) * unit;

        pick::TriangleHit hit{};
        if (!geometry.ray(localOrigin, localDirection, hit) || (found && hit.t >= out.t)) {
            continue;
        }

        glm::uvec3 corners{};
        geometry.corners(hit.face, corners);
        const asset::Vertex& a = scene_.vertices[corners[0]];
        const asset::Vertex& b = scene_.vertices[corners[1]];
        const asset::Vertex& c = scene_.vertices[corners[2]];
        const float third = 1.0f - hit.barycentric.x - hit.barycentric.y;
        const glm::vec3 localNormal =
            a.normal * third + b.normal * hit.barycentric.x + c.normal * hit.barycentric.y;

        out.node = static_cast<std::size_t>(primitive.node);
        out.primitive = static_cast<std::uint32_t>(index);
        out.triangle = hit.triangle;
        out.t = hit.t;
        out.barycentric = hit.barycentric;
        out.position = origin + unit * hit.t;
        out.uv = a.uv * third + b.uv * hit.barycentric.x + c.uv * hit.barycentric.y;
        const glm::vec3 worldNormal =
            skinned ? localNormal : glm::mat3(primitive.normalTransform) * localNormal;
        const float normalLength = glm::length(worldNormal);
        // An asset without normals leaves them zero, and a zero-length normal stays
        // zero rather than becoming an invented up vector.
        out.normal = normalLength > 0.0f ? worldNormal / normalLength : glm::vec3(0.0f);
        found = true;
    }
    return found;
}

std::size_t Renderer::queryBox(
    const glm::vec3& center,
    const glm::vec3& halfExtent,
    std::size_t capacity,
    std::vector<std::size_t>& outNodes) const
{
    outNodes.clear();
    const glm::vec3 reach = glm::abs(halfExtent);
    const glm::vec3 boxMin = center - reach;
    const glm::vec3 boxMax = center + reach;

    const std::size_t nodeCount = scene_.nodes.size();
    std::vector<glm::vec3> boundsMin(nodeCount, boxMin);
    std::vector<glm::vec3> boundsMax(nodeCount, boxMax);
    std::vector<char> hasBox(nodeCount, 0);
    // A primitive's world box belongs to its own node and to every ancestor of
    // that node -- the same subtree rule nodeSnapshot reports, walked from the
    // other end, which is what keeps a node with no geometry of its own selectable
    // through its children. Only nodes with no geometry anywhere are left out:
    // their box is a point at the origin, and a marquee that selects it selects
    // something no frame draws.
    for (const asset::Primitive& primitive : scene_.primitives) {
        if (!primitive.enabled || primitive.node < 0 ||
            static_cast<std::size_t>(primitive.node) >= nodeCount) {
            continue;
        }
        std::size_t owner = static_cast<std::size_t>(primitive.node);
        std::size_t guard = 0;
        while (true) {
            if (!hasBox[owner]) {
                boundsMin[owner] = primitive.boundsMin;
                boundsMax[owner] = primitive.boundsMax;
                hasBox[owner] = 1;
            } else {
                boundsMin[owner] = glm::min(boundsMin[owner], primitive.boundsMin);
                boundsMax[owner] = glm::max(boundsMax[owner], primitive.boundsMax);
            }
            const int parent = scene_.nodes[owner].parent;
            // The parent links are read as authored, so a malformed chain has to
            // stop the walk; the guard is nodeSnapshot's own bound.
            if (parent < 0 || static_cast<std::size_t>(parent) >= nodeCount ||
                ++guard > nodeCount) {
                break;
            }
            owner = static_cast<std::size_t>(parent);
        }
    }

    std::size_t matched = 0;
    for (std::size_t node = 0; node < nodeCount; ++node) {
        if (!hasBox[node]) {
            continue;
        }
        const bool separated =
            boundsMin[node].x > boxMax.x || boundsMax[node].x < boxMin.x ||
            boundsMin[node].y > boxMax.y || boundsMax[node].y < boxMin.y ||
            boundsMin[node].z > boxMax.z || boundsMax[node].z < boxMin.z;
        if (separated) {
            continue;
        }
        ++matched;
        if (outNodes.size() < capacity) {
            outNodes.push_back(node);
        }
    }
    return matched;
}

bool Renderer::createShadowResources(std::string& error)
{
    shadowMap_ = createTexture(
        *device_,
        SDL_GPU_TEXTURETYPE_2D_ARRAY,
        kDepthFormat,
        SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
        static_cast<Uint32>(shadowMapSize_),
        static_cast<Uint32>(shadowMapSize_),
        static_cast<Uint32>(shadowCascadeCount_),
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "directional-shadow-map",
        error);
    if (!shadowMap_) {
        return false;
    }

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = SDL_GPU_FILTER_NEAREST;
    samplerInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samplerInfo.min_lod = 0.0f;
    samplerInfo.max_lod = 0.0f;
    samplerInfo.enable_compare = false;

    SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetStringProperty(
            properties,
            SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
            "shadow-pcf");
        samplerInfo.props = properties;
    }
    SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &samplerInfo);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    if (!handle) {
        error = std::string("SDL_CreateGPUSampler failed for shadow-pcf: ") + SDL_GetError();
        return false;
    }
    shadowSampler_ = gpu::Sampler(device_->handle(), handle);
    return true;
}

bool Renderer::submitAndAwait(SDL_GPUCommandBuffer* command, std::string& error)
{
    SDL_GPUFence* rawFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!rawFence) {
        error = std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError();
        return false;
    }

    const bool waited = SDL_WaitForGPUFences(device_->handle(), true, &rawFence, 1);
    SDL_ReleaseGPUFence(device_->handle(), rawFence);
    if (!waited) {
        error = std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError();
        return false;
    }
    return true;
}

gpu::Texture Renderer::createSkyCubeTexture(std::string& error)
{
    return createTexture(
        *device_,
        SDL_GPU_TEXTURETYPE_CUBE,
        kHdrFormat,
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
        kSkyCubeSize,
        kSkyCubeSize,
        kCubeFaceCount,
        kSkyCubeMipLevels,
        SDL_GPU_SAMPLECOUNT_1,
        "sky-cube",
        error);
}

bool Renderer::createSkyCubeResources(std::string& error)
{
    skyCubeEnabled_ = false;
    activeEnv_.skyCube = createSkyCubeTexture(error);
    activeEnv_.skyCubeSize = kSkyCubeSize;
    activeEnv_.skyCubeMips = kSkyCubeMipLevels;

    if (activeEnv_.skyCube) {
        error.clear();
        cubeSampler_ = createCubeSampler(*device_, error);
    }

    bool ready = false;
    if (activeEnv_.skyCube && cubeSampler_) {
        ready = createFullscreenPipeline(
            skyCubeVertexShader_.get(),
            skyCubeFragmentShader_.get(),
            kHdrFormat,
            "sky-cube",
            skyCubePipeline_,
            error)
            && generateSkyCube(error);
    }

    if (!ready) {
        const std::string reason = error.empty() ? "unknown GPU failure" : error;
        error.clear();
        logWarn("Sky cubemap unavailable (%s); the background falls back to the clear color",
            reason.c_str());
        activeEnv_.skyCube.reset();
        skyCubePipeline_.reset();
        return true;
    }

    skyCubeEnabled_ = true;
    return true;
}

void Renderer::releaseSkyCube()
{
    skyCubePipeline_.reset();
    abandonSkyBake();
    activeEnv_ = EnvironmentSet{};
    legacyEnv_ = EnvironmentSet{};
    legacyEnvIsActive_ = false;
    cubeSampler_.reset();
    skyCubeEnabled_ = false;
}

bool Renderer::createIblTextures(std::string& error)
{
    constexpr SDL_GPUTextureUsageFlags kTargetAndSample =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

    bool created = true;

    activeEnv_.irradianceCube = createTexture(
        *device_,
        SDL_GPU_TEXTURETYPE_CUBE,
        kHdrFormat,
        kTargetAndSample,
        kIrradianceCubeSize,
        kIrradianceCubeSize,
        kCubeFaceCount,
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "ibl-irradiance-cube",
        error);
    activeEnv_.irradianceSize = kIrradianceCubeSize;
    created = created && static_cast<bool>(activeEnv_.irradianceCube);

    activeEnv_.prefilteredCube = createTexture(
        *device_,
        SDL_GPU_TEXTURETYPE_CUBE,
        kHdrFormat,
        kTargetAndSample,
        kPrefilterSize,
        kPrefilterSize,
        kCubeFaceCount,
        kPrefilterMipLevels,
        SDL_GPU_SAMPLECOUNT_1,
        "ibl-prefilter-cube",
        error);
    activeEnv_.prefilterSize = kPrefilterSize;
    activeEnv_.prefilterMips = kPrefilterMipLevels;
    created = created && static_cast<bool>(activeEnv_.prefilteredCube);

    brdfLut_ = createTexture(
        *device_,
        SDL_GPU_TEXTURETYPE_2D,
        kBrdfLutFormat,
        kTargetAndSample,
        kBrdfLutSize,
        kBrdfLutSize,
        1,
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "ibl-brdf-lut",
        error);
    created = created && static_cast<bool>(brdfLut_);
    return created;
}

bool Renderer::createIblResources(std::string& error)
{
    iblEnabled_ = false;
    iblPrefilterMaxMip_ = 0.0f;
    // A request is satisfied by either its filtered maps or its fallbacks.
    iblResourcesRequested_ = config_.ibl;
    if (!config_.ibl) {
        logInfo("Image-based lighting: disabled, ambient uses the hemispheric approximation");
        return createIblPlaceholders(error);
    }
    if (!skyCubeEnabled_) {
        logWarn("Image-based lighting unavailable (no sky cubemap); ambient falls back to the hemispheric approximation");
        return createIblPlaceholders(error);
    }

    bool created = createIblTextures(error);

    if (created && !cubeSampler_) {
        error.clear();
        cubeSampler_ = createCubeSampler(*device_, error);
        created = static_cast<bool>(cubeSampler_);
    }

    if (created) {
        created =
            createFullscreenPipeline(
                iblFilterVertexShader_.get(),
                iblFilterFragmentShader_.get(),
                kHdrFormat,
                "ibl-filter",
                iblFilterPipeline_,
                error)
            && createFullscreenPipeline(
                brdfLutVertexShader_.get(),
                brdfLutFragmentShader_.get(),
                kBrdfLutFormat,
                "ibl-brdf-lut",
                brdfLutPipeline_,
                error);
    }

    if (created) {
        created = precomputeIbl(error);
    }

    if (!created) {
        const std::string reason = error.empty() ? "unknown GPU failure" : error;
        error.clear();
        logWarn("Image-based lighting unavailable (%s); ambient falls back to the hemispheric approximation",
            reason.c_str());
        return createIblPlaceholders(error);
    }

    iblEnabled_ = true;
    iblPrefilterMaxMip_ = static_cast<float>(kPrefilterMipLevels - 1);
    return true;
}

bool Renderer::createIblPlaceholders(std::string& error)
{
    iblEnabled_ = false;
    iblPrefilterMaxMip_ = 0.0f;

    if (!cubeSampler_) {
        error.clear();
        cubeSampler_ = createCubeSampler(*device_, error);
        if (!cubeSampler_) {
            return false;
        }
    }

    if (!activeEnv_.irradianceCube) {
        error.clear();
        activeEnv_.irradianceCube = createTexture(
            *device_,
            SDL_GPU_TEXTURETYPE_CUBE,
            kHdrFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            kCubeFaceCount,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            "ibl-irradiance-fallback",
            error);
        activeEnv_.irradianceSize = 1;
        if (!activeEnv_.irradianceCube) {
            return false;
        }
    }

    if (!activeEnv_.prefilteredCube) {
        error.clear();
        activeEnv_.prefilteredCube = createTexture(
            *device_,
            SDL_GPU_TEXTURETYPE_CUBE,
            kHdrFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            kCubeFaceCount,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            "ibl-prefilter-fallback",
            error);
        activeEnv_.prefilterSize = 1;
        activeEnv_.prefilterMips = 1;
        if (!activeEnv_.prefilteredCube) {
            return false;
        }
    }

    if (!brdfLut_) {
        error.clear();
        brdfLut_ = createTexture(
            *device_,
            SDL_GPU_TEXTURETYPE_2D,
            kBrdfLutFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            1,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            "ibl-brdf-lut-fallback",
            error);
        if (!brdfLut_) {
            return false;
        }
    }

    return true;
}

bool Renderer::createOitPlaceholders(std::string& error)
{
    // The tonemap fragment declares all three textures regardless of the mode,
    // so the disabled path still needs valid descriptors in every slot. They are
    // also the fallback if the per-frame accumulation targets are ever missing.
    if (!oitPlaceholderAccum_) {
        error.clear();
        oitPlaceholderAccum_ = createTexture(
            *device_,
            kHdrFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            "oit-accum-fallback",
            error);
        if (!oitPlaceholderAccum_) {
            return false;
        }
    }

    if (!oitPlaceholderWeights_) {
        error.clear();
        oitPlaceholderWeights_ = createTexture(
            *device_,
            kOitWeightsFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            "oit-weights-fallback",
            error);
        if (!oitPlaceholderWeights_) {
            return false;
        }
    }

    return true;
}

bool Renderer::createPostResources(std::string& error)
{
    // The tonemap fragment declares the bloom sampler regardless of the mode,
    // so the disabled path still needs a valid descriptor in that slot. Like
    // the OIT fallbacks, the contents are never read while bloomEnabled is
    // cleared, so no upload is needed (and createTextureWithPixels assumes
    // 4 bytes per pixel, which would underfill a 16F level).
    if (!bloomPlaceholder_) {
        error.clear();
        bloomPlaceholder_ = createTexture(
            *device_,
            kHdrFormat,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            1,
            1,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            "bloom-fallback",
            error);
        if (!bloomPlaceholder_) {
            return false;
        }
    }

    if (!postSampler_) {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = SDL_GPU_FILTER_LINEAR;
        info.mag_filter = SDL_GPU_FILTER_LINEAR;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.min_lod = 0.0f;
        // Every post target has a single level, so no mip may be selected.
        info.max_lod = 0.0f;

        SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties) {
            SDL_SetStringProperty(
                properties,
                SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
                "post-linear-clamp");
            info.props = properties;
        }
        SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = std::string("SDL_CreateGPUSampler failed for post-linear-clamp: ") +
                SDL_GetError();
            return false;
        }
        postSampler_ = gpu::Sampler(device_->handle(), handle);
    }

    // M16-01: the TAA resolve samples depth at the reprojected texel; nearest
    // filtering keeps two different silhouette depths from blending into one.
    // M16-05: the sampler (and, after a runtime enable, the shaders and the
    // pipeline) are created through the same helper the frame's target gate
    // calls, so the two entry points cannot disagree.
    if (!ensureTaaResources(error)) {
        return false;
    }
    return true;
}

bool Renderer::ensureTaaResources(std::string& error)
{
    if (!taaEnabled_) {
        return true;
    }

    const std::string extension = device_->shaderExtension();
    if (extension.empty()) {
        error = "The GPU device does not expose a usable shader format.";
        return false;
    }
    if (!taaVertexShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "taa.vert." + extension),
            SDL_GPU_SHADERSTAGE_VERTEX,
            "VSMain",
            0,
            0,
            taaVertexShader_,
            error)) {
        return false;
    }
    if (!taaFragmentShader_ && !device_->createShader(
            joinPath(config_.shaderDir, "taa.frag." + extension),
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            "PSMain",
            4,
            1,
            taaFragmentShader_,
            error)) {
        return false;
    }
    if (!taaPipeline_ && !createFullscreenPipeline(
            taaVertexShader_.get(),
            taaFragmentShader_.get(),
            kHdrFormat,
            "taa",
            taaPipeline_,
            error)) {
        return false;
    }
    if (!ensureMotionResources(error)) {
        return false;
    }

    if (!taaDepthSampler_) {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = SDL_GPU_FILTER_NEAREST;
        info.mag_filter = SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.min_lod = 0.0f;
        info.max_lod = 0.0f;

        SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties) {
            SDL_SetStringProperty(
                properties,
                SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING,
                "taa-depth-nearest-clamp");
            info.props = properties;
        }
        SDL_GPUSampler* handle = SDL_CreateGPUSampler(device_->handle(), &info);
        if (properties) {
            SDL_DestroyProperties(properties);
        }
        if (!handle) {
            error = std::string("SDL_CreateGPUSampler failed for taa-depth-nearest-clamp: ") +
                SDL_GetError();
            return false;
        }
        taaDepthSampler_ = gpu::Sampler(device_->handle(), handle);
    }

    return true;
}

void Renderer::releaseIblResources()
{
    brdfLutPipeline_.reset();
    iblFilterPipeline_.reset();
    brdfLut_.reset();
    abandonSkyBake();
    // The sky cube shares the EnvironmentSet with the IBL maps but outlives an
    // IBL rebuild, so only the filtered half is released here. A pending first
    // runtime bake keeps legacyEnvIsActive_ set so the live legacy set is parked
    // in legacyEnv_ when that bake eventually commits.
    activeEnv_.irradianceCube.reset();
    activeEnv_.irradianceSize = 0;
    activeEnv_.prefilteredCube.reset();
    activeEnv_.prefilterSize = 0;
    activeEnv_.prefilterMips = 0;
    legacyEnv_.irradianceCube.reset();
    legacyEnv_.irradianceSize = 0;
    legacyEnv_.prefilteredCube.reset();
    legacyEnv_.prefilterSize = 0;
    legacyEnv_.prefilterMips = 0;
    drainRetiredSkyBakes();
    iblEnabled_ = false;
    // No request is satisfied any more, so the next build always runs -- the
    // shutdown path reaches here with a config_ that describes the next window.
    iblResourcesRequested_ = false;
    iblPrefilterMaxMip_ = 0.0f;
}

// Rebuilds the key uniforms and both pools from scene_.lights. The load calls
// this with updateActivation=true, which is where the Forward+ decision, the
// shadow switch and the zero-intensity warning live; a runtime write calls it
// with false, so pool membership follows the stored values while the activation,
// the shadow switch and the IBL stay exactly where the load left them.
void Renderer::resolveLights(bool updateActivation)
{
    lightsPS_ = shader::SceneLightsPS{};
    selectedLightCount_ = 0;
    droppedLightsByRange_ = 0;
    droppedLightsByLimit_ = 0;
    selectedLightIndices_.clear();
    clusterLightSourceIndices_.clear();
    nonKeyCandidateCount_ = 0;
    clusterableCandidateCount_ = 0;
    clusteredLightCount_ = 0;
    clusterDroppedByRange_ = 0;
    clusterDroppedByLimit_ = 0;

    if (scene_.lights.empty() || !config_.gltfLights) {
        return;
    }

    const float scale = lightScale_;

    // The key's color and intensity follow its source record; the direction is
    // the pose pass's channel and is re-normalized only when it is finite, so a
    // collapsed animation frame keeps the previous axis exactly as the clip
    // path already does.
    if (keyLightSourceIndex_ < scene_.lights.size()) {
        const asset::PunctualLight& key = scene_.lights[keyLightSourceIndex_];
        keyLightColor_ = key.color;
        keyLightIntensity_ = key.intensity * scale;
        const float lengthSquared = glm::dot(key.direction, key.direction);
        if (std::isfinite(lengthSquared) && lengthSquared > 1.0e-12f) {
            // M13-03: glm::normalize multiplies by inversesqrt(dot) while the
            // M12-03 form divided by sqrt(dot); the two differ by up to one ULP,
            // which moved 26 channels of the M3-10 stress frame. Keeping the
            // glm form restores the frozen M3-08 reference byte for byte.
            keyLightDirection_ = glm::normalize(key.direction);
        }
    }

    std::vector<asset::PunctualLight> candidates;
    std::vector<std::size_t> candidateSourceIndices;
    candidates.reserve(scene_.lights.size());
    candidateSourceIndices.reserve(scene_.lights.size());
    for (std::size_t index = 0; index < scene_.lights.size(); ++index) {
        if (index == keyLightSourceIndex_) {
            continue;
        }
        // A runtime light whose owner was tombstoned by a structural edit is
        // skipped like the pose pass skips it; imported lights stay selectable.
        if (index >= importedLightCount_ &&
            scene_.lights[index].node >= 0 &&
            static_cast<std::size_t>(scene_.lights[index].node) < scene_.nodes.size() &&
            !scene_.nodes[static_cast<std::size_t>(scene_.lights[index].node)].inScene) {
            continue;
        }
        asset::PunctualLight light = scene_.lights[index];
        light.intensity *= scale;
        candidates.push_back(light);
        candidateSourceIndices.push_back(index);
    }

    nonKeyCandidateCount_ = candidates.size();
    for (const asset::PunctualLight& candidate : candidates) {
        if (cluster::isClusterable(candidate)) {
            ++clusterableCandidateCount_;
        }
    }
    const cluster::ClusterSelection clustered = cluster::selectClusteredLights(
        candidates,
        scene_.boundsMin,
        scene_.boundsMax,
        cluster::kMaxLights);
    clusteredLightCount_ = clustered.lights.size();
    clusterDroppedByRange_ = clustered.droppedByRange;
    clusterDroppedByLimit_ = clustered.droppedByLimit;

    if (updateActivation) {
        const cluster::Activation activation = cluster::decideForwardPlus(
            config_.forwardPlus,
            nonKeyCandidateCount_,
            clusterableCandidateCount_,
            clusteredLightCount_);
        forwardPlusActive_ = activation.active;
        forwardPlusReason_ = activation.reason;
    }

    light::Selection selection;
    if (forwardPlusActive_) {
        // The two pools are disjoint: finite-range point/spot lights leave the
        // eight global slots entirely, which is the reason the switch exists.
        const cluster::PoolSelection pools = cluster::selectLightPools(
            candidates,
            scene_.boundsMin,
            scene_.boundsMax,
            light::kMaxPunctualLights,
            cluster::kMaxLights);
        selection = pools.global;
        selectedLightIndices_.reserve(selection.indices.size());
        for (const std::size_t filtered : selection.indices) {
            selectedLightIndices_.push_back(
                candidateSourceIndices[pools.globalIndices[filtered]]);
        }
        clusterLightSourceIndices_.reserve(pools.clustered.indices.size());
        for (const std::size_t candidate : pools.clustered.indices) {
            clusterLightSourceIndices_.push_back(candidateSourceIndices[candidate]);
        }
    } else {
        // Every earlier pixel baseline was captured with this single-pool
        // selection, so the inactive path keeps it byte for byte.
        selection = light::selectPunctualLights(
            candidates,
            scene_.boundsMin,
            scene_.boundsMax,
            light::kMaxPunctualLights);
        selectedLightIndices_.reserve(selection.indices.size());
        for (const std::size_t candidate : selection.indices) {
            selectedLightIndices_.push_back(candidateSourceIndices[candidate]);
        }
    }
    selectedLightCount_ = selection.lights.size();
    droppedLightsByRange_ = selection.droppedByRange;
    droppedLightsByLimit_ = selection.droppedByLimit;

    lightsPS_.counts.x = static_cast<float>(selection.lights.size());
    for (std::size_t index = 0; index < selection.lights.size(); ++index) {
        const asset::PunctualLight& source = selection.lights[index];
        shader::SceneLightPS& target = lightsPS_.lights[index];
        target.positionRange = glm::vec4(source.position, source.range);
        const float type = source.type == asset::LightType::Directional
            ? 0.0f
            : (source.type == asset::LightType::Point ? 1.0f : 2.0f);
        target.directionType = glm::vec4(source.direction, type);
        target.colorIntensity = glm::vec4(source.color, source.intensity);
        target.cone = glm::vec4(source.innerConeCos, source.outerConeCos, 0.0f, 0.0f);
    }
}

void Renderer::prepareLights()
{
    keyLightDirection_ = kLightDirection;
    keyLightIntensity_ = kLightIntensity;
    keyLightColor_ = kLightColor;
    importedLightCount_ = scene_.lights.size();
    keyLightSourceIndex_ = static_cast<std::size_t>(-1);
    lightScale_ = std::max(config_.lightScale, 0.0f);
    forwardPlusActive_ = false;
    forwardPlusReason_ = "no imported lights";
    forwardPlusPending_ = false;
    forwardPlusPendingActive_ = false;
    forwardPlusPendingReason_ = "";

    if (scene_.lights.empty()) {
        resolveLights(true);
        return;
    }
    if (!config_.gltfLights) {
        forwardPlusReason_ = "glTF punctual lights disabled";
        resolveLights(true);
        logInfo("glTF punctual lights: %zu imported, disabled by --no-gltf-lights | using the built-in sun",
            scene_.lights.size());
        return;
    }

    // The first directional in traversal order becomes the key light: it takes
    // over the built-in sun's intensity slot and owns the only shadow map.
    std::size_t keyIndex = scene_.lights.size();
    for (std::size_t index = 0; index < scene_.lights.size(); ++index) {
        if (scene_.lights[index].type == asset::LightType::Directional) {
            keyIndex = index;
            break;
        }
    }

    if (keyIndex < scene_.lights.size()) {
        keyLightSourceIndex_ = keyIndex;
        if (scene_.lights[keyIndex].intensity * lightScale_ <= 0.0f) {
            shadowsEnabled_ = false;
            logWarn("glTF punctual lights: the key directional has zero intensity; shadows are disabled");
        }
    } else {
        keyLightIntensity_ = 0.0f;
        shadowsEnabled_ = false;
        logWarn("glTF punctual lights: no directional light; the built-in sun is replaced by the imported set and shadows are disabled");
    }

    resolveLights(true);

    logInfo("glTF punctual lights: %zu imported | key directional %.2f (scale %.2f) | %zu punctual selected | %zu dropped (range/zero), %zu over the %zu-light cap",
        importedLightCount_,
        keyLightIntensity_,
        lightScale_,
        selectedLightCount_,
        droppedLightsByRange_,
        droppedLightsByLimit_,
        light::kMaxPunctualLights);
}

void Renderer::flushLightWrites()
{
    if (!lightsDirty_) {
        return;
    }
    lightsDirty_ = false;
    if (!config_.gltfLights) {
        return;
    }
    resolveLights(false);
    // M7-05: every light-table mutation re-runs the Auto rule with the counts the
    // resolve just produced. A different answer is recorded, not applied: this
    // frame keeps the family it started on, and the switch is committed before
    // the next draw entry takes its command buffer.
    if (config_.forwardPlus == cluster::ForwardPlusMode::Auto) {
        const cluster::Activation desired = cluster::decideForwardPlus(
            config_.forwardPlus,
            nonKeyCandidateCount_,
            clusterableCandidateCount_,
            clusteredLightCount_);
        if (desired.active != forwardPlusActive_) {
            forwardPlusPending_ = true;
            forwardPlusPendingActive_ = desired.active;
            forwardPlusPendingReason_ = desired.reason;
        }
    }
    logForwardPlus();
    // Light-table mutations re-resolve the glTF key; in runtime sky mode the
    // sun overrides it again without inheriting lightScale_.
    applyRuntimeSun();
}

void Renderer::flushRuntimeWrites()
{
    flushEntityTransforms();
    flushLightWrites();
}

// Commits the deferred family switch (M7-05). The old family's shaders and
// pipeline slots stay cached, so flipping back costs only the cluster buffers,
// which retire when a scene leaves the family.
void Renderer::applyPendingForwardPlusSwitch()
{
    if (!forwardPlusPending_) {
        return;
    }
    forwardPlusPending_ = false;
    if (forwardPlusPendingActive_ == forwardPlusActive_) {
        return;
    }

    const bool previous = forwardPlusActive_;
    forwardPlusActive_ = forwardPlusPendingActive_;
    std::string error;
    Uint32 createdScene = 0;
    Uint32 createdShadow = 0;
    Uint32 createdPrepass = 0;
    if (!ensureSceneShaders(error) ||
        !ensureVariantPipelines(
            error, &createdScene, &createdShadow, &createdPrepass) ||
        !ensureClusterPipeline(error) ||
        !ensureClusterBuffers(targetWidth_, targetHeight_, error)) {
        forwardPlusActive_ = previous;
        logError("Forward+ switch: %s", error.c_str());
        return;
    }
    // The second family's slots come out of the same variant cache the load
    // filled, so a flip back into a family already built reports 0 here.
    logInfo("Forward+ switch: %s | %u scene pipeline(s) built for the new family",
        forwardPlusActive_ ? "on" : "off",
        createdScene);
    forwardPlusReason_ = forwardPlusPendingReason_;
    resolveLights(false);
    logForwardPlus();
}

void Renderer::updateShadowMatrix(bool logDetails)
{
    const glm::vec3 boundsMin = scene_.boundsMin;
    const glm::vec3 boundsMax = scene_.boundsMax;
    const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
    const glm::vec3 extents = glm::max(boundsMax - boundsMin, glm::vec3(0.0f));
    const float sceneRadius = std::max(glm::length(extents) * 0.5f, 0.1f);

    const glm::vec3 lightDirection = keyLightDirection_;
    const glm::vec3 up = std::abs(lightDirection.y) > 0.99f
        ? glm::vec3(0.0f, 0.0f, 1.0f)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 eye = center - lightDirection * (sceneRadius * 3.0f + 1.0f);
    const glm::mat4 lightView = glm::lookAtRH(eye, center, up);

    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float minZ = std::numeric_limits<float>::max();
    float maxX = -std::numeric_limits<float>::max();
    float maxY = -std::numeric_limits<float>::max();
    float maxZ = -std::numeric_limits<float>::max();
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point(
            (corner & 1) ? boundsMax.x : boundsMin.x,
            (corner & 2) ? boundsMax.y : boundsMin.y,
            (corner & 4) ? boundsMax.z : boundsMin.z);
        const glm::vec4 lightSpace = lightView * glm::vec4(point, 1.0f);
        minX = std::min(minX, lightSpace.x);
        minY = std::min(minY, lightSpace.y);
        minZ = std::min(minZ, lightSpace.z);
        maxX = std::max(maxX, lightSpace.x);
        maxY = std::max(maxY, lightSpace.y);
        maxZ = std::max(maxZ, lightSpace.z);
    }

    float halfExtent = std::max(maxX - minX, maxY - minY) * 0.5f;
    halfExtent = std::max(halfExtent * 1.02f, 0.5f);

    const float texelSize = 2.0f * halfExtent / static_cast<float>(shadowMapSize_);
    const float centerX =
        std::floor((minX + maxX) * 0.5f / texelSize + 0.5f) * texelSize;
    const float centerY =
        std::floor((minY + maxY) * 0.5f / texelSize + 0.5f) * texelSize;

    const float depthMargin = std::max(sceneRadius * 0.25f, 0.5f);
    const float nearPlane = std::max(0.01f, -maxZ - depthMargin);
    const float farPlane = std::max(nearPlane + 0.01f, -minZ + depthMargin);

    const glm::mat4 lightProjection = glm::orthoRH_ZO(
        centerX - halfExtent,
        centerX + halfExtent,
        centerY - halfExtent,
        centerY + halfExtent,
        nearPlane,
        farPlane);
    shadowViewProjection_ = lightProjection * lightView;
    shadowWorldTexelSize_ = texelSize;

    if (logDetails) {
        logInfo("Shadow ortho: %.2f x %.2f world units, depth %.2f..%.2f, %.4f world/texel",
            halfExtent * 2.0f,
            halfExtent * 2.0f,
            nearPlane,
            farPlane,
            texelSize);
    }
}
void Renderer::updateShadowCascadeData(
    const glm::mat4& view,
    const glm::mat4& projection,
    float nearZ,
    float farZ,
    bool perspective)
{
    shadowCascadeEmpty_.fill(true);
    shadowCascadeMode_ = shadowsEnabled_ && shadowCascadeCount_ > 1u && perspective;
    if (!shadowCascadeMode_) {
        return;
    }

    shadow::CameraFrustum camera =
        shadow::makeCameraFrustum(view, projection, nearZ, farZ);
    shadow::CascadeConfig config{};
    config.count = shadowCascadeCount_;
    config.lambda = shadowCascadeLambda_;
    config.maxDistance = shadowCascadeMaxDistance_;
    config.blend = shadowCascadeBlend_;
    config.mapSize = static_cast<std::uint32_t>(shadowMapSize_);
    shadowCascades_ = shadow::buildCascades(camera, keyLightDirection_, config);
}

bool Renderer::uploadShadowDebugLines(std::string& error)
{
    overlayLineBuffer_.reset();
    overlayLineVertexCount_ = 0;
    if (!config_.shadowFrustumDebug) {
        return true;
    }

    const glm::mat4 inverseShadow = glm::inverse(shadowViewProjection_);
    std::array<glm::vec3, 8> frustumCorners;
    std::array<glm::vec3, 8> boundsCorners;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec4 lightNdc(
            (corner & 1) ? 1.0f : -1.0f,
            (corner & 2) ? 1.0f : -1.0f,
            (corner & 4) ? 1.0f : 0.0f,
            1.0f);
        glm::vec4 world = inverseShadow * lightNdc;
        world /= world.w;
        frustumCorners[corner] = glm::vec3(world);

        boundsCorners[corner] = glm::vec3(
            (corner & 1) ? scene_.boundsMax.x : scene_.boundsMin.x,
            (corner & 2) ? scene_.boundsMax.y : scene_.boundsMin.y,
            (corner & 4) ? scene_.boundsMax.z : scene_.boundsMin.z);
    }

    constexpr int edges[12][2] = {
        { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 },
        { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 },
        { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },
    };

    const glm::vec4 frustumColor(1.6f, 1.2f, 0.15f, 0.9f);
    const glm::vec4 boundsColor(0.2f, 1.2f, 1.8f, 0.9f);

    std::vector<OverlayVertex> vertices;
    vertices.reserve(48);
    for (const auto& edge : edges) {
        vertices.push_back(OverlayVertex{
            glm::vec4(frustumCorners[edge[0]], 1.0f), frustumColor });
        vertices.push_back(OverlayVertex{
            glm::vec4(frustumCorners[edge[1]], 1.0f), frustumColor });
        vertices.push_back(OverlayVertex{
            glm::vec4(boundsCorners[edge[0]], 1.0f), boundsColor });
        vertices.push_back(OverlayVertex{
            glm::vec4(boundsCorners[edge[1]], 1.0f), boundsColor });
    }

    const Uint32 byteSize =
        static_cast<Uint32>(vertices.size() * sizeof(OverlayVertex));
    if (!device_->createBufferWithData(
            SDL_GPU_BUFFERUSAGE_VERTEX,
            vertices.data(),
            byteSize,
            overlayLineBuffer_,
            error)) {
        return false;
    }

    overlayLineVertexCount_ = static_cast<std::uint32_t>(vertices.size());
    return true;
}

bool Renderer::createLodOverlayBuffers(std::string& error)
{
    if (!config_.lodDebug || scene_.lodChains.empty()) {
        return true;
    }

    const Uint32 byteSize = static_cast<Uint32>(
        kLodOverlayMaxBoxes * kLodOverlayBoxVertices * sizeof(OverlayVertex));
    for (FrameResources& frame : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size = byteSize;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the LOD overlay: ") +
                SDL_GetError();
            return false;
        }
        frame.lodOverlayBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = byteSize;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string(
                "SDL_CreateGPUTransferBuffer failed for the LOD overlay: ") + SDL_GetError();
            return false;
        }
        frame.lodOverlayTransfer = gpu::TransferBuffer(device_->handle(), transfer);
    }

    lodOverlayScratch_.reserve(kLodOverlayMaxBoxes * kLodOverlayBoxVertices);
    uploadedBytes_ += byteSize * static_cast<Uint32>(frames_.size());
    return true;
}

// The overlay follows the level choices, so it is repacked every frame; the
// slot's own transfer buffer is safe to overwrite because its fence passed.
bool Renderer::uploadLodOverlayData(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    if (!frame.lodOverlayBuffer || lodOverlayScratch_.empty()) {
        return true;
    }

    const Uint32 byteSize =
        static_cast<Uint32>(lodOverlayScratch_.size() * sizeof(OverlayVertex));
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.lodOverlayTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the LOD overlay: %s", SDL_GetError());
        return false;
    }
    std::memcpy(mapped, lodOverlayScratch_.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.lodOverlayTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the LOD overlay: %s", SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = frame.lodOverlayTransfer.get();
    source.offset = 0;
    SDL_GPUBufferRegion destination{};
    destination.buffer = frame.lodOverlayBuffer.get();
    destination.offset = 0;
    destination.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    return true;
}

void Renderer::captureDebugFrustum()
{
    debugFrustumValid_ = false;
    if (config_.debugView != DebugView::Frustum) {
        return;
    }

    int width = 0;
    int height = 0;
    windowPixelSize(width, height);
    const float aspect =
        width > 0 && height > 0
        ? static_cast<float>(width) / static_cast<float>(height)
        : 16.0f / 9.0f;
    const glm::mat4 viewProjection =
        camera_.projectionMatrix(aspect) * camera_.viewMatrix();
    debugFrustumCorners_ = Frustum::worldCorners(glm::inverse(viewProjection));
    debugFrustumBoundsMin_ = scene_.boundsMin;
    debugFrustumBoundsMax_ = scene_.boundsMax;
    debugFrustumValid_ = true;

    const glm::vec3 nearCenter =
        (debugFrustumCorners_[0] + debugFrustumCorners_[1] +
            debugFrustumCorners_[2] + debugFrustumCorners_[3]) * 0.25f;
    const glm::vec3 farCenter =
        (debugFrustumCorners_[4] + debugFrustumCorners_[5] +
            debugFrustumCorners_[6] + debugFrustumCorners_[7]) * 0.25f;
    logInfo("Frozen debug frustum: %.2f m to %.2f m from the framing camera | scene bounds (%.2f %.2f %.2f) - (%.2f %.2f %.2f)",
        glm::distance(camera_.position(), nearCenter),
        glm::distance(camera_.position(), farCenter),
        debugFrustumBoundsMin_.x,
        debugFrustumBoundsMin_.y,
        debugFrustumBoundsMin_.z,
        debugFrustumBoundsMax_.x,
        debugFrustumBoundsMax_.y,
        debugFrustumBoundsMax_.z);
}

void Renderer::buildDebugOverlay()
{
    debugOverlayScratch_.clear();
    debugOverlayVertexCount_ = 0;
    debugOverlayBoxesDrawn_ = 0;

    const DebugView view = config_.debugView;
    if (!debugViewIsLines(view)) {
        return;
    }
    if (view == DebugView::Frustum && !debugFrustumValid_) {
        return;
    }

    auto appendEdges = [this](const std::array<glm::vec3, 8>& corners, const glm::vec4& color) {
        for (const auto& edge : kDebugBoxEdgeIndices) {
            for (const std::uint8_t corner : edge) {
                debugOverlayScratch_.push_back(OverlayVertex{
                    glm::vec4(corners[corner], 1.0f), color });
            }
        }
        ++debugOverlayBoxesDrawn_;
    };
    auto appendBox = [&appendEdges](
        const glm::vec3& boundsMin, const glm::vec3& boundsMax, const glm::vec4& color) {
        std::array<glm::vec3, 8> corners{};
        for (std::uint32_t corner = 0; corner < corners.size(); ++corner) {
            corners[corner] = glm::vec3(
                (corner & 1u) ? boundsMax.x : boundsMin.x,
                (corner & 2u) ? boundsMax.y : boundsMin.y,
                (corner & 4u) ? boundsMax.z : boundsMin.z);
        }
        appendEdges(corners, color);
    };

    if (view == DebugView::Frustum) {
        const glm::vec4 frustumColor(1.6f, 0.85f, 0.2f, 0.9f);
        const glm::vec4 boundsColor(0.2f, 1.2f, 1.8f, 0.9f);
        appendEdges(debugFrustumCorners_, frustumColor);
        appendBox(debugFrustumBoundsMin_, debugFrustumBoundsMax_, boundsColor);
    } else {
        // One box per primitive the draw list accepted, colored by the level it
        // draws. Untagged primitives have no level, so they stay neutral.
        const glm::vec4 levelColors[lod::kMaxLevels] = {
            glm::vec4(0.15f, 1.5f, 0.3f, 0.85f),
            glm::vec4(1.5f, 1.35f, 0.15f, 0.85f),
            glm::vec4(0.2f, 1.2f, 1.8f, 0.85f),
            glm::vec4(1.5f, 0.35f, 1.4f, 0.85f),
        };
        const glm::vec4 untaggedColor(0.85f, 0.85f, 0.9f, 0.8f);
        const std::size_t wanted = opaqueDraws_.size() + transparentDraws_.size();
        const auto emit = [&](const DrawItem& item) {
            if (debugOverlayBoxesDrawn_ >= kDebugOverlayMaxBoxes) {
                return;
            }
            const asset::Primitive& primitive = scene_.primitives[item.primitive];
            glm::vec4 color = untaggedColor;
            if (primitive.lod >= 0) {
                const std::size_t level = static_cast<std::size_t>(primitive.lodLevel);
                color = level < lod::kMaxLevels
                    ? levelColors[level]
                    : levelColors[lod::kMaxLevels - 1];
            }
            appendBox(primitive.boundsMin, primitive.boundsMax, color);
        };
        for (const DrawItem& item : opaqueDraws_) {
            emit(item);
        }
        for (const DrawItem& item : transparentDraws_) {
            emit(item);
        }
        if (wanted > kDebugOverlayMaxBoxes && !debugOverlayTruncationLogged_) {
            logInfo("Debug AABB overlay: %zu visible primitive(s) exceed the %u-box cap; drawing %u, truncating %zu",
                wanted,
                kDebugOverlayMaxBoxes,
                debugOverlayBoxesDrawn_,
                wanted - debugOverlayBoxesDrawn_);
            debugOverlayTruncationLogged_ = true;
        }
    }

    debugOverlayVertexCount_ = static_cast<std::uint32_t>(debugOverlayScratch_.size());
    if (!debugOverlayBuildLogged_ && debugOverlayVertexCount_ > 0) {
        const std::uint32_t capacity =
            view == DebugView::Aabb ? kDebugOverlayMaxBoxes : kDebugFrustumBoxes;
        logInfo("Debug overlay %s: %u box(es), %u line vertices (cap %u box(es))",
            debugViewName(view),
            debugOverlayBoxesDrawn_,
            debugOverlayVertexCount_,
            capacity);
        debugOverlayBuildLogged_ = true;
    }
}

bool Renderer::createDebugOverlayBuffers(std::string& error)
{
    debugOverlayBytes_ = 0;
    const DebugView view = config_.debugView;
    if (!debugViewIsLines(view) || scene_.primitives.empty() ||
        (view == DebugView::Frustum && !debugFrustumValid_)) {
        return true;
    }

    const std::uint32_t boxes =
        view == DebugView::Aabb ? kDebugOverlayMaxBoxes : kDebugFrustumBoxes;
    const Uint32 byteSize = static_cast<Uint32>(
        boxes * kDebugOverlayBoxVertices * sizeof(OverlayVertex));
    for (FrameResources& frame : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size = byteSize;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the debug overlay: ") +
                SDL_GetError();
            return false;
        }
        frame.debugOverlayBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = byteSize;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string(
                "SDL_CreateGPUTransferBuffer failed for the debug overlay: ") + SDL_GetError();
            return false;
        }
        frame.debugOverlayTransfer = gpu::TransferBuffer(device_->handle(), transfer);
    }

    debugOverlayScratch_.reserve(
        static_cast<std::size_t>(boxes) * kDebugOverlayBoxVertices);
    debugOverlayBytes_ = byteSize;
    uploadedBytes_ += static_cast<std::size_t>(byteSize) * frames_.size();
    return true;
}

bool Renderer::uploadDebugOverlayData(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    if (!frame.debugOverlayBuffer || debugOverlayScratch_.empty()) {
        return true;
    }

    const Uint32 byteSize =
        static_cast<Uint32>(debugOverlayScratch_.size() * sizeof(OverlayVertex));
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.debugOverlayTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the debug overlay: %s", SDL_GetError());
        return false;
    }
    std::memcpy(mapped, debugOverlayScratch_.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.debugOverlayTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the debug overlay: %s", SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = frame.debugOverlayTransfer.get();
    source.offset = 0;
    SDL_GPUBufferRegion destination{};
    destination.buffer = frame.debugOverlayBuffer.get();
    destination.offset = 0;
    destination.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    return true;
}

// Host line list (M11-05 E5). One buffer pair per frame slot, because two
// frames are in flight and a slot may only be rewritten once its own fence has
// passed -- the same rule the instance and overlay streams follow. The size
// grows only: a host that submits 1k endpoints and then 100k pays one rebuild,
// and one that stays at 100k pays none.
bool Renderer::ensureHostLineBuffers(FrameResources& frame, std::string& error)
{
    const std::uint32_t needed = static_cast<std::uint32_t>(
        hostLines_.size() * sizeof(LineVertex));
    if (frame.hostLineBuffer && hostLineBytes_ >= needed) {
        return true;
    }

    // Both slots are rebuilt together so they cannot end up sized differently:
    // the draw picks the slot it is recording into, not slot 0.
    releaseHostLineBuffers();
    for (FrameResources& slot : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size = needed;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the host line list: ") +
                SDL_GetError();
            return false;
        }
        slot.hostLineBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = needed;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string(
                "SDL_CreateGPUTransferBuffer failed for the host line list: ") +
                SDL_GetError();
            return false;
        }
        slot.hostLineTransfer = gpu::TransferBuffer(device_->handle(), transfer);
    }
    hostLineBytes_ = needed;
    logInfo(
        "Host line buffers: %zu slot(s) x %u B for %u vertices",
        frames_.size(),
        needed,
        static_cast<std::uint32_t>(hostLines_.size()));
    return true;
}

bool Renderer::uploadHostLineData(SDL_GPUCommandBuffer* command, FrameResources& frame)
{
    if (hostLines_.empty()) {
        return true;
    }

    std::string error;
    if (!ensureHostLineBuffers(frame, error)) {
        logError("%s", error.empty() ? "Host line buffers could not be created." : error.c_str());
        return false;
    }

    const Uint32 byteSize =
        static_cast<Uint32>(hostLines_.size() * sizeof(LineVertex));
    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.hostLineTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the host line list: %s", SDL_GetError());
        return false;
    }
    // LineVertex and OverlayVertex publish the same two vec4 fields, and the
    // upload writes bytes the shared pipeline reads as a 32 B stride.
    static_assert(sizeof(LineVertex) == sizeof(OverlayVertex),
        "LineVertex drifted from the overlay vertex layout");
    std::memcpy(mapped, hostLines_.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.hostLineTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the host line list: %s", SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = frame.hostLineTransfer.get();
    source.offset = 0;
    SDL_GPUBufferRegion destination{};
    destination.buffer = frame.hostLineBuffer.get();
    destination.offset = 0;
    destination.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    frame.hostLineGeneration = hostLineGeneration_;
    return true;
}

void Renderer::releaseHostLineBuffers()
{
    for (FrameResources& frame : frames_) {
        frame.hostLineBuffer.reset();
        frame.hostLineTransfer.reset();
        frame.hostLineGeneration = 0;
    }
    hostLineBytes_ = 0;
}

void Renderer::setSpriteTexture(const std::string& path)
{
    spriteTexturePath_ = path;
    ++spriteTextureGeneration_;
    if (spriteTextureGeneration_ == 0) {
        spriteTextureGeneration_ = 1;
    }
}

void Renderer::setSpriteInstances(const SpriteInstance* instances, std::uint32_t count)
{
    if (count == 0) {
        spriteInstances_.clear();
        return;
    }
    spriteInstances_.assign(instances, instances + count);
}

void Renderer::releaseRetiredSpriteTextures()
{
    retiredSpriteTextures_.erase(
        std::remove_if(
            retiredSpriteTextures_.begin(),
            retiredSpriteTextures_.end(),
            [this](const RetiredSpriteTexture& retired) {
                return frameSubmits_ >= retired.releaseAfterSubmit;
            }),
        retiredSpriteTextures_.end());
}

void Renderer::applyPendingSpriteTexture()
{
    if (spriteTextureAppliedGeneration_ == spriteTextureGeneration_) {
        return;
    }
    spriteTextureAppliedGeneration_ = spriteTextureGeneration_;
    if (spriteTexturePath_.empty()) {
        return;
    }

    asset::ImageData image;
    std::string reason;
    if (!asset::loadImageFile(spriteTexturePath_, image, reason)) {
        logWarn("Sprite texture '%s': %s.", spriteTexturePath_.c_str(), reason.c_str());
        return;
    }

    const std::vector<MipLevel> mips = buildMipChain(image, true, false);
    std::vector<gpu::Device::TextureMipData> uploads;
    uploads.reserve(mips.size());
    for (const MipLevel& mip : mips) {
        uploads.push_back(gpu::Device::TextureMipData{
            mip.pixels.data(),
            mip.width,
            mip.height,
            0,
        });
    }

    gpu::Texture texture;
    std::string error;
    if (!device_->createTextureWithRgba8Mips(
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
            SDL_GPU_TEXTUREUSAGE_SAMPLER,
            uploads.data(),
            static_cast<Uint32>(uploads.size()),
            texture,
            error)) {
        logWarn("Sprite texture '%s': %s.", spriteTexturePath_.c_str(), error.c_str());
        return;
    }

    if (spriteTexture_) {
        retiredSpriteTextures_.push_back(RetiredSpriteTexture{
            std::move(spriteTexture_),
            frameSubmits_ + kFramesInFlight,
        });
    }
    spriteTexture_ = std::move(texture);
    spriteTextureBytes_ = mipChainBytes(mips);
    logInfo(
        "Sprite texture: '%s' | %ux%u | %zu mip(s) | %.2f MiB",
        spriteTexturePath_.c_str(),
        image.width,
        image.height,
        mips.size(),
        static_cast<double>(spriteTextureBytes_) / (1024.0 * 1024.0));
}

bool Renderer::ensureSpriteInstanceBuffers(
    FrameResources& frame,
    std::uint32_t bytes,
    std::string& error)
{
    if (frame.spriteInstanceBuffer && spriteInstanceBytes_ >= bytes) {
        return true;
    }

    releaseSpriteInstanceBuffers();
    for (FrameResources& slot : frames_) {
        SDL_GPUBufferCreateInfo bufferInfo{};
        bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufferInfo.size = bytes;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_->handle(), &bufferInfo);
        if (!buffer) {
            error = std::string("SDL_CreateGPUBuffer failed for the sprite batch: ") +
                SDL_GetError();
            return false;
        }
        slot.spriteInstanceBuffer = gpu::Buffer(device_->handle(), buffer);

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = bytes;
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!transfer) {
            error = std::string(
                "SDL_CreateGPUTransferBuffer failed for the sprite batch: ") +
                SDL_GetError();
            return false;
        }
        slot.spriteInstanceTransfer = gpu::TransferBuffer(device_->handle(), transfer);
    }
    spriteInstanceBytes_ = bytes;
    logInfo(
        "Sprite instance buffers: %zu slot(s) x %u B for %u instance(s)",
        frames_.size(),
        bytes,
        static_cast<std::uint32_t>(spriteInstances_.size()));
    return true;
}

bool Renderer::uploadSpriteInstances(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const glm::vec3& cameraPosition)
{
    if (spriteInstances_.empty()) {
        return true;
    }

    const Uint32 byteSize = static_cast<Uint32>(
        spriteInstances_.size() * sizeof(SpriteInstance));
    std::string error;
    if (!ensureSpriteInstanceBuffers(frame, byteSize, error)) {
        logError("%s", error.empty() ? "The sprite batch buffers could not be created."
                                     : error.c_str());
        return false;
    }

    spriteScratch_ = spriteInstances_;
    const auto distanceSquared = [&cameraPosition](const SpriteInstance& instance) {
        const double dx = static_cast<double>(instance.position.x) -
            static_cast<double>(cameraPosition.x);
        const double dy = static_cast<double>(instance.position.y) -
            static_cast<double>(cameraPosition.y);
        const double dz = static_cast<double>(instance.position.z) -
            static_cast<double>(cameraPosition.z);
        return dx * dx + dy * dy + dz * dz;
    };
    std::stable_sort(
        spriteScratch_.begin(),
        spriteScratch_.end(),
        [&distanceSquared](const SpriteInstance& left, const SpriteInstance& right) {
            return distanceSquared(left) > distanceSquared(right);
        });

    void* mapped = SDL_MapGPUTransferBuffer(
        device_->handle(),
        frame.spriteInstanceTransfer.get(),
        false);
    if (!mapped) {
        logError("SDL_MapGPUTransferBuffer failed for the sprite batch: %s", SDL_GetError());
        return false;
    }
    std::memcpy(mapped, spriteScratch_.data(), byteSize);
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.spriteInstanceTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        logError("SDL_BeginGPUCopyPass failed for the sprite batch: %s", SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = frame.spriteInstanceTransfer.get();
    source.offset = 0;
    SDL_GPUBufferRegion destination{};
    destination.buffer = frame.spriteInstanceBuffer.get();
    destination.offset = 0;
    destination.size = byteSize;
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    return true;
}

void Renderer::releaseSpriteInstanceBuffers()
{
    for (FrameResources& frame : frames_) {
        frame.spriteInstanceBuffer.reset();
        frame.spriteInstanceTransfer.reset();
    }
    spriteInstanceBytes_ = 0;
}

SDL_GPUTexture* Renderer::resolveTexture(
    const asset::TextureRef& reference,
    bool srgbSlot,
    SDL_GPUTexture* fallback) const
{
    if (!reference || reference.image < 0 ||
        static_cast<std::size_t>(reference.image) >= imageTextures_.size()) {
        return fallback;
    }

    const ImageTextures& textures = imageTextures_[static_cast<std::size_t>(reference.image)];
    SDL_GPUTexture* texture = srgbSlot ? textures.srgb : textures.linear;
    return texture ? texture : fallback;
}

SDL_GPUSampler* Renderer::resolveSampler(const asset::TextureRef& reference) const
{
    if (samplerEntries_.empty()) {
        return nullptr;
    }

    if (reference && reference.sampler >= 0 &&
        static_cast<std::size_t>(reference.sampler) < samplerRemap_.size()) {
        const std::size_t remapped =
            samplerRemap_[static_cast<std::size_t>(reference.sampler)];
        if (remapped < samplerEntries_.size()) {
            return samplerEntries_[remapped].sampler.get();
        }
    }

    return samplerEntries_[defaultSamplerIndex_].sampler.get();
}

bool Renderer::consumeInjectedFailure(InjectedStage stage, std::string& error)
{
    const InjectedFailureInfo& injected = kInjectedFailures[stage];
    if (!injectFrameActive_ || injectConsumed_ || renderFrameCount_ < 2
        || config_.injectFailure != injected.stage) {
        return false;
    }
    injectConsumed_ = true;
    error = injected.message;
    logWarn("Injected failure: %s", error.c_str());
    return true;
}

bool Renderer::waitForFence(gpu::Fence& fence, std::string& error)
{
    if (!fence) {
        return true;
    }

    SDL_GPUFence* rawFence = fence.get();
    if (!SDL_WaitForGPUFences(device_->handle(), true, &rawFence, 1)) {
        error = std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError();
        return false;
    }
    fence.reset();

    // Each retired group counted the fences alive when it was queued; release
    // it once that many slot fences have been consumed.
    for (RetiredTargets& retired : retiredTargets_) {
        if (retired.pendingFences > 0) {
            --retired.pendingFences;
        }
    }
    releaseRetiredTargets();
    return true;
}

bool Renderer::waitForAllFences(std::string& error)
{
    for (FrameResources& frame : frames_) {
        if (!waitForFence(frame.fence, error)) {
            return false;
        }
    }
    // HOST mode never arms a slot fence, so without this line a load tail or a
    // capture could replace objects a submitted viewport frame still reads.
    return waitForFence(hostFence_, error);
}

void Renderer::retireTargets(
    std::vector<gpu::Texture>&& textures,
    std::vector<gpu::Buffer>&& buffers,
    std::vector<gpu::TransferBuffer>&& transfers)
{
    if (textures.empty() && buffers.empty() && transfers.empty()) {
        return;
    }

    std::size_t pendingFences = 0;
    for (const FrameResources& frame : frames_) {
        if (frame.fence) {
            ++pendingFences;
        }
    }
    // A HOST submit arms no slot fence, so the host fence is the only thing
    // standing between a retired target and a command buffer that names it.
    if (hostFence_) {
        ++pendingFences;
    }

    if (pendingFences == 0) {
        // Nothing is in flight, so dropping the vectors here releases every
        // handle at once -- the same moment a `reset()` would have.
        return;
    }
    // The hit path does not wait for the frames in flight, so the geometry
    // buffers and the scratch streams it replaces have to be counted here too:
    // releasing a buffer another frame still binds is exactly the read-after-free
    // this queue exists for.
    retiredTargets_.push_back(RetiredTargets{
        std::move(textures),
        std::move(buffers),
        std::move(transfers),
        pendingFences });
}

void Renderer::releaseRetiredTargets()
{
    std::erase_if(
        retiredTargets_,
        [](const RetiredTargets& retired) { return retired.pendingFences == 0; });
}

bool Renderer::ensureTargets(int width, int height, std::string& error)
{
    if (width <= 0 || height <= 0) {
        return true;
    }

    // M16-05: a runtime enable creates the resolve shaders, pipeline and depth
    // sampler here, on the frame's target gate, so a renderer created with the
    // pass off keeps the historical object set until a host asks for it.
    // M25: the HZB compute stages follow the same lazy rule.
    if (!ensureTaaResources(error) || !ensureHzbResources(error)) {
        return false;
    }

    // M23: the particle layer is created only once a host actually enables an
    // emitter with live particles or nonzero precipitation. Default runs keep
    // the historical target set and pay zero particle memory or passes.
    const bool wantParticleTargets = particleLayerActive();
    particleTargetsNeeded_ = wantParticleTargets;
    bool targetsReady = true;
    for (const FrameResources& frame : frames_) {
        targetsReady = targetsReady && frame.hdrColor && frame.depth;
        if (wantParticleTargets) {
            targetsReady = targetsReady && frame.particleColor && frame.particleDepth;
        }
        if (transmissionEnabled_) {
            targetsReady = targetsReady && frame.sceneColorCopy;
        }
        if (waterCopyActive_) {
            targetsReady = targetsReady && frame.waterColorCopy &&
                frame.waterDepthCopy;
        }
        if (msaaEnabled()) {
            targetsReady = targetsReady && frame.msaaColor;
        }
        if (oitEnabled_) {
            targetsReady = targetsReady && frame.oitAccum && frame.oitWeights;
            if (msaaEnabled()) {
                targetsReady = targetsReady && frame.msaaOitAccum && frame.msaaOitWeights;
            }
        }
        if (bloomEnabled_) {
            for (const gpu::Texture& bloomMip : frame.bloomMips) {
                targetsReady = targetsReady && bloomMip;
            }
        }
        if (fxaaEnabled_) {
            targetsReady = targetsReady && frame.ldrColor;
        }
        if (taaEnabled_) {
            targetsReady = targetsReady && frame.taaColor[0] && frame.taaColor[1] &&
                frame.motionTarget && frame.motionDrawBuffer &&
                frame.motionDrawTransfer;
        }
        if (occlusionCullingActive()) {
            targetsReady = targetsReady && frame.hzbTexture;
        }
        if (config_.screenAo) {
            targetsReady = targetsReady && frame.aoGbuffer && frame.aoDepth;
        }
    }
    if (width == targetWidth_ && height == targetHeight_ && targetsReady) {
        return ensureAoBuffers(width, height, error) &&
            ensureClusterBuffers(width, height, error);
    }

    std::vector<gpu::Texture> oldTargets;
    std::vector<gpu::Buffer> oldBuffers;
    std::vector<gpu::TransferBuffer> oldTransfers;
    oldTargets.reserve(kFramesInFlight * (8 + kBloomLevelCount + 3) + 1);
    for (FrameResources& frame : frames_) {
        oldTargets.push_back(std::move(frame.hdrColor));
        oldTargets.push_back(std::move(frame.sceneColorCopy));
        oldTargets.push_back(std::move(frame.waterColorCopy));
        oldTargets.push_back(std::move(frame.waterDepthCopy));
        oldTargets.push_back(std::move(frame.msaaColor));
        oldTargets.push_back(std::move(frame.depth));
        oldTargets.push_back(std::move(frame.oitAccum));
        oldTargets.push_back(std::move(frame.oitWeights));
        oldTargets.push_back(std::move(frame.msaaOitAccum));
        oldTargets.push_back(std::move(frame.msaaOitWeights));
        oldTargets.push_back(std::move(frame.aoGbuffer));
        oldTargets.push_back(std::move(frame.aoDepth));
        for (gpu::Texture& bloomMip : frame.bloomMips) {
            oldTargets.push_back(std::move(bloomMip));
        }
        oldTargets.push_back(std::move(frame.ldrColor));
        oldTargets.push_back(std::move(frame.taaColor[0]));
        oldTargets.push_back(std::move(frame.taaColor[1]));
        oldTargets.push_back(std::move(frame.motionTarget));
        oldTargets.push_back(std::move(frame.hzbTexture));
        oldBuffers.push_back(std::move(frame.motionDrawBuffer));
        oldBuffers.push_back(std::move(frame.prevSkinPaletteBuffer));
        oldBuffers.push_back(std::move(frame.prevMorphStateBuffer));
        oldTransfers.push_back(std::move(frame.motionDrawTransfer));
        oldTargets.push_back(std::move(frame.particleColor));
        oldTargets.push_back(std::move(frame.particleDepth));
    }
    oldTargets.push_back(std::move(screenshotTarget_));
    screenshotWidth_ = 0;
    screenshotHeight_ = 0;
    retireTargets(std::move(oldTargets), std::move(oldBuffers),
        std::move(oldTransfers));
    waterCopyBytes_ = 0;

    const Uint32 targetWidth = static_cast<Uint32>(width);
    const Uint32 targetHeight = static_cast<Uint32>(height);
    for (std::size_t slot = 0; slot < frames_.size(); ++slot) {
        FrameResources& frame = frames_[slot];
        const std::string hdrName = "hdr-color-" + std::to_string(slot);
        const std::string depthName =
            (msaaEnabled() ? "msaa-depth-" : "depth-") + std::to_string(slot);

        frame.hdrColor = createTexture(
            *device_,
            kHdrFormat,
            SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
            targetWidth,
            targetHeight,
            1,
            SDL_GPU_SAMPLECOUNT_1,
            hdrName.c_str(),
            error);
        if (!frame.hdrColor) {
            return false;
        }

        if (transmissionEnabled_) {
            const std::string copyName =
                "scene-color-copy-" + std::to_string(slot);
            frame.sceneColorCopy = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                copyName.c_str(),
                error);
            if (!frame.sceneColorCopy) {
                return false;
            }
        }

        if (waterCopyActive_) {
            const std::string waterColorName =
                "water-color-copy-" + std::to_string(slot);
            frame.waterColorCopy = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                waterColorName.c_str(),
                error);
            if (!frame.waterColorCopy) {
                return false;
            }
            const std::string waterDepthName =
                "water-depth-copy-" + std::to_string(slot);
            frame.waterDepthCopy = createTexture(
                *device_,
                SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                waterDepthName.c_str(),
                error);
            if (!frame.waterDepthCopy) {
                return false;
            }
            waterCopyBytes_ += static_cast<std::size_t>(targetWidth) *
                targetHeight * (8u + 4u);
        }

        if (msaaEnabled()) {
            const std::string msaaName = "msaa-hdr-color-" + std::to_string(slot);
            frame.msaaColor = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                targetWidth,
                targetHeight,
                1,
                sampleCount_,
                msaaName.c_str(),
                error);
            if (!frame.msaaColor) {
                return false;
            }
        }

        frame.depth = createTexture(
            *device_,
            kDepthFormat,
            // M16-01: the resolve samples depth for reprojection; the flag is
            // added only in that mode so the default targets keep the exact
            // usage set the historical gates measured.
            SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                ((taaEnabled_ || waterCopyActive_ || occlusionCullingActive() ||
                     (wantParticleTargets && !msaaEnabled()))
                    ? SDL_GPU_TEXTUREUSAGE_SAMPLER : 0u),
            targetWidth,
            targetHeight,
            1,
            sampleCount_,
            depthName.c_str(),
            error);
        if (!frame.depth) {
            return false;
        }
        if (occlusionCullingActive()) {
            const std::uint32_t hzbWidth =
                (static_cast<std::uint32_t>(targetWidth) + 3u) / 4u;
            const std::uint32_t hzbHeight =
                (static_cast<std::uint32_t>(targetHeight) + 3u) / 4u;
            const std::string hzbName = "hzb-max-" + std::to_string(slot);
            frame.hzbTexture = createTexture(
                *device_,
                SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
                SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE |
                    SDL_GPU_TEXTUREUSAGE_SAMPLER,
                hzbWidth,
                hzbHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                hzbName.c_str(),
                error);
            if (!frame.hzbTexture) {
                return false;
            }
            hzbDepthValid_ = false;
        }

        if (oitEnabled_) {
            if (msaaEnabled()) {
                frame.msaaOitAccum = createTexture(
                    *device_,
                    kHdrFormat,
                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                    targetWidth,
                    targetHeight,
                    1,
                    sampleCount_,
                    "msaa-oit-accum-color",
                    error);
                if (!frame.msaaOitAccum) {
                    return false;
                }

                frame.msaaOitWeights = createTexture(
                    *device_,
                    kOitWeightsFormat,
                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                    targetWidth,
                    targetHeight,
                    1,
                    sampleCount_,
                    "msaa-oit-weight-sum",
                    error);
                if (!frame.msaaOitWeights) {
                    return false;
                }
            }

            frame.oitAccum = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                "oit-accum-color",
                error);
            if (!frame.oitAccum) {
                return false;
            }

            frame.oitWeights = createTexture(
                *device_,
                kOitWeightsFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                "oit-weight-sum",
                error);
            if (!frame.oitWeights) {
                return false;
            }
        }

        if (bloomEnabled_) {
            for (std::uint32_t level = 0; level < kBloomLevelCount; ++level) {
                const std::string bloomName =
                    "bloom-mip-" + std::to_string(slot) + "-" + std::to_string(level);
                frame.bloomMips[level] = createTexture(
                    *device_,
                    kHdrFormat,
                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                    bloom::levelSize(targetWidth, level),
                    bloom::levelSize(targetHeight, level),
                    1,
                    SDL_GPU_SAMPLECOUNT_1,
                    bloomName.c_str(),
                    error);
                if (!frame.bloomMips[level]) {
                    return false;
                }
            }
        }

        if (fxaaEnabled_) {
            const std::string ldrName = "ldr-color-" + std::to_string(slot);
            frame.ldrColor = createTexture(
                *device_,
                kScreenshotFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                ldrName.c_str(),
                error);
            if (!frame.ldrColor) {
                return false;
            }
        }

        // M16-01: two ping-pong HDR colors per slot, the current resolve and
        // the history the next use of this slot reads. A recreated slot always
        // starts without history.
        frame.taaIndex = 0;
        frame.taaHistoryValid = false;
        hzbDepthValid_ = false;
        if (taaEnabled_) {
            for (std::uint32_t index = 0; index < 2; ++index) {
                const std::string taaName =
                    "taa-color-" + std::to_string(slot) + "-" + std::to_string(index);
                frame.taaColor[index] = createTexture(
                    *device_,
                    kHdrFormat,
                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                    targetWidth,
                    targetHeight,
                    1,
                    SDL_GPU_SAMPLECOUNT_1,
                    taaName.c_str(),
                    error);
                if (!frame.taaColor[index]) {
                    return false;
                }
            }
            // M24: opaque UV velocity target and the per-frame draw block.
            const std::string motionName = "motion-vector-" + std::to_string(slot);
            frame.motionTarget = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                motionName.c_str(),
                error);
            if (!frame.motionTarget) {
                return false;
            }
            // The motion block indexes both streams: static slots first, then
            // the group ring starting at instanceCapacity_.
            const std::uint32_t motionCapacity = motionDrawCapacity();
            const Uint32 motionBytes = motionCapacity *
                static_cast<Uint32>(sizeof(shader::MotionDrawVS));
            SDL_GPUBufferCreateInfo motionBufferInfo{};
            motionBufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            motionBufferInfo.size = motionBytes;
            SDL_GPUBuffer* motionBuffer =
                SDL_CreateGPUBuffer(device_->handle(), &motionBufferInfo);
            if (!motionBuffer) {
                error = "SDL_CreateGPUBuffer failed for the motion draw stream: " +
                    std::string(SDL_GetError());
                return false;
            }
            frame.motionDrawBuffer = gpu::Buffer(device_->handle(), motionBuffer);
            SDL_GPUTransferBufferCreateInfo motionTransferInfo{};
            motionTransferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            motionTransferInfo.size = motionBytes;
            SDL_GPUTransferBuffer* motionTransfer =
                SDL_CreateGPUTransferBuffer(device_->handle(), &motionTransferInfo);
            if (!motionTransfer) {
                error = "SDL_CreateGPUTransferBuffer failed for the motion draw stream: " +
                    std::string(SDL_GetError());
                return false;
            }
            frame.motionDrawTransfer =
                gpu::TransferBuffer(device_->handle(), motionTransfer);
            frame.motionDrawCapacity = motionCapacity;
            if (frame.skinPaletteBuffer) {
                SDL_GPUBufferCreateInfo prevPaletteInfo{};
                prevPaletteInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
                prevPaletteInfo.size =
                    skinPaletteMatrixCount_ * static_cast<Uint32>(sizeof(glm::mat4));
                SDL_GPUBuffer* prevPalette =
                    SDL_CreateGPUBuffer(device_->handle(), &prevPaletteInfo);
                if (!prevPalette) {
                    error = "SDL_CreateGPUBuffer failed for the previous skin palette: " +
                        std::string(SDL_GetError());
                    return false;
                }
                frame.prevSkinPaletteBuffer =
                    gpu::Buffer(device_->handle(), prevPalette);
            }
            if (frame.morphStateBuffer) {
                SDL_GPUBufferCreateInfo prevMorphInfo{};
                prevMorphInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
                prevMorphInfo.size =
                    morphStateFloat4Count_ * static_cast<Uint32>(sizeof(glm::vec4));
                SDL_GPUBuffer* prevMorph =
                    SDL_CreateGPUBuffer(device_->handle(), &prevMorphInfo);
                if (!prevMorph) {
                    error = "SDL_CreateGPUBuffer failed for the previous morph state: " +
                        std::string(SDL_GetError());
                    return false;
                }
                frame.prevMorphStateBuffer =
                    gpu::Buffer(device_->handle(), prevMorph);
            }
        }

        // The AO gbuffer is single-sample even under MSAA: the compute stage
        // reads texels by index, and its depth only has to reject the back
        // faces of the same draw set, so it is written and never sampled.
        if (config_.screenAo) {
            const std::string gbufferName = "ao-gbuffer-" + std::to_string(slot);
            frame.aoGbuffer = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                gbufferName.c_str(),
                error);
            if (!frame.aoGbuffer) {
                return false;
            }

            const std::string aoDepthName = "ao-depth-" + std::to_string(slot);
            frame.aoDepth = createTexture(
                *device_,
                kDepthFormat,
                SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                aoDepthName.c_str(),
                error);
            if (!frame.aoDepth) {
                return false;
            }
        }

        if (wantParticleTargets) {
            frame.particleColor = createTexture(
                *device_,
                kHdrFormat,
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                ("particle-color-" + std::to_string(slot)).c_str(),
                error);
            if (!frame.particleColor) {
                return false;
            }
            // Under MSAA the main depth is multisampled; a single-sample copy of
            // the opaque view's depth is drawn so the fragment shader can sample
            // it for occlusion and soft fade on both backends.
            frame.particleDepth = createTexture(
                *device_,
                kDepthFormat,
                SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                targetWidth,
                targetHeight,
                1,
                SDL_GPU_SAMPLECOUNT_1,
                ("particle-depth-" + std::to_string(slot)).c_str(),
                error);
            if (!frame.particleDepth) {
                return false;
            }
        }
    }

    targetWidth_ = width;
    targetHeight_ = height;
    // Opt-in evidence lines (MR_LOG_TARGETS=1): a window/dock drag recreates
    // targets per frame and the two lines would spam the console; the resize
    // gates (m3-08/m6-03/m11-06) count them and set the variable.
    static const bool logTargets = SDL_getenv("MR_LOG_TARGETS") != nullptr;
    if (logTargets) {
        const std::string msaaLabel = msaaEnabled()
            ? "MSAA " + std::to_string(msaaSamples_) + "x"
            : "MSAA off";
        logInfo("Render targets recreated: %dx%d | %s (%zu frames in flight)",
            width,
            height,
            msaaLabel.c_str(),
            frames_.size());
    }

    if (msaaEnabled()) {
        const double samples = static_cast<double>(msaaSamples_);
        double bytesPerPixel = 8.0 + samples * 8.0 + samples * 4.0;
        if (oitEnabled_) {
            bytesPerPixel += 12.0 + samples * 12.0;
        }
        const double totalMiB =
            static_cast<double>(width) * static_cast<double>(height) * bytesPerPixel *
            static_cast<double>(frames_.size()) / (1024.0 * 1024.0);
        if (logTargets) {
            logInfo("MSAA target memory: %.1f MiB (%dx%d, %dx, %zu frames in flight)",
                totalMiB,
                width,
                height,
                msaaSamples_,
                frames_.size());
        }
        if (totalMiB >= 1024.0 && !msaaMemoryWarningLogged_) {
            msaaMemoryWarningLogged_ = true;
            logWarn(
                "MSAA targets use %.1f MiB at %dx%d with %dx; "
                "consider --msaa 2 or 1 on low-memory GPUs.",
                totalMiB,
                width,
                height,
                msaaSamples_);
        }
    }
    return ensureAoBuffers(width, height, error) &&
        ensureClusterBuffers(width, height, error);
}

// The four per-frame cluster buffers follow the offscreen target just like the
// render targets do: a resize rebuilds them, and a scene that leaves the
// Forward+ family retires them so a stale list can never be bound. The lights
// buffer always covers the frozen 256-entry pool so its size does not depend on
// the scene; only the uploaded slice follows the selected count.
bool Renderer::ensureClusterBuffers(int width, int height, std::string& error)
{
    if (!forwardPlusActive_ || width <= 0 || height <= 0) {
        const bool any = frames_[0].clusterLightsBuffer || frames_[0].clusterParamsBuffer ||
            frames_[0].clusterCountsBuffer || frames_[0].clusterIndicesBuffer;
        if (!any) {
            return true;
        }
        std::vector<gpu::Buffer> oldBuffers;
        std::vector<gpu::TransferBuffer> oldTransfers;
        for (FrameResources& frame : frames_) {
            oldBuffers.push_back(std::move(frame.clusterLightsBuffer));
            oldBuffers.push_back(std::move(frame.clusterParamsBuffer));
            oldBuffers.push_back(std::move(frame.clusterCountsBuffer));
            oldBuffers.push_back(std::move(frame.clusterIndicesBuffer));
            oldTransfers.push_back(std::move(frame.clusterLightsTransfer));
            oldTransfers.push_back(std::move(frame.clusterParamsTransfer));
        }
        retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));
        clusterTilesX_ = 0;
        clusterTilesY_ = 0;
        return true;
    }

    const std::uint32_t tilesX =
        cluster::tileCount(static_cast<std::uint32_t>(width));
    const std::uint32_t tilesY =
        cluster::tileCount(static_cast<std::uint32_t>(height));
    const std::size_t tileTotal = static_cast<std::size_t>(tilesX) * tilesY;

    bool ready = tilesX == clusterTilesX_ && tilesY == clusterTilesY_;
    for (const FrameResources& frame : frames_) {
        ready = ready &&
            frame.clusterLightsBuffer && frame.clusterLightsTransfer &&
            frame.clusterParamsBuffer && frame.clusterParamsTransfer &&
            frame.clusterCountsBuffer && frame.clusterIndicesBuffer;
    }
    if (ready) {
        return true;
    }

    std::vector<gpu::Buffer> oldBuffers;
    std::vector<gpu::TransferBuffer> oldTransfers;
    for (FrameResources& frame : frames_) {
        oldBuffers.push_back(std::move(frame.clusterLightsBuffer));
        oldBuffers.push_back(std::move(frame.clusterParamsBuffer));
        oldBuffers.push_back(std::move(frame.clusterCountsBuffer));
        oldBuffers.push_back(std::move(frame.clusterIndicesBuffer));
        oldTransfers.push_back(std::move(frame.clusterLightsTransfer));
        oldTransfers.push_back(std::move(frame.clusterParamsTransfer));
    }
    retireTargets({}, std::move(oldBuffers), std::move(oldTransfers));

    const Uint32 lightBytes = static_cast<Uint32>(
        static_cast<std::size_t>(cluster::kMaxLights) * sizeof(cluster::Light));
    const Uint32 paramsBytes = static_cast<Uint32>(sizeof(cluster::Params));
    const Uint32 countBytes = static_cast<Uint32>(
        tileTotal * sizeof(std::uint32_t));
    const Uint32 indexBytes = static_cast<Uint32>(
        tileTotal * cluster::kMaxIndicesPerTile * sizeof(std::uint32_t));

    for (FrameResources& frame : frames_) {
        if (!device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                lightBytes,
                frame.clusterLightsBuffer,
                error) ||
            !device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                paramsBytes,
                frame.clusterParamsBuffer,
                error) ||
            !device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
                countBytes,
                frame.clusterCountsBuffer,
                error) ||
            !device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
                indexBytes,
                frame.clusterIndicesBuffer,
                error)) {
            return false;
        }

        SDL_GPUTransferBufferCreateInfo transferInfo{};
        transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transferInfo.size = lightBytes;
        SDL_GPUTransferBuffer* lightsTransfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!lightsTransfer) {
            error = std::string("SDL_CreateGPUTransferBuffer failed for the cluster lights: ") +
                SDL_GetError();
            return false;
        }
        frame.clusterLightsTransfer =
            gpu::TransferBuffer(device_->handle(), lightsTransfer);

        transferInfo.size = paramsBytes;
        SDL_GPUTransferBuffer* paramsTransfer =
            SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo);
        if (!paramsTransfer) {
            error = std::string("SDL_CreateGPUTransferBuffer failed for the cluster params: ") +
                SDL_GetError();
            return false;
        }
        frame.clusterParamsTransfer =
            gpu::TransferBuffer(device_->handle(), paramsTransfer);
    }

    clusterTilesX_ = tilesX;
    clusterTilesY_ = tilesY;
    const double frameMiB =
        static_cast<double>(lightBytes + paramsBytes + countBytes + indexBytes) /
        (1024.0 * 1024.0);
    logInfo("Forward+ cluster buffers: %ux%u tiles (%zu total), %.2f MiB/frame, %.2f MiB for %zu frame(s)",
        tilesX,
        tilesY,
        tileTotal,
        frameMiB,
        frameMiB * static_cast<double>(frames_.size()),
        frames_.size());
    return true;
}

bool Renderer::ensureClusterPipeline(std::string& error)
{
    if (!forwardPlusActive_ || clusterBuildPipeline_) {
        return true;
    }

    return device_->createComputePipeline(
        joinPath(
            config_.shaderDir,
            std::string("cluster_build.compute.") + device_->shaderExtension()),
        "CSMain",
        0u,
        1u,
        0u,
        2u,
        2u,
        8u,
        8u,
        1u,
        clusterBuildPipeline_,
        error);
}

bool Renderer::recordClusterBuild(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const glm::mat4& view,
    const glm::mat4& projection,
    std::string& error)
{
    if (!forwardPlusActive_) {
        return true;
    }
    if (!clusterBuildPipeline_ || !frame.clusterLightsBuffer ||
        !frame.clusterLightsTransfer || !frame.clusterParamsBuffer ||
        !frame.clusterParamsTransfer || !frame.clusterCountsBuffer ||
        !frame.clusterIndicesBuffer) {
        error = "The Forward+ cluster resources are not ready.";
        return false;
    }
    if (clusterTilesX_ == 0u || clusterTilesY_ == 0u) {
        error = "The Forward+ cluster grid is empty.";
        return false;
    }

    const std::size_t lightCount = clusterLightSourceIndices_.size();
    if (lightCount > cluster::kMaxLights) {
        error = "The Forward+ clustered pool exceeds its 256-light cap.";
        return false;
    }

    clusterScratch_.resize(lightCount);
    for (std::size_t entry = 0; entry < lightCount; ++entry) {
        const asset::PunctualLight& source =
            scene_.lights[clusterLightSourceIndices_[entry]];
        cluster::Light& target = clusterScratch_[entry];
        target.positionRange = glm::vec4(source.position, source.range);
        const float type = source.type == asset::LightType::Point ? 1.0f : 2.0f;
        target.directionType = glm::vec4(source.direction, type);
        // The clustered indices point at scene_.lights, not at the pre-scaled
        // copies the global pool receives, so --light-scale is applied here.
        target.colorIntensity = glm::vec4(source.color, source.intensity * lightScale_);
        target.cone = glm::vec4(source.innerConeCos, source.outerConeCos, 0.0f, 0.0f);
        target.viewCenterRange = glm::vec4(
            glm::vec3(view * glm::vec4(source.position, 1.0f)),
            source.range);
    }

    cluster::Params params;
    params.lightCount = static_cast<std::uint32_t>(lightCount);
    params.tilesX = clusterTilesX_;
    params.tilesY = clusterTilesY_;
    params.tileSize = cluster::kTileSize;

    const Uint32 lightBytes = static_cast<Uint32>(
        lightCount * sizeof(cluster::Light));
    if (lightBytes > 0u) {
        void* mapped = SDL_MapGPUTransferBuffer(
            device_->handle(), frame.clusterLightsTransfer.get(), false);
        if (!mapped) {
            error = std::string("SDL_MapGPUTransferBuffer failed for the cluster lights: ") +
                SDL_GetError();
            return false;
        }
        std::memcpy(mapped, clusterScratch_.data(), lightBytes);
        SDL_UnmapGPUTransferBuffer(device_->handle(), frame.clusterLightsTransfer.get());
    }

    void* paramsMapped = SDL_MapGPUTransferBuffer(
        device_->handle(), frame.clusterParamsTransfer.get(), false);
    if (!paramsMapped) {
        error = std::string("SDL_MapGPUTransferBuffer failed for the cluster params: ") +
            SDL_GetError();
        return false;
    }
    std::memcpy(paramsMapped, &params, sizeof(params));
    SDL_UnmapGPUTransferBuffer(device_->handle(), frame.clusterParamsTransfer.get());

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    if (!copyPass) {
        error = std::string("SDL_BeginGPUCopyPass failed for the cluster build: ") +
            SDL_GetError();
        return false;
    }
    if (lightBytes > 0u) {
        SDL_GPUTransferBufferLocation source{};
        source.transfer_buffer = frame.clusterLightsTransfer.get();
        source.offset = 0;
        SDL_GPUBufferRegion destination{};
        destination.buffer = frame.clusterLightsBuffer.get();
        destination.offset = 0;
        destination.size = lightBytes;
        SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    }
    {
        SDL_GPUTransferBufferLocation source{};
        source.transfer_buffer = frame.clusterParamsTransfer.get();
        source.offset = 0;
        SDL_GPUBufferRegion destination{};
        destination.buffer = frame.clusterParamsBuffer.get();
        destination.offset = 0;
        destination.size = static_cast<Uint32>(sizeof(params));
        SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    }
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUStorageBufferReadWriteBinding writeBindings[2]{};
    writeBindings[0].buffer = frame.clusterCountsBuffer.get();
    writeBindings[0].cycle = false;
    writeBindings[1].buffer = frame.clusterIndicesBuffer.get();
    writeBindings[1].cycle = false;

    SDL_GPUComputePass* pass =
        SDL_BeginGPUComputePass(command, nullptr, 0u, writeBindings, 2u);
    if (!pass) {
        error = std::string("SDL_BeginGPUComputePass failed for the cluster build: ") +
            SDL_GetError();
        return false;
    }

    SDL_GPUBuffer* readBindings[2] = {
        frame.clusterLightsBuffer.get(),
        frame.clusterParamsBuffer.get(),
    };
    SDL_BindGPUComputePipeline(pass, clusterBuildPipeline_.get());
    SDL_BindGPUComputeStorageBuffers(pass, 0u, readBindings, 2u);

    cluster::View clusterView{};
    clusterView.projection = projection;
    clusterView.viewport = glm::vec4(
        static_cast<float>(targetWidth_),
        static_cast<float>(targetHeight_),
        camera_.nearPlane(),
        0.0f);
    SDL_PushGPUComputeUniformData(command, 0u, &clusterView, sizeof(clusterView));
    SDL_DispatchGPUCompute(
        pass,
        (clusterTilesX_ + 7u) / 8u,
        (clusterTilesY_ + 7u) / 8u,
        1u);
    SDL_EndGPUComputePass(pass);
    return true;
}

// The M6-03 AO streams follow the offscreen target just like the cluster buffers
// do: a resize rebuilds them and a run without --ssao never allocates them. The
// gbuffer is one RGBA16F texel per pixel (view distance, view normal) plus a
// write-only single-sample depth, and the two visibility buffers each carry a
// four-float header ahead of one float per texel.
bool Renderer::ensureAoBuffers(int width, int height, std::string& error)
{
    if (!config_.screenAo) {
        return true;
    }
    if (width <= 0 || height <= 0) {
        return true;
    }

    bool ready = true;
    for (const FrameResources& frame : frames_) {
        ready = ready && frame.aoRawBuffer && frame.aoBuffer;
    }
    if (ready) {
        return true;
    }

    std::vector<gpu::Buffer> oldBuffers;
    for (FrameResources& frame : frames_) {
        oldBuffers.push_back(std::move(frame.aoRawBuffer));
        oldBuffers.push_back(std::move(frame.aoBuffer));
    }
    if (!oldBuffers.empty()) {
        retireTargets({}, std::move(oldBuffers), {});
    }

    const Uint32 aoBytes = static_cast<Uint32>(
        (shader::kAoHeaderElements +
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) *
        sizeof(float));
    for (FrameResources& frame : frames_) {
        // The raw term is written by the hemisphere pass and read by the blur;
        // the blurred term is written by the blur and read by the fragment
        // stages, so each one declares exactly the two usages it is used for.
        if (!device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                aoBytes,
                frame.aoRawBuffer,
                error) ||
            !device_->createBuffer(
                SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                    SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
                aoBytes,
                frame.aoBuffer,
                error)) {
            return false;
        }
    }

    const double frameMiB =
        static_cast<double>(aoBytes * 2u + width * height * (8u + 4u)) /
        (1024.0 * 1024.0);
    logInfo("Screen-space AO streams: %dx%d gbuffer + 2 visibility buffers, "
            "%.2f MiB/frame, %.2f MiB for %zu frame(s)",
        width,
        height,
        frameMiB,
        frameMiB * static_cast<double>(frames_.size()),
        frames_.size());
    return true;
}

// Both compute stages run one thread per texel of the full-resolution target.
bool Renderer::ensureAoPipelines(std::string& error)
{
    if (!config_.screenAo) {
        return true;
    }
    if (aoComputePipeline_ && aoBlurComputePipeline_) {
        return true;
    }

    const std::string extension = device_->shaderExtension();
    if (!aoComputePipeline_ && !device_->createComputePipeline(
        joinPath(config_.shaderDir, "ssao.compute." + extension),
        "CSMain",
        1u,
        1u,
        0u,
        0u,
        1u,
        shader::kAoComputeTile,
        shader::kAoComputeTile,
        1u,
        aoComputePipeline_,
        error)) {
        return false;
    }
    if (!aoBlurComputePipeline_ && !device_->createComputePipeline(
        joinPath(config_.shaderDir, "ao_blur.compute." + extension),
        "CSMain",
        0u,
        1u,
        0u,
        1u,
        1u,
        shader::kAoComputeTile,
        shader::kAoComputeTile,
        1u,
        aoBlurComputePipeline_,
        error)) {
        return false;
    }
    return true;
}

// The prepass draws the camera-visible opaque and masked-alpha batches, exactly
// the set the shading pass will light, so a texel is either this frame's surface
// or cleared to sky. Transmissive and OIT surfaces are deliberately absent: they
// do not own the pixel they cover, so writing them here would occlude what the
// AO term is supposed to see through.
bool Renderer::renderPrepassPass(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const shader::SceneFrameVS& frameVS,
    const glm::mat4& view)
{
    if (!frame.aoGbuffer || !frame.aoDepth || !prepassFragmentShader_ ||
        !prepassPipelines_[static_cast<std::size_t>(VertexVariant::Static) * 2u]) {
        return false;
    }

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = frame.aoGbuffer.get();
    // A zero view distance is the gbuffer's sky marker, and the normal block
    // stays a zero vector the compute stage never normalises into a direction.
    colorTarget.clear_color = SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = frame.aoDepth.get();
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    // Nothing samples the prepass depth: the shading pass keeps its own buffer.
    depthTarget.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, &depthTarget);
    if (!renderPass) {
        return false;
    }

    SDL_GPUBufferBinding vertexBindings[2]{};
    vertexBindings[0].buffer = vertexBuffer_;
    vertexBindings[1].buffer = sceneInstances_.buffer.get();
    SDL_GPUBuffer* boundInstances = sceneInstances_.buffer.get();
    SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);

    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = indexBuffer_;
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));
    shader::PrepassPS prepassPS{};
    prepassPS.view = view;

    SDL_GPUGraphicsPipeline* currentPipeline = nullptr;
    std::uint8_t boundVariant = kNoVariantBound;
    for (const InstanceBatch& batch : opaqueBatches_) {
        SDL_GPUBuffer* wanted = batch.group != 0u
            ? frame.groupInstanceBuffer.get()
            : sceneInstances_.buffer.get();
        if (!wanted) {
            continue;
        }
        if (wanted != boundInstances) {
            vertexBindings[1].buffer = wanted;
            SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);
            boundInstances = wanted;
        }
        const VertexVariant variant = variantFor(batch.key.skinned, batch.key.morphed);
        SDL_GPUGraphicsPipeline* pipeline = prepassPipelines_[
            static_cast<std::size_t>(variant) * 2u + (batch.key.doubleSided ? 1u : 0u)];
        if (!pipeline) {
            continue;
        }
        if (pipeline != currentPipeline) {
            SDL_BindGPUGraphicsPipeline(renderPass, pipeline);
            currentPipeline = pipeline;
        }
        bindVariantStorage(renderPass, frame, variant, boundVariant);

        // Only the base colour map is bound: MASK cutout is the one material
        // feature the gbuffer has to reproduce, and it needs no other map.
        const MaterialBinding& binding = materialBindings_[batch.key.material];
        SDL_GPUTextureSamplerBinding textureBinding{};
        textureBinding.texture = binding.slots[0].texture;
        textureBinding.sampler = binding.slots[0].sampler;
        SDL_BindGPUFragmentSamplers(renderPass, 0, &textureBinding, 1);

        const shader::SceneMaterialPS materialPS =
            makeMaterialUniform(scene_.materials[batch.key.material]);
        SDL_PushGPUFragmentUniformData(command, 0, &prepassPS, sizeof(prepassPS));
        SDL_PushGPUFragmentUniformData(command, 1, &materialPS, sizeof(materialPS));

        SDL_DrawGPUIndexedPrimitives(
            renderPass,
            batch.key.indexCount,
            batch.instanceCount,
            batch.key.firstIndex,
            0,
            batch.firstInstance);
    }

    if (terrain_) {
        shader::TerrainFrameVS terrainVS{};
        shader::TerrainFramePS terrainPS{};
        shader::SceneFramePS unused{};
        computeTerrainFrameUniforms(frameVS.viewProjection, unused, terrainVS, terrainPS);
        drawTerrainPrepass(command, renderPass, terrainVS, view);
    }

    SDL_EndGPURenderPass(renderPass);
    return true;
}

// Hemisphere visibility, then the 4x4 blur that folds in the intensity. The
// intensity lives only in the second stage, so --ssao-intensity 0 publishes a
// constant 1.0 and the shading multiply stays an exact identity.
bool Renderer::recordAoCompute(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const glm::mat4& projection,
    bool gbufferValid,
    std::string& error)
{
    if (!frame.aoGbuffer || !frame.aoRawBuffer || !frame.aoBuffer ||
        !aoComputePipeline_ || !aoBlurComputePipeline_) {
        error = "The screen-space AO resources are not ready.";
        return false;
    }

    const float width = static_cast<float>(targetWidth_);
    const float height = static_cast<float>(targetHeight_);
    const Uint32 groupsX =
        (static_cast<Uint32>(targetWidth_) + shader::kAoComputeTile - 1u) /
        shader::kAoComputeTile;
    const Uint32 groupsY =
        (static_cast<Uint32>(targetHeight_) + shader::kAoComputeTile - 1u) /
        shader::kAoComputeTile;

    shader::AoComputeParams aoParams{};
    aoParams.projection = projection;
    aoParams.viewport = glm::vec4(width, height, 1.0f / width, 1.0f / height);
    aoParams.aoParams = glm::vec4(config_.aoRadius, 0.0f, 0.0f, gbufferValid ? 1.0f : 0.0f);

    SDL_GPUStorageBufferReadWriteBinding rawWrite{};
    rawWrite.buffer = frame.aoRawBuffer.get();
    // Each frame slot owns its own streams, so no cycling is needed: the slot is
    // only rewritten after its own fence passed.
    rawWrite.cycle = false;
    SDL_GPUComputePass* aoPass =
        SDL_BeginGPUComputePass(command, nullptr, 0u, &rawWrite, 1u);
    if (!aoPass) {
        error = std::string("SDL_BeginGPUComputePass failed for the AO build: ") +
            SDL_GetError();
        return false;
    }
    SDL_GPUTextureSamplerBinding gbufferBinding{};
    gbufferBinding.texture = frame.aoGbuffer.get();
    // The stage fetches texels with Load, so the filter never runs; the sampler
    // only has to exist for the combined-image binding.
    gbufferBinding.sampler = postSampler_.get();
    SDL_BindGPUComputePipeline(aoPass, aoComputePipeline_.get());
    SDL_BindGPUComputeSamplers(aoPass, 0u, &gbufferBinding, 1u);
    SDL_PushGPUComputeUniformData(command, 0u, &aoParams, sizeof(aoParams));
    SDL_DispatchGPUCompute(aoPass, groupsX, groupsY, 1u);
    SDL_EndGPUComputePass(aoPass);

    shader::AoBlurComputeParams blurParams{};
    blurParams.blurParams = glm::vec4(width, height, config_.aoIntensity, 0.0f);

    SDL_GPUStorageBufferReadWriteBinding outWrite{};
    outWrite.buffer = frame.aoBuffer.get();
    outWrite.cycle = false;
    SDL_GPUComputePass* blurPass =
        SDL_BeginGPUComputePass(command, nullptr, 0u, &outWrite, 1u);
    if (!blurPass) {
        error = std::string("SDL_BeginGPUComputePass failed for the AO blur: ") +
            SDL_GetError();
        return false;
    }
    SDL_GPUBuffer* rawRead = frame.aoRawBuffer.get();
    SDL_BindGPUComputePipeline(blurPass, aoBlurComputePipeline_.get());
    SDL_BindGPUComputeStorageBuffers(blurPass, 0u, &rawRead, 1u);
    SDL_PushGPUComputeUniformData(command, 0u, &blurParams, sizeof(blurParams));
    SDL_DispatchGPUCompute(blurPass, groupsX, groupsY, 1u);
    SDL_EndGPUComputePass(blurPass);
    return true;
}

bool Renderer::ensureScreenshotTarget(int width, int height, std::string& error)
{
    if (width == screenshotWidth_ && height == screenshotHeight_ && screenshotTarget_) {
        return true;
    }

    screenshotTarget_.reset();
    screenshotTarget_ = createTexture(
        *device_,
        kScreenshotFormat,
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
        static_cast<Uint32>(width),
        static_cast<Uint32>(height),
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "screenshot-color",
        error);
    if (!screenshotTarget_) {
        return false;
    }

    screenshotWidth_ = width;
    screenshotHeight_ = height;
    return true;
}

bool Renderer::renderFrame(std::string& error)
{
    struct FrameTimingScope
    {
        bool& active;
        explicit FrameTimingScope(bool& value)
            : active(value)
        {
            active = true;
        }
        ~FrameTimingScope() { active = false; }
    } timingScope(passTimingFrameActive_);
    // The same flag-on/flag-off scope marks the injection window: a shot may
    // only be spent by a detection point that runs inside a real frame.
    FrameTimingScope injectScope(injectFrameActive_);
    ++renderFrameCount_;

    const auto frameTimingStart = std::chrono::steady_clock::now();

    lastDrawCalls_ = 0;
    lastShadowDrawCalls_ = 0;
    lastInstances_ = 0;
    lastShadowInstances_ = 0;
    lastBatches_ = 0;
    lastCulledPrimitives_ = 0;
    lastVisiblePrimitives_ = 0;
    lastFrameSkipped_ = false;
    lastLodCulledPrimitives_ = 0;
    lastTrianglesDrawn_ = 0;
    lastTrianglesAtLod0_ = 0;
    lodChoiceLevels_.fill(0u);
    lastRecordMs_ = 0.0;

    // Collects finished decodes, spends the frame's upload budget and adopts a
    // slot once it is complete. A minimized window still makes progress.
    pumpAsyncLoad();
    applyRuntimeSun();
    if (!stepSkyBake(error)) {
        return false;
    }

    if (windowMinimized_) {
        lastFrameSkipped_ = true;
        return true;
    }

    int width = 0;
    int height = 0;
    windowPixelSize(width, height);
    if (width <= 0 || height <= 0) {
        lastFrameSkipped_ = true;
        return true;
    }

    {
        std::vector<const WaterBody*> visibleWater;
        const bool wantWaterCopies = visibleWaterBodies(visibleWater);
        if (waterCopyActive_ != wantWaterCopies) {
            waterCopyActive_ = wantWaterCopies;
            if (!wantWaterCopies) {
                releaseWaterCopyTargets();
            }
            // SDL_GPU 3.4.14 has no depth resolve or sampleable MSAA depth, so
            // the scene switches to single-sample while a visible body needs
            // the pre-water depth copy and restores the configured MSAA when
            // the last body is hidden or destroyed.
            if (!setWaterSingleSample(wantWaterCopies, error)) {
                logError("Water sample-count switch failed: %s", error.c_str());
                return false;
            }
            targetWidth_ = 0;
        }
    }
    if (!ensureTargets(width, height, error)) {
        return false;
    }

    FrameResources& frame = frames_[frameSlot_];
    // The fence arm is armed here rather than inside waitForFence: that helper
    // also serves the swap and shutdown paths, and an injection that lands in
    // them is handled as a load failure instead of reaching the frame loop's
    // terminal verdict. Waiting before the real call keeps the slot's fence
    // owned and skips the retired-target accounting, exactly as a genuine wait
    // failure does.
    if (consumeInjectedFailure(InjectedFence, error)) {
        return false;
    }
    if (!waitForFence(frame.fence, error)) {
        return false;
    }

    applyPendingForwardPlusSwitch();
    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }
    if (consumeInjectedFailure(InjectedAcquire, error)) {
        SDL_CancelGPUCommandBuffer(command);
        return false;
    }

    // The two swapchain arms are decided before the real acquire: SDL marks the
    // command buffer as "swapchain texture acquired" the moment a texture comes
    // back, and its debug layer then refuses SDL_CancelGPUCommandBuffer outright.
    // Injecting after the call would be a state a real acquire failure can never
    // produce, and Debug aborts inside SDL rather than in our code.
    if (consumeInjectedFailure(InjectedSwapchain, error)) {
        SDL_CancelGPUCommandBuffer(command);
        return false;
    }
    if (consumeInjectedFailure(InjectedNullTexture, error)) {
        // The real no-texture case is the silent skip below, so the injection
        // warning is the only difference from it.
        SDL_CancelGPUCommandBuffer(command);
        lastFrameSkipped_ = true;
        return true;
    }

    SDL_GPUTexture* swapchainTexture = nullptr;
    Uint32 swapchainWidth = 0;
    Uint32 swapchainHeight = 0;
    if (!device_->acquireSwapchain(
            command,
            &swapchainTexture,
            &swapchainWidth,
            &swapchainHeight)) {
        error = std::string("SDL_AcquireGPUSwapchainTexture failed: ") + SDL_GetError();
        SDL_CancelGPUCommandBuffer(command);
        return false;
    }

    if (!swapchainTexture) {
        SDL_CancelGPUCommandBuffer(command);
        lastFrameSkipped_ = true;
        return true;
    }

    const auto recordStart = std::chrono::steady_clock::now();
    renderContent(command, frame);
    // M16-01: resolve the temporal history before the post chain reads the HDR
    // image. The shadow-map debug view bypasses every post pass, TAA included.
    SDL_GPUTexture* postSource = frame.hdrColor.get();
    if (taaEnabled_ && !config_.shadowMapDebug && frame.taaColor[frame.taaIndex]) {
        SDL_GPUTexture* taaTarget = frame.taaColor[frame.taaIndex].get();
        const auto taaStart = std::chrono::steady_clock::now();
        renderTaa(command, frame, frame.hdrColor.get(), taaTarget,
            frame.motionTarget.get());
        recordPassTiming(PassTimingTaa, elapsedMilliseconds(taaStart));
        postSource = taaTarget;
    }
    if (config_.shadowMapDebug && shadowMap_) {
        const auto passStart = std::chrono::steady_clock::now();
        renderShadowMapDebug(
            command,
            swapchainTexture,
            shadowMapDebugSwapchainPipeline_.get(),
            static_cast<float>(swapchainWidth) / static_cast<float>(swapchainHeight),
            !isSrgbFormat(device_->swapchainFormat()));
        recordPassTiming(PassTimingShadowMapDebug, elapsedMilliseconds(passStart));
    } else {
        if (bloomEnabled_) {
            const auto passStart = std::chrono::steady_clock::now();
            renderBloom(command, postSource, frame);
            recordPassTiming(PassTimingBloom, elapsedMilliseconds(passStart));
        }
        // FXAA samples an offscreen LDR copy of the tonemapped image, so the
        // screenshot path runs the identical chain; without it the tonemap
        // writes the swapchain directly, exactly as before M3-08.
        const bool fxaaPass = fxaaEnabled_ && frame.ldrColor;
        const auto tonemapStart = std::chrono::steady_clock::now();
        renderTonemap(
            command,
            postSource,
            fxaaPass ? frame.ldrColor.get() : swapchainTexture,
            fxaaPass ? tonemapScreenshotPipeline_.get() : tonemapSwapchainPipeline_.get(),
            fxaaPass || !isSrgbFormat(device_->swapchainFormat()),
            frame);
        recordPassTiming(PassTimingTonemap, elapsedMilliseconds(tonemapStart));
        if (fxaaPass) {
            const auto fxaaStart = std::chrono::steady_clock::now();
            renderFxaa(
                command,
                frame.ldrColor.get(),
                swapchainTexture,
                fxaaSwapchainPipeline_.get(),
                isSrgbFormat(device_->swapchainFormat()));
            recordPassTiming(PassTimingFxaa, elapsedMilliseconds(fxaaStart));
        }
    }

    SDL_GPUFence* rawFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!rawFence) {
        error = std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError();
        return false;
    }
    const bool submitInjected = consumeInjectedFailure(InjectedSubmit, error);
    lastRecordMs_ = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - recordStart).count();
    frame.fence = gpu::Fence(device_->handle(), rawFence);
    ++frameSubmits_;
    // This slot now carries a single-sample depth buffer from the submitted
    // frame; the next frame can build its HZB from it.
    if (occlusionCullingActive()) {
        hzbDepthValid_ = true;
    }
    if (submitInjected) {
        // The fence the real submit produced is owned by the frame slot before
        // the injected failure is reported, so nothing escapes the ledger.
        return false;
    }
    frameSlot_ = (frameSlot_ + 1) % frames_.size();
    recordFrameCpuTiming(elapsedMilliseconds(frameTimingStart));
    return true;
}

bool Renderer::waitForLastFrame(std::string& error)
{
    const std::size_t last = (frameSlot_ + frames_.size() - 1) % frames_.size();
    return waitForFence(frames_[last].fence, error);
}

bool Renderer::captureScreenshot(const std::string& path, std::string& error)
{
    int width = 0;
    int height = 0;
    windowPixelSize(width, height);
    if (width <= 0 || height <= 0) {
        error = "Cannot capture a screenshot: the window has no drawable pixels.";
        return false;
    }

    if (!waitForAllFences(error) ||
        !ensureTargets(width, height, error) ||
        !ensureScreenshotTarget(width, height, error)) {
        return false;
    }

    const Uint32 rowBytes = static_cast<Uint32>(width) * 4;
    const Uint32 byteSize = rowBytes * static_cast<Uint32>(height);

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = byteSize;
    gpu::TransferBuffer transfer(
        device_->handle(),
        SDL_CreateGPUTransferBuffer(device_->handle(), &transferInfo));
    if (!transfer) {
        error = std::string("SDL_CreateGPUTransferBuffer failed: ") + SDL_GetError();
        return false;
    }

    applyPendingForwardPlusSwitch();

    FrameResources& captureFrame = frames_[0];
    // M16-03: a capture has to be byte-identical across runs, and a temporal
    // history cannot promise that on every backend -- two Vulkan runs that read
    // the previous submission's history texture differed by a few hundred
    // pixels even after a full GPU idle. The window path keeps the normal
    // accumulation; the capture path resets the history and phase, so its
    // resolve is a deterministic single jittered frame. M24-02 opts out with
    // MR_TAA_CAPTURE_HISTORY=1 to measure ghosting on the accumulated frame
    // (thresholds, never byte equality).
    static const bool captureKeepsHistory =
        SDL_getenv("MR_TAA_CAPTURE_HISTORY") != nullptr;
    if (taaEnabled_ && !captureKeepsHistory) {
        resetTaaHistory();
        logInfo("TAA capture: single frame (history reset)");
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    renderContent(command, captureFrame);
    // M16-01: the capture runs the same resolve as the display path.
    SDL_GPUTexture* captureSource = captureFrame.hdrColor.get();
    if (taaEnabled_ && !config_.shadowMapDebug && captureFrame.taaColor[captureFrame.taaIndex]) {
        SDL_GPUTexture* taaTarget = captureFrame.taaColor[captureFrame.taaIndex].get();
        renderTaa(command, captureFrame, captureFrame.hdrColor.get(), taaTarget,
            captureFrame.motionTarget.get());
        captureSource = taaTarget;
    }
    if (config_.shadowMapDebug && shadowMap_) {
        renderShadowMapDebug(
            command,
            screenshotTarget_.get(),
            shadowMapDebugScreenshotPipeline_.get(),
            static_cast<float>(width) / static_cast<float>(height),
            true);
    } else {
        if (bloomEnabled_) {
            renderBloom(command, captureSource, captureFrame);
        }
        const bool fxaaPass = fxaaEnabled_ && captureFrame.ldrColor;
        renderTonemap(
            command,
            captureSource,
            fxaaPass ? captureFrame.ldrColor.get() : screenshotTarget_.get(),
            tonemapScreenshotPipeline_.get(),
            true,
            captureFrame);
        if (fxaaPass) {
            renderFxaa(
                command,
                captureFrame.ldrColor.get(),
                screenshotTarget_.get(),
                fxaaScreenshotPipeline_.get(),
                false);
        }
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);

    SDL_GPUTextureRegion source{};
    source.texture = screenshotTarget_.get();
    source.mip_level = 0;
    source.layer = 0;
    source.x = 0;
    source.y = 0;
    source.z = 0;
    source.w = static_cast<Uint32>(width);
    source.h = static_cast<Uint32>(height);
    source.d = 1;

    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer.get();
    destination.offset = 0;
    destination.pixels_per_row = static_cast<Uint32>(width);
    destination.rows_per_layer = static_cast<Uint32>(height);

    SDL_DownloadFromGPUTexture(copyPass, &source, &destination);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* rawFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!rawFence) {
        error = std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError();
        return false;
    }
    gpu::Fence fence(device_->handle(), rawFence);
    ++frameSubmits_;

    if (!SDL_WaitForGPUFences(device_->handle(), true, &rawFence, 1)) {
        error = std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError();
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_->handle(), transfer.get(), false);
    if (!mapped) {
        error = std::string("SDL_MapGPUTransferBuffer failed: ") + SDL_GetError();
        return false;
    }

    SDL_Surface* surface = SDL_CreateSurfaceFrom(
        width,
        height,
        SDL_PIXELFORMAT_RGBA32,
        mapped,
        static_cast<int>(rowBytes));
    bool saved = false;
    std::string saveError;
    if (!surface) {
        saveError = SDL_GetError();
    } else {
        saved = SDL_SaveBMP(surface, path.c_str());
        if (!saved) {
            saveError = SDL_GetError();
        }
        SDL_DestroySurface(surface);
    }

    SDL_UnmapGPUTransferBuffer(device_->handle(), transfer.get());

    if (!saved) {
        error = "SDL_SaveBMP failed for " + path + ": " + saveError;
        return false;
    }

    logInfo("Screenshot saved: %s (%dx%d)", path.c_str(), width, height);
    return true;
}

void Renderer::setExternalWindowSize(int width, int height)
{
    externalWindowSize_ = true;
    externalWidth_ = width;
    externalHeight_ = height;
}

void Renderer::setWindowMinimized(bool minimized)
{
    windowMinimized_ = minimized;
}

void Renderer::windowPixelSize(int& width, int& height) const
{
    if (externalWindowSize_) {
        width = externalWidth_;
        height = externalHeight_;
        return;
    }
    SDL_GetWindowSizeInPixels(window_, &width, &height);
}

bool Renderer::beginHostFrame(std::string& error)
{
    lastDrawCalls_ = 0;
    lastShadowDrawCalls_ = 0;
    lastInstances_ = 0;
    lastShadowInstances_ = 0;
    lastBatches_ = 0;
    lastCulledPrimitives_ = 0;
    lastVisiblePrimitives_ = 0;
    lastFrameSkipped_ = false;
    lastLodCulledPrimitives_ = 0;
    lastTrianglesDrawn_ = 0;
    lastTrianglesAtLod0_ = 0;
    lodChoiceLevels_.fill(0u);
    lastRecordMs_ = 0.0;

    // The frame boundary still exists in HOST mode: finished decodes are
    // collected and the upload budget is spent. Everything swapchain-shaped
    // belongs to renderViewport, which acquires neither.
    pumpAsyncLoad();
    applyRuntimeSun();
    return stepSkyBake(error);
}

Viewport* Renderer::createViewport(int width, int height, std::string& error)
{
    if (presentMode_ != PresentMode::Host) {
        error = "A viewport requires host present mode.";
        return nullptr;
    }
    if (viewports_.size() >= kMaxViewportCount) {
        error = "At most four viewports may exist at once.";
        return nullptr;
    }
    if (width == 0 || height == 0) {
        windowPixelSize(width, height);
    }
    if (width <= 0 || height <= 0) {
        error = "Viewport width and height must be positive.";
        return nullptr;
    }

    auto viewport = std::make_unique<Viewport>();
    viewport->width = width;
    viewport->height = height;
    if (!ensureViewportTargets(*viewport, error)) {
        return nullptr;
    }
    Viewport* handle = viewport.get();
    viewports_.push_back(std::move(viewport));
    return handle;
}

bool Renderer::ownsViewport(const Viewport* viewport) const
{
    for (const std::unique_ptr<Viewport>& owned : viewports_) {
        if (owned.get() == viewport) {
            return true;
        }
    }
    return false;
}

bool Renderer::destroyViewport(Viewport* viewport, std::string& error)
{
    if (!ownsViewport(viewport)) {
        error = "Viewport does not belong to this renderer.";
        return false;
    }
    // The two textures may be named by the last submit; wait it out before the
    // unique_ptr releases them.
    if (!waitForHostFence(error)) {
        return false;
    }
    std::erase_if(
        viewports_,
        [viewport](const std::unique_ptr<Viewport>& owned) {
            return owned.get() == viewport;
        });
    return true;
}

bool Renderer::resizeViewport(Viewport& viewport, int width, int height)
{
    if (width <= 0 || height <= 0) {
        return false;
    }
    // Recorded only: ensureViewportTargets rebuilds the pair on the next
    // renderViewport, after that call has waited out the previous submit.
    viewport.width = width;
    viewport.height = height;
    return true;
}

bool Renderer::setViewportView(
    Viewport& viewport,
    const ViewportView& view,
    std::string& error)
{
    if (view.projection > 1) {
        error = "View projection must be perspective (0) or orthographic (1).";
        return false;
    }
    const auto finite3 = [](const glm::vec3& value) {
        return std::isfinite(value.x) && std::isfinite(value.y) &&
            std::isfinite(value.z);
    };
    if (!finite3(view.position) || !finite3(view.target) || !finite3(view.up) ||
        !std::isfinite(view.fovY) || !std::isfinite(view.nearPlane) ||
        !std::isfinite(view.farPlane) || !std::isfinite(view.orthoHeight)) {
        error = "View parameters must be finite.";
        return false;
    }
    const glm::vec3 backward = view.target - view.position;
    const float distance = glm::length(backward);
    if (distance < 1.0e-6f) {
        error = "View position and target must differ.";
        return false;
    }
    const float upLength = glm::length(view.up);
    if (upLength < 1.0e-6f) {
        error = "View up vector must be non-zero.";
        return false;
    }
    if (std::abs(glm::dot(backward / distance, view.up / upLength)) > 1.0f - 1.0e-6f) {
        error = "View up vector must not be parallel to the view direction.";
        return false;
    }
    if (!(view.nearPlane < view.farPlane)) {
        error = "View near plane must be smaller than the far plane.";
        return false;
    }
    if (view.projection == 0) {
        if (!(view.fovY > 0.0f) || view.fovY >= 3.14159265358979323846f) {
            error = "Perspective field of view must be in (0, pi).";
            return false;
        }
        if (!(view.nearPlane > 0.0f)) {
            error = "Perspective near plane must be positive.";
            return false;
        }
    } else if (!(view.orthoHeight > 0.0f)) {
        error = "Orthographic height must be positive.";
        return false;
    }

    viewport.view = view;
    viewport.view.enabled = true;
    return true;
}

bool Renderer::renderViewport(Viewport& viewport, std::string& error)
{
    if (presentMode_ != PresentMode::Host) {
        error = "Viewport rendering requires host present mode.";
        return false;
    }
    // Serialised through one fence: a second viewport render may reuse the
    // shared frame targets only after the previous submit released them.
    //
    // One host frame can therefore hold several viewport submits, in order
    // (M11-06 E6). The chain below is the whole frame graph of one viewport,
    // shadow pass included, because renderContent re-runs every view-dependent
    // stage per call: that is what makes a viewport's picture depend on nothing
    // but its own view, and it prices a multi-viewport frame as one shadow bake
    // per viewport. The shadow matrix itself only reads the scene bounds and the
    // key light, so the bakes of two viewports of one scene are the same image.
    if (!waitForHostFence(error)) {
        return false;
    }
    // The intermediate targets are sized by the viewport; the library path's
    // own targets are rebuilt when the window size returns in Library mode.
    // Two viewports of different sizes pay for that rebuild twice per frame,
    // and the "Render targets recreated:" line below is the count of that cost.
    if (!ensureTargets(viewport.width, viewport.height, error) ||
        !ensureViewportTargets(viewport, error)) {
        return false;
    }

    FrameView view{};
    const bool hasView = viewport.view.enabled;
    if (hasView) {
        const glm::vec3 up = glm::normalize(viewport.view.up);
        view.view = glm::lookAtRH(viewport.view.position, viewport.view.target, up);
        const float aspect =
            static_cast<float>(viewport.targetWidth) /
            static_cast<float>(viewport.targetHeight);
        if (viewport.view.projection == 1) {
            const float halfHeight = viewport.view.orthoHeight * 0.5f;
            const float halfWidth = halfHeight * aspect;
            view.projection = glm::orthoRH_ZO(
                -halfWidth,
                halfWidth,
                -halfHeight,
                halfHeight,
                viewport.view.nearPlane,
                viewport.view.farPlane);
        } else {
            view.projection = glm::perspectiveRH_ZO(
                viewport.view.fovY,
                aspect,
                viewport.view.nearPlane,
                viewport.view.farPlane);
        }
        view.position = viewport.view.position;
        view.radius = glm::length(viewport.view.target - viewport.view.position);
        view.nearZ = viewport.view.nearPlane;
        view.farZ = viewport.view.farPlane;
        view.perspective = viewport.view.projection == 0;
    }

    applyPendingForwardPlusSwitch();
    const auto recordStart = std::chrono::steady_clock::now();
    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (!command) {
        error = std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError();
        return false;
    }

    FrameResources& frame = frames_[0];
    // v1.6 per-viewport pose: this viewport's editedPose flag picks the pose
    // mode the content fold uses (the edited baseline for the editor's Scene
    // view, the simulated pose for the Game view). A mode alternation is
    // expressed as dirtiness through the same single channel, so the fold
    // re-runs for the other viewport even though nothing moved.
    if (lastFoldedEditedPose_ != viewport.editedPose)
        markEntityTransformsDirty();
    renderEditedPoseFilter_ = viewport.editedPose;
    renderContent(command, frame, hasView ? &view : nullptr, viewport.depth.get());
    if (config_.shadowMapDebug && shadowMap_) {
        renderShadowMapDebug(
            command,
            viewport.color.get(),
            shadowMapDebugScreenshotPipeline_.get(),
            static_cast<float>(viewport.targetWidth) /
                static_cast<float>(viewport.targetHeight),
            true);
    } else {
        if (bloomEnabled_) {
            renderBloom(command, frame.hdrColor.get(), frame);
        }
        // Identical to captureScreenshot's chain: the host has to be able to
        // compare a no-view viewport against mr_capture byte for byte.
        const bool fxaaPass = fxaaEnabled_ && frame.ldrColor;
        renderTonemap(
            command,
            frame.hdrColor.get(),
            fxaaPass ? frame.ldrColor.get() : viewport.color.get(),
            tonemapScreenshotPipeline_.get(),
            true,
            frame);
        if (fxaaPass) {
            renderFxaa(
                command,
                frame.ldrColor.get(),
                viewport.color.get(),
                fxaaScreenshotPipeline_.get(),
                false);
        }
    }

    SDL_GPUFence* rawFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!rawFence) {
        error = std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") +
            SDL_GetError();
        return false;
    }
    lastRecordMs_ = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - recordStart).count();
    hostFence_ = gpu::Fence(device_->handle(), rawFence);
    ++frameSubmits_;
    // This slot now carries a single-sample depth buffer written by the frame
    // just submitted; the next frame can conservatively build its HZB from it.
    if (occlusionCullingActive()) {
        hzbDepthValid_ = true;
    }
    return true;
}

// The host fence names the last submit of the frame, not the submit of the
// viewport the host asked about, so a wait issued for an earlier viewport also
// completes the later one. Over-wait, never under-wait: reading a target back
// after this call is defined for every viewport of the frame (M11-06 E6).
bool Renderer::waitViewport(std::string& error)
{
    return waitForHostFence(error);
}

bool Renderer::waitForHostFence(std::string& error)
{
    return waitForFence(hostFence_, error);
}

bool Renderer::ensureViewportTargets(Viewport& viewport, std::string& error)
{
    if (viewport.width <= 0 || viewport.height <= 0) {
        return true;
    }
    if (viewport.color && viewport.depth &&
        viewport.targetWidth == viewport.width &&
        viewport.targetHeight == viewport.height) {
        return true;
    }

    std::vector<gpu::Texture> oldTargets;
    if (viewport.color) {
        oldTargets.push_back(std::move(viewport.color));
    }
    if (viewport.depth) {
        oldTargets.push_back(std::move(viewport.depth));
    }
    viewport.targetWidth = 0;
    viewport.targetHeight = 0;
    retireTargets(std::move(oldTargets));

    const Uint32 width = static_cast<Uint32>(viewport.width);
    const Uint32 height = static_cast<Uint32>(viewport.height);
    // Same formats the screenshot path already targets: the colour is the
    // final single-sample LDR target, the depth is what the scene pass tests
    // against while under MSAA.
    viewport.color = createTexture(
        *device_,
        kScreenshotFormat,
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
        width,
        height,
        1,
        SDL_GPU_SAMPLECOUNT_1,
        "viewport-color",
        error);
    if (!viewport.color) {
        return false;
    }
    viewport.depth = createTexture(
        *device_,
        kDepthFormat,
        SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
        width,
        height,
        1,
        sampleCount_,
        "viewport-depth",
        error);
    if (!viewport.depth) {
        return false;
    }
    viewport.targetWidth = viewport.width;
    viewport.targetHeight = viewport.height;
    return true;
}

void Renderer::buildDrawList(
    const glm::mat4& viewProjection,
    const glm::vec3* cameraPositionOverride)
{
    const glm::vec3 cameraPosition =
        cameraPositionOverride ? *cameraPositionOverride : camera_.position();

    // M25-01: the draw list is a pure function of the scene/pose/group state,
    // the visibility stamp, the shadow fits and the exact view matrices and
    // pass flags. A hit is byte-identical to the rebuild below because every
    // value those branches read is either in the key or versioned into it.
    constexpr std::uint32_t kKeyShadows = 1u << 0;
    constexpr std::uint32_t kKeyCascade = 1u << 1;
    constexpr std::uint32_t kKeyTransmission = 1u << 2;
    constexpr std::uint32_t kKeyTransmissionNeeded = 1u << 3;
    constexpr std::uint32_t kKeyInstancing = 1u << 4;
    constexpr std::uint32_t kKeyOit = 1u << 5;
    constexpr std::uint32_t kKeyLod = 1u << 6;
    constexpr std::uint32_t kKeyLodDebug = 1u << 7;
    constexpr std::uint32_t kKeySkinning = 1u << 8;
    constexpr std::uint32_t kKeyMorph = 1u << 9;
    DrawListCacheKey cacheKey{};
    cacheKey.viewProjection = viewProjection;
    cacheKey.cameraPosition = cameraPosition;
    cacheKey.shadowViewProjection = shadowViewProjection_;
    for (std::size_t index = 0; index < shadow::kMaxCascades; ++index) {
        cacheKey.cascadeViewProjections[index] = shadowCascades_[index].fit.viewProjection;
    }
    cacheKey.sceneVersion = drawListVersion_;
    cacheKey.visibilityStamp = visibilityStamp_;
    cacheKey.groupRevision = instanceGroups_.revision();
    cacheKey.shadowCascadeCount = shadowCascadeCount_;
    cacheKey.lodMaxLevel = lodMaxLevel_;
    cacheKey.flags =
        (shadowsEnabled_ ? kKeyShadows : 0u) |
        (shadowCascadeMode_ ? kKeyCascade : 0u) |
        (transmissionEnabled_ ? kKeyTransmission : 0u) |
        (transmissionNeeded_ ? kKeyTransmissionNeeded : 0u) |
        (instancingEnabled_ ? kKeyInstancing : 0u) |
        (oitEnabled_ ? kKeyOit : 0u) |
        (lodEnabled_ ? kKeyLod : 0u) |
        (config_.lodDebug ? kKeyLodDebug : 0u) |
        (skinningEnabled_ ? kKeySkinning : 0u) |
        (morphEnabled_ ? kKeyMorph : 0u);

    const auto sameMatrix = [](const glm::mat4& left, const glm::mat4& right) {
        return std::memcmp(&left, &right, sizeof(glm::mat4)) == 0;
    };
    bool cacheHit = drawListCacheValid_ &&
        drawListCacheKey_.sceneVersion == cacheKey.sceneVersion &&
        drawListCacheKey_.visibilityStamp == cacheKey.visibilityStamp &&
        drawListCacheKey_.groupRevision == cacheKey.groupRevision &&
        drawListCacheKey_.shadowCascadeCount == cacheKey.shadowCascadeCount &&
        drawListCacheKey_.lodMaxLevel == cacheKey.lodMaxLevel &&
        drawListCacheKey_.flags == cacheKey.flags &&
        std::memcmp(&drawListCacheKey_.cameraPosition, &cacheKey.cameraPosition,
            sizeof(glm::vec3)) == 0 &&
        sameMatrix(drawListCacheKey_.viewProjection, cacheKey.viewProjection) &&
        sameMatrix(drawListCacheKey_.shadowViewProjection, cacheKey.shadowViewProjection);
    for (std::size_t index = 0; cacheHit && index < shadow::kMaxCascades; ++index) {
        cacheHit = sameMatrix(drawListCacheKey_.cascadeViewProjections[index],
            cacheKey.cascadeViewProjections[index]);
    }
    if (cacheHit) {
        // The frame preamble zeroes several of these counters and the cascade
        // update rewrites the empty mask before this call, so a hit has to put
        // back the outputs of the build the cached list came from.
        const DrawListCacheStats& stats = drawListCacheStats_;
        lastCulledPrimitives_ = stats.culledPrimitives;
        lastVisiblePrimitives_ = stats.visiblePrimitives;
        lastShadowCasters_ = stats.shadowCasters;
        lastLodCulledPrimitives_ = stats.lodCulledPrimitives;
        lastTrianglesDrawn_ = stats.trianglesDrawn;
        lastTrianglesAtLod0_ = stats.trianglesAtLod0;
        lodChoiceLevels_ = stats.lodChoiceLevels;
        shadowCascadeEmpty_ = stats.shadowCascadeEmpty;
        hzbFrustumCulledGroups_ = stats.hzbFrustumCulledGroups;
        ++drawListCacheHits_;
        if (!drawListCacheWasHit_) {
            drawListCacheWasHit_ = true;
            logInfo("Draw list: cache hit (scene version %llu, %u visible primitive(s))",
                static_cast<unsigned long long>(cacheKey.sceneVersion),
                lastVisiblePrimitives_);
        }
        return;
    }
    drawListCacheWasHit_ = false;
    ++drawListCacheRebuilds_;

    opaqueDraws_.clear();
    transparentDraws_.clear();
    transmissionDraws_.clear();
    shadowDraws_.clear();
    for (std::vector<DrawItem>& draws : shadowCascadeDraws_) {
        draws.clear();
    }
    for (std::vector<InstanceBatch>& batches : shadowCascadeBatches_) {
        batches.clear();
    }
    shadowCascadeEmpty_.fill(true);
    lastCulledPrimitives_ = 0;
    lastLodCulledPrimitives_ = 0;
    lastTrianglesDrawn_ = 0;
    lastTrianglesAtLod0_ = 0;
    lodChoiceLevels_.fill(0u);

    Frustum frustum;
    frustum.fromViewProjection(viewProjection);
    Frustum lightFrustum;
    if (!shadowCascadeMode_) {
        lightFrustum.fromViewProjection(shadowViewProjection_);
    }
    std::array<Frustum, shadow::kMaxCascades> cascadeFrusta{};
    if (shadowCascadeMode_) {
        for (std::uint32_t index = 0; index < shadowCascadeCount_; ++index) {
            cascadeFrusta[index].fromViewProjection(shadowCascades_[index].fit.viewProjection);
        }
    }
    updateLodChoices(cameraPosition);

    // Effective visibility is a property of the node chains, not of the camera,
    // so it is recomputed only after a write or a load moved the stamp.
    if (visibilityCacheStamp_ != visibilityStamp_ ||
        visibilityCache_.size() != scene_.nodes.size()) {
        visibilityCache_.assign(scene_.nodes.size(), 1u);
        for (std::size_t node = 0; node < scene_.nodes.size(); ++node) {
            visibilityCache_[node] = nodeVisibleEffective(node) ? 1u : 0u;
        }
        visibilityCacheStamp_ = visibilityStamp_;
    }

    for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
        const asset::Primitive& primitive = scene_.primitives[index];
        if (!primitive.enabled) {
            continue;
        }
        // A hidden primitive leaves every list before the cull test runs, so it
        // counts as neither visible nor culled -- the header says the same.
        if (primitive.node >= 0 &&
            static_cast<std::size_t>(primitive.node) < visibilityCache_.size() &&
            visibilityCache_[static_cast<std::size_t>(primitive.node)] == 0u) {
            continue;
        }
        const glm::vec3 center = (primitive.boundsMin + primitive.boundsMax) * 0.5f;
        const glm::vec3 offset = center - cameraPosition;
        const DrawItem item{
            static_cast<std::uint32_t>(index),
            glm::dot(offset, offset),
        };
        // A tagged primitive is drawn only while its chain picks its level; an
        // untagged one always passes, so scenes without chains take no new
        // branch here at all.
        const bool lodSkipped = primitive.lod >= 0 &&
            static_cast<std::size_t>(primitive.lod) < lodChoice_.size() &&
            primitive.lodLevel != lodChoice_[static_cast<std::size_t>(primitive.lod)];

        if (shadowsEnabled_ &&
            primitive.alphaMode != asset::AlphaMode::Blend &&
            !lodSkipped) {
            if (shadowCascadeMode_) {
                for (std::uint32_t cascade = 0; cascade < shadowCascadeCount_; ++cascade) {
                    if (cascadeFrusta[cascade].intersects(
                            primitive.boundsMin, primitive.boundsMax)) {
                        shadowCascadeDraws_[cascade].push_back(item);
                    }
                }
            } else if (lightFrustum.intersects(primitive.boundsMin, primitive.boundsMax)) {
                shadowDraws_.push_back(item);
            }
        }

        if (!frustum.intersects(primitive.boundsMin, primitive.boundsMax)) {
            ++lastCulledPrimitives_;
            continue;
        }

        const std::uint64_t triangles = primitive.indexCount / 3;
        if (primitive.lod < 0 || primitive.lodLevel == 0) {
            lastTrianglesAtLod0_ += triangles;
        }
        if (lodSkipped) {
            ++lastLodCulledPrimitives_;
            continue;
        }
        lastTrianglesDrawn_ += triangles;
        if (primitive.lod >= 0 && primitive.lodLevel < lodChoiceLevels_.size()) {
            lodChoiceLevels_[primitive.lodLevel] += 1;
        }

        // transmissionNeeded_ is the load-window decision that created the
        // transmission pipelines. A runtime material write (M11-03 E3) can
        // flip the predicate below without creating any, so both gates must
        // agree or the bucket would draw through a null pipeline.
        if (primitive.alphaMode == asset::AlphaMode::Blend) {
            transparentDraws_.push_back(item);
        } else if (transmissionEnabled_ && transmissionNeeded_ &&
            primitive.material >= 0 &&
            static_cast<std::size_t>(primitive.material) < scene_.materials.size() &&
            (materialTransmissive(
                 scene_.materials[static_cast<std::size_t>(primitive.material)]) ||
                materialDiffuseTransmissive(
                    scene_.materials[static_cast<std::size_t>(primitive.material)]))) {
            transmissionDraws_.push_back(item);
        } else {
            opaqueDraws_.push_back(item);
        }
    }

    std::sort(
        opaqueDraws_.begin(),
        opaqueDraws_.end(),
        [this](const DrawItem& left, const DrawItem& right) {
            const asset::Primitive& leftPrimitive =
                scene_.primitives[left.primitive];
            const asset::Primitive& rightPrimitive =
                scene_.primitives[right.primitive];
            if (leftPrimitive.doubleSided != rightPrimitive.doubleSided) {
                return !leftPrimitive.doubleSided;
            }
            if (leftPrimitive.material != rightPrimitive.material) {
                return leftPrimitive.material < rightPrimitive.material;
            }
            return left.primitive < right.primitive;
        });

    std::sort(
        transparentDraws_.begin(),
        transparentDraws_.end(),
        [](const DrawItem& left, const DrawItem& right) {
            return left.depthSquared > right.depthSquared;
        });

    // Near to far: every transmission draw writes depth, so the first surface
    // at a pixel wins and layers behind it fail the less test.
    std::sort(
        transmissionDraws_.begin(),
        transmissionDraws_.end(),
        [](const DrawItem& left, const DrawItem& right) {
            return left.depthSquared < right.depthSquared;
        });

    const auto shadowOrder = [this](const DrawItem& left, const DrawItem& right) {
        const asset::Primitive& leftPrimitive =
            scene_.primitives[left.primitive];
        const asset::Primitive& rightPrimitive =
            scene_.primitives[right.primitive];
        if (leftPrimitive.material != rightPrimitive.material) {
            return leftPrimitive.material < rightPrimitive.material;
        }
        return left.primitive < right.primitive;
    };
    std::sort(shadowDraws_.begin(), shadowDraws_.end(), shadowOrder);
    std::uint32_t shadowCasters = static_cast<std::uint32_t>(shadowDraws_.size());
    if (shadowCascadeMode_) {
        shadowCasters = 0;
        for (std::uint32_t cascade = 0; cascade < shadowCascadeCount_; ++cascade) {
            std::vector<DrawItem>& draws = shadowCascadeDraws_[cascade];
            std::sort(draws.begin(), draws.end(), shadowOrder);
            if (!draws.empty()) {
                ++shadowCasters;
            }
        }
        // Report distinct primitives reachable by any layer rather than layer
        // duplicates. The lists are sorted by primitive within material, so a
        // small dedup over the four lists is enough for the counter.
        std::vector<std::uint32_t> seen;
        seen.reserve(
            shadowCascadeDraws_[0].size() + shadowCascadeDraws_[1].size() +
            shadowCascadeDraws_[2].size() + shadowCascadeDraws_[3].size());
        for (std::uint32_t cascade = 0; cascade < shadowCascadeCount_; ++cascade) {
            for (const DrawItem& item : shadowCascadeDraws_[cascade]) {
                seen.push_back(item.primitive);
            }
        }
        std::sort(seen.begin(), seen.end());
        seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
        shadowCasters = static_cast<std::uint32_t>(seen.size());
    }

    lastVisiblePrimitives_ =
        static_cast<std::uint32_t>(opaqueDraws_.size() + transparentDraws_.size() +
            transmissionDraws_.size());
    lastShadowCasters_ = shadowCasters;

    // Four regions share one instance buffer: opaque, then transparent, then
    // transmission, then shadow casters. Without OIT, blended draws never merge
    // because their far-to-near order is the only thing keeping the transparent
    // stack correct; additive accumulation is order-free, so OIT may batch them
    // like opaques. Transmission never merges either: depth writes plus LESS
    // make the nearest layer the only one that lands.
    instanceScratch_.clear();
    auto appendRegion = [&](
        const std::vector<DrawItem>& draws,
        bool merge,
        bool keyOnDoubleSided,
        std::vector<InstanceBatch>& batches) {
        std::vector<InstanceCandidate<std::uint32_t>> candidates;
        candidates.reserve(draws.size());
        for (const DrawItem& item : draws) {
            const asset::Primitive& primitive = scene_.primitives[item.primitive];
            const VertexVariant variant = primitiveVariant(item.primitive);
            candidates.push_back(InstanceCandidate<std::uint32_t>{
                InstanceKey{
                    primitive.firstIndex,
                    primitive.indexCount,
                    primitive.material,
                    keyOnDoubleSided ? primitive.doubleSided : false,
                    variantSkinned(variant),
                    variantMorphed(variant) },
                item.primitive });
        }

        const BatchedDraws<std::uint32_t> batched = makeBatches(candidates, merge);
        batches = batched.batches;
        offsetBatchInstances(batches, static_cast<std::uint32_t>(instanceScratch_.size()));
        for (const std::uint32_t primitive : batched.payloads) {
            const asset::Primitive& source = scene_.primitives[primitive];
            shader::SceneDrawVS payload{ source.worldTransform, source.normalTransform };
            if (skinningEnabled_ && source.skin >= 0 &&
                primitive < primitivePaletteOffsets_.size()) {
                payload.skinOffset = primitivePaletteOffsets_[primitive];
            }
            if (primitiveMorphed(primitive)) {
                payload.morphOffset = morphBlockRanges_[primitive].stateOffset;
            }
            instanceScratch_.push_back(payload);
        }
    };

    // M25: static instance groups read their per-instance payloads from the
    // dynamic ring buffer (M25-01), one region per group shared by every one of
    // its primitives. Groups are appended in ascending region order so the
    // motion-vector block's dense slot order stays monotonic with the bases.
    auto appendInstanceGroups = [&](
        std::vector<InstanceBatch>& batches, const Frustum* cullFrustum,
        std::vector<shader::HzbBox>* boxes = nullptr) {
        std::vector<instances::Group*> ordered;
        ordered.reserve(instanceGroups_.groups().size());
        for (const auto& entry : instanceGroups_.groups()) {
            instances::Group* group = instanceGroups_.find(entry.first);
            if (!group || !group->visible || group->transforms.empty() ||
                group->base == instances::kNoGroupBase) {
                continue;
            }
            ordered.push_back(group);
        }
        std::sort(ordered.begin(), ordered.end(),
            [](const instances::Group* left, const instances::Group* right) {
                return left->base < right->base;
            });
        for (instances::Group* groupPtr : ordered) {
            const instances::Group& group = *groupPtr;
            const glm::vec3 localCenter = (group.boundsMin + group.boundsMax) * 0.5f;
            const glm::vec3 localHalf = (group.boundsMax - group.boundsMin) * 0.5f;
            glm::vec3 worldMin(std::numeric_limits<float>::max());
            glm::vec3 worldMax(-std::numeric_limits<float>::max());
            for (const instances::Transform& item : group.transforms) {
                const glm::mat3 rotation = glm::mat3_cast(item.rotation);
                const glm::vec3 center = item.translation + rotation * localCenter;
                const glm::vec3 scaled = glm::abs(item.scale) * localHalf;
                const glm::vec3 half(
                    std::abs(rotation[0][0]) * scaled.x +
                        std::abs(rotation[1][0]) * scaled.y +
                        std::abs(rotation[2][0]) * scaled.z,
                    std::abs(rotation[0][1]) * scaled.x +
                        std::abs(rotation[1][1]) * scaled.y +
                        std::abs(rotation[2][1]) * scaled.z,
                    std::abs(rotation[0][2]) * scaled.x +
                        std::abs(rotation[1][2]) * scaled.y +
                        std::abs(rotation[2][2]) * scaled.z);
                worldMin = glm::min(worldMin, center - half);
                worldMax = glm::max(worldMax, center + half);
            }
            if (cullFrustum && !cullFrustum->intersects(worldMin, worldMax)) {
                if (boxes) {
                    ++hzbFrustumCulledGroups_;
                }
                continue;
            }
            for (std::uint32_t primitive : group.primitives) {
                if (primitive >= scene_.primitives.size()) {
                    continue;
                }
                const asset::Primitive& source = scene_.primitives[primitive];
                std::uint32_t hzbSlot = 0xffffffffu;
                if (boxes && boxes->size() < 256u) {
                    hzbSlot = static_cast<std::uint32_t>(boxes->size());
                    boxes->push_back(shader::HzbBox{
                        glm::vec4(worldMin, 1.0f), glm::vec4(worldMax, 1.0f) });
                }
                batches.push_back(InstanceBatch{
                    InstanceKey{
                        source.firstIndex, source.indexCount, source.material,
                        source.doubleSided, false, false },
                    group.base,
                    static_cast<std::uint32_t>(group.transforms.size()),
                    hzbSlot,
                    group.id });
            }
        }
    };

    appendRegion(opaqueDraws_, instancingEnabled_, true, opaqueBatches_);
    hzbBoxes_.clear();
    hzbFrustumCulledGroups_ = 0u;
    appendInstanceGroups(opaqueBatches_, nullptr, &hzbBoxes_);
    appendRegion(
        transparentDraws_,
        instancingEnabled_ && oitEnabled_,
        true,
        transparentBatches_);
    appendRegion(transmissionDraws_, false, true, transmissionBatches_);
    if (shadowCascadeMode_) {
        for (std::uint32_t cascade = 0; cascade < shadowCascadeCount_; ++cascade) {
            appendRegion(
                shadowCascadeDraws_[cascade],
                instancingEnabled_,
                false,
                shadowCascadeBatches_[cascade]);
            appendInstanceGroups(
                shadowCascadeBatches_[cascade], &cascadeFrusta[cascade]);
            shadowCascadeEmpty_[cascade] = shadowCascadeBatches_[cascade].empty();
        }
    } else {
        appendRegion(shadowDraws_, instancingEnabled_, false, shadowBatches_);
        appendInstanceGroups(shadowBatches_, &lightFrustum);
    }
    const std::uint32_t groupBaseBefore = groupBufferBase_;
    std::string capacityError;
    if (!ensureInstanceCapacity(
            static_cast<std::uint32_t>(instanceScratch_.size()), capacityError)) {
        logError("%s", capacityError.c_str());
    }
    if (groupBufferBase_ != groupBaseBefore) {
        // Growing the static stream slid every group base by the same shared
        // prefix delta after the batches above were built against the old one.
        // Patch the batches this frame draws, and leave the cache invalid so
        // the next build records the new bases.
        const std::uint32_t delta = groupBufferBase_ - groupBaseBefore;
        const auto shiftGroupBatches = [delta](std::vector<InstanceBatch>& batches) {
            for (InstanceBatch& batch : batches) {
                if (batch.group != 0u) {
                    batch.firstInstance += delta;
                }
            }
        };
        shiftGroupBatches(opaqueBatches_);
        shiftGroupBatches(shadowBatches_);
        for (std::vector<InstanceBatch>& batches : shadowCascadeBatches_) {
            shiftGroupBatches(batches);
        }
        drawListCacheValid_ = false;
        return;
    }

    DrawListCacheStats stats;
    stats.culledPrimitives = lastCulledPrimitives_;
    stats.visiblePrimitives = lastVisiblePrimitives_;
    stats.shadowCasters = lastShadowCasters_;
    stats.lodCulledPrimitives = lastLodCulledPrimitives_;
    stats.trianglesDrawn = lastTrianglesDrawn_;
    stats.trianglesAtLod0 = lastTrianglesAtLod0_;
    stats.lodChoiceLevels = lodChoiceLevels_;
    stats.shadowCascadeEmpty = shadowCascadeEmpty_;
    stats.hzbFrustumCulledGroups = hzbFrustumCulledGroups_;
    drawListCacheStats_ = stats;
    drawListCacheKey_ = cacheKey;
    drawListCacheValid_ = true;
}

SDL_GPUGraphicsPipeline* Renderer::pipelineFor(
    bool blend,
    bool doubleSided,
    VertexVariant variant,
    shader::MaterialTier tier) const
{
    const BatchPipeline kind = blend ? BatchPipeline::Blend : BatchPipeline::Opaque;
    return scenePipelines_[
        scenePipelineSlot(
            variant,
            kind,
            forwardPlusActive_,
            opaqueTier(tier, kind, forwardPlusActive_, config_.materialTier,
                       config_.screenAo),
            config_.screenAo) +
        (doubleSided ? 1u : 0u)];
}

SDL_GPUGraphicsPipeline* Renderer::pipelineForOit(
    bool doubleSided,
    VertexVariant variant) const
{
    return scenePipelines_[
        scenePipelineSlot(
            variant, BatchPipeline::Oit, forwardPlusActive_,
            shader::MaterialTier::Full, config_.screenAo) +
        (doubleSided ? 1u : 0u)];
}

SDL_GPUGraphicsPipeline* Renderer::pipelineForTransmission(
    bool doubleSided,
    VertexVariant variant) const
{
    return scenePipelines_[
        scenePipelineSlot(
            variant, BatchPipeline::Transmission, forwardPlusActive_,
            shader::MaterialTier::Full, config_.screenAo) +
        (doubleSided ? 1u : 0u)];
}

void Renderer::bindVariantStorage(
    SDL_GPURenderPass* renderPass,
    const FrameResources& frame,
    VertexVariant variant,
    std::uint8_t& boundVariant) const
{
    if (boundVariant == static_cast<std::uint8_t>(variant)) {
        return;
    }
    boundVariant = static_cast<std::uint8_t>(variant);

    // Each variant declares its own dense storage range, so switching pipeline
    // family means re-binding whatever slots that shader reads.
    SDL_GPUBuffer* slots[3] = {
        frame.skinPaletteBuffer.get(),
        morphDeltasBuffer_,
        frame.morphStateBuffer.get() };
    switch (variant) {
    case VertexVariant::Static:
        return;
    case VertexVariant::Morph:
        SDL_BindGPUVertexStorageBuffers(renderPass, 0, slots + 1, 2);
        return;
    case VertexVariant::Skin:
        SDL_BindGPUVertexStorageBuffers(renderPass, 0, slots, 1);
        return;
    case VertexVariant::SkinMorph:
        SDL_BindGPUVertexStorageBuffers(renderPass, 0, slots, 3);
        return;
    }
}

void Renderer::renderContent(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const FrameView* viewOverride,
    SDL_GPUTexture* depthOverride)
{
    oitFrameRecorded_ = false;
    if (targetWidth_ <= 0 || targetHeight_ <= 0 || !frame.hdrColor || !frame.depth) {
        return;
    }
    // A viewport renders against its own depth target so the pair it lends the
    // host is the depth the frame actually tested against. Every library path
    // leaves the override null and keeps the slot's texture.
    SDL_GPUTexture* sceneDepth = depthOverride ? depthOverride : frame.depth.get();

    // Sprite host state (M13-01 E1): the retired textures whose sampling frames
    // have landed are released here, and a path set since the last draw is
    // decoded on this frame thread before anything is recorded.
    releaseRetiredSpriteTextures();
    applyPendingSpriteTexture();
    releaseRetiredTerrainResources();
    pollTerrainDecode();
    releaseRetiredParticleTextures();
    applyPendingParticleTextures();

    lastDrawCalls_ = 0;
    lastInstances_ = 0;
    lastBatches_ = 0;

    // Runtime entity writes are CPU-side and fold into the pose here, once per
    // frame drawn; a minimized or skipped frame leaves the flag pending.
    flushEntityTransforms();
    // Light writes are the same shape: the key uniforms and both pools take the
    // stored values on the first drawn frame after the write.
    flushLightWrites();

    // Frames before the first swap have nothing to bind: no vertex or index
    // buffer exists yet, so the pass carries the sky and the tonemap only.
    const bool hasScene = sceneReady_ &&
        vertexBuffer_ &&
        indexBuffer_ &&
        sceneInstances_.buffer &&
        !scene_.primitives.empty();

    const float aspect =
        static_cast<float>(targetWidth_) / static_cast<float>(targetHeight_);
    const glm::mat4 view = viewOverride ? viewOverride->view : camera_.viewMatrix();
    glm::mat4 projection =
        viewOverride ? viewOverride->projection : camera_.projectionMatrix(aspect);
    // M16-01: the main frame walks an eight-sample Halton(2,3) sub-pixel cycle.
    // Viewports keep their exact projection: their result is lent to the host
    // outside the temporal history, so a jitter there would only be noise. The
    // offset is in pixels and becomes a clip-space shift of 2 * px / size.
    const glm::mat4 unjitteredViewProjection = projection * view;
    jitterUv_ = glm::vec2(0.0f);
    if (taaEnabled_ && !viewOverride) {
        static constexpr float kTaaJitterPixels[8][2] = {
            { 0.0f, -0.166667f },
            { -0.25f, 0.166667f },
            { 0.25f, -0.388889f },
            { -0.375f, -0.055556f },
            { 0.125f, 0.277778f },
            { -0.125f, -0.277778f },
            { 0.375f, 0.055556f },
            { -0.4375f, 0.388889f },
        };
        const std::size_t phase = static_cast<std::size_t>(taaPhase_ % 8u);
        ++taaPhase_;
        projection[2][0] +=
            2.0f * kTaaJitterPixels[phase][0] / static_cast<float>(targetWidth_);
        projection[2][1] +=
            2.0f * kTaaJitterPixels[phase][1] / static_cast<float>(targetHeight_);
        jitterUv_ = glm::vec2(
            kTaaJitterPixels[phase][0] / static_cast<float>(targetWidth_),
            -kTaaJitterPixels[phase][1] / static_cast<float>(targetHeight_));
    }
    const glm::mat4 viewProjection = projection * view;
    if (taaEnabled_ && !viewOverride) {
        // The resolve reprojects current depth through this jittered matrix;
        // motion vectors and history use the unjittered previous frame.
        frame.taaViewProjection = viewProjection;
        frame.taaPrevViewProjection = prevUnjitteredViewProjection_;
    }
    const glm::vec3 cameraPosition =
        viewOverride ? viewOverride->position : camera_.position();
    const float cameraRadius = viewOverride ? viewOverride->radius : camera_.radius();
    const float cameraNear = viewOverride ? viewOverride->nearZ : camera_.nearPlane();
    const float cameraFar = viewOverride ? viewOverride->farZ : camera_.farPlane();
    const bool perspectiveCamera = viewOverride ? viewOverride->perspective : true;
    updateShadowCascadeData(view, projection, cameraNear, cameraFar, perspectiveCamera);
    if (terrain_) {
        prepareTerrainFrame(cameraPosition);
    }

    // Sprite batches sort against the view that records this pass, so a viewport
    // gets its own order. The upload precedes the HDR pass because that pass
    // has to keep depth for the sprite pass when this batch will draw.
    bool drawSprites = false;
    if (!spriteInstances_.empty() && spritePipeline_ && spriteSampler_) {
        if (!uploadSpriteInstances(command, frame, cameraPosition)) {
            return;
        }
        drawSprites = true;
    }

    shader::SceneFrameVS frameVS{};
    shader::SceneFramePS framePS{};
    const bool terrainCasts = terrain_ && terrain_->visible && terrain_->castShadows &&
        terrain_->vertexBuffer && terrain_->indexBuffer && terrain_->indexCount > 0u;
    const auto fillShadowFramePS = [&]() {
        framePS.lightViewProjection = shadowViewProjection_;
        framePS.shadowParams = glm::vec4(
            shadowBias_,
            shadowNormalOffsetTexels_ * shadowWorldTexelSize_,
            shadowPcfRadius_,
            shadowsEnabled_
                ? (config_.shadowDebug ? 2.0f : 1.0f)
                : 0.0f);
        framePS.shadowTexel = glm::vec4(
            1.0f / static_cast<float>(shadowMapSize_),
            shadowWorldTexelSize_,
            0.0f,
            0.0f);
        framePS.iblParams = glm::vec4(
            iblEnabled_ ? 1.0f : 0.0f,
            iblPrefilterMaxMip_,
            0.0f,
            0.0f);
        framePS.debugParams = glm::vec4(
            static_cast<float>(debugShadingCode(config_.debugView)),
            0.0f,
            0.0f,
            0.0f);
        framePS.fogWeather = makeFogWeatherBlock();
        framePS.cascadeParams = glm::vec4(
            shadowCascadeMode_ ? static_cast<float>(shadowCascadeCount_) : 1.0f,
            shadowCascadeBlend_,
            cameraNear,
            cameraFar);
        framePS.cascadeCameraView = view;
        if (shadowCascadeMode_) {
            const float baseTexel = shadowCascades_[0].fit.worldTexelSize;
            for (std::uint32_t index = 0; index < shadow::kMaxCascades; ++index) {
                const shadow::Cascade& cascade = shadowCascades_[index];
                framePS.cascadeLightViewProjection[index] = cascade.fit.viewProjection;
                float bias = shadowBias_;
                if (index < shadowCascadeCount_ && baseTexel > 1.0e-6f) {
                    bias *= std::clamp(cascade.fit.worldTexelSize / baseTexel, 1.0f, 4.0f);
                }
                framePS.cascadeShadowParams[index] = glm::vec4(
                    bias,
                    shadowNormalOffsetTexels_ * cascade.fit.worldTexelSize,
                    shadowPcfRadius_,
                    (index < shadowCascadeCount_ &&
                        (!shadowCascadeEmpty_[index] || terrainCasts)) ? 1.0f : 0.0f);
                framePS.cascadeTexel[index] = glm::vec4(
                    1.0f / static_cast<float>(shadowMapSize_),
                    cascade.fit.worldTexelSize,
                    cascade.splitFar,
                    cascade.splitNear);
            }
        } else {
            for (std::uint32_t index = 0; index < shadow::kMaxCascades; ++index) {
                framePS.cascadeLightViewProjection[index] = glm::mat4(1.0f);
                framePS.cascadeShadowParams[index] = glm::vec4(0.0f);
                framePS.cascadeTexel[index] = glm::vec4(0.0f);
            }
        }
    };
    if (hasScene) {
        const auto drawListStart = std::chrono::steady_clock::now();
        buildDrawList(viewProjection, viewOverride ? &cameraPosition : nullptr);
        buildDebugOverlay();
        const bool uploaded =
            uploadInstanceData(command, frame) &&
            uploadSkinPaletteData(command, frame) &&
            uploadMorphData(command, frame) &&
            uploadLodOverlayData(command, frame) &&
            uploadDebugOverlayData(command, frame);
        recordPassTiming(PassTimingDrawList, elapsedMilliseconds(drawListStart));
        if (!uploaded) {
            return;
        }
        const auto shadowStart = std::chrono::steady_clock::now();
        renderShadowPass(command, frame);
        recordPassTiming(PassTimingShadow, elapsedMilliseconds(shadowStart));

        // M6-03: the gbuffer and both compute stages run ahead of any shading,
        // so the ambient factor the AO twins multiply in is this frame's own.
        // An empty draw set still clears the gbuffer, and a pass that could not
        // record leaves the term at 1.0 rather than reading a stale texel.
        if (config_.screenAo) {
            const auto prepassStart = std::chrono::steady_clock::now();
            shader::SceneFrameVS prepassVS{};
            prepassVS.viewProjection = viewProjection;
            const bool gbufferValid =
                renderPrepassPass(command, frame, prepassVS, view);
            recordPassTiming(PassTimingPrepass, elapsedMilliseconds(prepassStart));

            const auto aoStart = std::chrono::steady_clock::now();
            std::string aoError;
            if (!recordAoCompute(
                    command, frame, projection, gbufferValid, aoError)) {
                logError("Screen-space AO compute failed: %s", aoError.c_str());
                return;
            }
            recordPassTiming(PassTimingAo, elapsedMilliseconds(aoStart));
        }

        // The tile lists are rebuilt every frame before the HDR pass: the
        // fragment stages sample this frame's counts/indices, never the previous
        // frame's. An inactive family skips the pass entirely.
        if (forwardPlusActive_) {
            const auto clusterStart = std::chrono::steady_clock::now();
            std::string clusterError;
            if (!recordClusterBuild(command, frame, view, projection, clusterError)) {
                logError("Forward+ cluster build failed: %s", clusterError.c_str());
                return;
            }
            recordPassTiming(PassTimingCluster, elapsedMilliseconds(clusterStart));
        }

        frameVS.viewProjection = viewProjection;
        framePS.cameraPosition = glm::vec4(cameraPosition, 0.0f);
        framePS.lightDirectionIntensity =
            glm::vec4(keyLightDirection_, keyLightIntensity_);
        framePS.lightColor = glm::vec4(keyLightColor_, 0.0f);
        framePS.skyAmbient = glm::vec4(kSkyAmbient, 0.0f);
        framePS.groundAmbient = glm::vec4(kGroundAmbient, 0.0f);
        fillShadowFramePS();
        // The accumulation weights only discriminate relative to the depth span the
        // camera actually frames, so the scale is rebuilt from the scene bounds.
        const glm::vec3 sceneCenter = (scene_.boundsMin + scene_.boundsMax) * 0.5f;
        framePS.oitParams = glm::vec4(
            oit::depthRange(
                glm::length(cameraPosition - sceneCenter),
                cameraRadius),
            0.0f,
            0.0f,
            0.0f);
    }

    if (!hasScene && terrainCasts) {
        const auto shadowStart = std::chrono::steady_clock::now();
        renderShadowPass(command, frame);
        recordPassTiming(PassTimingShadow, elapsedMilliseconds(shadowStart));
    }

    shader::TerrainFrameVS terrainVS{};
    shader::TerrainFramePS terrainPS{};
    bool terrainVisible = false;
    if (terrain_) {
        if (!hasScene) {
            // A terrain may draw before any scene is ready; feed the fragment
            // stage the key light and ambient defaults it would otherwise get
            // from the scene frame block.
            framePS.cameraPosition = glm::vec4(cameraPosition, 0.0f);
            framePS.lightDirectionIntensity =
                glm::vec4(keyLightDirection_, keyLightIntensity_);
            framePS.lightColor = glm::vec4(keyLightColor_, 0.0f);
            framePS.skyAmbient = glm::vec4(kSkyAmbient, 0.0f);
            framePS.groundAmbient = glm::vec4(kGroundAmbient, 0.0f);
            fillShadowFramePS();
        }
        if (terrain_->visible && terrain_->vertexBuffer && terrain_->indexBuffer &&
            terrain_->indexCount > 0u) {
            computeTerrainFrameUniforms(viewProjection, framePS, terrainVS, terrainPS);
            terrainVisible = true;
        }
    }

    // The transmission pass reads back the resolved colour and keeps depth
    // testing against the opaque buffer, so both survive this pass when it runs.
    const bool hasTransmission =
        hasScene && transmissionEnabled_ && !transmissionBatches_.empty();

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture =
        msaaEnabled() ? frame.msaaColor.get() : frame.hdrColor.get();
    colorTarget.clear_color = SDL_FColor{ 0.01f, 0.015f, 0.025f, 1.0f };
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    if (msaaEnabled()) {
        // The resolve happens at EndRenderPass, after the sky and every opaque
        // or blended draw has landed in the multisample target. When the
        // transmission pass follows, the multisample content is kept so the
        // second pass can draw into it and resolve again.
        colorTarget.store_op = hasTransmission
            ? SDL_GPU_STOREOP_RESOLVE_AND_STORE
            : SDL_GPU_STOREOP_RESOLVE;
        colorTarget.resolve_texture = frame.hdrColor.get();
    } else {
        colorTarget.store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = sceneDepth;
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    // The accumulation and transmission passes read the opaque depth buffer, so
    // it has to survive this pass when either one runs.
    depthTarget.store_op = (oitEnabled_ || hasTransmission || drawSprites)
        ? SDL_GPU_STOREOP_STORE
        : SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    // The host line list is drawn whether or not a scene loaded: a gizmo over an
    // empty scene is the same call, and the scene pass is what both the library
    // presentation and every viewport record, so one upload here covers both
    // paths. frameVS only carries the camera the scene path filled in, so with
    // no scene the lines get the view-projection this frame computes.
    if (!hostLines_.empty() && frame.hostLineGeneration != hostLineGeneration_) {
        if (!uploadHostLineData(command, frame)) {
            return;
        }
    }
    if (!hasScene) {
        frameVS.viewProjection = viewProjection;
    }

    // M25-03: CPU coarse occlusion fallback reads the previous-frame HZB of this
    // slot back at an interval and keeps a cached per-group decision.
    updateCpuOcclusion(frame, viewProjection, cameraPosition);

    // M25: build the previous-frame HZB and conservatively cull opaque
    // instance-group batches before the main pass clears this slot's depth.
    recordHzbPass(command, frame, viewProjection);

    const auto sceneStart = std::chrono::steady_clock::now();
    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, &depthTarget);
    if (!renderPass) {
        return;
    }

    // The sky is a full-screen background drawn before any geometry: both the
    // opaque and the blended batches then composite on top of it. The pipeline
    // keeps depth writes disabled, so it cannot occlude anything either way.
    renderSky(command, renderPass, viewProjection, cameraPosition);

    if (vegetationReady()) {
        shader::VegetationFrameVS vegVS{};
        vegVS.viewProjection = viewProjection;
        vegVS.windParams = glm::vec4(vegetationTime_, vegetationForce_, vegetationHeight_, 0.0f);
        vegVS.breeze = glm::vec4(vegetationBreeze_, vegetationFlutter_, vegetationFlutterHz_);
        vegVS.sunDir = glm::vec4(glm::normalize(vegetationSunDir_), 0.0f);
        vegVS.sunColor = glm::vec4(vegetationSunColor_, 1.0f);
        vegVS.skyColor = glm::vec4(vegetationSkyColor_, 1.0f);
        vegVS.groundColor = glm::vec4(vegetationGroundColor_, 1.0f);
        vegVS.fogColor = glm::vec4(vegetationFogColor_, 1.0f);
        vegVS.fogParams = glm::vec4(vegetationFogDensity_, 0.0f, 0.0f, 0.0f);
        vegVS.cameraPosition = glm::vec4(cameraPosition, 1.0f);
        {
            const glm::mat4 invVP = glm::inverse(viewProjection);
            const glm::vec3 camDirRaw = glm::normalize(glm::vec3(invVP[2]));
            glm::vec3 camDir = glm::vec3(camDirRaw.x, 0.0f, camDirRaw.z);
            camDir = glm::dot(camDir, camDir) > 1e-8f
                ? glm::normalize(camDir) : glm::vec3(0.0f, 0.0f, 1.0f);
            vegVS.cameraDir = glm::vec4(camDir, camDirRaw.y);
        }
        drawVegetation(command, renderPass, vegVS);
    }

    if (hasScene) {
        bindSceneResources(command, renderPass, frame, frameVS, framePS);

        lastBatches_ = static_cast<std::uint32_t>(
            opaqueBatches_.size() + transparentBatches_.size() +
            transmissionBatches_.size());

        drawBatches(command, renderPass, frame, opaqueBatches_, BatchPipeline::Opaque);
        if (terrainVisible) {
            drawTerrainMain(command, renderPass, frame, terrainVS, terrainPS);
        }

        if (!oitEnabled_) {
            drawBatches(command, renderPass, frame, transparentBatches_, BatchPipeline::Blend);
        }

        if (config_.shadowFrustumDebug && !config_.shadowMapDebug &&
            overlayLineVertexCount_ > 0 && overlayLineBuffer_) {
            SDL_BindGPUGraphicsPipeline(renderPass, overlayLinePipeline_.get());
            SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

            SDL_GPUBufferBinding overlayBinding{};
            overlayBinding.buffer = overlayLineBuffer_.get();
            overlayBinding.offset = 0;
            SDL_BindGPUVertexBuffers(renderPass, 0, &overlayBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, overlayLineVertexCount_, 1, 0, 0);
            ++lastDrawCalls_;
        }

        // The LOD boxes use the same line pipeline and uniform layout as the
        // shadow overlay, so the debug view costs no extra shader variant.
        if (config_.lodDebug && lodOverlayVertexCount_ > 0 && frame.lodOverlayBuffer) {
            SDL_BindGPUGraphicsPipeline(renderPass, overlayLinePipeline_.get());
            SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

            SDL_GPUBufferBinding lodBinding{};
            lodBinding.buffer = frame.lodOverlayBuffer.get();
            lodBinding.offset = 0;
            SDL_BindGPUVertexBuffers(renderPass, 0, &lodBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, lodOverlayVertexCount_, 1, 0, 0);
            ++lastDrawCalls_;
        }

        // --debug-view aabb/frustum stack with the LOD and shadow overlays: all
        // three are line lists sharing the overlay pipeline and uniform.
        if (debugViewIsLines(config_.debugView) && debugOverlayVertexCount_ > 0 &&
            frame.debugOverlayBuffer) {
            SDL_BindGPUGraphicsPipeline(renderPass, overlayLinePipeline_.get());
            SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

            SDL_GPUBufferBinding debugBinding{};
            debugBinding.buffer = frame.debugOverlayBuffer.get();
            debugBinding.offset = 0;
            SDL_BindGPUVertexBuffers(renderPass, 0, &debugBinding, 1);
            SDL_DrawGPUPrimitives(renderPass, debugOverlayVertexCount_, 1, 0, 0);
            ++lastDrawCalls_;
        }
    } else if (terrainVisible) {
        drawTerrainMain(command, renderPass, frame, terrainVS, terrainPS);
    }

    // Host lines draw last and outside the scene guard: the overlay pipeline
    // turns depth test and depth write off so editor gizmos cover the scene,
    // while depth-tested host lines are occluded by scene geometry. An empty
    // list costs no state change and no draw call at all. A dangling endpoint
    // is dropped here rather than left to the topology: D3D ignores an odd
    // vertex and Vulkan says nothing about one, so the even count is what makes
    // the published "two vertices make one line" wording hold on both backends.
    const std::size_t hostLineVertices = hostLines_.size() & ~std::size_t(1u);
    if (hostLineVertices > 0 && frame.hostLineBuffer) {
        SDL_BindGPUGraphicsPipeline(renderPass,
            hostLinesDepthTested_ ? hostLineDepthPipeline_.get()
                                  : overlayLinePipeline_.get());
        SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

        SDL_GPUBufferBinding hostBinding{};
        hostBinding.buffer = frame.hostLineBuffer.get();
        hostBinding.offset = 0;
        SDL_BindGPUVertexBuffers(renderPass, 0, &hostBinding, 1);
        SDL_DrawGPUPrimitives(renderPass, static_cast<Uint32>(hostLineVertices), 1, 0, 0);
        ++lastDrawCalls_;
    }

    SDL_EndGPURenderPass(renderPass);
    recordPassTiming(PassTimingScene, elapsedMilliseconds(sceneStart));

    // M24: opaque motion vectors precede water / transparency / post; only
    // opaque geometry writes UV velocity.
    if (taaEnabled_ && !viewOverride) {
        const auto motionStart = std::chrono::steady_clock::now();
        recordMotionPass(command, frame, unjitteredViewProjection, opaqueBatches_);
        recordPassTiming(PassTimingScene, elapsedMilliseconds(motionStart));
    }

    // M27: the frozen order is opaque -> water copies -> water -> transmission
    // -> OIT -> sprites/particles -> post. Both copies and the water pass are
    // recorded only when a visible body survives culling, so the default path
    // pays zero extra pass and zero extra target.
    if (waterCopyActive_ && frame.waterColorCopy && frame.waterDepthCopy) {
        const auto waterStart = std::chrono::steady_clock::now();
        recordWaterCopies(command, frame, cameraNear, cameraFar, perspectiveCamera);
        drawWaterPass(
            command, frame, viewProjection, framePS, sceneDepth);
        recordPassTiming(PassTimingScene, elapsedMilliseconds(waterStart));
    }

    if (hasTransmission) {
        const auto transmissionStart = std::chrono::steady_clock::now();
        // The transmission pass samples the colour as it stood before any
        // transmissive surface was shaded, so the resolved HDR target is copied
        // outside every pass first; the copy is also the only read the pass
        // performs, which keeps hdrColor itself write-only.
        SDL_GPUBlitInfo blit{};
        blit.source.texture = frame.hdrColor.get();
        blit.source.mip_level = 0;
        blit.source.layer_or_depth_plane = 0;
        blit.source.x = 0;
        blit.source.y = 0;
        blit.source.w = static_cast<Uint32>(targetWidth_);
        blit.source.h = static_cast<Uint32>(targetHeight_);
        blit.destination.texture = frame.sceneColorCopy.get();
        blit.destination.mip_level = 0;
        blit.destination.layer_or_depth_plane = 0;
        blit.destination.x = 0;
        blit.destination.y = 0;
        blit.destination.w = static_cast<Uint32>(targetWidth_);
        blit.destination.h = static_cast<Uint32>(targetHeight_);
        blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
        blit.filter = SDL_GPU_FILTER_NEAREST;
        blit.flip_mode = SDL_FLIP_NONE;
        blit.cycle = false;
        SDL_BlitGPUTexture(command, &blit);

        renderTransmissionPass(command, frame, frameVS, framePS, sceneDepth);
        recordPassTiming(PassTimingTransmission, elapsedMilliseconds(transmissionStart));
    }

    if (hasScene && oitEnabled_ && !transparentBatches_.empty()) {
        oitFrameRecorded_ = true;
        const auto oitStart = std::chrono::steady_clock::now();
        renderOitPass(command, frame, frameVS, framePS, sceneDepth);
        recordPassTiming(PassTimingOit, elapsedMilliseconds(oitStart));
    }

    // M23 particles and precipitation draw into their own 1x premultiplied
    // layer after the OIT/transmission passes and are composited into the HDR
    // image by the tonemap and bloom-prefilter shaders, before the tone curve.
    // With no emitter and no precipitation this records zero draws/uploads.
    frame.particleLayerValid = false;
    if (particleLayerActive() && frame.particleColor) {
        std::string particleError;
        if (!ensureParticleResources(particleError)) {
            logError("Particle resources failed: %s", particleError.c_str());
            return;
        }
        if (!uploadParticleInstances(
                command, frame, view, viewProjection, cameraPosition)) {
            return;
        }
        frame.particleLayerValid = !particleBatches_.empty();
    }

    if (drawSprites) {
        // The camera basis is the row pair of this view, so the library frame
        // and every viewport face their own camera. The pass is recorded last:
        // sprites sit in HDR ahead of the OIT resolve and bloom / tonemap.
        shader::SpriteFrameVS spriteVS{};
        spriteVS.viewProjection = viewProjection;
        spriteVS.right = glm::vec4(
            glm::normalize(glm::vec3(view[0][0], view[1][0], view[2][0])),
            0.0f);
        spriteVS.up = glm::vec4(
            glm::normalize(glm::vec3(view[0][1], view[1][1], view[2][1])),
            0.0f);
        renderSpritePass(command, frame, spriteVS, sceneDepth);
    }

    if (frame.particleLayerValid) {
        renderParticlePass(
            command,
            frame,
            view,
            viewProjection,
            cameraPosition,
            cameraNear,
            cameraFar,
            perspectiveCamera);
    }

    // M24: latch this frame's pose / palette / morph state as the source for
    // the next frame's rigid, skinning and morph motion vectors.
    if (taaEnabled_ && !viewOverride) {
        prevSkinPaletteScratch_ = skinPaletteScratch_;
        prevMorphStateScratch_ = morphStateScratch_;
        prevPrimitiveWorlds_.resize(scene_.primitives.size());
        for (std::size_t index = 0; index < scene_.primitives.size(); ++index) {
            prevPrimitiveWorlds_[index] = scene_.primitives[index].worldTransform;
        }
        prevUnjitteredViewProjection_ = unjitteredViewProjection;
        prevJitterUv_ = jitterUv_;
        motionHistoryValid_ = true;
    }
}

bool Renderer::oitComposited(const FrameResources& frame) const
{
    return oitFrameRecorded_ && oitEnabled_ && frame.oitAccum && frame.oitWeights;
}

std::array<SDL_GPUTextureSamplerBinding, shader::kEnvironmentSamplers>
Renderer::sceneEnvironmentBindings() const
{
    std::array<SDL_GPUTextureSamplerBinding, shader::kEnvironmentSamplers> bindings{};
    bindings[0].texture = shadowMap_.get();
    bindings[0].sampler = shadowSampler_.get();
    bindings[1].texture = activeEnv_.irradianceCube.get();
    bindings[2].texture = activeEnv_.prefilteredCube.get();
    bindings[3].texture = brdfLut_.get();
    for (std::size_t index = 1; index < bindings.size(); ++index) {
        bindings[index].sampler = cubeSampler_.get();
    }
    return bindings;
}

void Renderer::bindSceneResources(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const FrameResources& frame,
    const shader::SceneFrameVS& frameVS,
    const shader::SceneFramePS& framePS)
{
    SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));
    SDL_PushGPUFragmentUniformData(command, 0, &framePS, sizeof(framePS));
    SDL_PushGPUFragmentUniformData(command, 2, &lightsPS_, sizeof(lightsPS_));

    // The Forward+ fragment stages read the four cluster buffers at storage
    // slots 0..3 (t16..t19); the legacy stages declare none, so the family
    // decides whether the binding is legal at all.
    if (forwardPlusActive_) {
        SDL_GPUBuffer* clusterBindings[shader::kClusterStorageBufferCount] = {
            frame.clusterLightsBuffer.get(),
            frame.clusterCountsBuffer.get(),
            frame.clusterIndicesBuffer.get(),
            frame.clusterParamsBuffer.get(),
        };
        SDL_BindGPUFragmentStorageBuffers(
            renderPass,
            shader::kClusterStorageFirstSlot,
            clusterBindings,
            shader::kClusterStorageBufferCount);
    }

    // The AO twins declare one more storage buffer than their non-AO twin, at
    // the first free slot of the family's storage range: legacy takes slot 0,
    // Forward+ takes the slot right after the four cluster buffers.
    if (config_.screenAo && frame.aoBuffer) {
        SDL_GPUBuffer* aoBindings[shader::kAoFragmentStorageCount] = {
            frame.aoBuffer.get(),
        };
        SDL_BindGPUFragmentStorageBuffers(
            renderPass,
            forwardPlusActive_ ? shader::kAoStorageSlotForwardPlus
                               : shader::kAoStorageSlotLegacy,
            aoBindings,
            shader::kAoFragmentStorageCount);
    }

    const auto environment = sceneEnvironmentBindings();
    SDL_BindGPUFragmentSamplers(
        renderPass, shader::kShadowTextureSlot, &environment[0], 1);
    SDL_BindGPUFragmentSamplers(
        renderPass, shader::kIblFirstTextureSlot, &environment[1], 3);

    SDL_GPUBufferBinding vertexBindings[2]{};
    vertexBindings[0].buffer = vertexBuffer_;
    vertexBindings[1].buffer = sceneInstances_.buffer.get();
    SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);

    // Vertex storage depends on the vertex variant, so drawBatches binds it per
    // batch instead of here. The instance ring buffer is also rebound there
    // when a batch draws an M25 instance group.

    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = indexBuffer_;
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
}

void Renderer::drawBatches(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const FrameResources& frame,
    const std::vector<InstanceBatch>& batches,
    BatchPipeline kind)
{
    SDL_GPUGraphicsPipeline* currentPipeline = nullptr;
    std::uint8_t boundVariant = kNoVariantBound;
    // bindSceneResources bound the persistent stream; group batches switch the
    // instance binding to this slot's ring buffer and the next static batch
    // switches it back.
    SDL_GPUBuffer* boundInstances = sceneInstances_.buffer.get();
    for (const InstanceBatch& batch : batches) {
        // M25-03 CPU coarse fallback: a group the last readback marked fully
        // occluded is skipped whole; no indirect draw is involved. The cached
        // decision is only valid while the state key that produced it holds, so
        // updateCpuOcclusion clears it on any view/scene change.
        if (occlusionCullingCpuRequested_ && hzbCpuResultsValid_ &&
            batch.hzbSlot != 0xffffffffu &&
            batch.hzbSlot < hzbCpuCulled_.size() &&
            hzbCpuCulled_[batch.hzbSlot] != 0u) {
            continue;
        }
        SDL_GPUBuffer* wanted = batch.group != 0u
            ? frame.groupInstanceBuffer.get()
            : sceneInstances_.buffer.get();
        if (!wanted) {
            continue;
        }
        if (wanted != boundInstances) {
            SDL_GPUBufferBinding vertexBindings[2]{};
            vertexBindings[0].buffer = vertexBuffer_;
            vertexBindings[1].buffer = wanted;
            SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);
            boundInstances = wanted;
        }
        const VertexVariant variant = variantFor(batch.key.skinned, batch.key.morphed);
        const MaterialBinding& binding = materialBindings_[batch.key.material];
        const shader::MaterialTier tier = opaqueTier(
            binding.tier, kind, forwardPlusActive_, config_.materialTier,
            config_.screenAo);
        SDL_GPUGraphicsPipeline* pipeline = kind == BatchPipeline::Oit
            ? pipelineForOit(batch.key.doubleSided, variant)
            : pipelineFor(kind == BatchPipeline::Blend, batch.key.doubleSided, variant, tier);
        if (pipeline != currentPipeline) {
            SDL_BindGPUGraphicsPipeline(renderPass, pipeline);
            currentPipeline = pipeline;
        }
        bindVariantStorage(renderPass, frame, variant, boundVariant);

        // The full tier binds its twelve maps here and the environment once per
        // pass, exactly as before M6-04. A narrow stage renumbers the shadow map
        // and the IBL views to sit right behind its own prefix, so it takes one
        // dense bind of prefix plus environment instead.
        if (tier == shader::MaterialTier::Full) {
            SDL_GPUTextureSamplerBinding
                textureBindings[shader::kMaterialTextureSlots]{};
            for (std::size_t slot = 0; slot < shader::kMaterialTextureSlots; ++slot) {
                textureBindings[slot].texture = binding.slots[slot].texture;
                textureBindings[slot].sampler = binding.slots[slot].sampler;
            }
            SDL_BindGPUFragmentSamplers(
                renderPass, 0, textureBindings,
                static_cast<Uint32>(shader::kMaterialTextureSlots));
        } else {
            const std::size_t materialSlots =
                shader::kMaterialTierSlots[static_cast<std::size_t>(tier)];
            SDL_GPUTextureSamplerBinding
                textureBindings[shader::kSceneFragmentSamplersFull]{};
            for (std::size_t slot = 0; slot < materialSlots; ++slot) {
                textureBindings[slot].texture = binding.slots[slot].texture;
                textureBindings[slot].sampler = binding.slots[slot].sampler;
            }
            const auto environment = sceneEnvironmentBindings();
            for (std::size_t index = 0; index < environment.size(); ++index) {
                textureBindings[materialSlots + index] = environment[index];
            }
            SDL_BindGPUFragmentSamplers(
                renderPass,
                0,
                textureBindings,
                static_cast<Uint32>(materialSlots) + shader::kEnvironmentSamplers);
        }

        const shader::SceneMaterialPS materialPS =
            makeMaterialUniform(scene_.materials[batch.key.material]);
        SDL_PushGPUFragmentUniformData(command, 1, &materialPS, sizeof(materialPS));

        if (occlusionCullingRequested_ && hzbDepthValid_ &&
            batch.hzbSlot != 0xffffffffu) {
            // M25: the compute stage wrote this batch's full or zeroed
            // indirect argument at slot * 32 B; the remaining passes keep the
            // conservative full draw (missed culling cannot hide geometry).
            SDL_DrawGPUIndexedPrimitivesIndirect(
                renderPass,
                hzbCommandBuffer_.get(),
                batch.hzbSlot * static_cast<Uint32>(sizeof(shader::HzbDrawCommand)),
                1u);
        } else {
            SDL_DrawGPUIndexedPrimitives(
                renderPass,
                batch.key.indexCount,
                batch.instanceCount,
                batch.key.firstIndex,
                0,
                batch.firstInstance);
        }
        ++lastDrawCalls_;
        lastInstances_ += batch.instanceCount;
    }
}

void Renderer::renderOitPass(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const shader::SceneFrameVS& frameVS,
    const shader::SceneFramePS& framePS,
    SDL_GPUTexture* depthTexture)
{
    SDL_GPUColorTargetInfo accumTarget{};
    accumTarget.texture =
        msaaEnabled() ? frame.msaaOitAccum.get() : frame.oitAccum.get();
    accumTarget.clear_color = SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f };
    accumTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    if (msaaEnabled()) {
        accumTarget.store_op = SDL_GPU_STOREOP_RESOLVE;
        accumTarget.resolve_texture = frame.oitAccum.get();
    } else {
        accumTarget.store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPUColorTargetInfo weightsTarget{};
    weightsTarget.texture =
        msaaEnabled() ? frame.msaaOitWeights.get() : frame.oitWeights.get();
    weightsTarget.clear_color = SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f };
    weightsTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    if (msaaEnabled()) {
        weightsTarget.store_op = SDL_GPU_STOREOP_RESOLVE;
        weightsTarget.resolve_texture = frame.oitWeights.get();
    } else {
        weightsTarget.store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPUColorTargetInfo colorTargets[2] = { accumTarget, weightsTarget };

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = depthTexture;
    depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    depthTarget.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, colorTargets, 2, &depthTarget);
    if (!renderPass) {
        return;
    }

    bindSceneResources(command, renderPass, frame, frameVS, framePS);
    drawBatches(command, renderPass, frame, transparentBatches_, BatchPipeline::Oit);
    SDL_EndGPURenderPass(renderPass);
}

void Renderer::renderSpritePass(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const shader::SpriteFrameVS& frameVS,
    SDL_GPUTexture* depthTexture)
{
    if (spriteInstances_.empty() || !frame.spriteInstanceBuffer || !spritePipeline_) {
        return;
    }

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = msaaEnabled() ? frame.msaaColor.get() : frame.hdrColor.get();
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    if (msaaEnabled()) {
        colorTarget.store_op = SDL_GPU_STOREOP_RESOLVE;
        colorTarget.resolve_texture = frame.hdrColor.get();
    } else {
        colorTarget.store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = depthTexture;
    depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    // The sprite pass reads the opaque depth it occludes against but never
    // writes it: a sprite must not hide a later source of transparency.
    depthTarget.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, &depthTarget);
    if (!renderPass) {
        return;
    }

    SDL_BindGPUGraphicsPipeline(renderPass, spritePipeline_.get());
    SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = frame.spriteInstanceBuffer.get();
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);

    SDL_GPUTextureSamplerBinding textureBinding{};
    textureBinding.texture = spriteTexture_ ? spriteTexture_.get() : defaultWhiteSrgb_.get();
    textureBinding.sampler = spriteSampler_.get();
    SDL_BindGPUFragmentSamplers(renderPass, 0, &textureBinding, 1);

    SDL_DrawGPUPrimitives(
        renderPass,
        6,
        static_cast<Uint32>(spriteInstances_.size()),
        0,
        0);
    SDL_EndGPURenderPass(renderPass);
    ++lastDrawCalls_;
}

void Renderer::renderTransmissionPass(
    SDL_GPUCommandBuffer* command,
    FrameResources& frame,
    const shader::SceneFrameVS& frameVS,
    const shader::SceneFramePS& framePS,
    SDL_GPUTexture* depthTexture)
{
    if (transmissionBatches_.empty() || !frame.sceneColorCopy || !depthTexture) {
        return;
    }

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = msaaEnabled() ? frame.msaaColor.get() : frame.hdrColor.get();
    colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
    if (msaaEnabled()) {
        // The opaque content is already resolved into hdrColor; this second
        // resolve rewrites it with the transmissive pixels replacing the ones
        // they cover.
        colorTarget.store_op = SDL_GPU_STOREOP_RESOLVE;
        colorTarget.resolve_texture = frame.hdrColor.get();
    } else {
        colorTarget.store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = depthTexture;
    depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
    // Depth writes stay on: the per-pixel front-most transmissive layer wins
    // through LESS, which is why the bucket never batches and sorts near->far.
    depthTarget.store_op =
        oitEnabled_ ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(command, &colorTarget, 1, &depthTarget);
    if (!renderPass) {
        return;
    }

    bindTransmissionResources(command, renderPass, frame, frameVS, framePS);
    drawTransmissionBatches(command, renderPass, frame, transmissionBatches_);
    SDL_EndGPURenderPass(renderPass);
}

void Renderer::bindTransmissionResources(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const FrameResources& frame,
    const shader::SceneFrameVS& frameVS,
    const shader::SceneFramePS& framePS)
{
    SDL_PushGPUVertexUniformData(command, 0, &frameVS, sizeof(frameVS));
    SDL_PushGPUFragmentUniformData(command, 0, &framePS, sizeof(framePS));
    SDL_PushGPUFragmentUniformData(command, 2, &lightsPS_, sizeof(lightsPS_));

    // Same four cluster slots as the scene pass; the transmission UBOs stay at
    // b0..b3, which is exactly why cluster params is a storage buffer.
    if (forwardPlusActive_) {
        SDL_GPUBuffer* clusterBindings[shader::kClusterStorageBufferCount] = {
            frame.clusterLightsBuffer.get(),
            frame.clusterCountsBuffer.get(),
            frame.clusterIndicesBuffer.get(),
            frame.clusterParamsBuffer.get(),
        };
        SDL_BindGPUFragmentStorageBuffers(
            renderPass,
            shader::kClusterStorageFirstSlot,
            clusterBindings,
            shader::kClusterStorageBufferCount);
    }

    // The transmission AO twin has the same storage layout as the scene one.
    if (config_.screenAo && frame.aoBuffer) {
        SDL_GPUBuffer* aoBindings[shader::kAoFragmentStorageCount] = {
            frame.aoBuffer.get(),
        };
        SDL_BindGPUFragmentStorageBuffers(
            renderPass,
            forwardPlusActive_ ? shader::kAoStorageSlotForwardPlus
                               : shader::kAoStorageSlotLegacy,
            aoBindings,
            shader::kAoFragmentStorageCount);
    }

    // sceneColor sits right below the shadow map so the five bindings upload in
    // one call: 11 = pre-transmission colour, 12 = shadow, 13..15 = IBL.
    static_assert(
        shader::kTransmissionSlotSceneColor + 1 == shader::kTransmissionSlotShadow,
        "sceneColor and shadowMap must be adjacent");
    static_assert(
        shader::kTransmissionSlotShadow + 1 == shader::kTransmissionSlotIblFirst,
        "shadowMap and the IBL block must be adjacent");
    SDL_GPUTextureSamplerBinding tailBindings[5]{};
    tailBindings[0].texture = frame.sceneColorCopy.get();
    tailBindings[0].sampler = postSampler_.get();
    tailBindings[1].texture = shadowMap_.get();
    tailBindings[1].sampler = shadowSampler_.get();
    tailBindings[2].texture = activeEnv_.irradianceCube.get();
    tailBindings[3].texture = activeEnv_.prefilteredCube.get();
    tailBindings[4].texture = brdfLut_.get();
    for (std::size_t index = 2; index < 5; ++index) {
        tailBindings[index].sampler = cubeSampler_.get();
    }
    SDL_BindGPUFragmentSamplers(
        renderPass, shader::kTransmissionSlotSceneColor, tailBindings, 5);

    SDL_GPUBufferBinding vertexBindings[2]{};
    vertexBindings[0].buffer = vertexBuffer_;
    vertexBindings[1].buffer = sceneInstances_.buffer.get();
    SDL_BindGPUVertexBuffers(renderPass, 0, vertexBindings, 2);

    SDL_GPUBufferBinding indexBinding{};
    indexBinding.buffer = indexBuffer_;
    indexBinding.offset = 0;
    SDL_BindGPUIndexBuffer(renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
}

void Renderer::drawTransmissionBatches(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const FrameResources& frame,
    const std::vector<InstanceBatch>& batches)
{
    const float aspect =
        static_cast<float>(targetWidth_) / static_cast<float>(targetHeight_);
    const glm::mat4 viewProjection =
        camera_.projectionMatrix(aspect) * camera_.viewMatrix();
    const glm::vec4 screenParams(
        static_cast<float>(targetWidth_),
        static_cast<float>(targetHeight_),
        1.0f / static_cast<float>(targetWidth_),
        1.0f / static_cast<float>(targetHeight_));

    SDL_GPUGraphicsPipeline* currentPipeline = nullptr;
    std::uint8_t boundVariant = kNoVariantBound;
    for (const InstanceBatch& batch : batches) {
        const VertexVariant variant = variantFor(batch.key.skinned, batch.key.morphed);
        SDL_GPUGraphicsPipeline* pipeline =
            pipelineForTransmission(batch.key.doubleSided, variant);
        if (pipeline != currentPipeline) {
            SDL_BindGPUGraphicsPipeline(renderPass, pipeline);
            currentPipeline = pipeline;
        }
        bindVariantStorage(renderPass, frame, variant, boundVariant);

        // Slots 0..6 match the scene pass; 7..10 carry transmission, thickness
        // and the two diffuse-transmission maps.
        const MaterialBinding& binding = materialBindings_[batch.key.material];
        SDL_GPUTextureSamplerBinding textureBindings[11]{};
        for (std::size_t slot = 0; slot < 7; ++slot) {
            textureBindings[slot].texture = binding.slots[slot].texture;
            textureBindings[slot].sampler = binding.slots[slot].sampler;
        }
        const std::pair<std::size_t, std::size_t> extensionSlots[] = {
            { shader::kTransmissionSlotTransmission, shader::kMaterialBindingTransmission },
            { shader::kTransmissionSlotThickness, shader::kMaterialBindingThickness },
            { shader::kTransmissionSlotDiffuseTransmission,
                shader::kMaterialBindingDiffuseTransmission },
            { shader::kTransmissionSlotDiffuseTransmissionColor,
                shader::kMaterialBindingDiffuseTransmissionColor },
        };
        for (const auto& [shaderSlot, materialSlot] : extensionSlots) {
            textureBindings[shaderSlot].texture = binding.slots[materialSlot].texture;
            textureBindings[shaderSlot].sampler = binding.slots[materialSlot].sampler;
        }
        SDL_BindGPUFragmentSamplers(renderPass, 0, textureBindings, 11);

        const shader::SceneMaterialPS materialPS =
            makeMaterialUniform(scene_.materials[batch.key.material]);
        SDL_PushGPUFragmentUniformData(command, 1, &materialPS, sizeof(materialPS));

        const shader::TransmissionPS transmissionPS = makeTransmissionUniform(
            scene_.materials[batch.key.material], viewProjection, screenParams);
        SDL_PushGPUFragmentUniformData(command, 3, &transmissionPS, sizeof(transmissionPS));

        SDL_DrawGPUIndexedPrimitives(
            renderPass,
            batch.key.indexCount,
            batch.instanceCount,
            batch.key.firstIndex,
            0,
            batch.firstInstance);
        ++lastDrawCalls_;
        lastInstances_ += batch.instanceCount;
    }
}

void Renderer::renderSky(
    SDL_GPUCommandBuffer* command,
    SDL_GPURenderPass* renderPass,
    const glm::mat4& viewProjection,
    const glm::vec3& cameraPosition)
{
    if (!skyCubeEnabled_ || !skyPipeline_) {
        return;
    }

    shader::SkyPSUniforms uniforms{};
    uniforms.inverseViewProjection = glm::inverse(viewProjection);
    uniforms.cameraPosition = glm::vec4(cameraPosition, 0.0f);
    uniforms.fogWeather = makeFogWeatherBlock();
    uniforms.debugParams = glm::vec4(
        static_cast<float>(debugShadingCode(config_.debugView)),
        0.0f,
        0.0f,
        0.0f);

    SDL_GPUTextureSamplerBinding binding{};
    binding.texture = activeEnv_.skyCube.get();
    binding.sampler = cubeSampler_.get();

    SDL_BindGPUGraphicsPipeline(renderPass, skyPipeline_.get());
    SDL_BindGPUFragmentSamplers(renderPass, 0, &binding, 1);
    SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUPrimitives(renderPass, 3, 1, 0, 0);
    ++lastDrawCalls_;
}

}
