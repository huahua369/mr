#pragma once

// Shared helpers for generating and sampling image-based lighting.

static const float IBL_PI = 3.14159265359;

// Maps a cubemap face index (0..5 = +X,-X,+Y,-Y,+Z,-Z) and a face uv onto a
// direction, following the major-axis selection the sampler performs. uv.y = 0
// is the top row, matching SDL_GPU's cube layout.
float3 iblCubeFaceDirection(uint face, float2 uv)
{
    float s = uv.x * 2.0 - 1.0;
    float t = uv.y * 2.0 - 1.0;
    float3 direction;

    if (face == 0u) {
        direction = float3(1.0, -t, -s);
    } else if (face == 1u) {
        direction = float3(-1.0, -t, s);
    } else if (face == 2u) {
        direction = float3(s, 1.0, t);
    } else if (face == 3u) {
        direction = float3(s, -1.0, -t);
    } else if (face == 4u) {
        direction = float3(s, -t, 1.0);
    } else {
        direction = float3(-s, -t, -1.0);
    }

    return normalize(direction);
}

uint iblReverseBits(uint bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & uint(0x55555555)) << 1u) | ((bits & uint(0xAAAAAAAA)) >> 1u);
    bits = ((bits & uint(0x33333333)) << 2u) | ((bits & uint(0xCCCCCCCC)) >> 2u);
    bits = ((bits & uint(0x0F0F0F0F)) << 4u) | ((bits & uint(0xF0F0F0F0)) >> 4u);
    bits = ((bits & uint(0x00FF00FF)) << 8u) | ((bits & uint(0xFF00FF00)) >> 8u);
    return bits;
}

float iblRadicalInverse(uint bits)
{
    return float(iblReverseBits(bits)) * 2.3283064365386963e-10;
}

float2 iblHammersley(uint index, uint count)
{
    return float2(float(index) / float(count), iblRadicalInverse(index));
}

struct IblBasis
{
    float3 tangent;
    float3 bitangent;
};

IblBasis iblTangentBasis(float3 n)
{
    IblBasis basis;
    float3 up = abs(n.z) < 0.999 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
    basis.tangent = normalize(cross(up, n));
    basis.bitangent = cross(n, basis.tangent);
    return basis;
}

float3 iblCosineSampleHemisphere(float2 xi, float3 n)
{
    float phi = 2.0 * IBL_PI * xi.x;
    float cosTheta = sqrt(1.0 - xi.y);
    float sinTheta = sqrt(xi.y);

    IblBasis basis = iblTangentBasis(n);
    return normalize(
        basis.tangent * (cos(phi) * sinTheta) +
        basis.bitangent * (sin(phi) * sinTheta) +
        n * cosTheta);
}

float3 iblImportanceSampleGGX(float2 xi, float3 n, float roughness)
{
    float a = roughness * roughness;
    float phi = 2.0 * IBL_PI * xi.x;
    float cosTheta = sqrt((1.0 - xi.y) / max(1.0 + (a * a - 1.0) * xi.y, 1.0e-7));
    float sinTheta = sqrt(saturate(1.0 - cosTheta * cosTheta));
    float3 halfVector = float3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);

    IblBasis basis = iblTangentBasis(n);
    return normalize(
        basis.tangent * halfVector.x +
        basis.bitangent * halfVector.y +
        n * halfVector.z);
}

float iblGeometrySchlickGGX(float nDotV, float roughness)
{
    float k = roughness * roughness * 0.5;
    return nDotV / max(nDotV * (1.0 - k) + k, 1.0e-7);
}
