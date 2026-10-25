#include "asset/gltf.h"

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

struct FileContext
{
    std::string root;
};

bool isAsciiAlpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

std::string normalizePath(std::string_view input)
{
    std::string path(input);
    std::replace(path.begin(), path.end(), '\\', '/');

    std::string drive;
    size_t start = 0;
    if (path.size() >= 2 && isAsciiAlpha(path[0]) && path[1] == ':') {
        drive = path.substr(0, 2);
        start = 2;
    }

    const bool absolute = start < path.size() && path[start] == '/';
    std::vector<std::string_view> parts;
    size_t begin = start;
    while (begin <= path.size()) {
        const size_t end = path.find('/', begin);
        const size_t length = (end == std::string::npos ? path.size() : end) - begin;
        std::string_view part(path.data() + begin, length);
        if (!part.empty() && part != ".") {
            if (part == "..") {
                if (!parts.empty() && parts.back() != "..") {
                    parts.pop_back();
                } else if (!absolute) {
                    parts.push_back(part);
                }
            } else {
                parts.push_back(part);
            }
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }

    std::string result = drive;
    if (absolute) {
        result.push_back('/');
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            result.push_back('/');
        }
        result.append(parts[i]);
    }
    if (result.empty()) {
        result = ".";
    }
    return result;
}

bool isAbsolutePath(std::string_view path)
{
    if (path.empty()) {
        return false;
    }
    if (path.front() == '/' || path.front() == '\\') {
        return true;
    }
    return path.size() >= 2 && isAsciiAlpha(path[0]) && path[1] == ':';
}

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

std::string directoryOf(const std::string& path)
{
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return ".";
    }
    if (slash == 0) {
        return "/";
    }
    if (slash == 2 && path.size() >= 2 && path[1] == ':') {
        return path.substr(0, 3);
    }
    return path.substr(0, slash);
}

std::string asciiLower(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

bool isUnderRoot(const std::string& path, const std::string& root)
{
    const std::string normalizedPath = normalizePath(path);
    const std::string normalizedRoot = normalizePath(root);
#ifdef _WIN32
    const std::string candidate = asciiLower(normalizedPath);
    std::string prefix = asciiLower(normalizedRoot);
#else
    const std::string& candidate = normalizedPath;
    std::string prefix = normalizedRoot;
#endif
    if (prefix.empty()) {
        return false;
    }
    if (prefix.back() != '/') {
        prefix.push_back('/');
    }
    return candidate.size() > prefix.size() && candidate.compare(0, prefix.size(), prefix) == 0;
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

bool decodeImageCallback(
    tinygltf::Image* image,
    int imageIndex,
    std::string* error,
    std::string*,
    int,
    int,
    const unsigned char* bytes,
    int size,
    void*)
{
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
        if (index >= count_) {
            return false;
        }
        values[0] = 0.0;
        values[1] = 0.0;
        values[2] = 0.0;
        values[3] = 0.0;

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

            std::array<double, 4> components{};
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
    std::unordered_map<size_t, std::array<double, 4>> sparseValues_;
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

bool localTransform(const tinygltf::Node& node, glm::mat4& result, std::string& error)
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
                result[column][row] = static_cast<float>(value);
            }
        }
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

    const glm::vec3 translation = node.translation.size() == 3
        ? glm::vec3(
              static_cast<float>(node.translation[0]),
              static_cast<float>(node.translation[1]),
              static_cast<float>(node.translation[2]))
        : glm::vec3(0.0f);
    const glm::vec3 scale = node.scale.size() == 3
        ? glm::vec3(
              static_cast<float>(node.scale[0]),
              static_cast<float>(node.scale[1]),
              static_cast<float>(node.scale[2]))
        : glm::vec3(1.0f);

    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    if (node.rotation.size() == 4) {
        rotation = glm::quat(
            static_cast<float>(node.rotation[3]),
            static_cast<float>(node.rotation[0]),
            static_cast<float>(node.rotation[1]),
            static_cast<float>(node.rotation[2]));
        if (!std::isfinite(rotation.w) || !std::isfinite(rotation.x) ||
            !std::isfinite(rotation.y) || !std::isfinite(rotation.z) ||
            glm::dot(rotation, rotation) < 1.0e-12f) {
            error = "node rotation is invalid.";
            return false;
        }
        rotation = glm::normalize(rotation);
    }

    if (!std::isfinite(translation.x) || !std::isfinite(translation.y) || !std::isfinite(translation.z) ||
        !std::isfinite(scale.x) || !std::isfinite(scale.y) || !std::isfinite(scale.z)) {
        error = "node transform contains a non-finite value.";
        return false;
    }

    result = glm::translate(glm::mat4(1.0f), translation) *
        glm::mat4_cast(rotation) *
        glm::scale(glm::mat4(1.0f), scale);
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
    if (texture.source < 0 || static_cast<size_t>(texture.source) >= model.images.size()) {
        error = std::string(slot) + " texture " + std::to_string(textureIndex) +
            " has no valid image source.";
        return false;
    }

    const tinygltf::Image& image = model.images[static_cast<size_t>(texture.source)];
    if (image.width <= 0 || image.height <= 0 ||
        image.image.size() != static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4) {
        error = std::string(slot) + " image " + std::to_string(texture.source) +
            " ('" + (image.name.empty() ? image.uri : image.name) + "') was not loaded.";
        return false;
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

    reference.image = texture.source;
    reference.sampler = texture.sampler;
    reference.texCoord = 0;
    return true;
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

bool convertMaterial(
    const tinygltf::Model& model,
    const tinygltf::Material& source,
    Material& material,
    std::string& error)
{
    if (source.pbrMetallicRoughness.baseColorFactor.size() != 4 ||
        source.emissiveFactor.size() != 3) {
        error = "material '" + source.name + "' has malformed factors.";
        return false;
    }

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

    const auto& pbr = source.pbrMetallicRoughness;
    if (!textureRefFromInfo(model, pbr.baseColorTexture.extensions,
            pbr.baseColorTexture.index, pbr.baseColorTexture.texCoord,
            source.name, "baseColorTexture", material.baseColorTexture, error) ||
        !textureRefFromInfo(model, pbr.metallicRoughnessTexture.extensions,
            pbr.metallicRoughnessTexture.index, pbr.metallicRoughnessTexture.texCoord,
            source.name, "metallicRoughnessTexture", material.metallicRoughnessTexture, error) ||
        !textureRefFromInfo(model, source.normalTexture.extensions,
            source.normalTexture.index, source.normalTexture.texCoord,
            source.name, "normalTexture", material.normalTexture, error) ||
        !textureRefFromInfo(model, source.occlusionTexture.extensions,
            source.occlusionTexture.index, source.occlusionTexture.texCoord,
            source.name, "occlusionTexture", material.occlusionTexture, error) ||
        !textureRefFromInfo(model, source.emissiveTexture.extensions,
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
        extension == "KHR_materials_emissive_strength";
}

std::string extensionHint(const std::string& extension)
{
    if (extension == "KHR_draco_mesh_compression") {
        return " Draco-compressed meshes are not supported; export an uncompressed glTF.";
    }
    if (extension == "KHR_texture_basisu" || extension == "EXT_texture_webp") {
        return " Compressed GPU textures are not supported yet; export PNG or JPEG images.";
    }
    if (extension == "EXT_meshopt_compression") {
        return " meshopt-compressed buffers are not supported; export uncompressed buffers.";
    }
    return {};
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

// Several nodes may reference the same mesh. Recording the geometry range once
// gives those primitives identical (firstIndex, indexCount, material) triples,
// which is what lets the renderer collapse them into one instanced draw.
// Mirrored transforms need their own range because the winding fix is baked
// into the index buffer, not computed per instance.
struct GeometryKey
{
    int mesh = -1;
    int primitive = -1;
    bool mirrored = false;

    auto operator<=>(const GeometryKey&) const = default;
};

struct GeometryRange
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    glm::vec3 boundsMin{ 0.0f };
    glm::vec3 boundsMax{ 0.0f };
};

using GeometryCache = std::map<GeometryKey, GeometryRange>;

bool traverseNode(
    const tinygltf::Model& model,
    int nodeIndex,
    const glm::mat4& parentTransform,
    int depth,
    std::vector<std::uint8_t>& nodeState,
    GeometryCache& geometry,
    Scene& scene,
    std::size_t& fallbackMaterialIndex,
    std::string& error);

// Shared tail of appendPrimitive: a freshly decoded range and a cached one
// differ only in where the geometry came from, never in how the node draws it.
bool appendDrawable(
    const tinygltf::Primitive& primitive,
    const glm::mat4& worldTransform,
    float determinant,
    const GeometryRange& range,
    const std::vector<Material>& materials,
    std::size_t& fallbackMaterialIndex,
    Scene& scene,
    std::string& error)
{
    glm::vec3 worldMin;
    glm::vec3 worldMax;
    if (!transformBounds(worldTransform, range.boundsMin, range.boundsMax, worldMin, worldMax)) {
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
    drawable.material = static_cast<std::uint32_t>(materialIndex);
    drawable.worldTransform = worldTransform;
    drawable.normalTransform = normalTransform;
    drawable.boundsMin = worldMin;
    drawable.boundsMax = worldMax;
    drawable.mirrored = determinant < 0.0f;
    if (!materials.empty() && materialIndex < materials.size()) {
        drawable.doubleSided = materials[materialIndex].doubleSided;
        drawable.alphaMode = materials[materialIndex].alphaMode;
    }

    if (scene.primitives.empty()) {
        scene.boundsMin = worldMin;
        scene.boundsMax = worldMax;
    } else {
        scene.boundsMin = glm::min(scene.boundsMin, worldMin);
        scene.boundsMax = glm::max(scene.boundsMax, worldMax);
    }
    scene.primitives.push_back(drawable);
    return true;
}

bool appendPrimitive(
    const tinygltf::Model& model,
    const tinygltf::Primitive& primitive,
    int meshIndex,
    int primitiveIndex,
    const glm::mat4& worldTransform,
    const std::vector<Material>& materials,
    std::size_t& fallbackMaterialIndex,
    GeometryCache& geometry,
    Scene& scene,
    std::string& error)
{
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
    if (!primitive.targets.empty()) {
        logWarn("glTF morph targets are ignored in M1.");
    }
    if (scene.primitives.size() >= kMaxPrimitives) {
        error = "the scene exceeds the primitive limit.";
        return false;
    }

    const float determinant = glm::determinant(glm::mat3(worldTransform));
    if (std::abs(determinant) < 1.0e-8f) {
        error = "node transform is singular and cannot be inverted.";
        return false;
    }

    const GeometryKey key{ meshIndex, primitiveIndex, determinant < 0.0f };
    if (const auto cached = geometry.find(key); cached != geometry.end()) {
        return appendDrawable(
            primitive,
            worldTransform,
            determinant,
            cached->second,
            materials,
            fallbackMaterialIndex,
            scene,
            error);
    }

    const auto positionIt = primitive.attributes.find("POSITION");
    if (positionIt == primitive.attributes.end() || positionIt->second < 0) {
        error = "primitive has no POSITION attribute.";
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
    if (!isUnsignedIntegerType(positions.componentType()) && positions.componentType() != TINYGLTF_COMPONENT_TYPE_FLOAT) {
        error = "POSITION uses an unsupported component type.";
        return false;
    }

    const size_t vertexCountSize = positions.count();
    if (vertexCountSize > kMaxVertices ||
        scene.vertices.size() > kMaxVertices - vertexCountSize) {
        error = "the scene exceeds the vertex limit.";
        return false;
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
    // back-face culling still works with the CCW convention.
    if (determinant < 0.0f) {
        for (std::uint32_t index = 0; index + 2 < indexCount; index += 3) {
            std::swap(
                scene.indices[firstIndex + index + 1],
                scene.indices[firstIndex + index + 2]);
        }
    }

    const GeometryRange range{ firstIndex, indexCount, localMin, localMax };
    if (!appendDrawable(
            primitive,
            worldTransform,
            determinant,
            range,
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
    scene.lights.push_back(light);
    return true;
}

bool traverseNode(
    const tinygltf::Model& model,
    int nodeIndex,
    const glm::mat4& parentTransform,
    int depth,
    std::vector<std::uint8_t>& nodeState,
    GeometryCache& geometry,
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
    glm::mat4 local(1.0f);
    if (!localTransform(node, local, error)) {
        error = "node[" + std::to_string(nodeIndex) + "]: " + error;
        return false;
    }
    const glm::mat4 world = parentTransform * local;
    if (!finiteMatrix(world)) {
        error = "node[" + std::to_string(nodeIndex) + "] world transform is not finite.";
        return false;
    }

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
        logWarn("node[%d] '%s' has negative scale; winding is mirrored for its primitives.",
            nodeIndex,
            node.name.c_str());
    }

    if (node.skin >= 0) {
        logWarn("node[%d] '%s' is skinned; M1 renders the bind-pose meshes without skinning.",
            nodeIndex,
            node.name.c_str());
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
        const tinygltf::Mesh& mesh = model.meshes[static_cast<size_t>(node.mesh)];
        for (size_t primitiveIndex = 0; primitiveIndex < mesh.primitives.size(); ++primitiveIndex) {
            if (!appendPrimitive(
                    model,
                    mesh.primitives[primitiveIndex],
                    node.mesh,
                    static_cast<int>(primitiveIndex),
                    world,
                    scene.materials,
                    fallbackMaterialIndex,
                    geometry,
                    scene,
                    error)) {
                error = "mesh[" + std::to_string(node.mesh) + "] primitive[" +
                    std::to_string(primitiveIndex) + "]: " + error;
                return false;
            }
        }
    }

    for (const int child : node.children) {
        if (!traverseNode(
                model,
                child,
                world,
                depth + 1,
                nodeState,
                geometry,
                scene,
                fallbackMaterialIndex,
                error)) {
            return false;
        }
    }

    state = 2;
    return true;
}

bool loadImages(const tinygltf::Model& model, Scene& scene, std::string& error)
{
    if (model.images.size() > kMaxImages) {
        error = "the model contains more than " + std::to_string(kMaxImages) + " images.";
        return false;
    }

    scene.images.resize(model.images.size());
    size_t totalBytes = 0;
    for (size_t i = 0; i < model.images.size(); ++i) {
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

bool loadGltf(
    const std::string& path,
    int requestedScene,
    Scene& scene,
    std::string& error)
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

    loader.SetImageLoader(&decodeImageCallback, nullptr);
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

    if (!loadImages(model, scene, error)) {
        error = absolutePath + ": " + error;
        return false;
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
        if (!convertMaterial(model, model.materials[i], material, error)) {
            error = "material[" + std::to_string(i) + "]: " + error;
            return false;
        }
        scene.materials.push_back(material);
    }

    std::size_t transformedSlots = 0;
    std::size_t emissiveStrengths = 0;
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
    }
    if (transformedSlots != 0 || emissiveStrengths != 0) {
        logInfo("KHR_texture_transform: %zu slot(s) | KHR_materials_emissive_strength: %zu material(s)",
            transformedSlots,
            emissiveStrengths);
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

    if (model.animations.size() > 0) {
        logWarn("The model has %zu animation(s); M1 renders the static default pose.",
            model.animations.size());
    }

    std::size_t fallbackMaterialIndex = kMissingMaterial;
    std::vector<std::uint8_t> nodeState(model.nodes.size(), 0);
    GeometryCache geometry;
    const tinygltf::Scene& selectedScene = model.scenes[static_cast<size_t>(sceneIndex)];
    for (const int root : selectedScene.nodes) {
        if (!traverseNode(
                model,
                root,
                glm::mat4(1.0f),
                0,
                nodeState,
                geometry,
                scene,
                fallbackMaterialIndex,
                error)) {
            return false;
        }
    }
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
