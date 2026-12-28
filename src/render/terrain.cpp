#include "render/terrain.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace mr::terrain {
namespace {

bool spacingPositive(const Desc& desc)
{
    return std::isfinite(desc.spacing) && desc.spacing > 0.0f;
}

bool inGridBounds(const Desc& desc, float x, float z)
{
    if (!spacingPositive(desc))
        return false;
    const float maxX = desc.originX + static_cast<float>(desc.heightWidth - 1u) * desc.spacing;
    const float maxZ = desc.originZ + static_cast<float>(desc.heightHeight - 1u) * desc.spacing;
    return x >= desc.originX && x <= maxX && z >= desc.originZ && z <= maxZ;
}

struct GridFraction
{
    std::uint32_t x0 = 0;
    std::uint32_t z0 = 0;
    std::uint32_t x1 = 0;
    std::uint32_t z1 = 0;
    float fx = 0.0f;
    float fz = 0.0f;
};

GridFraction gridFraction(const Desc& desc, float x, float z, bool clampToBorder)
{
    float gx = (x - desc.originX) / desc.spacing;
    float gz = (z - desc.originZ) / desc.spacing;
    const float maxX = static_cast<float>(desc.heightWidth - 1u);
    const float maxZ = static_cast<float>(desc.heightHeight - 1u);
    if (clampToBorder) {
        gx = std::clamp(gx, 0.0f, maxX);
        gz = std::clamp(gz, 0.0f, maxZ);
    }
    gx = std::clamp(gx, 0.0f, maxX);
    gz = std::clamp(gz, 0.0f, maxZ);
    const std::uint32_t ix = std::min(
        static_cast<std::uint32_t>(std::floor(gx)), desc.heightWidth - 2u);
    const std::uint32_t iz = std::min(
        static_cast<std::uint32_t>(std::floor(gz)), desc.heightHeight - 2u);
    GridFraction result;
    result.x0 = ix;
    result.z0 = iz;
    result.x1 = ix + 1u;
    result.z1 = iz + 1u;
    result.fx = gx - static_cast<float>(ix);
    result.fz = gz - static_cast<float>(iz);
    return result;
}

float bilinear(const Desc& desc, const GridFraction& f)
{
    const auto sample = [&](std::uint32_t x, std::uint32_t z) {
        return desc.heights[static_cast<std::size_t>(z) * desc.heightWidth + x];
    };
    const float h00 = sample(f.x0, f.z0);
    const float h10 = sample(f.x1, f.z0);
    const float h01 = sample(f.x0, f.z1);
    const float h11 = sample(f.x1, f.z1);
    const float top = h00 + (h10 - h00) * f.fx;
    const float bottom = h01 + (h11 - h01) * f.fx;
    return top + (bottom - top) * f.fz;
}

void appendRect(Geometry& geometry, std::uint32_t level, float cellSize,
    float morphOuterCells, int x0, int z0, int x1, int z1)
{
    for (int bz = z0; bz < z1; bz += static_cast<int>(kBlockCells)) {
        const int bz1 = std::min(bz + static_cast<int>(kBlockCells), z1);
        for (int bx = x0; bx < x1; bx += static_cast<int>(kBlockCells)) {
            const int bx1 = std::min(bx + static_cast<int>(kBlockCells), x1);
            Block block;
            block.level = level;
            block.x0 = static_cast<float>(bx);
            block.z0 = static_cast<float>(bz);
            block.x1 = static_cast<float>(bx1);
            block.z1 = static_cast<float>(bz1);
            block.cellSize = cellSize;
            block.firstIndex = static_cast<std::uint32_t>(geometry.indices.size());
            const int width = bx1 - bx;
            const int height = bz1 - bz;
            const std::uint32_t base =
                static_cast<std::uint32_t>(geometry.vertices.size());
            for (int j = 0; j <= height; ++j) {
                for (int i = 0; i <= width; ++i) {
                    Vertex vertex;
                    vertex.cellX = static_cast<float>(bx + i);
                    vertex.cellZ = static_cast<float>(bz + j);
                    vertex.cellSize = cellSize;
                    vertex.outerCells = morphOuterCells;
                    geometry.vertices.push_back(vertex);
                }
            }
            const std::uint32_t row = static_cast<std::uint32_t>(width + 1);
            for (int j = 0; j < height; ++j) {
                for (int i = 0; i < width; ++i) {
                    const std::uint32_t v00 =
                        base + static_cast<std::uint32_t>(j) * row + static_cast<std::uint32_t>(i);
                    const std::uint32_t v10 = v00 + 1u;
                    const std::uint32_t v01 = v00 + row;
                    const std::uint32_t v11 = v01 + 1u;
                    geometry.indices.push_back(v00);
                    geometry.indices.push_back(v10);
                    geometry.indices.push_back(v01);
                    geometry.indices.push_back(v10);
                    geometry.indices.push_back(v11);
                    geometry.indices.push_back(v01);
                }
            }
            block.indexCount =
                static_cast<std::uint32_t>(geometry.indices.size()) - block.firstIndex;
            geometry.blocks.push_back(block);
        }
    }
}

} // namespace

void buildGeometry(const Desc& desc, Geometry& geometry)
{
    geometry.vertices.clear();
    geometry.indices.clear();
    geometry.blocks.clear();
    if (desc.spacing <= 0.0f || !std::isfinite(desc.spacing))
        return;

    // Ring radii in cells of each level: outer_0 = ring, and every following
    // ring picks up where the previous world radius ends, so the finer ring's
    // outer boundary and the coarser ring's inner boundary are the same line.
    std::array<std::uint32_t, kClipmapLevels> outerCells{};
    outerCells[0] = kRingCells;
    for (std::uint32_t level = 1; level < kClipmapLevels; ++level)
        outerCells[level] = outerCells[level - 1] / 2u + kRingCells;

    for (std::uint32_t level = 0; level < kClipmapLevels; ++level) {
        const float cellSize =
            desc.spacing * static_cast<float>(1u << level);
        const int outer = static_cast<int>(outerCells[level]);
        const int inner =
            level == 0u ? 0 : static_cast<int>(outerCells[level - 1] / 2u);
        // Only finer levels morph toward the coarser grid at their outer edge.
        const float morph = level + 1u < kClipmapLevels
            ? static_cast<float>(outerCells[level])
            : 0.0f;
        if (inner == 0) {
            appendRect(geometry, level, cellSize, morph, -outer, -outer, outer, outer);
        } else {
            appendRect(geometry, level, cellSize, morph, -outer, -outer, outer, -inner);
            appendRect(geometry, level, cellSize, morph, -outer, inner, outer, outer);
            appendRect(geometry, level, cellSize, morph, -outer, -inner, -inner, inner);
            appendRect(geometry, level, cellSize, morph, inner, -inner, outer, inner);
        }
    }
}

bool Data::sampleHeight(float x, float z, float& outHeight) const
{
    if (!inGridBounds(desc, x, z))
        return false;
    outHeight = bilinear(desc, gridFraction(desc, x, z, false));
    return true;
}

float Data::sampleHeightClamped(float x, float z) const
{
    return bilinear(desc, gridFraction(desc, x, z, true));
}

glm::vec3 Data::normalAt(float x, float z) const
{
    const float eps = std::max(desc.spacing * 0.5f,
        std::max(extentX(), extentZ()) * 1.0e-5f);
    const float left = sampleHeightClamped(x - eps, z);
    const float right = sampleHeightClamped(x + eps, z);
    const float down = sampleHeightClamped(x, z - eps);
    const float up = sampleHeightClamped(x, z + eps);
    const float dx = (right - left) / (2.0f * eps);
    const float dz = (up - down) / (2.0f * eps);
    const glm::vec3 normal(-dx, 1.0f, -dz);
    const float length = glm::length(normal);
    return length > 0.0f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
}

bool Data::raycast(const glm::vec3& origin, const glm::vec3& normalizedDirection,
    Result& out) const
{
    const float minX = desc.originX;
    const float maxX = desc.originX + extentX();
    const float minZ = desc.originZ;
    const float maxZ = desc.originZ + extentZ();
    const float minY = minHeight;
    const float maxY = maxHeight;

    // Slab intersection with the terrain's world AABB, including the height
    // span, so a march never leaves the field it is testing.
    float tMin = 0.0f;
    float tMax = std::numeric_limits<float>::infinity();
    const float o[3] = { origin.x, origin.y, origin.z };
    const float d[3] = { normalizedDirection.x, normalizedDirection.y,
        normalizedDirection.z };
    const float boundsMin[3] = { minX, minY, minZ };
    const float boundsMax[3] = { maxX, maxY, maxZ };
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(d[axis]) < 1.0e-12f) {
            if (o[axis] < boundsMin[axis] || o[axis] > boundsMax[axis])
                return false;
            continue;
        }
        const float inv = 1.0f / d[axis];
        float t0 = (boundsMin[axis] - o[axis]) * inv;
        float t1 = (boundsMax[axis] - o[axis]) * inv;
        if (t0 > t1)
            std::swap(t0, t1);
        tMin = std::max(tMin, t0);
        tMax = std::min(tMax, t1);
        if (tMin > tMax)
            return false;
    }
    if (!(tMax >= 0.0f))
        return false;
    tMin = std::max(tMin, 0.0f);

    const auto samplePoint = [&](float t, float& height) {
        const float x = origin.x + normalizedDirection.x * t;
        const float z = origin.z + normalizedDirection.z * t;
        const float y = origin.y + normalizedDirection.y * t;
        height = sampleHeightClamped(x, z);
        return y - height;
    };

    // Fixed-step march in world metres, then bisection on the sign change. The
    // step is half a grid spacing so a ridge narrower than one cell cannot be
    // skipped; the pitch and normal use the bilinear height, matching
    // mr_terrain_sample_height.
    const float step = std::max(desc.spacing * 0.5f, 1.0e-4f);
    float previousT = tMin;
    float previousHeight = 0.0f;
    const float previousF = samplePoint(tMin, previousHeight);
    if (previousF <= 0.0f) {
        const glm::vec3 position = origin + normalizedDirection * tMin;
        out.t = tMin;
        out.position = position;
        out.normal = normalAt(position.x, position.z);
        out.uv = glm::vec2(
            (position.x - desc.originX) / std::max(extentX(), 1.0e-6f),
            (position.z - desc.originZ) / std::max(extentZ(), 1.0e-6f));
        return true;
    }

    for (float t = tMin + step; ; t += step) {
        const bool last = t >= tMax;
        const float currentT = last ? tMax : t;
        float currentHeight = 0.0f;
        const float currentF = samplePoint(currentT, currentHeight);
        if (currentF <= 0.0f) {
            float lo = previousT;
            float hi = currentT;
            for (int iteration = 0; iteration < 40; ++iteration) {
                const float mid = (lo + hi) * 0.5f;
                float height = 0.0f;
                if (samplePoint(mid, height) > 0.0f)
                    lo = mid;
                else
                    hi = mid;
            }
            const float hitT = (lo + hi) * 0.5f;
            const glm::vec3 position = origin + normalizedDirection * hitT;
            out.t = hitT;
            out.position = position;
            out.normal = normalAt(position.x, position.z);
            out.uv = glm::vec2(
                (position.x - desc.originX) / std::max(extentX(), 1.0e-6f),
                (position.z - desc.originZ) / std::max(extentZ(), 1.0e-6f));
            return true;
        }
        previousT = currentT;
        (void)currentF;
        (void)previousHeight;
        if (last || t > tMax)
            break;
    }
    return false;
}

namespace {

std::uint32_t readU32(const std::uint8_t* data)
{
    std::uint32_t value = 0;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

float readF32(const std::uint8_t* data)
{
    float value = 0.0f;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

} // namespace

bool parseTbin(const std::uint8_t* data, std::size_t size, Desc& out,
    std::string& error)
{
    constexpr std::size_t kHeaderBytes = 72;
    if (!data || size < kHeaderBytes) {
        error = "truncated MTR1 header.";
        return false;
    }
    if (std::memcmp(data, "MTR1", 4) != 0) {
        error = "bad MTR1 magic.";
        return false;
    }
    Desc parsed;
    parsed.heightWidth = readU32(data + 4);
    parsed.heightHeight = readU32(data + 8);
    parsed.splatWidth = readU32(data + 12);
    parsed.splatHeight = readU32(data + 16);
    parsed.layerCount = readU32(data + 20);
    const std::uint32_t reserved = readU32(data + 24);
    parsed.spacing = readF32(data + 28);
    parsed.originX = readF32(data + 32);
    parsed.originZ = readF32(data + 36);
    for (std::uint32_t layer = 0; layer < kMaxLayers; ++layer) {
        parsed.tiling[layer] = readF32(data + 40 + 4 * layer);
        parsed.roughness[layer] = readF32(data + 56 + 4 * layer);
    }
    if (reserved != 0u) {
        error = "MTR1 reserved field must be zero.";
        return false;
    }
    if (parsed.heightWidth < 2u || parsed.heightWidth > kMaxHeight ||
        parsed.heightHeight < 2u || parsed.heightHeight > kMaxHeight ||
        static_cast<std::uint64_t>(parsed.heightWidth) * parsed.heightHeight >
            static_cast<std::uint64_t>(kMaxHeight) * kMaxHeight) {
        error = "MTR1 height dimensions must be 2..2048 with at most 2048*2048 samples.";
        return false;
    }
    if (parsed.splatWidth < 1u || parsed.splatWidth > kMaxSplat ||
        parsed.splatHeight < 1u || parsed.splatHeight > kMaxSplat) {
        error = "MTR1 splat dimensions must be 1..1024.";
        return false;
    }
    if (parsed.layerCount < 1u || parsed.layerCount > kMaxLayers) {
        error = "MTR1 layer_count must be 1..4.";
        return false;
    }
    if (!std::isfinite(parsed.spacing) || parsed.spacing <= 0.0f) {
        error = "MTR1 spacing must be finite and positive.";
        return false;
    }
    if (!std::isfinite(parsed.originX) || !std::isfinite(parsed.originZ)) {
        error = "MTR1 origin must be finite.";
        return false;
    }
    for (std::uint32_t layer = 0; layer < kMaxLayers; ++layer) {
        if (!std::isfinite(parsed.tiling[layer]) || parsed.tiling[layer] <= 0.0f) {
            error = "MTR1 layer_tiling must be finite and positive.";
            return false;
        }
        if (!std::isfinite(parsed.roughness[layer])) {
            error = "MTR1 layer_roughness must be finite.";
            return false;
        }
    }
    const std::size_t heightSamples =
        static_cast<std::size_t>(parsed.heightWidth) * parsed.heightHeight;
    const std::size_t splatBytes =
        static_cast<std::size_t>(parsed.splatWidth) * parsed.splatHeight * 4u;
    if (size != kHeaderBytes + heightSamples * sizeof(float) + splatBytes) {
        error = "MTR1 payload size does not match its header.";
        return false;
    }
    const std::uint8_t* heightBytes = data + kHeaderBytes;
    parsed.heights.resize(heightSamples);
    std::memcpy(parsed.heights.data(), heightBytes, heightSamples * sizeof(float));
    for (std::size_t index = 0; index < heightSamples; ++index) {
        if (!std::isfinite(parsed.heights[index])) {
            error = "MTR1 heights must be finite.";
            return false;
        }
    }
    parsed.splat.assign(heightBytes + heightSamples * sizeof(float),
        heightBytes + heightSamples * sizeof(float) + splatBytes);
    out = std::move(parsed);
    return true;
}

} // namespace mr::terrain
