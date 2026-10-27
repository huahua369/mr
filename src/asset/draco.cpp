#include "asset/draco.h"

#include <cstring>
#include <memory>

#pragma warning(push, 0)
#include <draco/attributes/geometry_attribute.h>
#include <draco/attributes/point_attribute.h>
#include <draco/compression/decode.h>
#include <draco/core/decoder_buffer.h>
#include <draco/mesh/mesh.h>
#include <draco/point_cloud/point_cloud.h>
#pragma warning(pop)

namespace mr::asset {
namespace {

std::size_t componentSize(DracoComponentType type)
{
    switch (type) {
    case DracoComponentType::Int8:
    case DracoComponentType::Uint8:
        return 1;
    case DracoComponentType::Int16:
    case DracoComponentType::Uint16:
        return 2;
    case DracoComponentType::Uint32:
    case DracoComponentType::Float32:
        return 4;
    }
    return 0;
}

template <typename T>
bool copyAttribute(
    const draco::PointAttribute& attribute,
    std::uint32_t pointCount,
    int components,
    std::vector<std::uint8_t>& out,
    std::string& error)
{
    out.resize(static_cast<std::size_t>(pointCount) * components * sizeof(T));
    T values[4] = {};
    std::uint8_t* destination = out.data();
    for (std::uint32_t point = 0; point < pointCount; ++point) {
        const draco::AttributeValueIndex value =
            attribute.mapped_index(draco::PointIndex(point));
        // Draco takes the component count as int8_t; callers pass 1..4 (the size
        // of `values`), so the narrowing cannot lose a bit.
        if (!attribute.ConvertValue<T>(value, static_cast<std::int8_t>(components), values)) {
            error = "Draco attribute " + std::to_string(attribute.unique_id()) +
                " could not be converted to the requested component type.";
            return false;
        }
        std::memcpy(destination, values, static_cast<std::size_t>(components) * sizeof(T));
        destination += static_cast<std::size_t>(components) * sizeof(T);
    }
    return true;
}

bool copyAttribute(
    const draco::PointAttribute& attribute,
    std::uint32_t pointCount,
    DracoComponentType type,
    int components,
    std::vector<std::uint8_t>& out,
    std::string& error)
{
    switch (type) {
    case DracoComponentType::Int8:
        return copyAttribute<std::int8_t>(attribute, pointCount, components, out, error);
    case DracoComponentType::Uint8:
        return copyAttribute<std::uint8_t>(attribute, pointCount, components, out, error);
    case DracoComponentType::Int16:
        return copyAttribute<std::int16_t>(attribute, pointCount, components, out, error);
    case DracoComponentType::Uint16:
        return copyAttribute<std::uint16_t>(attribute, pointCount, components, out, error);
    case DracoComponentType::Uint32:
        return copyAttribute<std::uint32_t>(attribute, pointCount, components, out, error);
    case DracoComponentType::Float32:
        return copyAttribute<float>(attribute, pointCount, components, out, error);
    }
    error = "Draco attribute component type is unsupported.";
    return false;
}

}

bool decodeDracoMesh(
    const std::uint8_t* bytes,
    std::size_t size,
    const std::vector<DracoAttributeRequest>& requests,
    DracoDecodedMesh& mesh,
    std::string& error)
{
    mesh = DracoDecodedMesh{};
    if (bytes == nullptr || size == 0) {
        error = "Draco payload is empty.";
        return false;
    }
    if (requests.empty()) {
        error = "Draco primitive maps no attributes.";
        return false;
    }
    for (const DracoAttributeRequest& request : requests) {
        if (request.components < 1 || request.components > 4 ||
            componentSize(request.componentType) == 0) {
            error = "Draco attribute '" + request.semantic + "' has an unsupported layout.";
            return false;
        }
    }

    draco::DecoderBuffer buffer;
    buffer.Init(reinterpret_cast<const char*>(bytes), size);
    draco::Decoder decoder;
    auto decoded = decoder.DecodeMeshFromBuffer(&buffer);
    if (!decoded.ok()) {
        error = "Draco bitstream could not be decoded: " +
            std::string(decoded.status().error_msg());
        return false;
    }
    const std::unique_ptr<draco::Mesh>& source = decoded.value();
    if (!source || source->num_points() == 0 || source->num_faces() == 0) {
        error = "Draco payload contains no triangle geometry.";
        return false;
    }

    mesh.vertexCount = source->num_points();
    mesh.indices.reserve(static_cast<std::size_t>(source->num_faces()) * 3);
    for (draco::FaceIndex face(0); face < source->num_faces(); ++face) {
        const draco::Mesh::Face& triangle = source->face(face);
        for (int corner = 0; corner < 3; ++corner) {
            const std::uint32_t index = triangle[corner].value();
            if (index >= mesh.vertexCount) {
                error = "Draco face " + std::to_string(face.value()) +
                    " references point " + std::to_string(index) +
                    " outside the point count.";
                return false;
            }
            mesh.indices.push_back(index);
        }
    }

    mesh.attributes.resize(requests.size());
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const DracoAttributeRequest& request = requests[i];
        const draco::PointAttribute* attribute =
            source->GetAttributeByUniqueId(request.uniqueId);
        if (attribute == nullptr) {
            error = "Draco attribute unique id " + std::to_string(request.uniqueId) +
                " ('" + request.semantic + "') does not exist.";
            return false;
        }
        if (attribute->num_components() != request.components) {
            error = "Draco attribute '" + request.semantic + "' has " +
                std::to_string(attribute->num_components()) + " components but the accessor expects " +
                std::to_string(request.components) + ".";
            return false;
        }
        DracoAttributeBuffer& output = mesh.attributes[i];
        output.semantic = request.semantic;
        if (!copyAttribute(*attribute, mesh.vertexCount, request.componentType,
                request.components, output.bytes, error)) {
            return false;
        }
    }
    return true;
}

}
