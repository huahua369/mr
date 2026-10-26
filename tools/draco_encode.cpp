// Offline fixture encoder: packs raw float/uint32 arrays into a lossless Draco
// bitstream. Attribute insertion order fixes the unique ids the glTF extension
// must reference: POSITION=0, NORMAL=1, TEXCOORD_0=2.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#pragma warning(push, 0)
#include <draco/attributes/geometry_attribute.h>
#include <draco/attributes/point_attribute.h>
#include <draco/compression/encode.h>
#include <draco/core/encoder_buffer.h>
#include <draco/mesh/mesh.h>
#pragma warning(pop)

namespace {

bool readFile(const std::string& path, std::vector<std::uint8_t>& bytes)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        std::fprintf(stderr, "mr_draco_encode: cannot open '%s'\n", path.c_str());
        return false;
    }
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    if (size < 0) {
        std::fprintf(stderr, "mr_draco_encode: cannot size '%s'\n", path.c_str());
        return false;
    }
    bytes.resize(static_cast<std::size_t>(size));
    if (size > 0) {
        stream.read(reinterpret_cast<char*>(bytes.data()), size);
    }
    return static_cast<bool>(stream) || stream.eof();
}

bool hasArgument(int argc, char** argv, const char* name)
{
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], name) == 0) {
            return true;
        }
    }
    return false;
}

bool option(int argc, char** argv, const char* name, std::string& value)
{
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], name) == 0) {
            value = argv[i + 1];
            return true;
        }
    }
    return false;
}

bool addAttribute(
    draco::Mesh& mesh,
    draco::GeometryAttribute::Type type,
    int components,
    const std::vector<std::uint8_t>& bytes,
    std::uint32_t vertexCount)
{
    draco::GeometryAttribute attribute;
    attribute.Init(type, nullptr, static_cast<std::uint8_t>(components),
        draco::DT_FLOAT32, false, static_cast<std::int64_t>(components) * sizeof(float), 0);
    const int id = mesh.AddAttribute(attribute, true, vertexCount);
    if (id < 0) {
        return false;
    }
    draco::PointAttribute* target = mesh.attribute(id);
    const float* values = reinterpret_cast<const float*>(bytes.data());
    for (std::uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
        target->SetAttributeValue(
            draco::AttributeValueIndex(vertex),
            values + static_cast<std::size_t>(vertex) * components);
    }
    return true;
}

}

int main(int argc, char** argv)
{
    std::string positionsPath;
    std::string normalsPath;
    std::string uvsPath;
    std::string indicesPath;
    std::string outputPath;
    std::string verticesText;
    if (!option(argc, argv, "--positions", positionsPath) ||
        !option(argc, argv, "--normals", normalsPath) ||
        !option(argc, argv, "--uvs", uvsPath) ||
        !option(argc, argv, "--indices", indicesPath) ||
        !option(argc, argv, "--vertices", verticesText) ||
        !option(argc, argv, "--output", outputPath)) {
        std::fprintf(stderr,
            "Usage: mr_draco_encode --positions P.bin --normals N.bin --uvs UV.bin\n"
            "                       --indices I.bin --vertices COUNT --output OUT.drc\n");
        return 2;
    }
    const unsigned long parsedVertices = std::strtoul(verticesText.c_str(), nullptr, 10);
    if (parsedVertices == 0) {
        std::fprintf(stderr, "mr_draco_encode: --vertices must be positive\n");
        return 2;
    }
    const std::uint32_t vertexCount = static_cast<std::uint32_t>(parsedVertices);

    std::vector<std::uint8_t> positions;
    std::vector<std::uint8_t> normals;
    std::vector<std::uint8_t> uvs;
    std::vector<std::uint8_t> indices;
    if (!readFile(positionsPath, positions) || !readFile(normalsPath, normals) ||
        !readFile(uvsPath, uvs) || !readFile(indicesPath, indices)) {
        return 1;
    }
    if (positions.size() != static_cast<std::size_t>(vertexCount) * 3 * sizeof(float) ||
        normals.size() != static_cast<std::size_t>(vertexCount) * 3 * sizeof(float) ||
        uvs.size() != static_cast<std::size_t>(vertexCount) * 2 * sizeof(float) ||
        indices.size() % (3 * sizeof(std::uint32_t)) != 0) {
        std::fprintf(stderr, "mr_draco_encode: input sizes do not match --vertices or are not triangle indices\n");
        return 2;
    }

    draco::Mesh mesh;
    mesh.set_num_points(vertexCount);
    const std::size_t indexCount = indices.size() / sizeof(std::uint32_t);
    mesh.SetNumFaces(indexCount / 3);
    const std::uint32_t* indexValues = reinterpret_cast<const std::uint32_t*>(indices.data());
    for (std::size_t face = 0; face < indexCount / 3; ++face) {
        draco::Mesh::Face triangle;
        for (int corner = 0; corner < 3; ++corner) {
            const std::uint32_t index = indexValues[face * 3 + static_cast<std::size_t>(corner)];
            if (index >= vertexCount) {
                std::fprintf(stderr, "mr_draco_encode: index %u is out of range\n", index);
                return 2;
            }
            triangle[corner] = draco::PointIndex(index);
        }
        mesh.SetFace(draco::FaceIndex(static_cast<std::uint32_t>(face)), triangle);
    }

    if (!addAttribute(mesh, draco::GeometryAttribute::POSITION, 3, positions, vertexCount) ||
        !addAttribute(mesh, draco::GeometryAttribute::NORMAL, 3, normals, vertexCount) ||
        !addAttribute(mesh, draco::GeometryAttribute::TEX_COORD, 2, uvs, vertexCount)) {
        std::fprintf(stderr, "mr_draco_encode: could not add attributes\n");
        return 1;
    }

    draco::Encoder encoder;
    encoder.SetAttributeQuantization(draco::GeometryAttribute::POSITION, 0);
    encoder.SetAttributeQuantization(draco::GeometryAttribute::NORMAL, 0);
    encoder.SetAttributeQuantization(draco::GeometryAttribute::TEX_COORD, 0);
    draco::EncoderBuffer buffer;
    const draco::Status status = encoder.EncodeMeshToBuffer(mesh, &buffer);
    if (!status.ok()) {
        std::fprintf(stderr, "mr_draco_encode: encode failed: %s\n", status.error_msg());
        return 1;
    }

    std::ofstream output(outputPath, std::ios::binary);
    if (!output) {
        std::fprintf(stderr, "mr_draco_encode: cannot write '%s'\n", outputPath.c_str());
        return 1;
    }
    output.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    if (!output) {
        std::fprintf(stderr, "mr_draco_encode: write failed\n");
        return 1;
    }

    const double rawBytes = static_cast<double>(
        positions.size() + normals.size() + uvs.size() + indices.size());
    std::printf("Draco encode: %u vertices, %zu indices, %.1f KiB raw -> %.1f KiB drc (%.1f%%)\n",
        vertexCount, indexCount, rawBytes / 1024.0,
        static_cast<double>(buffer.size()) / 1024.0,
        rawBytes > 0.0 ? 100.0 * static_cast<double>(buffer.size()) / rawBytes : 0.0);
    return 0;
}
