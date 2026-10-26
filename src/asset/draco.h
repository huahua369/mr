#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mr::asset {

enum class DracoComponentType : std::uint8_t
{
    Int8,
    Uint8,
    Int16,
    Uint16,
    Uint32,
    Float32
};

struct DracoAttributeRequest
{
    std::string semantic;
    std::uint32_t uniqueId = 0;
    DracoComponentType componentType = DracoComponentType::Float32;
    int components = 0;
};

struct DracoAttributeBuffer
{
    std::string semantic;
    std::vector<std::uint8_t> bytes;
};

struct DracoDecodedMesh
{
    std::uint32_t vertexCount = 0;
    std::vector<std::uint32_t> indices;
    std::vector<DracoAttributeBuffer> attributes;
};

// Decodes a KHR_draco_mesh_compression payload into packed accessor-ready
// attribute bytes and 32-bit triangle indices. Attribute values are converted
// to the requested component type; the caller owns size validation.
bool decodeDracoMesh(
    const std::uint8_t* bytes,
    std::size_t size,
    const std::vector<DracoAttributeRequest>& requests,
    DracoDecodedMesh& mesh,
    std::string& error);

}
