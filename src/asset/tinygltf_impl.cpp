// Single translation unit for tinygltf and stb_image implementations.
#pragma warning(push, 0)

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO

#include <stb_image.h>
#include <tiny_gltf.h>

#pragma warning(pop)
