#include "asset/gltf.h"

#include "asset/draco.h"
#include "asset/ktx2.h"
#include "asset/morph.h"
#include "asset/path.h"
#include "asset/skinning.h"
#include "core/log.h"

#pragma warning(push, 0)
// Must match tinygltf_impl.cpp; the header bakes the default loaders into
// TinyGLTF's constructor, and ours are installed through SetImageLoader.
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include <tiny_gltf.h>
#pragma warning(pop)

#pragma warning(push, 0)
#include <stb_image.h>
#pragma warning(pop)

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mr::asset {
namespace {

constexpr size_t kMaxModelBytes = 256ull * 1024ull * 1024ull;
constexpr size_t kMaxExternalBytes = 256ull * 1024ull * 1024ull;
constexpr uint32_t kMaxImageDimension = 8192;
constexpr size_t kMaxImages = 128;
constexpr size_t kMaxVertices = 8'000'000;
constexpr size_t kMaxIndices = 24'000'000;
constexpr size_t kMaxPrimitives = 65'536;
constexpr int kMaxNodeDepth = 64;
constexpr std::size_t kMissingMaterial = std::numeric_limits<std::size_t>::max();

std::size_t bc7LevelBytes(std::uint32_t width, std::uint32_t height)
{
    return static_cast<std::size_t>((width + 3) / 4) * ((height + 3) / 4) * 16;
}

struct FileContext
{
    std::string root;
};

struct Ktx2ImageRecord
{
    ImageData image;
    Ktx2DecodeStats stats;
    std::string error;
    // The vector is indexed by image id and resized up to the highest KTX2
    // image, so a default record does not mean the image was KTX2.
    bool attempted = false;
};

// Lives for one loadGltf call. KTX2 images are decoded on the loader thread
// inside the tinygltf callback and parked here by image index, because
// tinygltf's Image only has room for an RGBA8 payload.
struct ImageDecodeContext
{
    bool allowKtx2 = true;
    std::vector<Ktx2ImageRecord> ktx2;
    std::size_t ktx2Count = 0;
    std::size_t bc7Bytes = 0;
    std::size_t rgbaEquivalentBytes = 0;
    std::uint64_t transcodeNs = 0;
};

std::string currentDirectory()
{
    char* directory = SDL_GetCurrentDirectory();
    if (!directory) {
        return {};
    }
    std::string result(directory);
    SDL_free(directory);
    return result;
}

bool readFile(const std::string& path, size_t maxBytes, std::vector<std::uint8_t>& bytes, std::string& error)
{
    SDL_IOStream* stream = SDL_IOFromFile(path.c_str(), "rb");
    if (!stream) {
        error = "Could not open '" + path + "': " + SDL_GetError();
        return false;
    }

    const Sint64 size = SDL_GetIOSize(stream);
    if (size < 0) {
        error = "Could not query the size of '" + path + "': " + SDL_GetError();
        SDL_CloseIO(stream);
        return false;
    }
    if (static_cast<std::uint64_t>(size) > maxBytes) {
        error = "'" + path + "' is larger than the " + std::to_string(maxBytes) + " byte limit.";
        SDL_CloseIO(stream);
        return false;
    }

    bytes.resize(static_cast<size_t>(size));
    size_t total = 0;
    while (total < bytes.size()) {
        const size_t read = SDL_ReadIO(stream, bytes.data() + total, bytes.size() - total);
        if (read == 0) {
            break;
        }
        total += read;
    }
    SDL_CloseIO(stream);

    if (total != bytes.size()) {
        error = "Unexpected end of file while reading '" + path + "'.";
        return false;
    }
    return true;
}

bool fileExistsCallback(const std::string& absolutePath, void* userData)
{
    const auto* context = static_cast<const FileContext*>(userData);
    if (!isUnderRoot(absolutePath, context->root)) {
        return false;
    }

    SDL_PathInfo info;
    return SDL_GetPathInfo(absolutePath.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

std::string expandPathCallback(const std::string& path, void*)
{
    return path;
}

bool readWholeFileCallback(
    std::vector<unsigned char>* out,
    std::string* error,
    const std::string& absolutePath,
    void* userData)
{
    const auto* context = static_cast<const FileContext*>(userData);
    if (!isUnderRoot(absolutePath, context->root)) {
        if (error) {
            *error = "External asset escapes the model directory: " + absolutePath;
        }
        return false;
    }

    std::vector<std::uint8_t> bytes;
    std::string readError;
    if (!readFile(absolutePath, kMaxExternalBytes, bytes, readError)) {
        if (error) {
            *error = readError;
        }
        return false;
    }

    out->assign(bytes.begin(), bytes.end());
    return true;
}

bool writeWholeFileCallback(
    std::string* error,
    const std::string&,
    const std::vector<unsigned char>&,
    void*)
{
    if (error) {
        *error = "Writing glTF assets is not supported.";
    }
    return false;
}

bool getFileSizeCallback(
    size_t* sizeOut,
    std::string* error,
    const std::string& absolutePath,
    void* userData)
{
    const auto* context = static_cast<const FileContext*>(userData);
    if (!isUnderRoot(absolutePath, context->root)) {
        if (error) {
            *error = "External asset escapes the model directory: " + absolutePath;
        }
        return false;
    }

    SDL_PathInfo info;
    if (!SDL_GetPathInfo(absolutePath.c_str(), &info) || info.type != SDL_PATHTYPE_FILE ||
        info.size < 0) {
        if (error) {
            *error = "File not found: " + absolutePath;
        }
        return false;
    }
    *sizeOut = static_cast<size_t>(info.size);
    return true;
}

std::string percentDecode(std::string_view uri)
{
    std::string result;
    result.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size()) {
            const auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') {
                    return c - '0';
                }
                if (c >= 'a' && c <= 'f') {
                    return c - 'a' + 10;
                }
                if (c >= 'A' && c <= 'F') {
                    return c - 'A' + 10;
                }
                return -1;
            };
            const int high = hex(uri[i + 1]);
            const int low = hex(uri[i + 2]);
            if (high >= 0 && low >= 0) {
                result.push_back(static_cast<char>((high << 4) | low));
                i += 2;
                continue;
            }
        }
        result.push_back(uri[i]);
    }
    return result;
}

bool decodeUriCallback(const std::string& input, std::string* output, void*)
{
    *output = percentDecode(input);
    return true;
}

bool hasKtx2Extension(const std::string& uri)
{
    constexpr std::string_view extension = ".ktx2";
    if (uri.size() < extension.size()) {
        return false;
    }
    const std::size_t start = uri.size() - extension.size();
    for (std::size_t index = 0; index < extension.size(); ++index) {
        char character = uri[start + index];
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
        if (character != extension[index]) {
            return false;
        }
    }
    return true;
}

bool decodeImageCallback(
    tinygltf::Image* image,
    int imageIndex,
    std::string* error,
    std::string* warn,
    int,
    int,
    const unsigned char* bytes,
    int size,
    void* userData)
{
    // A corrupt KTX2 must still go through the container decoder so a
    // KHR_texture_basisu source can fall back to its core PNG; the magic alone
    // cannot identify those files.
    const bool ktx2Image = image->mimeType == "image/ktx2" || hasKtx2Extension(image->uri) ||
        (size > 0 && isKtx2(bytes, static_cast<std::size_t>(size)));
    if (ktx2Image) {
        auto* context = static_cast<ImageDecodeContext*>(userData);
        if (!context || imageIndex < 0) {
            if (error) {
                *error += "KTX2 image[" + std::to_string(imageIndex) +
                    "] has no decode context.\n";
            }
            return false;
        }

        if (static_cast<std::size_t>(imageIndex) >= context->ktx2.size()) {
            context->ktx2.resize(static_cast<std::size_t>(imageIndex) + 1u);
        }
        Ktx2ImageRecord& record = context->ktx2[static_cast<std::size_t>(imageIndex)];
        record.attempted = true;
        if (!decodeKtx2(bytes, static_cast<std::size_t>(size), context->allowKtx2,
                record.image, record.stats, record.error)) {
            // Returning false would abort the whole model; a KHR_texture_basisu
            // source must be able to fall back to the core PNG.
            if (warn) {
                *warn += "image[" + std::to_string(imageIndex) + "] '" + image->name +
                    "': " + record.error + "\n";
            }
            record.image = ImageData{};
            image->width = 0;
            image->height = 0;
            image->as_is = true;
            return true;
        }

        ++context->ktx2Count;
        context->bc7Bytes += record.stats.bc7Bytes;
        context->rgbaEquivalentBytes += record.stats.rgbaEquivalentBytes;
        context->transcodeNs += record.stats.elapsedNs;
        if (record.stats.missingMips) {
            logWarn("image[%d] '%s': KTX2 carries %u of %u mip levels; "
                    "using RGBA8 level 0 and regenerating the chain.",
                imageIndex,
                image->name.c_str(),
                record.stats.sourceLevels,
                record.stats.requiredLevels);
        }

        image->width = static_cast<int>(record.image.width);
        image->height = static_cast<int>(record.image.height);
        image->component = 4;
        image->bits = 8;
        image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
        image->as_is = true;
        return true;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    if (!stbi_info_from_memory(bytes, size, &width, &height, &channels)) {
        if (error) {
            *error += "image[" + std::to_string(imageIndex) + "] '" + image->name +
                "' is not a supported PNG/JPEG image.\n";
        }
        return false;
    }

    if (width <= 0 || height <= 0 ||
        static_cast<uint64_t>(width) > kMaxImageDimension ||
        static_cast<uint64_t>(height) > kMaxImageDimension) {
        if (error) {
            *error += "image[" + std::to_string(imageIndex) + "] '" + image->name +
                "' has unsupported dimensions " + std::to_string(width) + "x" +
                std::to_string(height) + " (limit " + std::to_string(kMaxImageDimension) + ").\n";
        }
        return false;
    }

    unsigned char* pixels = stbi_load_from_memory(bytes, size, &width, &height, &channels, 4);
    if (!pixels) {
        if (error) {
            *error += "image[" + std::to_string(imageIndex) + "] '" + image->name +
                "' could not be decoded: " + (stbi_failure_reason() ? stbi_failure_reason() : "unknown error") + ".\n";
        }
        return false;
    }

    image->width = width;
    image->height = height;
    image->component = 4;
    image->bits = 8;
    image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
    image->as_is = false;
    image->image.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
    stbi_image_free(pixels);
    return true;
}

int componentSize(int componentType)
{
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_BYTE:
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        return 1;
    case TINYGLTF_COMPONENT_TYPE_SHORT:
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        return 2;
    case TINYGLTF_COMPONENT_TYPE_INT:
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
    case TINYGLTF_COMPONENT_TYPE_FLOAT:
        return 4;
    default:
        return 0;
    }
}

int componentCount(int type)
{
    switch (type) {
    case TINYGLTF_TYPE_SCALAR:
        return 1;
    case TINYGLTF_TYPE_VEC2:
        return 2;
    case TINYGLTF_TYPE_VEC3:
        return 3;
    case TINYGLTF_TYPE_VEC4:
        return 4;
    case TINYGLTF_TYPE_MAT4:
        return 16;
    default:
        return 0;
    }
}

bool isUnsignedIntegerType(int componentType)
{
    return componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
        componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT ||
        componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT;
}

// KHR_mesh_quantization widens the component types each attribute may use. The
// core and extension tables live here so primitive validation and the morph
// delta fallback cannot drift apart.
enum class QuantizedAttribute
{
    Position,
    NormalTangent,
    TexCoord,
    Color,
    MorphPosition,
    MorphNormalTangent,
};

enum class AttributeTypeStatus
{
    Allowed,
    RequiresExtension,
    Unsupported,
};

bool coreAttributeType(QuantizedAttribute attribute, int componentType, bool normalized)
{
    if (componentType == TINYGLTF_COMPONENT_TYPE_FLOAT) {
        return !normalized;
    }
    const bool coreInteger =
        componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
        componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    return coreInteger && normalized &&
        (attribute == QuantizedAttribute::TexCoord || attribute == QuantizedAttribute::Color);
}

bool quantizedAttributeType(QuantizedAttribute attribute, int componentType, bool normalized)
{
    switch (attribute) {
    case QuantizedAttribute::Position:
    case QuantizedAttribute::TexCoord:
        return componentType == TINYGLTF_COMPONENT_TYPE_BYTE ||
            componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
            componentType == TINYGLTF_COMPONENT_TYPE_SHORT ||
            componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    case QuantizedAttribute::MorphPosition:
        return componentType == TINYGLTF_COMPONENT_TYPE_BYTE ||
            componentType == TINYGLTF_COMPONENT_TYPE_SHORT;
    case QuantizedAttribute::NormalTangent:
    case QuantizedAttribute::MorphNormalTangent:
        return normalized &&
            (componentType == TINYGLTF_COMPONENT_TYPE_BYTE ||
                componentType == TINYGLTF_COMPONENT_TYPE_SHORT);
    case QuantizedAttribute::Color:
        return false;
    }
    return false;
}

AttributeTypeStatus attributeTypeStatus(
    QuantizedAttribute attribute,
    int componentType,
    bool normalized)
{
    if (coreAttributeType(attribute, componentType, normalized)) {
        return AttributeTypeStatus::Allowed;
    }
    if (quantizedAttributeType(attribute, componentType, normalized)) {
        return AttributeTypeStatus::RequiresExtension;
    }
    return AttributeTypeStatus::Unsupported;
}

struct QuantizationContext
{
    bool required = false;
    bool declared = false;
    bool usedOnlyWarned = false;
    std::size_t primitives = 0;
    std::size_t positions = 0;
    std::size_t normals = 0;
    std::size_t tangents = 0;
    std::size_t texcoords = 0;
    std::size_t morphDeltas = 0;

    void noteUsedOnly()
    {
        if (!declared || required || usedOnlyWarned) {
            return;
        }
        usedOnlyWarned = true;
        logWarn("KHR_mesh_quantization is listed in extensionsUsed but not extensionsRequired; "
                "quantized attributes are accepted, but the spec requires the extension to be required.");
    }
};


double readRawComponent(const std::uint8_t* pointer, int componentType)
{
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_BYTE: {
        std::int8_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return static_cast<double>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        return static_cast<double>(*pointer);
    case TINYGLTF_COMPONENT_TYPE_SHORT: {
        std::int16_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return static_cast<double>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: {
        std::uint16_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return static_cast<double>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_INT: {
        std::int32_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return static_cast<double>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT: {
        std::uint32_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return static_cast<double>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_FLOAT: {
        float value = 0.0f;
        std::memcpy(&value, pointer, sizeof(value));
        return static_cast<double>(value);
    }
    default:
        return 0.0;
    }
}

uint64_t readRawUnsigned(const std::uint8_t* pointer, int componentType)
{
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        return *pointer;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: {
        std::uint16_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return value;
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT: {
        std::uint32_t value = 0;
        std::memcpy(&value, pointer, sizeof(value));
        return value;
    }
    default:
        return 0;
    }
}

double normalizeComponent(double value, int componentType)
{
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_BYTE:
        return std::max(value / 127.0, -1.0);
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        return value / 255.0;
    case TINYGLTF_COMPONENT_TYPE_SHORT:
        return std::max(value / 32767.0, -1.0);
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        return value / 65535.0;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        return value / 4294967295.0;
    default:
        return value;
    }
}

bool getBufferView(
    const tinygltf::Model& model,
    int viewIndex,
    const std::uint8_t*& data,
    size_t& size,
    std::string& error)
{
    if (viewIndex < 0 || static_cast<size_t>(viewIndex) >= model.bufferViews.size()) {
        error = "bufferView index " + std::to_string(viewIndex) + " is out of range.";
        return false;
    }

    const tinygltf::BufferView& view = model.bufferViews[static_cast<size_t>(viewIndex)];
    if (view.buffer < 0 || static_cast<size_t>(view.buffer) >= model.buffers.size()) {
        error = "bufferView[" + std::to_string(viewIndex) + "] references invalid buffer " +
            std::to_string(view.buffer) + ".";
        return false;
    }

    const std::vector<unsigned char>& buffer = model.buffers[static_cast<size_t>(view.buffer)].data;
    if (view.byteOffset > buffer.size() || view.byteLength > buffer.size() - view.byteOffset) {
        error = "bufferView[" + std::to_string(viewIndex) + "] is outside buffer " +
            std::to_string(view.buffer) + ".";
        return false;
    }

    data = buffer.data() + view.byteOffset;
    size = view.byteLength;
    return true;
}

class AccessorDecoder
{
public:
    bool initialize(const tinygltf::Model& model, int accessorIndex, std::string& error)
    {
        if (accessorIndex < 0 || static_cast<size_t>(accessorIndex) >= model.accessors.size()) {
            error = "accessor index " + std::to_string(accessorIndex) + " is out of range.";
            return false;
        }

        accessor_ = &model.accessors[static_cast<size_t>(accessorIndex)];
        components_ = componentCount(accessor_->type);
        componentSize_ = componentSize(accessor_->componentType);
        if (components_ <= 0) {
            error = "accessor[" + std::to_string(accessorIndex) + "] uses an unsupported type.";
            return false;
        }
        if (componentSize_ <= 0) {
            error = "accessor[" + std::to_string(accessorIndex) + "] uses an unsupported componentType " +
                std::to_string(accessor_->componentType) + ".";
            return false;
        }
        if (accessor_->count == 0) {
            error = "accessor[" + std::to_string(accessorIndex) + "] is empty.";
            return false;
        }

        const size_t elementSize = static_cast<size_t>(componentSize_) * static_cast<size_t>(components_);
        count_ = accessor_->count;
        byteOffset_ = accessor_->byteOffset;
        normalized_ = accessor_->normalized;

        if (accessor_->bufferView >= 0) {
            const tinygltf::BufferView& view = model.bufferViews[static_cast<size_t>(accessor_->bufferView)];
            const std::uint8_t* viewData = nullptr;
            size_t viewSize = 0;
            if (!getBufferView(model, accessor_->bufferView, viewData, viewSize, error)) {
                error = "accessor[" + std::to_string(accessorIndex) + "]: " + error;
                return false;
            }

            if (view.byteStride > 0) {
                if (view.byteStride < elementSize ||
                    view.byteStride % static_cast<size_t>(componentSize_) != 0) {
                    error = "accessor[" + std::to_string(accessorIndex) + "] has an invalid byteStride " +
                        std::to_string(view.byteStride) + ".";
                    return false;
                }
                stride_ = view.byteStride;
            } else {
                stride_ = elementSize;
            }

            if (byteOffset_ > viewSize ||
                (count_ - 1) > (viewSize - byteOffset_) / stride_ ||
                elementSize > viewSize - byteOffset_ - (count_ - 1) * stride_) {
                error = "accessor[" + std::to_string(accessorIndex) + "] reads outside bufferView[" +
                    std::to_string(accessor_->bufferView) + "].";
                return false;
            }
            data_ = viewData;
        } else {
            stride_ = elementSize;
            if (!accessor_->sparse.isSparse) {
                error = "accessor[" + std::to_string(accessorIndex) +
                    "] has no bufferView and is not sparse.";
                return false;
            }
        }

        if (accessor_->sparse.isSparse) {
            if (!readSparse(model, accessorIndex, elementSize, error)) {
                return false;
            }
        }
        return true;
    }

    bool readRaw(size_t index, double values[4]) const
    {
        if (components_ > 4) {
            return false;
        }
        return readComponents(index, values, 4);
    }

    bool readMatrix(size_t index, glm::mat4& matrix) const
    {
        if (components_ != 16 || accessor_->componentType != TINYGLTF_COMPONENT_TYPE_FLOAT) {
            return false;
        }
        std::array<double, 16> values{};
        if (!readComponents(index, values.data(), static_cast<int>(values.size()))) {
            return false;
        }
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                matrix[column][row] = static_cast<float>(values[static_cast<size_t>(column) * 4 + row]);
            }
        }
        return true;
    }

    double decode(double value) const
    {
        return normalized_ ? normalizeComponent(value, accessor_->componentType) : value;
    }

    bool readUnsignedScalar(size_t index, uint64_t& value, std::string& error) const
    {
        if (components_ != 1 || !isUnsignedIntegerType(accessor_->componentType) || normalized_) {
            error = "index accessor must be an unnormalized unsigned scalar.";
            return false;
        }

        double decoded[4] = {};
        if (!readRaw(index, decoded)) {
            error = "Index read is out of range.";
            return false;
        }
        if (decoded[0] < 0.0 || decoded[0] > static_cast<double>(std::numeric_limits<uint32_t>::max())) {
            error = "Index value is outside the 32-bit unsigned range.";
            return false;
        }
        value = static_cast<uint64_t>(decoded[0]);
        return true;
    }

    int components() const { return components_; }
    int componentType() const { return accessor_->componentType; }
    size_t count() const { return count_; }
    int type() const { return accessor_->type; }
    bool normalized() const { return normalized_; }

private:
    bool readComponents(size_t index, double* values, int capacity) const
    {
        if (index >= count_ || capacity < components_) {
            return false;
        }
        for (int component = 0; component < capacity; ++component) {
            values[component] = 0.0;
        }

        if (data_) {
            const std::uint8_t* element = data_ + byteOffset_ + index * stride_;
            for (int component = 0; component < components_; ++component) {
                values[component] = readRawComponent(
                    element + static_cast<size_t>(component) * componentSize_,
                    accessor_->componentType);
            }
        }

        const auto override = sparseValues_.find(index);
        if (override != sparseValues_.end()) {
            for (int component = 0; component < components_; ++component) {
                values[component] = override->second[static_cast<size_t>(component)];
            }
        }
        return true;
    }

    bool readSparse(
        const tinygltf::Model& model,
        int accessorIndex,
        size_t elementSize,
        std::string& error)
    {
        const tinygltf::Accessor::Sparse& sparse = accessor_->sparse;
        if (sparse.count <= 0 || static_cast<size_t>(sparse.count) > count_) {
            error = "accessor[" + std::to_string(accessorIndex) + "] has an invalid sparse count.";
            return false;
        }
        if (!isUnsignedIntegerType(sparse.indices.componentType)) {
            error = "accessor[" + std::to_string(accessorIndex) +
                "] has sparse indices with an invalid componentType.";
            return false;
        }

        const int indexSize = componentSize(sparse.indices.componentType);
        const std::uint8_t* indices = nullptr;
        size_t indicesSize = 0;
        if (!getBufferView(model, sparse.indices.bufferView, indices, indicesSize, error)) {
            error = "accessor[" + std::to_string(accessorIndex) + "] sparse indices: " + error;
            return false;
        }
        const size_t indexBytes = static_cast<size_t>(sparse.count) * static_cast<size_t>(indexSize);
        if (sparse.indices.byteOffset > indicesSize || indexBytes > indicesSize - sparse.indices.byteOffset) {
            error = "accessor[" + std::to_string(accessorIndex) + "] sparse indices are out of bounds.";
            return false;
        }

        const std::uint8_t* values = nullptr;
        size_t valuesSize = 0;
        if (!getBufferView(model, sparse.values.bufferView, values, valuesSize, error)) {
            error = "accessor[" + std::to_string(accessorIndex) + "] sparse values: " + error;
            return false;
        }
        const size_t valueBytes = static_cast<size_t>(sparse.count) * elementSize;
        if (sparse.values.byteOffset > valuesSize || valueBytes > valuesSize - sparse.values.byteOffset) {
            error = "accessor[" + std::to_string(accessorIndex) + "] sparse values are out of bounds.";
            return false;
        }

        sparseValues_.reserve(static_cast<size_t>(sparse.count));
        for (int i = 0; i < sparse.count; ++i) {
            const uint64_t target = readRawUnsigned(
                indices + sparse.indices.byteOffset + static_cast<size_t>(i) * indexSize,
                sparse.indices.componentType);
            if (target >= count_) {
                error = "accessor[" + std::to_string(accessorIndex) + "] sparse index " +
                    std::to_string(target) + " is out of range.";
                return false;
            }

            std::array<double, 16> components{};
            const std::uint8_t* value = values + sparse.values.byteOffset + static_cast<size_t>(i) * elementSize;
            for (int component = 0; component < components_; ++component) {
                components[static_cast<size_t>(component)] = readRawComponent(
                    value + static_cast<size_t>(component) * componentSize_,
                    accessor_->componentType);
            }
            sparseValues_[static_cast<size_t>(target)] = components;
        }
        return true;
    }

    const tinygltf::Accessor* accessor_ = nullptr;
    const std::uint8_t* data_ = nullptr;
    size_t byteOffset_ = 0;
    size_t stride_ = 0;
    size_t count_ = 0;
    int components_ = 0;
    int componentSize_ = 0;
    bool normalized_ = false;
    std::unordered_map<size_t, std::array<double, 16>> sparseValues_;
};

bool finiteMatrix(const glm::mat4& matrix)
{
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(matrix[column][row])) {
                return false;
            }
        }
    }
    return true;
}

bool readNodeTransform(const tinygltf::Node& node, SceneNode& result, std::string& error)
{
    if (!node.matrix.empty()) {
        if (node.matrix.size() != 16) {
            error = "node matrix must contain 16 values.";
            return false;
        }
        if (!node.translation.empty() || !node.rotation.empty() || !node.scale.empty()) {
            logWarn("glTF node uses both matrix and TRS; matrix takes precedence.");
        }
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                const double value = node.matrix[static_cast<size_t>(column) * 4 + static_cast<size_t>(row)];
                if (!std::isfinite(value)) {
                    error = "node matrix contains a non-finite value.";
                    return false;
                }
                result.localMatrix[column][row] = static_cast<float>(value);
            }
        }
        result.hasMatrix = true;
        return true;
    }

    if (node.translation.size() != 0 && node.translation.size() != 3) {
        error = "node translation must contain 3 values.";
        return false;
    }
    if (node.rotation.size() != 0 && node.rotation.size() != 4) {
        error = "node rotation must contain 4 values.";
        return false;
    }
    if (node.scale.size() != 0 && node.scale.size() != 3) {
        error = "node scale must contain 3 values.";
        return false;
    }

    result.hasMatrix = false;
    result.translation = node.translation.size() == 3
        ? glm::vec3(
              static_cast<float>(node.translation[0]),
              static_cast<float>(node.translation[1]),
              static_cast<float>(node.translation[2]))
        : glm::vec3(0.0f);
    result.scale = node.scale.size() == 3
        ? glm::vec3(
              static_cast<float>(node.scale[0]),
              static_cast<float>(node.scale[1]),
              static_cast<float>(node.scale[2]))
        : glm::vec3(1.0f);

    result.rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (node.rotation.size() == 4) {
        result.rotation = glm::quat(
            static_cast<float>(node.rotation[3]),
            static_cast<float>(node.rotation[0]),
            static_cast<float>(node.rotation[1]),
            static_cast<float>(node.rotation[2]));
        if (!std::isfinite(result.rotation.w) || !std::isfinite(result.rotation.x) ||
            !std::isfinite(result.rotation.y) || !std::isfinite(result.rotation.z) ||
            glm::dot(result.rotation, result.rotation) < 1.0e-12f) {
            error = "node rotation is invalid.";
            return false;
        }
        result.rotation = glm::normalize(result.rotation);
    }

    if (!std::isfinite(result.translation.x) || !std::isfinite(result.translation.y) ||
        !std::isfinite(result.translation.z) ||
        !std::isfinite(result.scale.x) || !std::isfinite(result.scale.y) ||
        !std::isfinite(result.scale.z)) {
        error = "node transform contains a non-finite value.";
        return false;
    }

    result.localMatrix = glm::translate(glm::mat4(1.0f), result.translation) *
        glm::mat4_cast(result.rotation) *
        glm::scale(glm::mat4(1.0f), result.scale);
    return true;
}

bool readTransformVector(
    const tinygltf::Value& transform,
    const char* key,
    const std::string& materialName,
    const char* slot,
    glm::vec2& result,
    std::string& error)
{
    if (!transform.Has(key)) {
        return true;
    }
    const tinygltf::Value& value = transform.Get(key);
    if (!value.IsArray() || value.ArrayLen() != 2 ||
        !value.Get(0).IsNumber() || !value.Get(1).IsNumber()) {
        error = "material '" + materialName + "' " + slot + " KHR_texture_transform." + key +
            " must be an array of two numbers.";
        return false;
    }
    const float x = static_cast<float>(value.Get(0).GetNumberAsDouble());
    const float y = static_cast<float>(value.Get(1).GetNumberAsDouble());
    if (!std::isfinite(x) || !std::isfinite(y)) {
        error = "material '" + materialName + "' " + slot + " KHR_texture_transform." + key +
            " contains a non-finite value.";
        return false;
    }
    result = glm::vec2(x, y);
    return true;
}

bool readTextureTransform(
    const tinygltf::ExtensionMap& extensions,
    int coreTexCoord,
    const std::string& materialName,
    const char* slot,
    TextureTransform& transform,
    int& texCoord,
    bool& hasTransform,
    std::string& error)
{
    transform = TextureTransform{};
    texCoord = coreTexCoord;
    hasTransform = false;

    const auto found = extensions.find("KHR_texture_transform");
    if (found == extensions.end()) {
        return true;
    }
    const tinygltf::Value& extension = found->second;
    if (!extension.IsObject()) {
        error = "material '" + materialName + "' " + slot +
            " KHR_texture_transform must be an object.";
        return false;
    }

    if (!readTransformVector(extension, "offset", materialName, slot, transform.offset, error) ||
        !readTransformVector(extension, "scale", materialName, slot, transform.scale, error)) {
        return false;
    }

    if (extension.Has("rotation")) {
        const tinygltf::Value& rotation = extension.Get("rotation");
        if (!rotation.IsNumber()) {
            error = "material '" + materialName + "' " + slot +
                " KHR_texture_transform.rotation must be a number.";
            return false;
        }
        transform.rotation = static_cast<float>(rotation.GetNumberAsDouble());
        if (!std::isfinite(transform.rotation)) {
            error = "material '" + materialName + "' " + slot +
                " KHR_texture_transform.rotation contains a non-finite value.";
            return false;
        }
    }

    if (extension.Has("texCoord")) {
        const tinygltf::Value& override = extension.Get("texCoord");
        if (!override.IsInt() || override.GetNumberAsInt() < 0) {
            error = "material '" + materialName + "' " + slot +
                " KHR_texture_transform.texCoord must be a non-negative integer.";
            return false;
        }
        texCoord = override.GetNumberAsInt();
    }

    hasTransform = true;
    return true;
}

bool textureRefFromInfo(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::ExtensionMap& extensions,
    int textureIndex,
    int coreTexCoord,
    const std::string& materialName,
    const char* slot,
    TextureRef& reference,
    std::string& error)
{
    reference = TextureRef{};
    if (textureIndex < 0) {
        return true;
    }

    if (static_cast<size_t>(textureIndex) >= model.textures.size()) {
        error = std::string(slot) + " references texture " + std::to_string(textureIndex) +
            " which does not exist.";
        return false;
    }

    const tinygltf::Texture& texture = model.textures[static_cast<size_t>(textureIndex)];
    const auto loaded = [&images](int index) {
        return index >= 0 && static_cast<size_t>(index) < images.size() &&
            images[static_cast<size_t>(index)].valid();
    };
    const auto reasonFor = [&imageErrors](int index) {
        if (index >= 0 && static_cast<size_t>(index) < imageErrors.size() &&
            !imageErrors[static_cast<size_t>(index)].empty()) {
            return imageErrors[static_cast<size_t>(index)];
        }
        return std::string("was not loaded");
    };

    int basisuSource = -1;
    const auto basisu = texture.extensions.find("KHR_texture_basisu");
    if (basisu != texture.extensions.end()) {
        const tinygltf::Value& extension = basisu->second;
        if (!extension.IsObject() || !extension.Has("source")) {
            error = std::string(slot) + " texture " + std::to_string(textureIndex) +
                " KHR_texture_basisu must be an object with a source.";
            return false;
        }
        const tinygltf::Value& source = extension.Get("source");
        if (!source.IsInt() || source.GetNumberAsInt() < 0 ||
            static_cast<size_t>(source.GetNumberAsInt()) >= model.images.size()) {
            error = std::string(slot) + " texture " + std::to_string(textureIndex) +
                " KHR_texture_basisu.source does not name an image.";
            return false;
        }
        basisuSource = source.GetNumberAsInt();
    }

    int chosenSource = -1;
    if (basisuSource >= 0) {
        if (loaded(basisuSource)) {
            chosenSource = basisuSource;
        } else if (loaded(texture.source)) {
            logWarn("%s texture %d: KHR_texture_basisu image %d %s; using core image %d.",
                slot,
                textureIndex,
                basisuSource,
                reasonFor(basisuSource).c_str(),
                texture.source);
            chosenSource = texture.source;
        } else {
            error = std::string(slot) + " texture " + std::to_string(textureIndex) +
                " has no decoded image: KHR_texture_basisu image " +
                std::to_string(basisuSource) + " " + reasonFor(basisuSource);
            if (texture.source >= 0) {
                error += "; core image " + std::to_string(texture.source) + " " +
                    reasonFor(texture.source);
            }
            if (!error.empty() && error.back() != '.') {
                error += '.';
            }
            return false;
        }
    } else {
        if (texture.source < 0 ||
            static_cast<size_t>(texture.source) >= model.images.size()) {
            error = std::string(slot) + " texture " + std::to_string(textureIndex) +
                " has no valid image source.";
            return false;
        }
        if (!loaded(texture.source)) {
            error = std::string(slot) + " image " + std::to_string(texture.source) +
                " ('" +
                (model.images[static_cast<size_t>(texture.source)].name.empty()
                        ? model.images[static_cast<size_t>(texture.source)].uri
                        : model.images[static_cast<size_t>(texture.source)].name) +
                "') " + reasonFor(texture.source);
            if (error.back() != '.') {
                error += '.';
            }
            return false;
        }
        chosenSource = texture.source;
    }

    if (texture.sampler >= 0 && static_cast<size_t>(texture.sampler) >= model.samplers.size()) {
        error = std::string(slot) + " references sampler " + std::to_string(texture.sampler) +
            " which does not exist.";
        return false;
    }

    int effectiveTexCoord = coreTexCoord;
    if (!readTextureTransform(extensions, coreTexCoord, materialName, slot,
            reference.transform, effectiveTexCoord, reference.hasTransform, error)) {
        return false;
    }

    if (effectiveTexCoord != 0) {
        logWarn("%s uses TEXCOORD_%d; M1 only supports TEXCOORD_0 and will use it instead.",
            slot,
            effectiveTexCoord);
    }

    reference.image = chosenSource;
    reference.sampler = texture.sampler;
    reference.texCoord = 0;
    return true;
}

// Material extensions carry textureInfo objects as raw JSON values, so the
// core typed path above cannot be used directly. Only KHR_texture_transform is
// forwarded; other textureInfo extensions are irrelevant to these slots.
bool textureRefFromExtensionValue(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Value& info,
    const std::string& materialName,
    const char* slot,
    TextureRef& reference,
    std::string& error)
{
    reference = TextureRef{};
    if (!info.IsObject()) {
        error = "material '" + materialName + "' " + slot + " must be a textureInfo object.";
        return false;
    }
    if (!info.Has("index")) {
        error = "material '" + materialName + "' " + slot + " is missing its texture index.";
        return false;
    }

    const tinygltf::Value& index = info.Get("index");
    if (!index.IsInt() || index.GetNumberAsInt() < 0) {
        error = "material '" + materialName + "' " + slot +
            ".index must be a non-negative integer.";
        return false;
    }

    int texCoord = 0;
    if (info.Has("texCoord")) {
        const tinygltf::Value& value = info.Get("texCoord");
        if (!value.IsInt() || value.GetNumberAsInt() < 0) {
            error = "material '" + materialName + "' " + slot +
                ".texCoord must be a non-negative integer.";
            return false;
        }
        texCoord = value.GetNumberAsInt();
    }

    tinygltf::ExtensionMap transformExtensions;
    if (info.Has("extensions")) {
        const tinygltf::Value& extensions = info.Get("extensions");
        if (!extensions.IsObject()) {
            error = "material '" + materialName + "' " + slot +
                ".extensions must be an object.";
            return false;
        }
        const tinygltf::Value::Object object =
            extensions.Get<tinygltf::Value::Object>();
        const auto found = object.find("KHR_texture_transform");
        if (found != object.end()) {
            transformExtensions.emplace(found->first, found->second);
        }
    }

    return textureRefFromInfo(model, images, imageErrors, transformExtensions,
        index.GetNumberAsInt(), texCoord, materialName, slot, reference, error);
}

bool readEmissiveStrength(
    const tinygltf::Material& source,
    float& strength,
    std::string& error)
{
    strength = 1.0f;
    const auto found = source.extensions.find("KHR_materials_emissive_strength");
    if (found == source.extensions.end()) {
        return true;
    }
    const tinygltf::Value& extension = found->second;
    if (!extension.IsObject()) {
        error = "material '" + source.name +
            "' KHR_materials_emissive_strength must be an object.";
        return false;
    }
    if (!extension.Has("emissiveStrength")) {
        return true;
    }
    const tinygltf::Value& value = extension.Get("emissiveStrength");
    if (!value.IsNumber()) {
        error = "material '" + source.name +
            "' KHR_materials_emissive_strength.emissiveStrength must be a number.";
        return false;
    }
    const float parsed = static_cast<float>(value.GetNumberAsDouble());
    if (!std::isfinite(parsed) || parsed < 0.0f) {
        error = "material '" + source.name +
            "' KHR_materials_emissive_strength.emissiveStrength must be finite and non-negative.";
        return false;
    }
    strength = parsed;
    return true;
}

bool readUnlit(const tinygltf::Material& source, Material& material, std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_unlit");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_unlit must be an object.";
        return false;
    }
    material.unlit = true;
    return true;
}

bool readIor(const tinygltf::Material& source, Material& material, std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_ior");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_ior must be an object.";
        return false;
    }
    material.hasIor = true;
    if (!found->second.Has("ior")) {
        return true;
    }

    const tinygltf::Value& value = found->second.Get("ior");
    if (!value.IsNumber()) {
        error = "material '" + source.name + "' KHR_materials_ior.ior must be a number.";
        return false;
    }
    const float parsed = static_cast<float>(value.GetNumberAsDouble());
    // Zero selects the legacy specular-glossiness compatibility mode; every
    // other valid IOR is at least air.
    if (!std::isfinite(parsed) || (parsed != 0.0f && parsed < 1.0f)) {
        error = "material '" + source.name +
            "' KHR_materials_ior.ior must be finite and either 0 or at least 1.";
        return false;
    }
    material.ior = parsed;
    return true;
}

bool readSpecular(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_specular");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_specular must be an object.";
        return false;
    }
    material.hasSpecular = true;
    const tinygltf::Value& extension = found->second;

    if (extension.Has("specularFactor")) {
        const tinygltf::Value& value = extension.Get("specularFactor");
        if (!value.IsNumber()) {
            error = "material '" + source.name +
                "' KHR_materials_specular.specularFactor must be a number.";
            return false;
        }
        const float parsed = static_cast<float>(value.GetNumberAsDouble());
        if (!std::isfinite(parsed) || parsed < 0.0f || parsed > 1.0f) {
            error = "material '" + source.name +
                "' KHR_materials_specular.specularFactor must be finite and in [0, 1].";
            return false;
        }
        material.specularFactor = parsed;
    }

    if (extension.Has("specularColorFactor")) {
        const tinygltf::Value& value = extension.Get("specularColorFactor");
        if (!value.IsArray() || value.ArrayLen() != 3) {
            error = "material '" + source.name +
                "' KHR_materials_specular.specularColorFactor must be an array of three numbers.";
            return false;
        }
        glm::vec3 color(1.0f);
        for (std::size_t index = 0; index < 3; ++index) {
            const tinygltf::Value& component = value.Get(static_cast<int>(index));
            if (!component.IsNumber()) {
                error = "material '" + source.name +
                    "' KHR_materials_specular.specularColorFactor must be an array of three numbers.";
                return false;
            }
            const float parsed = static_cast<float>(component.GetNumberAsDouble());
            if (!std::isfinite(parsed) || parsed < 0.0f) {
                error = "material '" + source.name +
                    "' KHR_materials_specular.specularColorFactor must be finite and non-negative.";
                return false;
            }
            color[static_cast<glm::length_t>(index)] = parsed;
        }
        material.specularColorFactor = color;
    }

    if (extension.Has("specularTexture")) {
        if (!textureRefFromExtensionValue(model, images, imageErrors,
                extension.Get("specularTexture"), source.name, "specularTexture",
                material.specularTexture, error)) {
            return false;
        }
    }
    if (extension.Has("specularColorTexture")) {
        if (!textureRefFromExtensionValue(model, images, imageErrors,
                extension.Get("specularColorTexture"), source.name, "specularColorTexture",
                material.specularColorTexture, error)) {
            return false;
        }
    }
    return true;
}

// The layered-material extensions carry raw JSON values, so their scalar and
// color fields need the same validation the core typed path gives for free.
// `predicate` completes the error sentence with the range the specification
// defines, keeping each field's wording specific without a variant per range.
bool readOptionalExtensionNumber(
    const tinygltf::Value& extension,
    const std::string& materialName,
    const char* extensionName,
    const char* field,
    const char* predicate,
    float minimum,
    float maximum,
    float& result,
    std::string& error)
{
    if (!extension.Has(field)) {
        return true;
    }
    const tinygltf::Value& value = extension.Get(field);
    if (!value.IsNumber()) {
        error = "material '" + materialName + "' " + extensionName + "." + field +
            " must be a number.";
        return false;
    }
    const float parsed = static_cast<float>(value.GetNumberAsDouble());
    if (!std::isfinite(parsed) || parsed < minimum || parsed > maximum) {
        error = "material '" + materialName + "' " + extensionName + "." + field +
            " must be " + predicate + ".";
        return false;
    }
    result = parsed;
    return true;
}

bool readOptionalExtensionColor(
    const tinygltf::Value& extension,
    const std::string& materialName,
    const char* extensionName,
    const char* field,
    glm::vec3& result,
    std::string& error)
{
    if (!extension.Has(field)) {
        return true;
    }
    const tinygltf::Value& value = extension.Get(field);
    if (!value.IsArray() || value.ArrayLen() != 3) {
        error = "material '" + materialName + "' " + extensionName + "." + field +
            " must be an array of three numbers.";
        return false;
    }
    glm::vec3 color(0.0f);
    for (std::size_t index = 0; index < 3; ++index) {
        const tinygltf::Value& component = value.Get(static_cast<int>(index));
        if (!component.IsNumber()) {
            error = "material '" + materialName + "' " + extensionName + "." + field +
                " must be an array of three numbers.";
            return false;
        }
        const float parsed = static_cast<float>(component.GetNumberAsDouble());
        if (!std::isfinite(parsed) || parsed < 0.0f) {
            error = "material '" + materialName + "' " + extensionName + "." + field +
                " must be finite and non-negative.";
            return false;
        }
        color[static_cast<glm::length_t>(index)] = parsed;
    }
    result = color;
    return true;
}

bool readExtensionTexture(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Value& extension,
    const char* field,
    const std::string& materialName,
    TextureRef& reference,
    std::string& error)
{
    if (!extension.Has(field)) {
        return true;
    }
    return textureRefFromExtensionValue(
        model, images, imageErrors, extension.Get(field), materialName, field, reference, error);
}

bool readClearcoat(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_clearcoat");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_clearcoat must be an object.";
        return false;
    }
    material.hasClearcoat = true;
    const tinygltf::Value& extension = found->second;

    if (!readOptionalExtensionNumber(extension, source.name, "KHR_materials_clearcoat",
            "clearcoatFactor", "finite and in [0, 1]", 0.0f, 1.0f,
            material.clearcoatFactor, error) ||
        !readOptionalExtensionNumber(extension, source.name, "KHR_materials_clearcoat",
            "clearcoatRoughnessFactor", "finite and in [0, 1]", 0.0f, 1.0f,
            material.clearcoatRoughnessFactor, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "clearcoatTexture",
            source.name, material.clearcoatTexture, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "clearcoatRoughnessTexture",
            source.name, material.clearcoatRoughnessTexture, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "clearcoatNormalTexture",
            source.name, material.clearcoatNormalTexture, error)) {
        return false;
    }

    if (extension.Has("clearcoatNormalTexture")) {
        const tinygltf::Value& info = extension.Get("clearcoatNormalTexture");
        if (info.Has("scale")) {
            const tinygltf::Value& scale = info.Get("scale");
            if (!scale.IsNumber()) {
                error = "material '" + source.name +
                    "' KHR_materials_clearcoat.clearcoatNormalTexture.scale must be a number.";
                return false;
            }
            const float parsed = static_cast<float>(scale.GetNumberAsDouble());
            if (!std::isfinite(parsed)) {
                error = "material '" + source.name +
                    "' KHR_materials_clearcoat.clearcoatNormalTexture.scale must be finite.";
                return false;
            }
            material.clearcoatNormalScale = parsed;
        }
    }
    if (material.clearcoatRoughnessTexture) {
        logWarn("material '%s' KHR_materials_clearcoat.clearcoatRoughnessTexture is parsed but "
                "not bound; clearcoatRoughnessFactor alone controls the coat roughness.",
            source.name.c_str());
    }
    return true;
}

bool readSheen(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_sheen");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_sheen must be an object.";
        return false;
    }
    material.hasSheen = true;
    const tinygltf::Value& extension = found->second;

    if (!readOptionalExtensionColor(extension, source.name, "KHR_materials_sheen",
            "sheenColorFactor", material.sheenColorFactor, error) ||
        !readOptionalExtensionNumber(extension, source.name, "KHR_materials_sheen",
            "sheenRoughnessFactor", "finite and in [0, 1]", 0.0f, 1.0f,
            material.sheenRoughnessFactor, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "sheenColorTexture",
            source.name, material.sheenColorTexture, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "sheenRoughnessTexture",
            source.name, material.sheenRoughnessTexture, error)) {
        return false;
    }
    if (material.sheenRoughnessTexture) {
        logWarn("material '%s' KHR_materials_sheen.sheenRoughnessTexture is parsed but "
                "not bound; sheenRoughnessFactor alone controls the sheen roughness.",
            source.name.c_str());
    }
    return true;
}

bool readAnisotropy(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_anisotropy");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_anisotropy must be an object.";
        return false;
    }
    material.hasAnisotropy = true;
    const tinygltf::Value& extension = found->second;
    constexpr float kUnbounded = std::numeric_limits<float>::max();

    if (!readOptionalExtensionNumber(extension, source.name, "KHR_materials_anisotropy",
            "anisotropyStrength", "finite and in [0, 1]", 0.0f, 1.0f,
            material.anisotropyStrength, error) ||
        !readOptionalExtensionNumber(extension, source.name, "KHR_materials_anisotropy",
            "anisotropyRotation", "finite", -kUnbounded, kUnbounded,
            material.anisotropyRotation, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "anisotropyTexture",
            source.name, material.anisotropyTexture, error)) {
        return false;
    }
    return true;
}

bool readIridescence(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_iridescence");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_iridescence must be an object.";
        return false;
    }
    material.hasIridescence = true;
    const tinygltf::Value& extension = found->second;
    constexpr float kUnbounded = std::numeric_limits<float>::max();

    if (!readOptionalExtensionNumber(extension, source.name, "KHR_materials_iridescence",
            "iridescenceFactor", "finite and in [0, 1]", 0.0f, 1.0f,
            material.iridescenceFactor, error) ||
        !readOptionalExtensionNumber(extension, source.name, "KHR_materials_iridescence",
            "iridescenceIor", "finite and at least 1", 1.0f, kUnbounded,
            material.iridescenceIor, error) ||
        !readOptionalExtensionNumber(extension, source.name, "KHR_materials_iridescence",
            "iridescenceThicknessMinimum", "finite and non-negative", 0.0f, kUnbounded,
            material.iridescenceThicknessMinimum, error) ||
        !readOptionalExtensionNumber(extension, source.name, "KHR_materials_iridescence",
            "iridescenceThicknessMaximum", "finite and non-negative", 0.0f, kUnbounded,
            material.iridescenceThicknessMaximum, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "iridescenceTexture",
            source.name, material.iridescenceTexture, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "iridescenceThicknessTexture",
            source.name, material.iridescenceThicknessTexture, error)) {
        return false;
    }
    if (material.iridescenceTexture) {
        logWarn("material '%s' KHR_materials_iridescence.iridescenceTexture is parsed but "
                "not bound; iridescenceFactor alone controls the film strength.",
            source.name.c_str());
    }
    return true;
}

bool readTransmission(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_transmission");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_transmission must be an object.";
        return false;
    }
    material.hasTransmission = true;
    const tinygltf::Value& extension = found->second;

    if (!readOptionalExtensionNumber(extension, source.name, "KHR_materials_transmission",
            "transmissionFactor", "finite and in [0, 1]", 0.0f, 1.0f,
            material.transmissionFactor, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "transmissionTexture",
            source.name, material.transmissionTexture, error)) {
        return false;
    }
    return true;
}

bool readVolume(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_volume");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_volume must be an object.";
        return false;
    }
    material.hasVolume = true;
    const tinygltf::Value& extension = found->second;
    constexpr float kUnbounded = std::numeric_limits<float>::max();

    if (!readOptionalExtensionNumber(extension, source.name, "KHR_materials_volume",
            "thicknessFactor", "finite and non-negative", 0.0f, kUnbounded,
            material.thicknessFactor, error) ||
        !readExtensionTexture(model, images, imageErrors, extension, "thicknessTexture",
            source.name, material.thicknessTexture, error)) {
        return false;
    }

    // attenuationDistance is strictly positive; the texture-absent default is
    // infinity (no attenuation), which no JSON number expresses.
    if (extension.Has("attenuationDistance")) {
        const tinygltf::Value& value = extension.Get("attenuationDistance");
        if (!value.IsNumber()) {
            error = "material '" + source.name +
                "' KHR_materials_volume.attenuationDistance must be a number.";
            return false;
        }
        const float parsed = static_cast<float>(value.GetNumberAsDouble());
        if (!std::isfinite(parsed) || parsed <= 0.0f) {
            error = "material '" + source.name +
                "' KHR_materials_volume.attenuationDistance must be finite and greater than 0.";
            return false;
        }
        material.attenuationDistance = parsed;
    }

    glm::vec3 color = material.attenuationColor;
    if (!readOptionalExtensionColor(extension, source.name, "KHR_materials_volume",
            "attenuationColor", color, error)) {
        return false;
    }
    if (color.r > 1.0f || color.g > 1.0f || color.b > 1.0f) {
        error = "material '" + source.name +
            "' KHR_materials_volume.attenuationColor must be finite and in [0, 1].";
        return false;
    }
    material.attenuationColor = color;
    return true;
}

bool readDiffuseTransmission(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_diffuse_transmission");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name +
            "' KHR_materials_diffuse_transmission must be an object.";
        return false;
    }
    material.hasDiffuseTransmission = true;
    const tinygltf::Value& extension = found->second;

    glm::vec3 color = material.diffuseTransmissionColorFactor;
    if (!readOptionalExtensionNumber(extension, source.name,
            "KHR_materials_diffuse_transmission", "diffuseTransmissionFactor",
            "finite and in [0, 1]", 0.0f, 1.0f, material.diffuseTransmissionFactor, error) ||
        !readOptionalExtensionColor(extension, source.name,
            "KHR_materials_diffuse_transmission", "diffuseTransmissionColorFactor", color,
            error) ||
        !readExtensionTexture(model, images, imageErrors, extension,
            "diffuseTransmissionTexture", source.name, material.diffuseTransmissionTexture,
            error) ||
        !readExtensionTexture(model, images, imageErrors, extension,
            "diffuseTransmissionColorTexture", source.name,
            material.diffuseTransmissionColorTexture, error)) {
        return false;
    }
    if (color.r > 1.0f || color.g > 1.0f || color.b > 1.0f) {
        error = "material '" + source.name + "' KHR_materials_diffuse_transmission." +
            std::string("diffuseTransmissionColorFactor must be finite and in [0, 1].");
        return false;
    }
    material.diffuseTransmissionColorFactor = color;
    return true;
}

bool readDispersion(
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    const auto found = source.extensions.find("KHR_materials_dispersion");
    if (found == source.extensions.end()) {
        return true;
    }
    if (!found->second.IsObject()) {
        error = "material '" + source.name + "' KHR_materials_dispersion must be an object.";
        return false;
    }
    material.hasDispersion = true;
    // The schema only sets a minimum; [0, 1] is the physically realistic range
    // the specification recommends, not a limit to clamp to.
    constexpr float kUnbounded = std::numeric_limits<float>::max();
    if (!readOptionalExtensionNumber(found->second, source.name, "KHR_materials_dispersion",
            "dispersion", "finite and non-negative", 0.0f, kUnbounded, material.dispersion,
            error)) {
        return false;
    }
    return true;
}

bool convertMaterial(
    const tinygltf::Model& model,
    const std::vector<ImageData>& images,
    const std::vector<std::string>& imageErrors,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    if (source.pbrMetallicRoughness.baseColorFactor.size() != 4 ||
        source.emissiveFactor.size() != 3) {
        error = "material '" + source.name + "' has malformed factors.";
        return false;
    }
    material.name = source.name;

    material.baseColorFactor = glm::vec4(
        static_cast<float>(source.pbrMetallicRoughness.baseColorFactor[0]),
        static_cast<float>(source.pbrMetallicRoughness.baseColorFactor[1]),
        static_cast<float>(source.pbrMetallicRoughness.baseColorFactor[2]),
        static_cast<float>(source.pbrMetallicRoughness.baseColorFactor[3]));
    const glm::vec3 emissiveFactor(
        static_cast<float>(source.emissiveFactor[0]),
        static_cast<float>(source.emissiveFactor[1]),
        static_cast<float>(source.emissiveFactor[2]));
    if (!readEmissiveStrength(source, material.emissiveStrength, error)) {
        return false;
    }
    material.emissiveFactor = emissiveFactor * material.emissiveStrength;
    if (!std::isfinite(material.emissiveFactor.x) ||
        !std::isfinite(material.emissiveFactor.y) ||
        !std::isfinite(material.emissiveFactor.z)) {
        error = "material '" + source.name +
            "' emissive factor overflows after applying emissiveStrength.";
        return false;
    }
    material.metallicFactor = static_cast<float>(source.pbrMetallicRoughness.metallicFactor);
    material.roughnessFactor = static_cast<float>(source.pbrMetallicRoughness.roughnessFactor);
    material.alphaCutoff = static_cast<float>(source.alphaCutoff);
    material.normalScale = static_cast<float>(source.normalTexture.scale);
    material.occlusionStrength = static_cast<float>(source.occlusionTexture.strength);
    material.doubleSided = source.doubleSided;

    if (source.alphaMode == "MASK") {
        material.alphaMode = AlphaMode::Mask;
    } else if (source.alphaMode == "BLEND") {
        material.alphaMode = AlphaMode::Blend;
    } else if (source.alphaMode != "OPAQUE") {
        logWarn("material '%s' uses unknown alphaMode '%s'; treating it as OPAQUE.",
            source.name.c_str(),
            source.alphaMode.c_str());
        material.alphaMode = AlphaMode::Opaque;
    }

    if (!readUnlit(source, material, error) ||
        !readIor(source, material, error) ||
        !readSpecular(model, images, imageErrors, source, material, error) ||
        !readClearcoat(model, images, imageErrors, source, material, error) ||
        !readSheen(model, images, imageErrors, source, material, error) ||
        !readAnisotropy(model, images, imageErrors, source, material, error) ||
        !readIridescence(model, images, imageErrors, source, material, error) ||
        !readTransmission(model, images, imageErrors, source, material, error) ||
        !readVolume(model, images, imageErrors, source, material, error) ||
        !readDiffuseTransmission(model, images, imageErrors, source, material, error) ||
        !readDispersion(source, material, error)) {
        return false;
    }
    if (material.unlit &&
        (material.hasIor || material.hasSpecular || material.hasTransmission ||
            material.hasDiffuseTransmission)) {
        logWarn("material '%s' combines KHR_materials_unlit with IOR/specular/transmission; "
                "unlit takes precedence.",
            source.name.c_str());
    }
    if (material.hasVolume && !material.hasTransmission) {
        logWarn("material '%s' declares KHR_materials_volume without "
                "KHR_materials_transmission; volume is ignored.",
            source.name.c_str());
    }
    if (material.alphaMode == AlphaMode::Blend && material.hasTransmission) {
        logWarn("material '%s' combines KHR_materials_transmission with BLEND; the OIT path "
                "handles it and transmission is ignored.",
            source.name.c_str());
    }
    if (material.hasTransmission && material.transmissionFactor > 0.0f &&
        (material.hasClearcoat || material.hasSheen || material.hasAnisotropy ||
            material.hasIridescence)) {
        logWarn("material '%s' combines KHR_materials_transmission with layered extensions; "
                "clearcoat/sheen/anisotropy/iridescence are not shaded in the transmission pass.",
            source.name.c_str());
    }
    // The specification says transmission overrides diffuse transmission
    // whenever it is used; this importer reads "used" as an effective factor so
    // a zero-factor transmission extension does not suppress a diffuse layer.
    const bool transmissionEffective =
        material.hasTransmission && material.transmissionFactor > 0.0f;
    if (transmissionEffective && material.hasDiffuseTransmission) {
        logWarn("material '%s' combines KHR_materials_transmission with "
                "KHR_materials_diffuse_transmission; specular transmission takes precedence "
                "and the diffuse layer is ignored.",
            source.name.c_str());
    }
    if (material.hasDiffuseTransmission && material.alphaMode == AlphaMode::Blend) {
        logWarn("material '%s' combines KHR_materials_diffuse_transmission with BLEND; "
                "the OIT path handles it and diffuse transmission is ignored.",
            source.name.c_str());
    }
    if (material.hasDispersion && (!transmissionEffective || !material.hasVolume)) {
        logWarn("material '%s' declares KHR_materials_dispersion without an effective "
                "KHR_materials_transmission and KHR_materials_volume; dispersion is ignored.",
            source.name.c_str());
    }
    if (material.hasDispersion &&
        (material.unlit || material.alphaMode == AlphaMode::Blend)) {
        logWarn("material '%s' combines KHR_materials_dispersion with unlit/BLEND; "
                "dispersion is ignored.",
            source.name.c_str());
    }

    const auto& pbr = source.pbrMetallicRoughness;
    if (!textureRefFromInfo(model, images, imageErrors, pbr.baseColorTexture.extensions,
            pbr.baseColorTexture.index, pbr.baseColorTexture.texCoord,
            source.name, "baseColorTexture", material.baseColorTexture, error) ||
        !textureRefFromInfo(model, images, imageErrors, pbr.metallicRoughnessTexture.extensions,
            pbr.metallicRoughnessTexture.index, pbr.metallicRoughnessTexture.texCoord,
            source.name, "metallicRoughnessTexture", material.metallicRoughnessTexture, error) ||
        !textureRefFromInfo(model, images, imageErrors, source.normalTexture.extensions,
            source.normalTexture.index, source.normalTexture.texCoord,
            source.name, "normalTexture", material.normalTexture, error) ||
        !textureRefFromInfo(model, images, imageErrors, source.occlusionTexture.extensions,
            source.occlusionTexture.index, source.occlusionTexture.texCoord,
            source.name, "occlusionTexture", material.occlusionTexture, error) ||
        !textureRefFromInfo(model, images, imageErrors, source.emissiveTexture.extensions,
            source.emissiveTexture.index, source.emissiveTexture.texCoord,
            source.name, "emissiveTexture", material.emissiveTexture, error)) {
        return false;
    }

    if (material.normalTexture.hasTransform) {
        const glm::mat2 matrix = textureTransformMatrix(material.normalTexture.transform);
        if (std::abs(glm::determinant(matrix)) < 1.0e-8f) {
            logWarn("material '%s' normalTexture has a zero-area KHR_texture_transform; "
                    "tangent frames fall back to the untransformed basis.",
                source.name.c_str());
        }
    }
    return true;
}

bool supportedRequiredExtension(const std::string& extension)
{
    return extension == "KHR_lights_punctual" ||
        extension == "KHR_texture_transform" ||
        extension == "KHR_materials_emissive_strength" ||
        extension == "KHR_materials_unlit" ||
        extension == "KHR_materials_ior" ||
        extension == "KHR_materials_specular" ||
        extension == "KHR_materials_clearcoat" ||
        extension == "KHR_materials_sheen" ||
        extension == "KHR_materials_anisotropy" ||
        extension == "KHR_materials_iridescence" ||
        extension == "KHR_materials_transmission" ||
        extension == "KHR_materials_volume" ||
        extension == "KHR_materials_diffuse_transmission" ||
        extension == "KHR_materials_dispersion" ||
        extension == "KHR_texture_basisu" ||
        extension == "KHR_draco_mesh_compression" ||
        extension == "KHR_mesh_quantization" ||
        extension == "KHR_materials_variants" ||
        extension == "MSFT_lod";
}

std::string extensionHint(const std::string& extension)
{
    if (extension == "KHR_texture_basisu") {
        return " KTX2/BasisU needs a BC7-capable KTX2 image; re-export the texture or "
               "run with --no-ktx2 for the RGBA8 path.";
    }
    if (extension == "EXT_texture_webp") {
        return " WebP images are not supported; export PNG/JPEG or KTX2/BasisU images.";
    }
    if (extension == "EXT_meshopt_compression") {
        return " meshopt-compressed buffers are not supported; export uncompressed buffers.";
    }
    return {};
}

// KHR_materials_variants is import-time only: the root name table and every
// primitive mapping are validated once, then the selected variant rewrites the
// effective material index before traversal. Nothing renders differently unless
// a variant was requested.
struct VariantContext
{
    std::vector<std::string> names;
    std::size_t mappings = 0;
    std::size_t remappedPrimitives = 0;
    int selected = -1;
};

bool parseVariantNames(const tinygltf::Model& model, VariantContext& variants, std::string& error)
{
    const auto extension = model.extensions.find("KHR_materials_variants");
    if (extension == model.extensions.end()) {
        return true;
    }

    const tinygltf::Value& root = extension->second;
    if (!root.IsObject() || !root.Has("variants") || !root.Get("variants").IsArray()) {
        error = "KHR_materials_variants must be an object with a 'variants' array.";
        return false;
    }
    const tinygltf::Value& list = root.Get("variants");
    if (list.ArrayLen() == 0) {
        error = "KHR_materials_variants declares an empty 'variants' array.";
        return false;
    }

    for (std::size_t i = 0; i < list.ArrayLen(); ++i) {
        const tinygltf::Value& entry = list.Get(i);
        const std::string at = "KHR_materials_variants variants[" + std::to_string(i) + "] ";
        if (!entry.IsObject() || !entry.Has("name") || !entry.Get("name").IsString()) {
            error = at + "must be an object with a string 'name'.";
            return false;
        }
        std::string name = entry.Get("name").Get<std::string>();
        if (name.empty()) {
            error = at + "has an empty name.";
            return false;
        }
        if (std::find(variants.names.begin(), variants.names.end(), name) != variants.names.end()) {
            logWarn("KHR_materials_variants declares duplicate variant name '%s'; "
                    "selections by name use the first occurrence.",
                name.c_str());
        }
        variants.names.push_back(std::move(name));
    }
    return true;
}

bool resolveVariantSelection(
    const VariantContext& variants,
    const std::string& selection,
    int& selected,
    std::string& error)
{
    if (selection.empty()) {
        return true;
    }
    if (variants.names.empty()) {
        error = "The model declares no KHR_materials_variants variants; cannot select '" +
            selection + "'.";
        return false;
    }

    for (std::size_t i = 0; i < variants.names.size(); ++i) {
        if (variants.names[i] == selection) {
            selected = static_cast<int>(i);
            return true;
        }
    }

    bool numeric = true;
    std::size_t value = 0;
    for (const char character : selection) {
        if (character < '0' || character > '9') {
            numeric = false;
            break;
        }
        value = std::min<std::size_t>(value * 10 + static_cast<std::size_t>(character - '0'), 1'000'000);
    }
    if (numeric && value < variants.names.size()) {
        selected = static_cast<int>(value);
        return true;
    }

    std::string available;
    for (std::size_t i = 0; i < variants.names.size(); ++i) {
        if (!available.empty()) {
            available += ", ";
        }
        available += "'" + variants.names[i] + "' (" + std::to_string(i) + ")";
    }
    error = "Variant '" + selection + "' was not found. Available variants: " + available + ".";
    return false;
}

bool applyVariantMappings(tinygltf::Model& model, VariantContext& variants, std::string& error)
{
    // Every mapping is validated even when no variant is selected: a malformed
    // mapping is a defect of the asset, not of the selection.
    for (std::size_t mesh = 0; mesh < model.meshes.size(); ++mesh) {
        for (std::size_t index = 0; index < model.meshes[mesh].primitives.size(); ++index) {
            tinygltf::Primitive& primitive = model.meshes[mesh].primitives[index];
            const auto extension = primitive.extensions.find("KHR_materials_variants");
            if (extension == primitive.extensions.end()) {
                continue;
            }

            const std::string where = "mesh[" + std::to_string(mesh) + "] primitive[" +
                std::to_string(index) + "]: ";
            const tinygltf::Value& root = extension->second;
            if (!root.IsObject() || !root.Has("mappings") || !root.Get("mappings").IsArray() ||
                root.Get("mappings").ArrayLen() == 0) {
                error = where + "KHR_materials_variants mappings must be a non-empty array.";
                return false;
            }

            const tinygltf::Value& mappings = root.Get("mappings");
            std::vector<int> materialForVariant(variants.names.size(), -1);
            std::vector<int> mappedBy(variants.names.size(), -1);
            for (std::size_t m = 0; m < mappings.ArrayLen(); ++m) {
                const tinygltf::Value& mapping = mappings.Get(m);
                const std::string at = where + "mapping[" + std::to_string(m) + "] ";
                if (!mapping.IsObject() || !mapping.Has("material") ||
                    !mapping.Get("material").IsInt()) {
                    error = at + "must be an object with an integer 'material'.";
                    return false;
                }
                const int material = mapping.Get("material").GetNumberAsInt();
                if (material < 0 || static_cast<std::size_t>(material) >= model.materials.size()) {
                    error = at + "material " + std::to_string(material) + " is out of range (" +
                        std::to_string(model.materials.size()) + " material(s)).";
                    return false;
                }
                if (!mapping.Has("variants") || !mapping.Get("variants").IsArray() ||
                    mapping.Get("variants").ArrayLen() == 0) {
                    error = at + "variants must be a non-empty array.";
                    return false;
                }

                ++variants.mappings;
                const tinygltf::Value& list = mapping.Get("variants");
                std::vector<int> seen;
                for (std::size_t v = 0; v < list.ArrayLen(); ++v) {
                    const tinygltf::Value& entry = list.Get(v);
                    if (!entry.IsInt()) {
                        error = at + "variant entries must be integers.";
                        return false;
                    }
                    const int variant = entry.GetNumberAsInt();
                    if (variant < 0 ||
                        static_cast<std::size_t>(variant) >= variants.names.size()) {
                        error = at + "variant " + std::to_string(variant) +
                            " is out of range (" + std::to_string(variants.names.size()) +
                            " variant(s)).";
                        return false;
                    }
                    if (std::find(seen.begin(), seen.end(), variant) != seen.end()) {
                        logWarn("%smapping[%zu] lists variant %d twice; the duplicate is ignored.",
                            where.c_str(),
                            m,
                            variant);
                        continue;
                    }
                    seen.push_back(variant);
                    if (mappedBy[variant] >= 0) {
                        error = at + "variant " + std::to_string(variant) + " ('" +
                            variants.names[variant] + "') is already mapped by mapping[" +
                            std::to_string(mappedBy[variant]) + "].";
                        return false;
                    }
                    mappedBy[variant] = static_cast<int>(m);
                    materialForVariant[variant] = material;
                }
            }

            if (variants.selected >= 0 && materialForVariant[variants.selected] >= 0) {
                primitive.material = materialForVariant[variants.selected];
                ++variants.remappedPrimitives;
            }
        }
    }
    return true;
}

void generateNormals(
    Scene& scene,
    std::uint32_t baseVertex,
    std::uint32_t vertexCount,
    std::uint32_t firstIndex,
    std::uint32_t indexCount)
{
    std::vector<glm::vec3> accumulated(vertexCount, glm::vec3(0.0f));
    for (std::uint32_t i = 0; i + 2 < indexCount; i += 3) {
        const std::uint32_t i0 = scene.indices[firstIndex + i] - baseVertex;
        const std::uint32_t i1 = scene.indices[firstIndex + i + 1] - baseVertex;
        const std::uint32_t i2 = scene.indices[firstIndex + i + 2] - baseVertex;
        if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) {
            continue;
        }

        const glm::vec3& p0 = scene.vertices[baseVertex + i0].position;
        const glm::vec3& p1 = scene.vertices[baseVertex + i1].position;
        const glm::vec3& p2 = scene.vertices[baseVertex + i2].position;
        const glm::vec3 faceNormal = glm::cross(p1 - p0, p2 - p0);
        accumulated[i0] += faceNormal;
        accumulated[i1] += faceNormal;
        accumulated[i2] += faceNormal;
    }

    for (std::uint32_t i = 0; i < vertexCount; ++i) {
        const float lengthSquared = glm::dot(accumulated[i], accumulated[i]);
        scene.vertices[baseVertex + i].normal = lengthSquared > 1.0e-20f
            ? accumulated[i] / std::sqrt(lengthSquared)
            : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

glm::vec3 transformPoint(const glm::mat4& matrix, const glm::vec3& point)
{
    return glm::vec3(matrix * glm::vec4(point, 1.0f));
}

bool transformBounds(
    const glm::mat4& matrix,
    const glm::vec3& localMin,
    const glm::vec3& localMax,
    glm::vec3& worldMin,
    glm::vec3& worldMax)
{
    const std::array<glm::vec3, 8> corners = {
        glm::vec3(localMin.x, localMin.y, localMin.z),
        glm::vec3(localMax.x, localMin.y, localMin.z),
        glm::vec3(localMin.x, localMax.y, localMin.z),
        glm::vec3(localMax.x, localMax.y, localMin.z),
        glm::vec3(localMin.x, localMin.y, localMax.z),
        glm::vec3(localMax.x, localMin.y, localMax.z),
        glm::vec3(localMin.x, localMax.y, localMax.z),
        glm::vec3(localMax.x, localMax.y, localMax.z),
    };

    worldMin = glm::vec3(std::numeric_limits<float>::max());
    worldMax = glm::vec3(-std::numeric_limits<float>::max());
    for (const glm::vec3& corner : corners) {
        const glm::vec3 transformed = transformPoint(matrix, corner);
        if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y) ||
            !std::isfinite(transformed.z)) {
            return false;
        }
        worldMin = glm::min(worldMin, transformed);
        worldMax = glm::max(worldMax, transformed);
    }
    return true;
}

void loadSkins(const tinygltf::Model& model, Scene& scene)
{
    scene.skins.resize(model.skins.size());
    std::size_t totalJoints = 0;
    std::size_t invalidSkins = 0;
    for (std::size_t index = 0; index < model.skins.size(); ++index) {
        const tinygltf::Skin& source = model.skins[index];
        Skin& skin = scene.skins[index];
        const std::string prefix = "skin[" + std::to_string(index) + "]: ";
        if (source.joints.empty()) {
            logWarn("%shas no joints; nodes using it render unskinned.", prefix.c_str());
            skin.valid = false;
            ++invalidSkins;
            continue;
        }
        if (source.joints.size() > kMaxSkinJoints) {
            logWarn("%sdefines %zu joints; the limit is %zu. Nodes using it render unskinned.",
                prefix.c_str(),
                source.joints.size(),
                kMaxSkinJoints);
            skin.valid = false;
            ++invalidSkins;
            continue;
        }

        skin.joints = source.joints;
        skin.inverseBindMatrices.assign(source.joints.size(), glm::mat4(1.0f));
        bool valid = true;
        for (const int joint : source.joints) {
            if (joint < 0 || static_cast<std::size_t>(joint) >= model.nodes.size()) {
                logWarn("%sjoint node %d is out of range; nodes using it render unskinned.",
                    prefix.c_str(),
                    joint);
                valid = false;
                break;
            }
        }

        if (valid && source.inverseBindMatrices >= 0) {
            AccessorDecoder accessor;
            std::string decodeError;
            if (!accessor.initialize(model, source.inverseBindMatrices, decodeError)) {
                logWarn("%sinverseBindMatrices: %s Nodes using it render unskinned.",
                    prefix.c_str(),
                    decodeError.c_str());
                valid = false;
            } else if (accessor.type() != TINYGLTF_TYPE_MAT4 ||
                accessor.componentType() != TINYGLTF_COMPONENT_TYPE_FLOAT ||
                accessor.normalized()) {
                logWarn("%sinverseBindMatrices must be MAT4 FLOAT; nodes using it render unskinned.",
                    prefix.c_str());
                valid = false;
            } else if (accessor.count() != source.joints.size()) {
                logWarn("%sinverseBindMatrices has %zu matrices for %zu joints; nodes using it render unskinned.",
                    prefix.c_str(),
                    accessor.count(),
                    source.joints.size());
                valid = false;
            } else {
                for (std::size_t joint = 0; joint < source.joints.size(); ++joint) {
                    glm::mat4 matrix(1.0f);
                    if (!accessor.readMatrix(joint, matrix) || !finiteMatrix(matrix)) {
                        logWarn("%sinverseBindMatrices[%zu] is not finite; nodes using it render unskinned.",
                            prefix.c_str(),
                            joint);
                        valid = false;
                        break;
                    }
                    skin.inverseBindMatrices[joint] = matrix;
                }
            }
        }

        skin.valid = valid;
        if (valid) {
            totalJoints += skin.joints.size();
        } else {
            ++invalidSkins;
        }
    }

    if (!scene.skins.empty()) {
        logInfo("Skins: %zu definition(s), %zu valid joint(s), %zu invalid.",
            scene.skins.size(),
            totalJoints,
            invalidSkins);
    }
}

// Morph target analysis runs over every mesh before traversal. A mesh's weight
// vector is the concatenation of its primitives' declared target counts, so
// each primitive's slice has to be known while the primitives are appended.
struct PrimitiveMorphInfo
{
    // Declared targets drive the weight slice; stored targets are the ones that
    // survived validation and the per-primitive cap.
    std::uint32_t declaredTargets = 0;
    std::uint32_t storedTargets = 0;
    std::uint32_t weightBase = 0;
    MorphLayout layout = MorphLayout::Position;
    bool usable = false;
    std::vector<int> positions;
    std::vector<int> normals;
    std::vector<int> tangents;
};

struct MeshMorphInfo
{
    std::uint32_t weightTotal = 0;
    std::vector<PrimitiveMorphInfo> primitives;
};

using MorphAnalysis = std::vector<MeshMorphInfo>;

const PrimitiveMorphInfo* morphInfoFor(
    const MorphAnalysis& analysis,
    int meshIndex,
    int primitiveIndex)
{
    if (meshIndex < 0 || static_cast<std::size_t>(meshIndex) >= analysis.size()) {
        return nullptr;
    }
    const MeshMorphInfo& mesh = analysis[static_cast<std::size_t>(meshIndex)];
    if (primitiveIndex < 0 ||
        static_cast<std::size_t>(primitiveIndex) >= mesh.primitives.size()) {
        return nullptr;
    }
    return &mesh.primitives[static_cast<std::size_t>(primitiveIndex)];
}

// mesh.extras.targetAttributes marks an attribute kind as absolute instead of
// the relative deltas this renderer implements. Absolute attributes are
// dropped, which leaves the affected targets without that attribute rather than
// applying a wrong deformation.
bool morphAttributeIsAbsolute(const tinygltf::Value& extras, const char* attributeName)
{
    if (!extras.IsObject() || !extras.Has("targetAttributes")) {
        return false;
    }
    const tinygltf::Value& attributes = extras.Get("targetAttributes");
    if (!attributes.IsObject() || !attributes.Has(attributeName)) {
        return false;
    }
    const tinygltf::Value& kinds = attributes.Get(attributeName);
    if (!kinds.IsArray()) {
        return false;
    }
    for (int index = 0; index < kinds.Size(); ++index) {
        const tinygltf::Value& kind = kinds.Get(index);
        if (kind.IsString() && kind.Get<std::string>() == "Absolute") {
            return true;
        }
    }
    return false;
}

bool morphAccessorUsable(
    const tinygltf::Model& model,
    int accessorIndex,
    std::size_t expectedCount,
    QuantizedAttribute attribute,
    const QuantizationContext& quantization,
    bool& quantized)
{
    quantized = false;
    if (accessorIndex < 0 ||
        static_cast<std::size_t>(accessorIndex) >= model.accessors.size()) {
        return false;
    }
    const tinygltf::Accessor& accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
    if (accessor.type != TINYGLTF_TYPE_VEC3 || accessor.count != expectedCount) {
        return false;
    }
    const AttributeTypeStatus status =
        attributeTypeStatus(attribute, accessor.componentType, accessor.normalized);
    if (status == AttributeTypeStatus::Unsupported) {
        return false;
    }
    if (status == AttributeTypeStatus::RequiresExtension && !quantization.declared) {
        return false;
    }
    quantized = status == AttributeTypeStatus::RequiresExtension;
    return true;
}

void analyzeMorphPrimitive(
    const tinygltf::Model& model,
    int meshIndex,
    int primitiveIndex,
    const tinygltf::Primitive& primitive,
    const tinygltf::Value& meshExtras,
    std::size_t vertexCount,
    QuantizationContext& quantization,
    PrimitiveMorphInfo& info)
{
    const std::string label = "mesh[" + std::to_string(meshIndex) + "] primitive[" +
        std::to_string(primitiveIndex) + "]";
    const bool absolute[3] = {
        morphAttributeIsAbsolute(primitive.extras, "POSITION") ||
            morphAttributeIsAbsolute(meshExtras, "POSITION"),
        morphAttributeIsAbsolute(primitive.extras, "NORMAL") ||
            morphAttributeIsAbsolute(meshExtras, "NORMAL"),
        morphAttributeIsAbsolute(primitive.extras, "TANGENT") ||
            morphAttributeIsAbsolute(meshExtras, "TANGENT"),
    };
    static constexpr const char* kAttributeNames[3] = { "POSITION", "NORMAL", "TANGENT" };
    for (int slot = 0; slot < 3; ++slot) {
        if (absolute[slot]) {
            logWarn("%s declares absolute %s morph targets; the attribute is ignored "
                "(only relative deltas are supported).",
                label.c_str(),
                kAttributeNames[slot]);
        }
    }

    const std::size_t stored = std::min<std::size_t>(
        primitive.targets.size(),
        kMaxMorphTargetsPerPrimitive);
    if (primitive.targets.size() > stored) {
        logWarn("%s declares %zu morph targets; only the first %zu are imported.",
            label.c_str(),
            primitive.targets.size(),
            stored);
    }

    std::size_t unknownAttributes = 0;
    std::size_t droppedAttributes = 0;
    std::size_t droppedTargets = 0;
    bool anyNormal = false;
    bool anyTangent = false;
    for (std::size_t target = 0; target < stored; ++target) {
        const std::map<std::string, int>& attributes = primitive.targets[target];
        int accessorIndices[3] = { -1, -1, -1 };
        for (int slot = 0; slot < 3; ++slot) {
            const auto it = attributes.find(kAttributeNames[slot]);
            if (it != attributes.end() && !absolute[slot]) {
                accessorIndices[slot] = it->second;
            }
        }
        for (const auto& attribute : attributes) {
            if (attribute.first != "POSITION" && attribute.first != "NORMAL" &&
                attribute.first != "TANGENT") {
                ++unknownAttributes;
            }
        }

        // A POSITION delta that does not match the primitive's vertex count makes
        // the whole target unusable; the weight slot is kept so the asset's
        // weight vector still lines up. Quantized deltas follow the same rule:
        // an undeclared or illegal component type drops the target/attribute
        // with a warning instead of failing the whole asset.
        bool dropTarget = false;
        bool positionQuantized = false;
        if (accessorIndices[0] >= 0 &&
            !morphAccessorUsable(
                model,
                accessorIndices[0],
                vertexCount,
                QuantizedAttribute::MorphPosition,
                quantization,
                positionQuantized)) {
            logWarn("%s target %zu has an invalid POSITION delta accessor; the target is ignored.",
                label.c_str(),
                target);
            dropTarget = true;
            ++droppedTargets;
        }
        if (dropTarget) {
            accessorIndices[0] = accessorIndices[1] = accessorIndices[2] = -1;
        } else {
            if (positionQuantized) {
                quantization.noteUsedOnly();
                ++quantization.morphDeltas;
            }
            for (int slot = 1; slot < 3; ++slot) {
                if (accessorIndices[slot] < 0) {
                    continue;
                }
                bool quantized = false;
                if (!morphAccessorUsable(
                        model,
                        accessorIndices[slot],
                        vertexCount,
                        QuantizedAttribute::MorphNormalTangent,
                        quantization,
                        quantized)) {
                    logWarn("%s target %zu has an invalid %s delta accessor; the attribute is skipped.",
                        label.c_str(),
                        target,
                        kAttributeNames[slot]);
                    accessorIndices[slot] = -1;
                    ++droppedAttributes;
                } else if (quantized) {
                    quantization.noteUsedOnly();
                    ++quantization.morphDeltas;
                }
            }
        }

        info.positions.push_back(accessorIndices[0]);
        info.normals.push_back(accessorIndices[1]);
        info.tangents.push_back(accessorIndices[2]);
        anyNormal = anyNormal || accessorIndices[1] >= 0;
        anyTangent = anyTangent || accessorIndices[2] >= 0;
    }

    if (unknownAttributes != 0) {
        logWarn("%s has %zu morph attribute(s) outside POSITION/NORMAL/TANGENT; ignored.",
            label.c_str(),
            unknownAttributes);
    }
    if (droppedAttributes != 0) {
        logWarn("%s dropped %zu invalid morph attribute delta accessor(s).",
            label.c_str(),
            droppedAttributes);
    }
    if (droppedTargets != 0) {
        logWarn("%s dropped %zu morph target(s) with invalid POSITION deltas.",
            label.c_str(),
            droppedTargets);
    }

    info.storedTargets = static_cast<std::uint32_t>(stored);
    info.layout = anyTangent
        ? MorphLayout::PositionNormalTangent
        : (anyNormal ? MorphLayout::PositionNormal : MorphLayout::Position);
    info.usable = stored > 0 && vertexCount > 0;
    if (!info.usable) {
        logWarn("%s has no importable morph targets; drawing the base geometry.",
            label.c_str());
    }
}

MorphAnalysis buildMorphAnalysis(const tinygltf::Model& model, QuantizationContext& quantization)
{
    MorphAnalysis analysis(model.meshes.size());
    for (std::size_t meshIndex = 0; meshIndex < model.meshes.size(); ++meshIndex) {
        const tinygltf::Mesh& mesh = model.meshes[meshIndex];
        MeshMorphInfo& meshInfo = analysis[meshIndex];
        std::uint32_t running = 0;
        for (std::size_t primitiveIndex = 0;
             primitiveIndex < mesh.primitives.size();
             ++primitiveIndex) {
            const tinygltf::Primitive& primitive = mesh.primitives[primitiveIndex];
            PrimitiveMorphInfo info;
            info.weightBase = running;
            info.declaredTargets = static_cast<std::uint32_t>(primitive.targets.size());

            const auto positionIt = primitive.attributes.find("POSITION");
            std::size_t vertexCount = 0;
            if (positionIt != primitive.attributes.end() && positionIt->second >= 0 &&
                static_cast<std::size_t>(positionIt->second) < model.accessors.size()) {
                vertexCount = model.accessors[static_cast<std::size_t>(positionIt->second)].count;
            }
            if (!primitive.targets.empty()) {
                analyzeMorphPrimitive(
                    model,
                    static_cast<int>(meshIndex),
                    static_cast<int>(primitiveIndex),
                    primitive,
                    mesh.extras,
                    vertexCount,
                    quantization,
                    info);
            }

            running += info.declaredTargets;
            meshInfo.primitives.push_back(std::move(info));
        }
        meshInfo.weightTotal = running;
    }
    return analysis;
}

// Packs one geometry range's deltas into the layout the vertex shader reads.
// Invalid or absent attributes stay zero, so indexing never depends on what an
// individual target happened to provide.
bool appendMorphGeometry(
    const tinygltf::Model& model,
    const PrimitiveMorphInfo& info,
    std::uint32_t vertexBase,
    std::uint32_t vertexCount,
    MorphGeometry& geometry,
    std::string& error)
{
    geometry.vertexBase = vertexBase;
    geometry.vertexCount = vertexCount;
    geometry.declaredTargetCount = info.declaredTargets;
    geometry.targetCount = info.storedTargets;
    geometry.layout = info.layout;

    const std::uint32_t stride = geometry.strideInFloat4();
    const std::size_t entries =
        static_cast<std::size_t>(vertexCount) * geometry.targetCount * stride;
    if (entries == 0) {
        error = "the morph target block is empty.";
        return false;
    }

    geometry.deltas.assign(entries, glm::vec4(0.0f));
    std::size_t nonFiniteValues = 0;
    for (std::uint32_t target = 0; target < geometry.targetCount; ++target) {
        const int accessorIndices[3] = {
            info.positions[target],
            stride > 1 ? info.normals[target] : -1,
            stride > 2 ? info.tangents[target] : -1,
        };
        for (std::uint32_t slot = 0; slot < stride; ++slot) {
            if (accessorIndices[slot] < 0) {
                continue;
            }
            AccessorDecoder decoder;
            if (!decoder.initialize(model, accessorIndices[slot], error)) {
                error = "morph target " + std::to_string(target) + " attribute " +
                    std::to_string(slot) + ": " + error;
                return false;
            }
            for (std::uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
                double raw[4] = {};
                if (!decoder.readRaw(vertex, raw)) {
                    error = "morph delta read is out of range.";
                    return false;
                }
                glm::vec4 delta(0.0f);
                for (int component = 0; component < 3; ++component) {
                    const float value = static_cast<float>(decoder.decode(raw[component]));
                    if (!std::isfinite(value)) {
                        ++nonFiniteValues;
                        continue;
                    }
                    delta[component] = value;
                }
                geometry.deltas[
                    (static_cast<std::size_t>(vertex) * geometry.targetCount + target) *
                    stride + slot] = delta;
            }
        }
    }

    if (nonFiniteValues != 0) {
        logWarn("glTF morph: %zu non-finite delta component(s) replaced with zero.",
            nonFiniteValues);
    }
    return true;
}

// Several nodes may reference the same mesh. Recording the geometry range once
// gives those primitives identical (firstIndex, indexCount, material) triples,
// which is what lets the renderer collapse them into one instanced draw.
// Mirrored transforms and skins need their own range because the winding fix
// and the resolved joint weights are baked into the shared vertices.
struct GeometryKey
{
    int mesh = -1;
    int primitive = -1;
    int skin = -1;
    bool mirrored = false;

    auto operator<=>(const GeometryKey&) const = default;
};
struct GeometryRange
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t baseVertex = 0;
    std::uint32_t vertexCount = 0;
    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };
    std::vector<glm::vec3> jointBoundsMin;
    std::vector<glm::vec3> jointBoundsMax;
    // Index into Scene::morphs for the shared block, or -1.
    int morph = -1;
    std::uint32_t morphWeightBase = 0;
    std::uint32_t morphWeightCount = 0;
};

using GeometryCache = std::map<GeometryKey, GeometryRange>;

struct DracoLoadContext;

bool traverseNode(
    tinygltf::Model& model,
    int nodeIndex,
    int parentNodeIndex,
    const glm::mat4& parentTransform,
    int depth,
    std::vector<std::uint8_t>& nodeState,
    const MorphAnalysis& morphs,
    std::size_t& morphDeltaFloat4s,
    GeometryCache& geometry,
    DracoLoadContext& draco,
    QuantizationContext& quantization,
    Scene& scene,
    std::size_t& fallbackMaterialIndex,
    std::string& error);

// Shared tail of appendPrimitive: a freshly decoded range and a cached one
// differ only in where the geometry came from, never in how the node draws it.
bool appendDrawable(
    const tinygltf::Primitive& primitive,
    int nodeIndex,
    const glm::mat4& worldTransform,
    float determinant,
    const GeometryRange& range,
    int skinIndex,
    const std::vector<Material>& materials,
    std::size_t& fallbackMaterialIndex,
    Scene& scene,
    std::string& error)
{
    glm::vec3 worldMin;
    glm::vec3 worldMax;
    if (skinIndex >= 0) {
        // The finalize pass rebuilds this from the joint palette.
        worldMin = range.boundsMin;
        worldMax = range.boundsMax;
    } else if (!transformBounds(worldTransform, range.boundsMin, range.boundsMax, worldMin, worldMax)) {
        error = "primitive bounds are not finite after the node transform.";
        return false;
    }

    const glm::mat4 normalTransform(
        glm::mat3(glm::transpose(glm::inverse(glm::mat3(worldTransform)))));

    std::size_t materialIndex = 0;
    if (primitive.material >= 0) {
        materialIndex = static_cast<std::size_t>(primitive.material);
    } else {
        if (fallbackMaterialIndex == kMissingMaterial) {
            fallbackMaterialIndex = scene.materials.size();
            scene.materials.emplace_back();
        }
        materialIndex = fallbackMaterialIndex;
    }

    Primitive drawable;
    drawable.firstIndex = range.firstIndex;
    drawable.indexCount = range.indexCount;
    drawable.baseVertex = range.baseVertex;
    drawable.vertexCount = range.vertexCount;
    drawable.material = static_cast<std::uint32_t>(materialIndex);
    drawable.node = nodeIndex;
    drawable.worldTransform = worldTransform;
    drawable.normalTransform = normalTransform;
    drawable.boundsMin = worldMin;
    drawable.boundsMax = worldMax;
    drawable.localBoundsMin = range.boundsMin;
    drawable.localBoundsMax = range.boundsMax;
    drawable.skin = skinIndex;
    drawable.morph = range.morph;
    drawable.morphWeightBase = range.morphWeightBase;
    drawable.morphWeightCount = range.morphWeightCount;
    if (skinIndex >= 0) {
        drawable.jointBoundsMin = range.jointBoundsMin;
        drawable.jointBoundsMax = range.jointBoundsMax;
    }
    drawable.mirrored = skinIndex < 0 && determinant < 0.0f;
    if (!materials.empty() && materialIndex < materials.size()) {
        drawable.doubleSided = materials[materialIndex].doubleSided;
        drawable.alphaMode = materials[materialIndex].alphaMode;
    }

    if (skinIndex < 0) {
        if (scene.primitives.empty()) {
            scene.boundsMin = worldMin;
            scene.boundsMax = worldMax;
        } else {
            scene.boundsMin = glm::min(scene.boundsMin, worldMin);
            scene.boundsMax = glm::max(scene.boundsMax, worldMax);
        }
    }
    scene.primitives.push_back(drawable);
    return true;
}

bool validateSkinAttributes(
    const tinygltf::Model& model,
    const tinygltf::Primitive& primitive,
    std::size_t vertexCount,
    std::string& error)
{
    const auto jointsIt = primitive.attributes.find("JOINTS_0");
    const auto weightsIt = primitive.attributes.find("WEIGHTS_0");
    if (jointsIt == primitive.attributes.end() || jointsIt->second < 0 ||
        weightsIt == primitive.attributes.end() || weightsIt->second < 0) {
        error = "the mesh primitive has no JOINTS_0/WEIGHTS_0 attributes";
        return false;
    }

    AccessorDecoder joints;
    if (!joints.initialize(model, jointsIt->second, error)) {
        error = "JOINTS_0: " + error;
        return false;
    }
    if (joints.components() != 4 || joints.count() != vertexCount ||
        joints.normalized() ||
        (joints.componentType() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE &&
            joints.componentType() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT)) {
        error = "JOINTS_0 must be an unnormalized UNSIGNED_BYTE/UNSIGNED_SHORT VEC4 accessor "
            "with one element per vertex";
        return false;
    }

    AccessorDecoder weights;
    if (!weights.initialize(model, weightsIt->second, error)) {
        error = "WEIGHTS_0: " + error;
        return false;
    }
    const bool integerWeights =
        weights.componentType() == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
        weights.componentType() == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    const bool floatWeights = weights.componentType() == TINYGLTF_COMPONENT_TYPE_FLOAT;
    if (weights.components() != 4 || weights.count() != vertexCount ||
        !(floatWeights || (integerWeights && weights.normalized()))) {
        error = "WEIGHTS_0 must be a VEC4 accessor with one element per vertex, either FLOAT "
            "or normalized UNSIGNED_BYTE/UNSIGNED_SHORT";
        return false;
    }
    return true;
}

struct DracoLoadContext
{
    bool enabled = true;
    std::vector<std::vector<bool>> prepared;
    std::size_t primitives = 0;
    std::set<int> views;
    std::uint64_t compressedBytes = 0;
    std::uint64_t decodedBytes = 0;
    std::uint64_t decodeNs = 0;
};

bool dracoComponentType(int componentType, DracoComponentType& type)
{
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_BYTE:
        type = DracoComponentType::Int8;
        return true;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        type = DracoComponentType::Uint8;
        return true;
    case TINYGLTF_COMPONENT_TYPE_SHORT:
        type = DracoComponentType::Int16;
        return true;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        type = DracoComponentType::Uint16;
        return true;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        type = DracoComponentType::Uint32;
        return true;
    case TINYGLTF_COMPONENT_TYPE_FLOAT:
        type = DracoComponentType::Float32;
        return true;
    default:
        return false;
    }
}

// Replaces accessors that KHR_draco_mesh_compression owns with synthetic
// tightly packed buffers. Everything downstream keeps reading accessors, so
// the import, skinning, morph and upload paths need no Draco awareness.
bool prepareDracoPrimitive(
    tinygltf::Model& model,
    int meshIndex,
    int primitiveIndex,
    DracoLoadContext& context,
    std::string& error)
{
    if (meshIndex < 0 || static_cast<std::size_t>(meshIndex) >= model.meshes.size() ||
        primitiveIndex < 0 ||
        static_cast<std::size_t>(primitiveIndex) >= model.meshes[static_cast<std::size_t>(meshIndex)].primitives.size()) {
        error = "Draco primitive index is out of range.";
        return false;
    }
    tinygltf::Primitive& primitive =
        model.meshes[static_cast<std::size_t>(meshIndex)].primitives[static_cast<std::size_t>(primitiveIndex)];
    const auto extension = primitive.extensions.find("KHR_draco_mesh_compression");
    if (extension == primitive.extensions.end()) {
        return true;
    }
    if (static_cast<std::size_t>(meshIndex) < context.prepared.size() &&
        static_cast<std::size_t>(primitiveIndex) < context.prepared[static_cast<std::size_t>(meshIndex)].size() &&
        context.prepared[static_cast<std::size_t>(meshIndex)][static_cast<std::size_t>(primitiveIndex)]) {
        return true;
    }

    if (!context.enabled) {
        error = "uses KHR_draco_mesh_compression but Draco is disabled by --no-draco; "
            "remove the flag or export an uncompressed glTF.";
        return false;
    }
    if (primitive.mode != -1 && primitive.mode != TINYGLTF_MODE_TRIANGLES) {
        error = "uses Draco with mode " + std::to_string(primitive.mode) +
            "; only TRIANGLES is supported.";
        return false;
    }
    if (!primitive.targets.empty()) {
        error = "combines Draco with morph targets, which the extension does not support.";
        return false;
    }
    if (primitive.indices < 0 ||
        static_cast<std::size_t>(primitive.indices) >= model.accessors.size()) {
        error = "uses Draco without a valid indices accessor.";
        return false;
    }

    const tinygltf::Value& value = extension->second;
    if (!value.IsObject()) {
        error = "has a malformed KHR_draco_mesh_compression object.";
        return false;
    }
    const tinygltf::Value& bufferViewValue = value.Get("bufferView");
    const tinygltf::Value& attributesValue = value.Get("attributes");
    if (!bufferViewValue.IsInt() || !attributesValue.IsObject()) {
        error = "needs an integer bufferView and an attributes object.";
        return false;
    }
    const int bufferViewIndex = bufferViewValue.Get<int>();
    const std::uint8_t* compressed = nullptr;
    std::size_t compressedSize = 0;
    if (!getBufferView(model, bufferViewIndex, compressed, compressedSize, error)) {
        return false;
    }

    const tinygltf::Value::Object& attributes = attributesValue.Get<tinygltf::Value::Object>();
    if (attributes.empty()) {
        error = "maps no Draco attributes.";
        return false;
    }

    std::vector<DracoAttributeRequest> requests;
    std::vector<int> accessorIndices;
    requests.reserve(attributes.size());
    accessorIndices.reserve(attributes.size());
    for (const auto& entry : attributes) {
        const tinygltf::Value& uniqueId = entry.second;
        if (!uniqueId.IsInt() || uniqueId.Get<int>() < 0) {
            error = "has a non-integer Draco attribute id for '" + entry.first + "'.";
            return false;
        }
        const auto attributeIt = primitive.attributes.find(entry.first);
        if (attributeIt == primitive.attributes.end() || attributeIt->second < 0) {
            error = "maps Draco attribute '" + entry.first +
                "' which the primitive does not declare.";
            return false;
        }
        const int accessorIndex = attributeIt->second;
        if (static_cast<std::size_t>(accessorIndex) >= model.accessors.size()) {
            error = "attribute '" + entry.first + "' references accessor " +
                std::to_string(accessorIndex) + " which does not exist.";
            return false;
        }
        const tinygltf::Accessor& accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
        if (accessor.sparse.isSparse) {
            error = "attribute '" + entry.first + "' is sparse; Draco accessors must not be.";
            return false;
        }
        if (accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT || accessor.normalized) {
            error = "attribute '" + entry.first + "' must be an unnormalized FLOAT accessor; "
                "KHR_draco_mesh_compression cannot be combined with quantized attributes.";
            return false;
        }
        const int components = componentCount(accessor.type);
        DracoComponentType componentType = DracoComponentType::Float32;
        if (components < 1 || components > 4 ||
            !dracoComponentType(accessor.componentType, componentType)) {
            error = "attribute '" + entry.first +
                "' uses an accessor layout Draco cannot decode.";
            return false;
        }
        requests.push_back(DracoAttributeRequest{
            entry.first,
            static_cast<std::uint32_t>(uniqueId.Get<int>()),
            componentType,
            components });
        accessorIndices.push_back(accessorIndex);
    }

    for (const auto& entry : primitive.attributes) {
        if (attributes.find(entry.first) != attributes.end()) {
            continue;
        }
        if (entry.second < 0 ||
            static_cast<std::size_t>(entry.second) >= model.accessors.size()) {
            error = "attribute '" + entry.first + "' references accessor " +
                std::to_string(entry.second) + " which does not exist.";
            return false;
        }
        const tinygltf::Accessor& accessor =
            model.accessors[static_cast<std::size_t>(entry.second)];
        if (accessor.bufferView < 0 && !accessor.sparse.isSparse) {
            error = "attribute '" + entry.first +
                "' is not in the Draco mapping and has no uncompressed bufferView.";
            return false;
        }
    }

    const tinygltf::Accessor& indexAccessor =
        model.accessors[static_cast<std::size_t>(primitive.indices)];
    if (indexAccessor.sparse.isSparse || indexAccessor.normalized ||
        !isUnsignedIntegerType(indexAccessor.componentType) ||
        componentCount(indexAccessor.type) != 1) {
        error = "indices must be an unnormalized unsigned scalar accessor.";
        return false;
    }

    const auto start = std::chrono::steady_clock::now();
    DracoDecodedMesh decoded;
    std::string decodeError;
    const bool decodedOk =
        decodeDracoMesh(compressed, compressedSize, requests, decoded, decodeError);
    context.decodeNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start)
            .count());
    if (!decodedOk) {
        error = decodeError;
        return false;
    }
    if (decoded.vertexCount == 0 || decoded.indices.size() % 3 != 0) {
        error = "decoded no triangle geometry.";
        return false;
    }
    if (decoded.vertexCount > kMaxVertices || decoded.indices.size() > kMaxIndices) {
        error = "exceeds the vertex or index limit after Draco decode.";
        return false;
    }
    for (std::size_t i = 0; i < accessorIndices.size(); ++i) {
        const tinygltf::Accessor& accessor =
            model.accessors[static_cast<std::size_t>(accessorIndices[i])];
        if (accessor.count != decoded.vertexCount) {
            error = "attribute '" + requests[i].semantic + "' counts " +
                std::to_string(accessor.count) + " vertices but Draco decoded " +
                std::to_string(decoded.vertexCount) + ".";
            return false;
        }
    }
    if (indexAccessor.count != decoded.indices.size()) {
        error = "indices count " + std::to_string(indexAccessor.count) +
            " but Draco decoded " + std::to_string(decoded.indices.size()) + " indices.";
        return false;
    }

    std::uint64_t attributeBytes = 0;
    for (const DracoAttributeBuffer& attribute : decoded.attributes) {
        attributeBytes += attribute.bytes.size();
    }

    const int indexSize = componentSize(indexAccessor.componentType);
    std::uint64_t maxIndex = 0;
    for (const std::uint32_t index : decoded.indices) {
        maxIndex = std::max<std::uint64_t>(maxIndex, index);
    }
    const std::uint64_t indexLimit = indexAccessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE
        ? 0xFFu
        : (indexAccessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT ? 0xFFFFu : 0xFFFFFFFFu);
    if (maxIndex > indexLimit) {
        error = "decoded an index above the accessor's component type.";
        return false;
    }

    const auto appendView = [&model](std::vector<std::uint8_t> bytes, int target) {
        tinygltf::Buffer buffer;
        buffer.data = std::move(bytes);
        model.buffers.push_back(std::move(buffer));
        tinygltf::BufferView view;
        view.buffer = static_cast<int>(model.buffers.size()) - 1;
        view.byteOffset = 0;
        view.byteLength = static_cast<int>(model.buffers.back().data.size());
        view.byteStride = 0;
        view.target = target;
        model.bufferViews.push_back(view);
        return static_cast<int>(model.bufferViews.size()) - 1;
    };

    for (std::size_t i = 0; i < requests.size(); ++i) {
        const int view = appendView(
            std::move(decoded.attributes[i].bytes), TINYGLTF_TARGET_ARRAY_BUFFER);
        tinygltf::Accessor& accessor =
            model.accessors[static_cast<std::size_t>(accessorIndices[i])];
        accessor.bufferView = view;
        accessor.byteOffset = 0;
        accessor.count = decoded.vertexCount;
    }

    std::vector<std::uint8_t> indexBytes(decoded.indices.size() * static_cast<std::size_t>(indexSize));
    for (std::size_t i = 0; i < decoded.indices.size(); ++i) {
        std::uint8_t* destination = indexBytes.data() + i * static_cast<std::size_t>(indexSize);
        if (indexSize == 1) {
            const std::uint8_t packed = static_cast<std::uint8_t>(decoded.indices[i]);
            std::memcpy(destination, &packed, 1);
        } else if (indexSize == 2) {
            const std::uint16_t packed = static_cast<std::uint16_t>(decoded.indices[i]);
            std::memcpy(destination, &packed, 2);
        } else {
            std::memcpy(destination, &decoded.indices[i], 4);
        }
    }
    const int indexView = appendView(std::move(indexBytes), TINYGLTF_TARGET_ELEMENT_ARRAY_BUFFER);
    tinygltf::Accessor& patchedIndices =
        model.accessors[static_cast<std::size_t>(primitive.indices)];
    patchedIndices.bufferView = indexView;
    patchedIndices.byteOffset = 0;
    patchedIndices.count = decoded.indices.size();

    if (context.views.insert(bufferViewIndex).second) {
        context.compressedBytes += compressedSize;
    }
    context.decodedBytes += static_cast<std::uint64_t>(decoded.indices.size() * static_cast<std::size_t>(indexSize));
    context.decodedBytes += attributeBytes;
    ++context.primitives;
    if (static_cast<std::size_t>(meshIndex) < context.prepared.size() &&
        static_cast<std::size_t>(primitiveIndex) < context.prepared[static_cast<std::size_t>(meshIndex)].size()) {
        context.prepared[static_cast<std::size_t>(meshIndex)][static_cast<std::size_t>(primitiveIndex)] = true;
    }
    return true;
}

struct QuantizedAttributes
{
    bool position = false;
    bool normal = false;
    bool tangent = false;
    bool texcoord = false;
};

// Runs before the geometry cache lookup so a shared mesh whose second node hits
// the cache still gets its accessor types checked.
bool validatePrimitiveAttributeTypes(
    const tinygltf::Model& model,
    const tinygltf::Primitive& primitive,
    QuantizationContext& quantization,
    QuantizedAttributes& quantized,
    std::string& error)
{
    static constexpr struct
    {
        const char* name;
        QuantizedAttribute kind;
        bool QuantizedAttributes::*flag;
    } kAttributes[] = {
        { "POSITION", QuantizedAttribute::Position, &QuantizedAttributes::position },
        { "NORMAL", QuantizedAttribute::NormalTangent, &QuantizedAttributes::normal },
        { "TANGENT", QuantizedAttribute::NormalTangent, &QuantizedAttributes::tangent },
        { "TEXCOORD_0", QuantizedAttribute::TexCoord, &QuantizedAttributes::texcoord },
        { "COLOR_0", QuantizedAttribute::Color, nullptr },
    };

    for (const auto& rule : kAttributes) {
        const auto it = primitive.attributes.find(rule.name);
        if (it == primitive.attributes.end() || it->second < 0) {
            continue;
        }
        if (static_cast<std::size_t>(it->second) >= model.accessors.size()) {
            error = std::string(rule.name) + " references accessor " +
                std::to_string(it->second) + " which does not exist.";
            return false;
        }
        const tinygltf::Accessor& accessor =
            model.accessors[static_cast<std::size_t>(it->second)];
        const AttributeTypeStatus status =
            attributeTypeStatus(rule.kind, accessor.componentType, accessor.normalized);
        if (status == AttributeTypeStatus::Unsupported) {
            error = std::string(rule.name) + " uses an unsupported componentType " +
                std::to_string(accessor.componentType) +
                (accessor.normalized ? " (normalized)." : " (not normalized).");
            return false;
        }
        if (status == AttributeTypeStatus::RequiresExtension) {
            if (!quantization.declared) {
                error = std::string(rule.name) + " uses a quantized componentType " +
                    std::to_string(accessor.componentType) +
                    (accessor.normalized ? " (normalized)" : " (not normalized)") +
                    ", which requires KHR_mesh_quantization in extensionsRequired.";
                return false;
            }
            quantization.noteUsedOnly();
            if (rule.flag != nullptr) {
                quantized.*(rule.flag) = true;
            }
        }
    }
    return true;
}

bool appendPrimitive(
    tinygltf::Model& model,
    const tinygltf::Primitive& primitive,
    int meshIndex,
    int primitiveIndex,
    int nodeIndex,
    const glm::mat4& worldTransform,
    const Skin* skin,
    int skinIndex,
    const MorphAnalysis& morphs,
    std::size_t& morphDeltaFloat4s,
    const std::vector<Material>& materials,
    std::size_t& fallbackMaterialIndex,
    GeometryCache& geometry,
    DracoLoadContext& draco,
    QuantizationContext& quantization,
    Scene& scene,
    std::string& error)
{
    if (!prepareDracoPrimitive(model, meshIndex, primitiveIndex, draco, error)) {
        return false;
    }
    if (static_cast<size_t>(primitive.material) >= materials.size() && primitive.material >= 0) {
        error = "primitive references material " + std::to_string(primitive.material) +
            " which does not exist.";
        return false;
    }
    if (primitive.mode != -1 && primitive.mode != TINYGLTF_MODE_TRIANGLES) {
        error = "primitive mode " + std::to_string(primitive.mode) +
            " is not supported; only TRIANGLES is accepted.";
        return false;
    }
    if (scene.primitives.size() >= kMaxPrimitives) {
        error = "the scene exceeds the primitive limit.";
        return false;
    }

    const auto positionIt = primitive.attributes.find("POSITION");
    if (positionIt == primitive.attributes.end() || positionIt->second < 0) {
        error = "primitive has no POSITION attribute.";
        return false;
    }

    QuantizedAttributes quantized;
    if (!validatePrimitiveAttributeTypes(model, primitive, quantization, quantized, error)) {
        return false;
    }

    AccessorDecoder positions;
    if (!positions.initialize(model, positionIt->second, error)) {
        error = "POSITION: " + error;
        return false;
    }
    if (positions.components() != 3) {
        error = "POSITION must be a VEC3 accessor.";
        return false;
    }

    const size_t vertexCountSize = positions.count();
    const std::string nodeLabel =
        "node[" + std::to_string(nodeIndex) + "] mesh[" + std::to_string(meshIndex) +
        "] primitive[" + std::to_string(primitiveIndex) + "]";
    int effectiveSkin = -1;
    if (skin != nullptr && skinIndex >= 0) {
        std::string skinError;
        if (!validateSkinAttributes(model, primitive, vertexCountSize, skinError)) {
            logWarn("%s: %s; rendering unskinned.", nodeLabel.c_str(), skinError.c_str());
        } else {
            if (primitive.attributes.find("JOINTS_1") != primitive.attributes.end() ||
                primitive.attributes.find("WEIGHTS_1") != primitive.attributes.end()) {
                logWarn("%s: JOINTS_1/WEIGHTS_1 are ignored; only four influences are imported.",
                    nodeLabel.c_str());
            }
            effectiveSkin = skinIndex;
        }
    }

    float determinant = 1.0f;
    if (effectiveSkin < 0) {
        determinant = glm::determinant(glm::mat3(worldTransform));
        if (std::abs(determinant) < 1.0e-8f) {
            error = "node transform is singular and cannot be inverted.";
            return false;
        }
    }

    const bool mirrored = effectiveSkin < 0 && determinant < 0.0f;
    const GeometryKey key{ meshIndex, primitiveIndex, effectiveSkin, mirrored };
    if (const auto cached = geometry.find(key); cached != geometry.end()) {
        return appendDrawable(
            primitive,
            nodeIndex,
            worldTransform,
            determinant,
            cached->second,
            effectiveSkin,
            materials,
            fallbackMaterialIndex,
            scene,
            error);
    }

    if (vertexCountSize > kMaxVertices ||
        scene.vertices.size() > kMaxVertices - vertexCountSize) {
        error = "the scene exceeds the vertex limit.";
        return false;
    }

    if (quantized.position || quantized.normal || quantized.tangent || quantized.texcoord) {
        ++quantization.primitives;
        quantization.positions += quantized.position ? 1 : 0;
        quantization.normals += quantized.normal ? 1 : 0;
        quantization.tangents += quantized.tangent ? 1 : 0;
        quantization.texcoords += quantized.texcoord ? 1 : 0;
    }

    const std::uint32_t baseVertex = static_cast<std::uint32_t>(scene.vertices.size());
    const std::uint32_t vertexCount = static_cast<std::uint32_t>(vertexCountSize);
    scene.vertices.resize(scene.vertices.size() + vertexCountSize);

    glm::vec3 localMin(std::numeric_limits<float>::max());
    glm::vec3 localMax(-std::numeric_limits<float>::max());
    for (std::uint32_t i = 0; i < vertexCount; ++i) {
        double values[4] = {};
        if (!positions.readRaw(i, values)) {
            error = "POSITION read is out of range.";
            return false;
        }
        glm::vec3 position(
            static_cast<float>(positions.decode(values[0])),
            static_cast<float>(positions.decode(values[1])),
            static_cast<float>(positions.decode(values[2])));
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
            error = "POSITION contains a non-finite value.";
            return false;
        }
        scene.vertices[baseVertex + i].position = position;
        localMin = glm::min(localMin, position);
        localMax = glm::max(localMax, position);
    }

    bool hasNormals = false;
    const auto normalIt = primitive.attributes.find("NORMAL");
    if (normalIt != primitive.attributes.end() && normalIt->second >= 0) {
        AccessorDecoder normals;
        if (!normals.initialize(model, normalIt->second, error)) {
            error = "NORMAL: " + error;
            return false;
        }
        if (normals.components() != 3 || normals.count() != vertexCountSize) {
            error = "NORMAL must be a VEC3 accessor with one element per vertex.";
            return false;
        }
        hasNormals = true;
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            double values[4] = {};
            normals.readRaw(i, values);
            glm::vec3 normal(
                static_cast<float>(normals.decode(values[0])),
                static_cast<float>(normals.decode(values[1])),
                static_cast<float>(normals.decode(values[2])));
            const float lengthSquared = glm::dot(normal, normal);
            scene.vertices[baseVertex + i].normal = lengthSquared > 1.0e-20f
                ? normal / std::sqrt(lengthSquared)
                : glm::vec3(0.0f);
        }
    }

    const auto uvIt = primitive.attributes.find("TEXCOORD_0");
    if (uvIt != primitive.attributes.end() && uvIt->second >= 0) {
        AccessorDecoder uvs;
        if (!uvs.initialize(model, uvIt->second, error)) {
            error = "TEXCOORD_0: " + error;
            return false;
        }
        if (uvs.components() < 2 || uvs.count() != vertexCountSize) {
            error = "TEXCOORD_0 must contain at least two components per vertex.";
            return false;
        }
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            double values[4] = {};
            uvs.readRaw(i, values);
            scene.vertices[baseVertex + i].uv = glm::vec2(
                static_cast<float>(uvs.decode(values[0])),
                static_cast<float>(uvs.decode(values[1])));
        }
    }

    const auto tangentIt = primitive.attributes.find("TANGENT");
    if (tangentIt != primitive.attributes.end() && tangentIt->second >= 0) {
        AccessorDecoder tangents;
        if (!tangents.initialize(model, tangentIt->second, error)) {
            error = "TANGENT: " + error;
            return false;
        }
        if (tangents.components() != 4 || tangents.count() != vertexCountSize) {
            error = "TANGENT must be a VEC4 accessor with one element per vertex.";
            return false;
        }
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            double values[4] = {};
            tangents.readRaw(i, values);
            const glm::vec3 tangent(
                static_cast<float>(tangents.decode(values[0])),
                static_cast<float>(tangents.decode(values[1])),
                static_cast<float>(tangents.decode(values[2])));
            const float lengthSquared = glm::dot(tangent, tangent);
            scene.vertices[baseVertex + i].tangent = glm::vec4(
                lengthSquared > 1.0e-20f ? tangent / std::sqrt(lengthSquared) : glm::vec3(0.0f),
                values[3] < 0.0 ? -1.0f : 1.0f);
        }
    }

    const auto colorIt = primitive.attributes.find("COLOR_0");
    if (colorIt != primitive.attributes.end() && colorIt->second >= 0) {
        AccessorDecoder colors;
        if (!colors.initialize(model, colorIt->second, error)) {
            error = "COLOR_0: " + error;
            return false;
        }
        if (colors.components() < 3 || colors.count() != vertexCountSize) {
            error = "COLOR_0 must contain at least three components per vertex.";
            return false;
        }
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            double values[4] = {};
            colors.readRaw(i, values);
            scene.vertices[baseVertex + i].color = glm::vec4(
                static_cast<float>(colors.decode(values[0])),
                static_cast<float>(colors.decode(values[1])),
                static_cast<float>(colors.decode(values[2])),
                colors.components() >= 4 ? static_cast<float>(colors.decode(values[3])) : 1.0f);
        }
    }

    std::vector<glm::vec3> jointBoundsMin;
    std::vector<glm::vec3> jointBoundsMax;
    if (effectiveSkin >= 0 && skin != nullptr) {
        const std::size_t jointCount = skin->joints.size();
        jointBoundsMin.assign(
            jointCount,
            glm::vec3(std::numeric_limits<float>::max()));
        jointBoundsMax.assign(
            jointCount,
            glm::vec3(-std::numeric_limits<float>::max()));

        const auto& jointsAccessorIndex = primitive.attributes.at("JOINTS_0");
        const auto& weightsAccessorIndex = primitive.attributes.at("WEIGHTS_0");
        AccessorDecoder jointAccessor;
        AccessorDecoder weightAccessor;
        if (!jointAccessor.initialize(model, jointsAccessorIndex, error) ||
            !weightAccessor.initialize(model, weightsAccessorIndex, error)) {
            error = "skin attribute decode failed: " + error;
            return false;
        }

        std::size_t zeroWeightVertices = 0;
        std::size_t prunedInfluences = 0;
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            double jointValues[4] = {};
            double weightValues[4] = {};
            if (!jointAccessor.readRaw(i, jointValues) ||
                !weightAccessor.readRaw(i, weightValues)) {
                error = "skin attribute read is out of range.";
                return false;
            }

            Vertex& vertex = scene.vertices[baseVertex + i];
            std::uint32_t resolvedJoints[4] = { 0u, 0u, 0u, 0u };
            float resolvedWeights[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            float totalWeight = 0.0f;
            for (int influence = 0; influence < 4; ++influence) {
                const double rawJoint = jointValues[influence];
                const float weight = static_cast<float>(weightAccessor.decode(weightValues[influence]));
                if (!std::isfinite(weight) || weight <= 0.0f) {
                    if (weight > 0.0f) {
                        ++prunedInfluences;
                    }
                    continue;
                }
                if (rawJoint < 0.0 || rawJoint > 65535.0 ||
                    std::floor(rawJoint) != rawJoint) {
                    ++prunedInfluences;
                    continue;
                }
                const std::uint32_t joint = static_cast<std::uint32_t>(rawJoint);
                if (joint >= jointCount) {
                    ++prunedInfluences;
                    continue;
                }
                resolvedJoints[influence] = joint;
                resolvedWeights[influence] = weight;
                totalWeight += weight;
            }

            if (!(totalWeight > 0.0f)) {
                resolvedJoints[0] = 0u;
                resolvedWeights[0] = 1.0f;
                totalWeight = 1.0f;
                ++zeroWeightVertices;
            }

            vertex.joints = glm::uvec4(
                resolvedJoints[0], resolvedJoints[1], resolvedJoints[2], resolvedJoints[3]);
            vertex.weights = glm::vec4(
                resolvedWeights[0] / totalWeight,
                resolvedWeights[1] / totalWeight,
                resolvedWeights[2] / totalWeight,
                resolvedWeights[3] / totalWeight);

            for (int influence = 0; influence < 4; ++influence) {
                if (vertex.weights[influence] <= 0.0f) {
                    continue;
                }
                const std::size_t joint = vertex.joints[influence];
                jointBoundsMin[joint] = glm::min(jointBoundsMin[joint], vertex.position);
                jointBoundsMax[joint] = glm::max(jointBoundsMax[joint], vertex.position);
            }
        }

        if (zeroWeightVertices > 0) {
            logWarn("%s: %zu vertex/vertices have no usable skin influence; using joint 0.",
                nodeLabel.c_str(),
                zeroWeightVertices);
        }
        if (prunedInfluences > 0) {
            logWarn("%s: %zu skin influence(s) were dropped (invalid joint or weight).",
                nodeLabel.c_str(),
                prunedInfluences);
        }
    }

    int morphIndex = -1;
    std::uint32_t morphWeightBase = 0;
    std::uint32_t morphWeightCount = 0;
    if (const PrimitiveMorphInfo* info = morphInfoFor(morphs, meshIndex, primitiveIndex);
        info != nullptr && info->usable) {
        const std::size_t entries = static_cast<std::size_t>(vertexCount) *
            info->storedTargets *
            (static_cast<std::uint32_t>(info->layout) + 1u);
        if (entries > kMaxMorphDeltaFloat4s - morphDeltaFloat4s) {
            logWarn("%s needs %zu morph delta values; the scene limit is %zu, so its targets "
                "are ignored.",
                nodeLabel.c_str(),
                entries,
                kMaxMorphDeltaFloat4s);
        } else {
            MorphGeometry morphGeometry;
            std::string morphError;
            glm::vec3 morphMin;
            glm::vec3 morphMax;
            if (appendMorphGeometry(
                    model, *info, baseVertex, vertexCount, morphGeometry, morphError) &&
                computeMorphBounds(scene.vertices.data(), morphGeometry, morphMin, morphMax)) {
                morphDeltaFloat4s += morphGeometry.deltas.size();
                localMin = morphMin;
                localMax = morphMax;

                // Skinned primitives keep per-joint influence boxes; expand them by
                // the delta box so a morphed pose cannot escape the culling bounds.
                if (!jointBoundsMin.empty()) {
                    glm::vec3 deltaMin;
                    glm::vec3 deltaMax;
                    morphDeltaBounds(morphGeometry, deltaMin, deltaMax);
                    for (std::size_t joint = 0; joint < jointBoundsMin.size(); ++joint) {
                        if (jointBoundsMin[joint].x <= jointBoundsMax[joint].x) {
                            jointBoundsMin[joint] += deltaMin;
                            jointBoundsMax[joint] += deltaMax;
                        }
                    }
                }

                morphIndex = static_cast<int>(scene.morphs.size());
                morphWeightBase = info->weightBase;
                morphWeightCount = info->declaredTargets;
                scene.morphs.push_back(std::move(morphGeometry));
            } else {
                logWarn("%s: %s; its morph targets are ignored.",
                    nodeLabel.c_str(),
                    morphError.empty() ? "the morph bounds are not finite" : morphError.c_str());
            }
        }
    }

    const std::uint32_t firstIndex = static_cast<std::uint32_t>(scene.indices.size());
    if (primitive.indices >= 0) {
        AccessorDecoder indices;
        if (!indices.initialize(model, primitive.indices, error)) {
            error = "indices: " + error;
            return false;
        }
        if (indices.count() > kMaxIndices ||
            scene.indices.size() > kMaxIndices - indices.count()) {
            error = "the scene exceeds the index limit.";
            return false;
        }
        if (indices.count() % 3 != 0) {
            error = "index count is not a multiple of three.";
            return false;
        }
        for (size_t i = 0; i < indices.count(); ++i) {
            uint64_t value = 0;
            if (!indices.readUnsignedScalar(i, value, error)) {
                error = "indices: " + error;
                return false;
            }
            if (value >= vertexCount) {
                error = "index " + std::to_string(value) + " is outside the POSITION range.";
                return false;
            }
            scene.indices.push_back(baseVertex + static_cast<std::uint32_t>(value));
        }
    } else {
        if (vertexCount % 3 != 0) {
            error = "non-indexed vertex count is not a multiple of three.";
            return false;
        }
        if (scene.indices.size() > kMaxIndices - vertexCount) {
            error = "the scene exceeds the index limit.";
            return false;
        }
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            scene.indices.push_back(baseVertex + i);
        }
    }

    const std::uint32_t indexCount = static_cast<std::uint32_t>(scene.indices.size()) - firstIndex;
    if (indexCount == 0) {
        error = "primitive has no triangles.";
        return false;
    }

    if (!hasNormals) {
        generateNormals(scene, baseVertex, vertexCount, firstIndex, indexCount);
    }

    // A negative determinant mirrors world-space winding. Flip the triangles so
    // back-face culling still works with the CCW convention. Skinned primitives
    // ignore the mesh node transform, so its sign does not affect them.
    if (mirrored) {
        for (std::uint32_t index = 0; index + 2 < indexCount; index += 3) {
            std::swap(
                scene.indices[firstIndex + index + 1],
                scene.indices[firstIndex + index + 2]);
        }
    }

    const GeometryRange range{
        firstIndex,
        indexCount,
        baseVertex,
        vertexCount,
        localMin,
        localMax,
        std::move(jointBoundsMin),
        std::move(jointBoundsMax),
        morphIndex,
        morphWeightBase,
        morphWeightCount,
    };
    if (!appendDrawable(
            primitive,
            nodeIndex,
            worldTransform,
            determinant,
            range,
            effectiveSkin,
            materials,
            fallbackMaterialIndex,
            scene,
            error)) {
        return false;
    }
    geometry.emplace(key, range);
    return true;
}

bool readOptionalNumber(
    const tinygltf::Value& object,
    const char* key,
    float fallback,
    float& result)
{
    if (!object.Has(key)) {
        result = fallback;
        return true;
    }
    const tinygltf::Value& value = object.Get(key);
    if (!value.IsNumber()) {
        return false;
    }
    result = static_cast<float>(value.GetNumberAsDouble());
    return std::isfinite(result);
}

bool appendNodeLight(
    const tinygltf::Model& model,
    const tinygltf::Node& node,
    int nodeIndex,
    const glm::mat4& world,
    Scene& scene,
    std::string& error)
{
    const auto extension = node.extensions.find("KHR_lights_punctual");
    if (extension == node.extensions.end()) {
        return true;
    }

    const std::string prefix =
        "node[" + std::to_string(nodeIndex) + "] KHR_lights_punctual: ";
    const tinygltf::Value& extensionValue = extension->second;
    if (!extensionValue.IsObject() || !extensionValue.Has("light")) {
        error = prefix + "missing light index.";
        return false;
    }
    const tinygltf::Value& indexValue = extensionValue.Get("light");
    if (!indexValue.IsInt()) {
        error = prefix + "light index is not an integer.";
        return false;
    }
    const int lightIndex = indexValue.GetNumberAsInt();

    const auto document = model.extensions.find("KHR_lights_punctual");
    if (document == model.extensions.end() || !document->second.IsObject()) {
        error = prefix + "the document has no KHR_lights_punctual extension object.";
        return false;
    }
    const tinygltf::Value& definitions = document->second.Get("lights");
    if (!definitions.IsArray()) {
        error = prefix + "the document has no lights array.";
        return false;
    }
    if (lightIndex < 0 || static_cast<std::size_t>(lightIndex) >= definitions.ArrayLen()) {
        error = prefix + "light " + std::to_string(lightIndex) + " is out of range (" +
            std::to_string(definitions.ArrayLen()) + " defined).";
        return false;
    }
    const tinygltf::Value& definition = definitions.Get(static_cast<std::size_t>(lightIndex));
    if (!definition.IsObject()) {
        error = prefix + "light " + std::to_string(lightIndex) + " is not an object.";
        return false;
    }

    const tinygltf::Value& typeValue = definition.Get("type");
    if (!typeValue.IsString()) {
        error = prefix + "light " + std::to_string(lightIndex) + " has no type.";
        return false;
    }
    const std::string& typeName = typeValue.Get<std::string>();
    PunctualLight light;
    if (typeName == "directional") {
        light.type = LightType::Directional;
    } else if (typeName == "point") {
        light.type = LightType::Point;
    } else if (typeName == "spot") {
        light.type = LightType::Spot;
    } else {
        error = prefix + "unsupported light type '" + typeName + "'.";
        return false;
    }

    if (definition.Has("color")) {
        const tinygltf::Value& color = definition.Get("color");
        if (!color.IsArray() || color.ArrayLen() != 3) {
            error = prefix + "color must be an array of three numbers.";
            return false;
        }
        for (int channel = 0; channel < 3; ++channel) {
            const tinygltf::Value& component = color.Get(static_cast<std::size_t>(channel));
            if (!component.IsNumber()) {
                error = prefix + "color must be an array of three numbers.";
                return false;
            }
            const double value = component.GetNumberAsDouble();
            if (!std::isfinite(value) || value < 0.0) {
                error = prefix + "color components must be finite and non-negative.";
                return false;
            }
            light.color[channel] = static_cast<float>(value);
        }
    }

    float intensity = 1.0f;
    if (!readOptionalNumber(definition, "intensity", 1.0f, intensity) || intensity < 0.0f) {
        error = prefix + "intensity must be a finite, non-negative number.";
        return false;
    }
    light.intensity = intensity;

    if (light.type != LightType::Directional) {
        float range = 0.0f;
        if (!readOptionalNumber(definition, "range", 0.0f, range)) {
            error = prefix + "range must be a finite number.";
            return false;
        }
        if (range < 0.0f) {
            logWarn("%snegative range %.3f treated as unlimited.", prefix.c_str(), range);
            range = 0.0f;
        }
        light.range = range;
    }

    if (light.type == LightType::Spot) {
        constexpr float kDefaultOuterAngle = 0.7853981633974483f;
        constexpr float kHalfPi = 1.5707963267948966f;
        float innerAngle = 0.0f;
        float outerAngle = kDefaultOuterAngle;
        if (definition.Has("spot")) {
            const tinygltf::Value& spot = definition.Get("spot");
            if (!spot.IsObject()) {
                error = prefix + "spot must be an object.";
                return false;
            }
            if (!readOptionalNumber(spot, "innerConeAngle", 0.0f, innerAngle) ||
                !readOptionalNumber(spot, "outerConeAngle", kDefaultOuterAngle, outerAngle)) {
                error = prefix + "spot cone angles must be finite numbers.";
                return false;
            }
        }
        if (innerAngle < 0.0f || outerAngle <= 0.0f || innerAngle >= outerAngle ||
            outerAngle > kHalfPi) {
            error = prefix + "spot cone angles are invalid (inner " +
                std::to_string(innerAngle) + " rad, outer " + std::to_string(outerAngle) + " rad).";
            return false;
        }
        light.innerConeCos = std::cos(innerAngle);
        light.outerConeCos = std::cos(outerAngle);
        // Keep the smoothstep edges strictly ordered even when an exporter
        // writes nearly equal angles.
        light.innerConeCos = std::min(1.0f, std::max(light.innerConeCos, light.outerConeCos + 1.0e-4f));
    }

    light.position = glm::vec3(world[3]);
    const glm::vec3 axis = glm::vec3(world[2]);
    const float axisLength = glm::length(axis);
    if (!std::isfinite(axisLength) || axisLength < 1.0e-8f) {
        error = prefix + "the node transform collapses the -Z light axis.";
        return false;
    }
    light.direction = -axis / axisLength;
    light.node = nodeIndex;
    scene.lights.push_back(light);
    return true;
}

bool traverseNode(
    tinygltf::Model& model,
    int nodeIndex,
    int parentNodeIndex,
    const glm::mat4& parentTransform,
    int depth,
    std::vector<std::uint8_t>& nodeState,
    const MorphAnalysis& morphs,
    std::size_t& morphDeltaFloat4s,
    GeometryCache& geometry,
    DracoLoadContext& draco,
    QuantizationContext& quantization,
    Scene& scene,
    std::size_t& fallbackMaterialIndex,
    std::string& error)
{
    if (nodeIndex < 0 || static_cast<size_t>(nodeIndex) >= model.nodes.size()) {
        error = "node index " + std::to_string(nodeIndex) + " is out of range.";
        return false;
    }
    if (depth > kMaxNodeDepth) {
        error = "node hierarchy exceeds the maximum depth.";
        return false;
    }
    std::uint8_t& state = nodeState[static_cast<size_t>(nodeIndex)];
    if (state == 1) {
        error = "node hierarchy contains a cycle at node " + std::to_string(nodeIndex) + ".";
        return false;
    }
    if (state == 2) {
        error = "node " + std::to_string(nodeIndex) + " is referenced more than once.";
        return false;
    }
    state = 1;

    const tinygltf::Node& node = model.nodes[static_cast<size_t>(nodeIndex)];
    SceneNode& sceneNode = scene.nodes[static_cast<size_t>(nodeIndex)];
    sceneNode.parent = parentNodeIndex;
    sceneNode.inScene = true;
    sceneNode.name = node.name;
    if (!readNodeTransform(node, sceneNode, error)) {
        error = "node[" + std::to_string(nodeIndex) + "]: " + error;
        return false;
    }
    scene.nodeOrder.push_back(nodeIndex);
    const glm::mat4 world = parentTransform * sceneNode.localMatrix;
    if (!finiteMatrix(world)) {
        error = "node[" + std::to_string(nodeIndex) + "] world transform is not finite.";
        return false;
    }
    sceneNode.worldTransform = world;

    const glm::mat3 basis(world);
    const glm::vec3 axisX = glm::normalize(basis[0]);
    const glm::vec3 axisY = glm::normalize(basis[1]);
    const glm::vec3 axisZ = glm::normalize(basis[2]);
    if (std::abs(glm::dot(axisX, axisY)) > 0.01f ||
        std::abs(glm::dot(axisX, axisZ)) > 0.01f ||
        std::abs(glm::dot(axisY, axisZ)) > 0.01f) {
        logWarn("node[%d] '%s' has a sheared transform; normals use the inverse transpose.",
            nodeIndex,
            node.name.c_str());
    }
    const float determinant = glm::determinant(glm::mat3(world));
    if (determinant < 0.0f) {
        logWarn("node[%d] '%s' has negative scale.", nodeIndex, node.name.c_str());
    }
    if (node.camera >= 0) {
        logWarn("node[%d] '%s' has a camera; glTF cameras are not used by the viewer.",
            nodeIndex,
            node.name.c_str());
    }

    if (!appendNodeLight(model, node, nodeIndex, world, scene, error)) {
        return false;
    }

    if (node.mesh >= 0) {
        if (static_cast<size_t>(node.mesh) >= model.meshes.size()) {
            error = "node[" + std::to_string(nodeIndex) + "] references mesh " +
                std::to_string(node.mesh) + " which does not exist.";
            return false;
        }
        const Skin* skin = nullptr;
        int nodeSkin = -1;
        if (node.skin >= 0) {
            if (static_cast<std::size_t>(node.skin) >= model.skins.size()) {
                logWarn("node[%d] '%s' references skin %d which does not exist; rendering unskinned.",
                    nodeIndex,
                    node.name.c_str(),
                    node.skin);
            } else {
                const Skin& candidate = scene.skins[static_cast<std::size_t>(node.skin)];
                if (!candidate.valid) {
                    logWarn("node[%d] '%s' uses a skin that failed validation; rendering unskinned.",
                        nodeIndex,
                        node.name.c_str());
                } else {
                    skin = &candidate;
                    nodeSkin = node.skin;
                }
            }
        }
        const tinygltf::Mesh& mesh = model.meshes[static_cast<size_t>(node.mesh)];
        const MeshMorphInfo* meshMorphs =
            static_cast<std::size_t>(node.mesh) < morphs.size()
                ? &morphs[static_cast<std::size_t>(node.mesh)]
                : nullptr;
        for (size_t primitiveIndex = 0; primitiveIndex < mesh.primitives.size(); ++primitiveIndex) {
            if (!appendPrimitive(
                    model,
                    mesh.primitives[primitiveIndex],
                    node.mesh,
                    static_cast<int>(primitiveIndex),
                    nodeIndex,
                    world,
                    skin,
                    nodeSkin,
                    morphs,
                    morphDeltaFloat4s,
                    scene.materials,
                    fallbackMaterialIndex,
                    geometry,
                    draco,
                    quantization,
                    scene,
                    error)) {
                error = "mesh[" + std::to_string(node.mesh) + "] primitive[" +
                    std::to_string(primitiveIndex) + "]: " + error;
                return false;
            }
        }

        // Each node that draws a morphed mesh owns a weight slice; nodes sharing
        // the mesh get identical defaults but animate independently.
        if (meshMorphs != nullptr && meshMorphs->weightTotal > 0) {
            const std::uint32_t total = meshMorphs->weightTotal;
            if (mesh.weights.size() != total) {
                logWarn("mesh[%d] '%s' declares %u morph target(s) but %zu default weight(s).",
                    node.mesh,
                    mesh.name.c_str(),
                    total,
                    mesh.weights.size());
            }
            MorphWeightRange& range = scene.nodeMorphWeights[static_cast<size_t>(nodeIndex)];
            range.offset = static_cast<std::uint32_t>(scene.morphWeightDefaults.size());
            range.count = total;
            for (std::uint32_t index = 0; index < total; ++index) {
                const double declared = index < mesh.weights.size() ? mesh.weights[index] : 0.0;
                const float value = std::isfinite(declared)
                    ? static_cast<float>(std::clamp(declared, 0.0, 1.0))
                    : 0.0f;
                scene.morphWeightDefaults.push_back(value);
            }
        }
    }

    for (const int child : node.children) {
        if (!traverseNode(
                model,
                child,
                nodeIndex,
                world,
                depth + 1,
                nodeState,
                morphs,
                morphDeltaFloat4s,
                geometry,
                draco,
                quantization,
                scene,
                fallbackMaterialIndex,
                error)) {
            return false;
        }
    }

    state = 2;
    return true;
}

// A mesh whose primitives declare or store morph targets. Chains that contain
// one are voided: LOD selection composes with skinning and morphing only once
// the per-level palettes and weight slices exist, which is a later item.
bool meshUsesMorphs(const MorphAnalysis& morphs, int meshIndex)
{
    if (meshIndex < 0 || static_cast<std::size_t>(meshIndex) >= morphs.size()) {
        return false;
    }
    const MeshMorphInfo& mesh = morphs[static_cast<std::size_t>(meshIndex)];
    if (mesh.weightTotal > 0) {
        return true;
    }
    for (const PrimitiveMorphInfo& primitive : mesh.primitives) {
        if (primitive.declaredTargets > 0 || primitive.storedTargets > 0) {
            return true;
        }
    }
    return false;
}

// Walks one candidate LOD member and requires the whole subtree to be free:
// unreachable, unclaimed by another level of the same chain, not itself a chain
// root, and neither skinned nor morphed. Rejecting rather than guessing keeps
// `--lod-debug` and the coverage maths honest for assets from other tools.
bool collectLodMemberSubtree(
    const tinygltf::Model& model,
    const MorphAnalysis& morphs,
    int nodeIndex,
    int depth,
    const std::vector<std::uint8_t>& nodeState,
    std::vector<std::uint8_t>& claimed,
    std::string& reason)
{
    if (nodeIndex < 0 || static_cast<std::size_t>(nodeIndex) >= model.nodes.size()) {
        reason = "node " + std::to_string(nodeIndex) + " does not exist";
        return false;
    }
    if (depth > kMaxNodeDepth) {
        reason = "subtree exceeds the maximum node depth";
        return false;
    }
    const std::size_t index = static_cast<std::size_t>(nodeIndex);
    const tinygltf::Node& node = model.nodes[index];
    if (nodeState[index] != 0) {
        reason = "node[" + std::to_string(nodeIndex) + "] '" + node.name +
            "' is already reachable in the scene";
        return false;
    }
    if (claimed[index] != 0) {
        reason = "node[" + std::to_string(nodeIndex) + "] '" + node.name +
            "' is claimed by more than one level of this chain";
        return false;
    }
    claimed[index] = 1;
    if (!node.lods.empty()) {
        reason = "node[" + std::to_string(nodeIndex) + "] '" + node.name +
            "' declares its own MSFT_lod chain";
        return false;
    }
    if (node.skin >= 0) {
        reason = "node[" + std::to_string(nodeIndex) + "] '" + node.name +
            "' is skinned; LOD chains cannot contain skinning";
        return false;
    }
    if (meshUsesMorphs(morphs, node.mesh)) {
        reason = "node[" + std::to_string(nodeIndex) + "] '" + node.name +
            "' uses morph targets; LOD chains cannot contain morphing";
        return false;
    }
    if (node.light >= 0) {
        logWarn("MSFT_lod: light on node[%d] '%s' is ignored; only chain roots light the scene.",
            nodeIndex,
            node.name.c_str());
    }
    for (const int child : node.children) {
        if (!collectLodMemberSubtree(model, morphs, child, depth + 1, nodeState, claimed, reason)) {
            return false;
        }
    }
    return true;
}

// extras.MSFT_screencoverage on a chain root, matched without case because the
// vendor prose and the extension's own example capitalise the key differently.
// Without the key the documented default ladder applies. A malformed or
// non-finite ladder voids the chain instead of silently reinterpreting it.
bool readLodCoverage(
    const tinygltf::Value& extras,
    std::size_t declaredLevels,
    std::vector<float>& coverage,
    std::string& reason)
{
    const tinygltf::Value* declared = nullptr;
    if (extras.IsObject()) {
        if (extras.Has("MSFT_screencoverage")) {
            declared = &extras.Get("MSFT_screencoverage");
        } else {
            for (const std::string& key : extras.Keys()) {
                if (asciiLower(key) == "msft_screencoverage") {
                    declared = &extras.Get(key);
                    break;
                }
            }
        }
    }
    if (declared == nullptr) {
        coverage.assign(declaredLevels, 0.0f);
        for (std::size_t level = 0; level < declaredLevels; ++level) {
            coverage[level] = kLodDefaultCoverage[
                level < kLodMaxLevels ? level : kLodMaxLevels - 1];
        }
        return true;
    }
    if (!declared->IsArray() || declared->ArrayLen() != declaredLevels) {
        reason = "extras.MSFT_screencoverage must hold " + std::to_string(declaredLevels) +
            " number(s), one per level";
        return false;
    }
    coverage.assign(declaredLevels, 0.0f);
    for (std::size_t level = 0; level < declaredLevels; ++level) {
        const tinygltf::Value& value = declared->Get(level);
        if (!value.IsNumber()) {
            reason = "extras.MSFT_screencoverage[" + std::to_string(level) + "] is not a number";
            return false;
        }
        const double number = value.GetNumberAsDouble();
        if (!std::isfinite(number) || number < 0.0 || number > 1.0) {
            reason = "extras.MSFT_screencoverage[" + std::to_string(level) +
                "] must be a finite bound within [0, 1]";
            return false;
        }
        coverage[level] = static_cast<float>(number);
    }
    return true;
}

struct LodChainPlan
{
    // One node per level, most detailed first. Entry 0 is the root that carries
    // the extension; the rest were unreachable before this chain claimed them.
    std::vector<int> levelNodes;
    std::vector<float> coverage;
};

bool planLodChain(
    const tinygltf::Model& model,
    const MorphAnalysis& morphs,
    std::size_t root,
    const std::vector<std::uint8_t>& nodeState,
    std::vector<std::uint8_t>& claimed,
    LodChainPlan& plan,
    std::string& reason)
{
    const tinygltf::Node& node = model.nodes[root];
    const std::size_t declaredLevels = node.lods.size() + 1;
    if (!readLodCoverage(node.extras, declaredLevels, plan.coverage, reason)) {
        return false;
    }
    if (declaredLevels > kLodMaxLevels) {
        logWarn("MSFT_lod: chain on node[%zu] '%s' declares %zu level(s); capped at %zu.",
            root,
            node.name.c_str(),
            declaredLevels,
            kLodMaxLevels);
    }
    const std::size_t levels = declaredLevels < kLodMaxLevels ? declaredLevels : kLodMaxLevels;
    plan.coverage.resize(levels);
    plan.levelNodes.assign(levels, -1);
    plan.levelNodes[0] = static_cast<int>(root);

    for (std::size_t level = 1; level < levels; ++level) {
        const int member = node.lods[level - 1];
        if (!collectLodMemberSubtree(model, morphs, member, 0, nodeState, claimed, reason)) {
            return false;
        }
        plan.levelNodes[level] = member;
    }
    return true;
}

// Resolves the node-level MSFT_lod chains of the selected scene. Members become
// children of their chain root, so the per-frame pose pass composes their world
// matrices exactly like any other node in the subtree, and the geometry comes
// through the same appendPrimitive path as level 0.
bool loadLodChains(
    tinygltf::Model& model,
    const MorphAnalysis& morphs,
    std::size_t& morphDeltaFloat4s,
    GeometryCache& geometry,
    DracoLoadContext& draco,
    QuantizationContext& quantization,
    Scene& scene,
    std::size_t& fallbackMaterialIndex,
    std::vector<std::uint8_t>& nodeState,
    std::string& error)
{
    for (const tinygltf::Material& material : model.materials) {
        if (!material.lods.empty()) {
            logWarn("MSFT_lod: material-level LOD on '%s' is not supported; ignoring it.",
                material.name.c_str());
            break;
        }
    }

    std::vector<std::uint8_t> claimed(model.nodes.size(), 0);
    std::vector<LodChainPlan> plans;
    std::size_t voided = 0;
    for (std::size_t root = 0; root < model.nodes.size(); ++root) {
        const tinygltf::Node& node = model.nodes[root];
        if (node.lods.empty() || nodeState[root] != 2) {
            // Only a node the selected scene draws can anchor a chain.
            continue;
        }
        LodChainPlan plan;
        std::string reason;
        if (!planLodChain(model, morphs, root, nodeState, claimed, plan, reason)) {
            ++voided;
            logWarn("MSFT_lod: chain on node[%zu] '%s' voided (%s); drawing level 0 only.",
                root,
                node.name.c_str(),
                reason.c_str());
            for (std::uint8_t& mark : claimed) {
                mark = 0;
            }
            continue;
        }
        // Commit the chain before the next one is validated: claiming these
        // members is what makes them unavailable to a second chain.
        const glm::mat4& rootWorld = scene.nodes[root].worldTransform;
        for (std::size_t level = 1; level < plan.levelNodes.size(); ++level) {
            if (!traverseNode(
                    model,
                    plan.levelNodes[level],
                    static_cast<int>(root),
                    rootWorld,
                    0,
                    nodeState,
                    morphs,
                    morphDeltaFloat4s,
                    geometry,
                    draco,
                    quantization,
                    scene,
                    fallbackMaterialIndex,
                    error)) {
                error = "MSFT_lod: level " + std::to_string(level) + " of the chain on node[" +
                    std::to_string(root) + "]: " + error;
                return false;
            }
        }
        for (std::uint8_t& mark : claimed) {
            mark = 0;
        }
        plans.push_back(std::move(plan));
    }

    if (plans.empty()) {
        if (voided != 0) {
            logWarn("MSFT_lod: %zu chain(s) voided; scene has no LOD.", voided);
        }
        return true;
    }

    std::vector<std::int32_t> chainOf(model.nodes.size(), -1);
    std::vector<std::uint8_t> levelOf(model.nodes.size(), 0);
    scene.lodChains.clear();
    scene.lodChains.reserve(plans.size());
    std::size_t totalLevels = 0;
    for (const LodChainPlan& plan : plans) {
        LodChain chain;
        chain.root = plan.levelNodes[0];
        chain.levels.resize(plan.levelNodes.size());
        for (std::size_t level = 0; level < plan.levelNodes.size(); ++level) {
            chain.levels[level].coverage = plan.coverage[level];
            chainOf[static_cast<std::size_t>(plan.levelNodes[level])] =
                static_cast<std::int32_t>(scene.lodChains.size());
            levelOf[static_cast<std::size_t>(plan.levelNodes[level])] =
                static_cast<std::uint8_t>(level);
        }
        totalLevels += chain.levels.size();
        scene.lodChains.push_back(std::move(chain));
    }

    // Nearest tagged ancestor wins, so a chain nested inside another chain's
    // level-0 subtree keeps selecting for itself.
    std::size_t tagged = 0;
    for (Primitive& primitive : scene.primitives) {
        int node = primitive.node;
        while (node >= 0 &&
            static_cast<std::size_t>(node) < chainOf.size() &&
            chainOf[static_cast<std::size_t>(node)] < 0) {
            node = scene.nodes[static_cast<std::size_t>(node)].parent;
        }
        if (node < 0 || static_cast<std::size_t>(node) >= chainOf.size()) {
            continue;
        }
        const std::int32_t chain = chainOf[static_cast<std::size_t>(node)];
        const std::uint8_t level = levelOf[static_cast<std::size_t>(node)];
        primitive.lod = chain;
        primitive.lodLevel = level;
        LodLevel& entry = scene.lodChains[static_cast<std::size_t>(chain)].levels[level];
        entry.primitives += 1;
        entry.triangles += primitive.indexCount / 3;
        ++tagged;
    }

    logInfo("MSFT_lod: %zu chain(s), %zu level(s) | %zu primitive(s) tagged | %zu chain(s) voided",
        scene.lodChains.size(),
        totalLevels,
        tagged,
        voided);
    return true;
}

void finalizeSkinning(Scene& scene)
{
    if (scene.skins.empty()) {
        return;
    }

    std::vector<glm::mat4> nodeWorld(scene.nodes.size(), glm::mat4(1.0f));
    for (std::size_t index = 0; index < scene.nodes.size(); ++index) {
        nodeWorld[index] = scene.nodes[index].worldTransform;
    }

    std::vector<std::vector<glm::mat4>> palettes(scene.skins.size());
    std::vector<std::uint8_t> paletteReady(scene.skins.size(), 0);
    const auto paletteFor = [&](int skinIndex) -> const std::vector<glm::mat4>* {
        if (skinIndex < 0) {
            return nullptr;
        }
        std::vector<glm::mat4>& palette = palettes[static_cast<std::size_t>(skinIndex)];
        std::uint8_t& ready = paletteReady[static_cast<std::size_t>(skinIndex)];
        if (!ready) {
            ready = 1;
            if (!computeSkinPalette(scene, nodeWorld, skinIndex, palette)) {
                palette.clear();
            }
        }
        return palette.empty() ? nullptr : &palette;
    };

    std::size_t skinnedPrimitives = 0;
    std::size_t paletteMatrices = 0;
    std::size_t fallbackPrimitives = 0;
    for (Primitive& primitive : scene.primitives) {
        if (primitive.skin < 0) {
            continue;
        }
        const Skin& skin = scene.skins[static_cast<std::size_t>(primitive.skin)];
        bool jointsInScene = true;
        for (const int joint : skin.joints) {
            if (joint < 0 || static_cast<std::size_t>(joint) >= scene.nodes.size() ||
                !scene.nodes[static_cast<std::size_t>(joint)].inScene) {
                jointsInScene = false;
                break;
            }
        }

        const std::vector<glm::mat4>* palette = jointsInScene
            ? paletteFor(primitive.skin)
            : nullptr;
        // Initialised because the compiler cannot see that the bounds helper
        // writes both outputs on every path that returns true.
        glm::vec3 skinnedMin{ 0.0f };
        glm::vec3 skinnedMax{ 0.0f };
        bool boundsOk = false;
        if (palette != nullptr) {
            boundsOk = computeSkinnedBounds(primitive, *palette, skinnedMin, skinnedMax);
        }
        if (!boundsOk) {
            logWarn("primitive on node[%d] cannot be skinned (%s); rendering unskinned.",
                primitive.node,
                !jointsInScene
                    ? "a joint node is outside the selected scene"
                    : (palette == nullptr
                        ? "its joint palette could not be built"
                        : "its skinned bounds are not finite"));
            primitive.skin = -1;
            primitive.jointBoundsMin.clear();
            primitive.jointBoundsMax.clear();
            if (!transformBounds(
                    primitive.worldTransform,
                    primitive.localBoundsMin,
                    primitive.localBoundsMax,
                    primitive.boundsMin,
                    primitive.boundsMax)) {
                primitive.boundsMin = primitive.localBoundsMin;
                primitive.boundsMax = primitive.localBoundsMax;
            }
            ++fallbackPrimitives;
            continue;
        }

        primitive.boundsMin = skinnedMin;
        primitive.boundsMax = skinnedMax;
        ++skinnedPrimitives;
    }
    for (std::size_t index = 0; index < palettes.size(); ++index) {
        if (paletteReady[index]) {
            paletteMatrices += palettes[index].size();
        }
    }

    if (!scene.primitives.empty()) {
        scene.boundsMin = scene.primitives.front().boundsMin;
        scene.boundsMax = scene.primitives.front().boundsMax;
        for (std::size_t index = 1; index < scene.primitives.size(); ++index) {
            scene.boundsMin = glm::min(scene.boundsMin, scene.primitives[index].boundsMin);
            scene.boundsMax = glm::max(scene.boundsMax, scene.primitives[index].boundsMax);
        }
    }

    if (skinnedPrimitives > 0 || fallbackPrimitives > 0) {
        logInfo("Skinning: %zu skinned primitive(s), %zu palette matrix/matrices, %zu fallback(s).",
            skinnedPrimitives,
            paletteMatrices,
            fallbackPrimitives);
    }
}

void logMorphStats(const Scene& scene, std::size_t deltaFloat4s)
{
    if (scene.morphs.empty()) {
        return;
    }

    std::size_t targets = 0;
    std::size_t declared = 0;
    std::size_t morphedPrimitives = 0;
    for (const MorphGeometry& geometry : scene.morphs) {
        targets += geometry.targetCount;
        declared += geometry.declaredTargetCount;
    }
    for (const Primitive& primitive : scene.primitives) {
        if (primitive.morph >= 0) {
            ++morphedPrimitives;
        }
    }

    logInfo("Morph targets: %zu geometry block(s) | %zu target(s) imported (%zu declared) | "
        "%zu morphed primitive(s) | %zu B of deltas",
        scene.morphs.size(),
        targets,
        declared,
        morphedPrimitives,
        deltaFloat4s * sizeof(glm::vec4));
}

const char* animationPathName(AnimationPath path)
{
    switch (path) {
    case AnimationPath::Translation: return "translation";
    case AnimationPath::Rotation: return "rotation";
    case AnimationPath::Scale: return "scale";
    case AnimationPath::Weights: return "weights";
    }
    return "unknown";
}

bool loadAnimationSampler(
    const tinygltf::Model& model,
    const tinygltf::AnimationSampler& source,
    AnimationPath path,
    std::size_t weightsPerKey,
    AnimationSampler& sampler,
    std::string& error)
{
    if (source.input < 0 || source.output < 0) {
        error = "sampler is missing an input or output accessor.";
        return false;
    }

    if (source.interpolation.empty() || source.interpolation == "LINEAR") {
        sampler.interpolation = AnimationInterpolation::Linear;
    } else if (source.interpolation == "STEP") {
        sampler.interpolation = AnimationInterpolation::Step;
    } else if (source.interpolation == "CUBICSPLINE") {
        sampler.interpolation = AnimationInterpolation::CubicSpline;
    } else {
        error = "unsupported interpolation '" + source.interpolation + "'.";
        return false;
    }

    AccessorDecoder input;
    if (!input.initialize(model, source.input, error)) {
        error = "input " + error;
        return false;
    }
    if (input.components() != 1 ||
        input.componentType() != TINYGLTF_COMPONENT_TYPE_FLOAT ||
        input.normalized()) {
        error = "input must be an unnormalized FLOAT SCALAR accessor.";
        return false;
    }

    sampler.times.resize(input.count());
    float previous = 0.0f;
    for (std::size_t index = 0; index < input.count(); ++index) {
        double raw[4] = {};
        input.readRaw(index, raw);
        const float time = static_cast<float>(raw[0]);
        if (!std::isfinite(time)) {
            error = "input times contain a non-finite value.";
            return false;
        }
        if (index > 0 && !(time > previous)) {
            error = "input times must be strictly increasing.";
            return false;
        }
        sampler.times[index] = time;
        previous = time;
    }

    const bool isWeights = path == AnimationPath::Weights;
    if (isWeights && weightsPerKey == 0) {
        error = "the weights channel targets a node without morph targets.";
        return false;
    }

    const int expectedComponents = isWeights ? 1 : (path == AnimationPath::Rotation ? 4 : 3);
    const std::size_t keyStride =
        sampler.interpolation == AnimationInterpolation::CubicSpline ? 3 : 1;
    // Weights store one scalar per target per key; TRS stores one element per key.
    const std::size_t expectedValues =
        input.count() * keyStride * (isWeights ? weightsPerKey : 1);

    AccessorDecoder output;
    if (!output.initialize(model, source.output, error)) {
        error = "output " + error;
        return false;
    }
    if (output.components() != expectedComponents) {
        error = isWeights
            ? "output must be a SCALAR accessor with " + std::to_string(weightsPerKey) +
                " weight(s) per key."
            : std::string("output must be a ") +
                (expectedComponents == 4 ? "VEC4" : "VEC3") + " accessor for " +
                animationPathName(path) + ".";
        return false;
    }
    if (output.componentType() != TINYGLTF_COMPONENT_TYPE_FLOAT || output.normalized()) {
        error = "output must be an unnormalized FLOAT accessor.";
        return false;
    }
    if (output.count() != expectedValues) {
        error = "output has " + std::to_string(output.count()) + " values; expected " +
            std::to_string(expectedValues) + " (" +
            std::to_string(input.count()) + " keys" +
            (keyStride == 3 ? " x 3 for CUBICSPLINE" : "") +
            (isWeights ? " x " + std::to_string(weightsPerKey) + " weights" : "") + ").";
        return false;
    }

    if (isWeights) {
        sampler.targetCount = weightsPerKey;
        sampler.scalars.resize(expectedValues);
        std::size_t nonFiniteValues = 0;
        for (std::size_t index = 0; index < expectedValues; ++index) {
            double raw[4] = {};
            output.readRaw(index, raw);
            const float value = static_cast<float>(raw[0]);
            if (std::isfinite(value)) {
                sampler.scalars[index] = value;
            } else {
                ++nonFiniteValues;
            }
        }
        if (nonFiniteValues != 0) {
            logWarn("glTF animation: %zu non-finite weight value(s) replaced with 0.",
                nonFiniteValues);
        }
        return true;
    }

    sampler.values.resize(expectedValues);
    for (std::size_t index = 0; index < expectedValues; ++index) {
        double raw[4] = {};
        output.readRaw(index, raw);
        glm::vec4 value(
            static_cast<float>(raw[0]),
            static_cast<float>(raw[1]),
            static_cast<float>(raw[2]),
            expectedComponents == 4 ? static_cast<float>(raw[3]) : 0.0f);
        for (int component = 0; component < expectedComponents; ++component) {
            if (!std::isfinite(value[component])) {
                error = "output contains a non-finite value.";
                return false;
            }
        }
        if (path == AnimationPath::Rotation &&
            (keyStride == 1 || index % 3 == 1)) {
            const float lengthSquared = glm::dot(value, value);
            if (!(lengthSquared > 1.0e-12f) || !std::isfinite(lengthSquared)) {
                error = "rotation key is not a valid quaternion.";
                return false;
            }
            value /= std::sqrt(lengthSquared);
        }
        sampler.values[index] = value;
    }
    return true;
}

void loadAnimations(const tinygltf::Model& model, Scene& scene)
{
    if (model.animations.empty()) {
        return;
    }

    std::size_t skippedChannels = 0;
    std::size_t skippedWeights = 0;
    std::size_t skippedPointer = 0;

    for (std::size_t animationIndex = 0; animationIndex < model.animations.size(); ++animationIndex) {
        const tinygltf::Animation& source = model.animations[animationIndex];
        Animation animation;
        animation.name = source.name.empty()
            ? "animation[" + std::to_string(animationIndex) + "]"
            : source.name;

        std::set<std::pair<int, int>> seenTargets;
        for (std::size_t channelIndex = 0; channelIndex < source.channels.size(); ++channelIndex) {
            const tinygltf::AnimationChannel& sourceChannel = source.channels[channelIndex];
            const std::string prefix = "glTF animation[" + std::to_string(animationIndex) +
                "] '" + animation.name + "' channel[" + std::to_string(channelIndex) + "]";

            AnimationPath path = AnimationPath::Translation;
            if (sourceChannel.target_path == "weights") {
                path = AnimationPath::Weights;
            } else if (sourceChannel.target_path == "translation") {
                path = AnimationPath::Translation;
            } else if (sourceChannel.target_path == "rotation") {
                path = AnimationPath::Rotation;
            } else if (sourceChannel.target_path == "scale") {
                path = AnimationPath::Scale;
            } else if (sourceChannel.target_path.empty() ||
                sourceChannel.target_extensions.count("KHR_animation_pointer") != 0) {
                ++skippedPointer;
                continue;
            } else {
                logWarn("%s has unsupported target path '%s'; skipped.",
                    prefix.c_str(),
                    sourceChannel.target_path.c_str());
                ++skippedChannels;
                continue;
            }

            const int nodeIndex = sourceChannel.target_node;
            if (nodeIndex < 0 ||
                static_cast<std::size_t>(nodeIndex) >= scene.nodes.size() ||
                !scene.nodes[static_cast<std::size_t>(nodeIndex)].inScene) {
                logWarn("%s targets node %d which is not in the selected scene; skipped.",
                    prefix.c_str(),
                    nodeIndex);
                ++skippedChannels;
                continue;
            }

            // Weights channels address the node's morph slice; matrix nodes are
            // allowed because weights do not touch the node transform.
            std::size_t weightsPerKey = 0;
            if (path == AnimationPath::Weights) {
                const MorphWeightRange& range =
                    scene.nodeMorphWeights[static_cast<std::size_t>(nodeIndex)];
                if (!range.valid()) {
                    logWarn("%s animates morph weights on node %d which has no morph targets; skipped.",
                        prefix.c_str(),
                        nodeIndex);
                    ++skippedWeights;
                    continue;
                }
                weightsPerKey = range.count;
            } else if (scene.nodes[static_cast<std::size_t>(nodeIndex)].hasMatrix) {
                logWarn("%s targets a matrix node; TRS animation is not supported; skipped.",
                    prefix.c_str());
                ++skippedChannels;
                continue;
            }
            if (sourceChannel.sampler < 0 ||
                static_cast<std::size_t>(sourceChannel.sampler) >= source.samplers.size()) {
                logWarn("%s references sampler %d which does not exist; skipped.",
                    prefix.c_str(),
                    sourceChannel.sampler);
                ++skippedChannels;
                continue;
            }

            const std::pair<int, int> target{ nodeIndex, static_cast<int>(path) };
            if (seenTargets.count(target) != 0) {
                logWarn("%s duplicates node %d %s; skipped.",
                    prefix.c_str(),
                    nodeIndex,
                    animationPathName(path));
                ++skippedChannels;
                continue;
            }

            AnimationChannel channel;
            channel.node = nodeIndex;
            channel.path = path;
            std::string error;
            if (!loadAnimationSampler(
                    model,
                    source.samplers[static_cast<std::size_t>(sourceChannel.sampler)],
                    path,
                    weightsPerKey,
                    channel.sampler,
                    error)) {
                logWarn("%s (node %d %s): %s",
                    prefix.c_str(),
                    nodeIndex,
                    animationPathName(path),
                    error.c_str());
                ++skippedChannels;
                continue;
            }
            seenTargets.insert(target);
            animation.duration = std::max(animation.duration, channel.sampler.times.back());
            animation.channels.push_back(std::move(channel));
        }

        if (animation.channels.empty()) {
            logWarn("glTF animation[%zu] '%s' has no supported channels; dropped.",
                animationIndex,
                animation.name.c_str());
            continue;
        }
        scene.animations.push_back(std::move(animation));
    }

    if (skippedChannels != 0) {
        logWarn("glTF animations: %zu channel(s) skipped as invalid.", skippedChannels);
    }
    if (skippedWeights != 0) {
        logWarn("glTF animations: %zu weights channel(s) skipped; "
            "the target node has no usable morph weights.",
            skippedWeights);
    }
    if (skippedPointer != 0) {
        logWarn("glTF animations: %zu pointer or typeless channel(s) skipped.", skippedPointer);
    }
    if (!scene.animations.empty()) {
        std::size_t channelCount = 0;
        for (const Animation& animation : scene.animations) {
            channelCount += animation.channels.size();
        }
        logInfo("glTF animations: %zu clip(s), %zu supported channel(s).",
            scene.animations.size(),
            channelCount);
        for (std::size_t index = 0; index < scene.animations.size(); ++index) {
            const Animation& animation = scene.animations[index];
            logInfo("  clip[%zu] '%s': %.3f s, %zu channel(s)",
                index,
                animation.name.c_str(),
                animation.duration,
                animation.channels.size());
        }
    }
}

bool isDataUri(const std::string& uri)
{
    return uri.compare(0, 5, "data:") == 0;
}

bool isEmbeddedImage(const tinygltf::Image& image)
{
    return image.bufferView >= 0 || image.uri.empty() || isDataUri(image.uri);
}

// Identity of the bytes behind one `images[i]` entry. External files (plain
// PNG/JPG and .ktx2 sources alike) resolve against the model directory the same
// way the file callbacks do, so two models sharing a texture file share the key.
// Anything that has no file of its own - a GLB chunk or a data URI - is only
// unique inside its own model, so the model path carries it.
std::string imageSourceKey(
    const std::string& modelPath,
    const std::string& modelDirectory,
    const tinygltf::Image& image,
    size_t index)
{
    std::string key;
    if (isEmbeddedImage(image)) {
        key = modelPath + "#image/" + std::to_string(index);
    } else {
        const std::string decoded = percentDecode(image.uri);
        key = normalizePath(
            isAbsolutePath(decoded) ? decoded : modelDirectory + "/" + decoded);
    }
#ifdef _WIN32
    // One file has many spellings here, and AssetKey folds its path the same
    // way, so a texture reached through a differently cased directory must not
    // become a second GPU copy.
    return asciiLower(key);
#else
    return key;
#endif
}

bool loadImages(
    const tinygltf::Model& model,
    ImageDecodeContext& decode,
    const std::string& modelPath,
    const std::string& modelDirectory,
    Scene& scene,
    std::vector<std::string>& imageErrors,
    std::string& error)
{
    if (model.images.size() > kMaxImages) {
        error = "the model contains more than " + std::to_string(kMaxImages) + " images.";
        return false;
    }

    scene.images.resize(model.images.size());
    imageErrors.assign(model.images.size(), std::string{});
    size_t totalBytes = 0;
    for (size_t i = 0; i < model.images.size(); ++i) {
        std::string sourceKey = imageSourceKey(modelPath, modelDirectory, model.images[i], i);
        if (!isEmbeddedImage(model.images[i]) && !isUnderRoot(sourceKey, modelDirectory)) {
            // The file callbacks already refuse to read it; saying so here keeps
            // the failure attributable instead of looking like a missing image.
            imageErrors[i] = "escapes the model directory";
            continue;
        }
        if (i < decode.ktx2.size() && decode.ktx2[i].attempted) {
            Ktx2ImageRecord& record = decode.ktx2[i];
            if (!record.error.empty()) {
                // Reasons are spliced into warnings and composed errors that
                // supply their own terminator; a trailing period here produced
                // "not supported.; using core image".
                std::string reason = record.error;
                if (reason.back() == '.') {
                    reason.pop_back();
                }
                imageErrors[i] = "could not be decoded: " + reason;
            }
            if (record.image.valid()) {
                ImageData& destination = scene.images[i];
                destination = std::move(record.image);
                destination.sourceKey = std::move(sourceKey);
                totalBytes += destination.byteSize();
                if (totalBytes > kMaxExternalBytes) {
                    error = "the model's decoded image data exceeds the memory limit.";
                    return false;
                }
            }
            continue;
        }

        const tinygltf::Image& image = model.images[i];
        if (image.width <= 0 || image.height <= 0) {
            continue;
        }
        if (image.bits != 8 || image.component != 4 ||
            image.image.size() != static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4) {
            error = "image[" + std::to_string(i) + "] was not decoded to RGBA8.";
            return false;
        }

        ImageData& destination = scene.images[i];
        destination.width = static_cast<std::uint32_t>(image.width);
        destination.height = static_cast<std::uint32_t>(image.height);
        destination.rgba = image.image;
        destination.sourceKey = std::move(sourceKey);
        totalBytes += destination.rgba.size();
        if (totalBytes > kMaxExternalBytes) {
            error = "the model's decoded image data exceeds the memory limit.";
            return false;
        }
    }
    return true;
}

bool loadSamplers(const tinygltf::Model& model, Scene& scene)
{
    scene.samplers.reserve(model.samplers.size());
    for (const tinygltf::Sampler& sampler : model.samplers) {
        SamplerDesc descriptor;
        descriptor.minFilter = sampler.minFilter;
        descriptor.magFilter = sampler.magFilter;
        descriptor.wrapS = sampler.wrapS;
        descriptor.wrapT = sampler.wrapT;
        scene.samplers.push_back(descriptor);
    }
    return true;
}

}

bool ImageData::valid() const
{
    if (width == 0 || height == 0) {
        return false;
    }
    if (format == ImageFormat::Rgba8) {
        return mips.empty() &&
            rgba.size() == static_cast<std::size_t>(width) * height * 4;
    }

    if (mips.empty()) {
        return false;
    }
    std::uint32_t mipWidth = width;
    std::uint32_t mipHeight = height;
    for (const ImageMip& mip : mips) {
        if (mip.width != mipWidth || mip.height != mipHeight ||
            mip.bytes.size() != bc7LevelBytes(mipWidth, mipHeight)) {
            return false;
        }
        mipWidth = mipWidth > 1 ? mipWidth / 2 : 1;
        mipHeight = mipHeight > 1 ? mipHeight / 2 : 1;
    }
    return mips.back().width == 1 && mips.back().height == 1;
}

std::size_t ImageData::byteSize() const
{
    if (format == ImageFormat::Rgba8) {
        return rgba.size();
    }
    std::size_t bytes = 0;
    for (const ImageMip& mip : mips) {
        bytes += mip.bytes.size();
    }
    return bytes;
}

bool loadGltf(
    const std::string& path,
    int requestedScene,
    Scene& scene,
    std::string& error,
    const LoadOptions& options)
{
    scene = Scene{};

    std::string absolutePath = normalizePath(path);
    if (!isAbsolutePath(absolutePath)) {
        const std::string workingDirectory = currentDirectory();
        if (workingDirectory.empty()) {
            error = "Could not determine the current directory for '" + path + "'.";
            return false;
        }
        absolutePath = normalizePath(workingDirectory + "/" + absolutePath);
    }

    std::vector<std::uint8_t> entryBytes;
    if (!readFile(absolutePath, kMaxModelBytes, entryBytes, error)) {
        return false;
    }
    if (entryBytes.size() > std::numeric_limits<unsigned int>::max()) {
        error = "The glTF file is too large for the parser.";
        return false;
    }

    const std::string modelDirectory = directoryOf(absolutePath);
    std::string baseDirectory = modelDirectory;
    if (baseDirectory.empty()) {
        baseDirectory = ".";
    }
    if (baseDirectory.back() != '/') {
        baseDirectory.push_back('/');
    }

    FileContext fileContext{ normalizePath(modelDirectory) };

    tinygltf::TinyGLTF loader;
    tinygltf::FsCallbacks fsCallbacks;
    fsCallbacks.FileExists = &fileExistsCallback;
    fsCallbacks.ExpandFilePath = &expandPathCallback;
    fsCallbacks.ReadWholeFile = &readWholeFileCallback;
    fsCallbacks.WriteWholeFile = &writeWholeFileCallback;
    fsCallbacks.GetFileSizeInBytes = &getFileSizeCallback;
    fsCallbacks.user_data = &fileContext;
    if (!loader.SetFsCallbacks(fsCallbacks, &error)) {
        error = "Could not configure glTF file callbacks: " + error;
        return false;
    }

    tinygltf::URICallbacks uriCallbacks;
    uriCallbacks.encode = nullptr;
    uriCallbacks.decode = &decodeUriCallback;
    uriCallbacks.user_data = nullptr;
    if (!loader.SetURICallbacks(uriCallbacks, &error)) {
        error = "Could not configure glTF URI callbacks: " + error;
        return false;
    }

    ImageDecodeContext decode;
    decode.allowKtx2 = options.ktx2;
    loader.SetImageLoader(&decodeImageCallback, &decode);
    loader.SetMaxExternalFileSize(kMaxExternalBytes);

    tinygltf::Model model;
    std::string parseError;
    std::string parseWarning;
    const bool isGlb = entryBytes.size() >= 4 &&
        entryBytes[0] == 'g' && entryBytes[1] == 'l' && entryBytes[2] == 'T' && entryBytes[3] == 'F';

    const bool parsed = isGlb
        ? loader.LoadBinaryFromMemory(
              &model,
              &parseError,
              &parseWarning,
              entryBytes.data(),
              static_cast<unsigned int>(entryBytes.size()),
              baseDirectory)
        : loader.LoadASCIIFromString(
              &model,
              &parseError,
              &parseWarning,
              reinterpret_cast<const char*>(entryBytes.data()),
              static_cast<unsigned int>(entryBytes.size()),
              baseDirectory);

    if (!parseWarning.empty()) {
        logWarn("glTF warnings for %s:\n%s", absolutePath.c_str(), parseWarning.c_str());
    }
    if (!parsed) {
        error = "Failed to load '" + absolutePath + "': " + parseError;
        return false;
    }
    if (!parseError.empty()) {
        logWarn("glTF parser reported: %s", parseError.c_str());
    }

    if (model.asset.version.empty() || model.asset.version.front() != '2') {
        error = "Only glTF 2.x assets are supported; '" + absolutePath + "' reports version '" +
            model.asset.version + "'.";
        return false;
    }

    for (const std::string& extension : model.extensionsRequired) {
        if (!supportedRequiredExtension(extension)) {
            error = "Required glTF extension '" + extension + "' is not supported." +
                extensionHint(extension);
            return false;
        }
    }
    for (const std::string& extension : model.extensionsUsed) {
        if (!supportedRequiredExtension(extension)) {
            logWarn("Ignoring unsupported glTF extension '%s'.", extension.c_str());
        }
    }

    VariantContext materialVariants;
    if (!parseVariantNames(model, materialVariants, error)) {
        return false;
    }
    if (!resolveVariantSelection(
            materialVariants, options.variant, materialVariants.selected, error)) {
        return false;
    }
    scene.variants = materialVariants.names;
    scene.selectedVariant = materialVariants.selected;

    QuantizationContext quantization;
    quantization.required =
        std::find(model.extensionsRequired.begin(), model.extensionsRequired.end(),
            "KHR_mesh_quantization") != model.extensionsRequired.end();
    quantization.declared = quantization.required ||
        std::find(model.extensionsUsed.begin(), model.extensionsUsed.end(),
            "KHR_mesh_quantization") != model.extensionsUsed.end();

    std::vector<std::string> imageErrors;
    if (!loadImages(model, decode, absolutePath, modelDirectory, scene, imageErrors, error)) {
        error = absolutePath + ": " + error;
        return false;
    }
    if (decode.ktx2Count > 0) {
        logInfo("KTX2: %zu image(s) | %.2f MiB BC7 | %.2f MiB RGBA8 equivalent | %.2f ms transcode",
            decode.ktx2Count,
            static_cast<double>(decode.bc7Bytes) / (1024.0 * 1024.0),
            static_cast<double>(decode.rgbaEquivalentBytes) / (1024.0 * 1024.0),
            static_cast<double>(decode.transcodeNs) / 1.0e6);
    }
    if (!loadSamplers(model, scene)) {
        return false;
    }

    if (model.materials.size() > 4096) {
        error = "The model contains more than 4096 materials.";
        return false;
    }
    scene.materials.reserve(model.materials.size() + 1);
    for (size_t i = 0; i < model.materials.size(); ++i) {
        Material material;
        if (!convertMaterial(model, scene.images, imageErrors, model.materials[i], material, error)) {
            error = "material[" + std::to_string(i) + "]: " + error;
            return false;
        }
        scene.materials.push_back(material);
    }

    if (!applyVariantMappings(model, materialVariants, error)) {
        return false;
    }
    if (!materialVariants.names.empty()) {
        if (materialVariants.selected >= 0) {
            logInfo("KHR_materials_variants: %zu variant(s) | selected %d \"%s\" | %zu mapping(s), "
                    "%zu primitive(s) remapped",
                materialVariants.names.size(),
                materialVariants.selected,
                materialVariants.names[static_cast<std::size_t>(materialVariants.selected)].c_str(),
                materialVariants.mappings,
                materialVariants.remappedPrimitives);
        } else {
            logInfo("KHR_materials_variants: %zu variant(s) | no selection (core materials)",
                materialVariants.names.size());
        }
    }

    std::size_t transformedSlots = 0;
    std::size_t emissiveStrengths = 0;
    std::size_t layeredMaterials = 0;
    std::size_t transmissiveMaterials = 0;
    std::size_t diffuseTransmissiveMaterials = 0;
    std::size_t dispersiveMaterials = 0;
    for (const Material& material : scene.materials) {
        for (const TextureRef* texture : { &material.baseColorTexture,
                 &material.metallicRoughnessTexture,
                 &material.normalTexture,
                 &material.occlusionTexture,
                 &material.emissiveTexture }) {
            if (texture->hasTransform) {
                ++transformedSlots;
            }
        }
        if (material.emissiveStrength != 1.0f) {
            ++emissiveStrengths;
        }
        if (material.hasClearcoat || material.hasSheen || material.hasAnisotropy ||
            material.hasIridescence) {
            ++layeredMaterials;
        }
        if (material.hasTransmission) {
            ++transmissiveMaterials;
        }
        if (material.hasDiffuseTransmission) {
            ++diffuseTransmissiveMaterials;
        }
        if (material.hasDispersion) {
            ++dispersiveMaterials;
        }
    }
    if (transformedSlots != 0 || emissiveStrengths != 0) {
        logInfo("KHR_texture_transform: %zu slot(s) | KHR_materials_emissive_strength: %zu material(s)",
            transformedSlots,
            emissiveStrengths);
    }
    if (layeredMaterials != 0) {
        logInfo("KHR_materials_clearcoat/sheen/anisotropy/iridescence: %zu material(s)",
            layeredMaterials);
    }
    if (transmissiveMaterials != 0) {
        logInfo("KHR_materials_transmission: %zu material(s)", transmissiveMaterials);
    }
    if (diffuseTransmissiveMaterials != 0) {
        logInfo("KHR_materials_diffuse_transmission: %zu material(s)",
            diffuseTransmissiveMaterials);
    }
    if (dispersiveMaterials != 0) {
        logInfo("KHR_materials_dispersion: %zu material(s)", dispersiveMaterials);
    }

    int sceneIndex = requestedScene;
    if (sceneIndex < 0) {
        sceneIndex = model.defaultScene;
        if (sceneIndex >= 0 && static_cast<size_t>(sceneIndex) >= model.scenes.size()) {
            logWarn("defaultScene %d is out of range; using scene 0.", sceneIndex);
            sceneIndex = -1;
        }
    }
    if (sceneIndex < 0) {
        sceneIndex = 0;
    }
    if (model.scenes.empty() || static_cast<size_t>(sceneIndex) >= model.scenes.size()) {
        error = "Scene index " + std::to_string(sceneIndex) + " does not exist; the asset has " +
            std::to_string(model.scenes.size()) + " scene(s).";
        return false;
    }

    loadSkins(model, scene);

    const MorphAnalysis morphs = buildMorphAnalysis(model, quantization);
    std::size_t morphDeltaFloat4s = 0;
    std::size_t fallbackMaterialIndex = kMissingMaterial;
    std::vector<std::uint8_t> nodeState(model.nodes.size(), 0);
    scene.nodes.resize(model.nodes.size());
    scene.nodeMorphWeights.assign(model.nodes.size(), MorphWeightRange{});
    GeometryCache geometry;
    DracoLoadContext draco;
    draco.enabled = options.draco;
    draco.prepared.resize(model.meshes.size());
    for (std::size_t mesh = 0; mesh < model.meshes.size(); ++mesh) {
        draco.prepared[mesh].assign(model.meshes[mesh].primitives.size(), false);
    }
    const tinygltf::Scene& selectedScene = model.scenes[static_cast<size_t>(sceneIndex)];
    for (const int root : selectedScene.nodes) {
        if (!traverseNode(
                model,
                root,
                -1,
                glm::mat4(1.0f),
                0,
                nodeState,
                morphs,
                morphDeltaFloat4s,
                geometry,
                draco,
                quantization,
                scene,
                fallbackMaterialIndex,
                error)) {
            return false;
        }
    }
    if (draco.primitives != 0) {
        logInfo("Draco: %zu primitive(s) | %.2f KiB compressed -> %.2f KiB decoded | %.2f ms decode",
            draco.primitives,
            static_cast<double>(draco.compressedBytes) / 1024.0,
            static_cast<double>(draco.decodedBytes) / 1024.0,
            static_cast<double>(draco.decodeNs) / 1.0e6);
    }
    scene.dracoPrimitives = draco.primitives;
    if (!loadLodChains(
            model,
            morphs,
            morphDeltaFloat4s,
            geometry,
            draco,
            quantization,
            scene,
            fallbackMaterialIndex,
            nodeState,
            error)) {
        error = absolutePath + ": " + error;
        return false;
    }
    if (quantization.primitives != 0 || quantization.morphDeltas != 0) {
        logInfo("KHR_mesh_quantization: %zu primitive(s) | POSITION %zu, NORMAL %zu, TANGENT %zu, "
                "TEXCOORD_0 %zu | morph deltas %zu",
            quantization.primitives,
            quantization.positions,
            quantization.normals,
            quantization.tangents,
            quantization.texcoords,
            quantization.morphDeltas);
    }
    finalizeSkinning(scene);
    logMorphStats(scene, morphDeltaFloat4s);
    loadAnimations(model, scene);
    logInfo("Shared geometry: %zu mesh ranges back %zu draws.",
        geometry.size(),
        scene.primitives.size());

    if (!scene.lights.empty()) {
        std::size_t directional = 0;
        std::size_t point = 0;
        std::size_t spot = 0;
        for (const PunctualLight& light : scene.lights) {
            switch (light.type) {
            case LightType::Directional: ++directional; break;
            case LightType::Point: ++point; break;
            case LightType::Spot: ++spot; break;
            }
        }
        logInfo("KHR_lights_punctual: %zu node instance(s) | %zu directional, %zu point, %zu spot",
            scene.lights.size(),
            directional,
            point,
            spot);
    }

    for (size_t i = 0; i < scene.images.size(); ++i) {
        const tinygltf::Image& image = model.images[i];
        if (scene.images[i].width == 0 && !image.uri.empty()) {
            logWarn("image[%zu] '%s' was not loaded; it is not used by any material.",
                i,
                image.uri.c_str());
        }
    }

    if (scene.primitives.empty() || scene.vertices.empty() || scene.indices.empty()) {
        error = "The selected glTF scene contains no renderable triangle geometry.";
        return false;
    }

    scene.path = absolutePath;
    scene.name = selectedScene.name;
    return true;
}

}
