#pragma once

// Shared internals for the Renderer pass recording modules. The pass bodies
// live in pass_shadow.cpp / pass_post.cpp / pass_environment.cpp; what they
// still share with renderer.cpp (sky dimensions, sky colours and the material
// uniform packer) sits here so the split needs no renderer.h surface.

#include "asset/gltf.h"
#include "gpu/device.h"
#include "gpu/resources.h"
#include "render/shader_types.h"

#include <SDL3/SDL_gpu.h>
#include <glm/vec3.hpp>

#include <cstdint>
#include <string>

namespace mr {

// The background and the IBL sources are generated on the GPU from the same
// analytic sky, so no HDR asset is required and reflections cannot disagree
// with what is drawn behind the scene.
inline constexpr std::uint32_t kCubeFaceCount = 6;
inline constexpr std::uint32_t kSkyCubeSize = 512;
inline constexpr std::uint32_t kSkyCubeMipLevels = 8;
inline constexpr std::uint32_t kIrradianceCubeSize = 32;
inline constexpr std::uint32_t kIrradianceSourceMip = 2;
inline constexpr std::uint32_t kPrefilterSize = 128;
inline constexpr std::uint32_t kPrefilterMipLevels = 8;
inline constexpr std::uint32_t kBrdfLutSize = 256;
inline constexpr SDL_GPUTextureFormat kHdrFormat =
    SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

inline const glm::vec3 kSkyZenith(0.055f, 0.11f, 0.22f);
inline const glm::vec3 kSkyHorizon(0.44f, 0.53f, 0.66f);
inline const glm::vec3 kGroundColor(0.055f, 0.062f, 0.075f);

shader::SceneMaterialPS makeMaterialUniform(const asset::Material& material);

}
