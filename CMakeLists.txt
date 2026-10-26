cmake_minimum_required(VERSION 3.25)

if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
endif()

if(MSVC)
  # Replace the default /W3 with /W4 (added on the interface target) and keep
  # the static CRT selection free of CMake's default /MD flag.
  set(CMAKE_CXX_FLAGS_INIT "/DWIN32 /D_WINDOWS /GR /EHsc")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(mr LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(ktx CONFIG REQUIRED)
find_package(draco CONFIG REQUIRED)

# tinygltf v3 has no exported CMake package; resolve its headers through vcpkg.
find_path(MR_TINYGLTF_INCLUDE_DIR
  NAMES tiny_gltf.h
  HINTS
    "${VCPKG_INSTALLED_DIR}/x64-windows-static/include"
    "$ENV{VCPKG_ROOT}/installed/x64-windows-static/include"
)
if(NOT MR_TINYGLTF_INCLUDE_DIR)
  message(FATAL_ERROR "tiny_gltf.h not found. Install tinygltf through vcpkg.")
endif()
message(STATUS "mr: tinygltf headers = ${MR_TINYGLTF_INCLUDE_DIR}")

# Slang is a host dependency and is only used at build time.
if(NOT SLANGC_EXECUTABLE)
  find_program(SLANGC_EXECUTABLE
    NAMES slangc slangc.exe
    HINTS
      "${VCPKG_INSTALLED_DIR}/x64-windows/tools/shader-slang"
      "$ENV{VCPKG_ROOT}/installed/x64-windows/tools/shader-slang"
      "$ENV{VCPKG_ROOT}/packages/shader-slang_x64-windows/tools/shader-slang"
  )
endif()
if(NOT SLANGC_EXECUTABLE)
  message(FATAL_ERROR "slangc not found. Install the shader-slang host dependency through vcpkg.")
endif()
message(STATUS "mr: slangc = ${SLANGC_EXECUTABLE}")

add_library(mr_build_options INTERFACE)
target_compile_features(mr_build_options INTERFACE cxx_std_23)
target_compile_definitions(mr_build_options INTERFACE GLM_FORCE_RADIANS GLM_FORCE_DEPTH_ZERO_TO_ONE)
if(MSVC)
  target_compile_options(mr_build_options INTERFACE /W4 /permissive- /utf-8)
endif()

# ---------------------------------------------------------------------------
# Offline shader compilation
# ---------------------------------------------------------------------------

set(MR_SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(MR_SHADER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/shaders")
set(MR_SHADER_INCLUDE_DIR "${MR_SHADER_SOURCE_DIR}/include")
set(MR_SHADER_OUTPUTS)

set(MR_SHADER_DEBUG_FLAGS)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  list(APPEND MR_SHADER_DEBUG_FLAGS -g)
endif()

file(GLOB MR_SHADER_HEADERS CONFIGURE_DEPENDS "${MR_SHADER_INCLUDE_DIR}/*.slang")

function(mr_add_shader_variant shader_name stage entry)
  set(source "${MR_SHADER_SOURCE_DIR}/${shader_name}.slang")
  if(stage STREQUAL "vertex")
    set(stage_suffix "vert")
  elseif(stage STREQUAL "fragment")
    set(stage_suffix "frag")
  else()
    set(stage_suffix "${stage}")
  endif()
  foreach(target_format IN ITEMS dxil spv)
    if(target_format STREQUAL "dxil")
      set(slang_target dxil)
    else()
      set(slang_target spirv)
    endif()

    set(output "${MR_SHADER_OUTPUT_DIR}/${shader_name}.${stage_suffix}.${target_format}")
    set(depfile "${output}.d")

    add_custom_command(
      OUTPUT "${output}"
      COMMAND "${SLANGC_EXECUTABLE}"
        -target "${slang_target}"
        -profile sm_6_0
        -entry "${entry}"
        -stage "${stage}"
        -matrix-layout-column-major
        -I "${MR_SHADER_INCLUDE_DIR}"
        -depfile "${depfile}"
        ${MR_SHADER_DEBUG_FLAGS}
        -o "${output}"
        "${source}"
      DEPFILE "${depfile}"
      DEPENDS "${source}" ${MR_SHADER_HEADERS}
      COMMENT "slangc ${shader_name}.slang ${stage}/${entry} -> ${target_format}"
      VERBATIM
    )
    list(APPEND MR_SHADER_OUTPUTS "${output}")
  endforeach()
  set(MR_SHADER_OUTPUTS ${MR_SHADER_OUTPUTS} PARENT_SCOPE)
endfunction()

mr_add_shader_variant(scene vertex VSMain)
mr_add_shader_variant(scene_morph vertex VSMain)
mr_add_shader_variant(scene_skin vertex VSMain)
mr_add_shader_variant(scene_skin_morph vertex VSMain)
mr_add_shader_variant(scene fragment PSMain)
mr_add_shader_variant(oit fragment PSMain)
mr_add_shader_variant(shadow vertex VSMain)
mr_add_shader_variant(shadow_morph vertex VSMain)
mr_add_shader_variant(shadow_skin vertex VSMain)
mr_add_shader_variant(shadow_skin_morph vertex VSMain)
mr_add_shader_variant(shadow fragment PSMain)
mr_add_shader_variant(sky vertex VSMain)
mr_add_shader_variant(sky fragment PSMain)
mr_add_shader_variant(sky_cube vertex VSMain)
mr_add_shader_variant(sky_cube fragment PSMain)
mr_add_shader_variant(tonemap vertex VSMain)
mr_add_shader_variant(tonemap fragment PSMain)
mr_add_shader_variant(shadowmap_debug vertex VSMain)
mr_add_shader_variant(shadowmap_debug fragment PSMain)
mr_add_shader_variant(overlay_line vertex VSMain)
mr_add_shader_variant(overlay_line fragment PSMain)
mr_add_shader_variant(ibl_filter vertex VSMain)
mr_add_shader_variant(ibl_filter fragment PSMain)
mr_add_shader_variant(brdf_lut vertex VSMain)
mr_add_shader_variant(brdf_lut fragment PSMain)
mr_add_shader_variant(mip_filter compute CSMain)
mr_add_shader_variant(mip_copy vertex VSMain)
mr_add_shader_variant(mip_copy fragment FSMain)
mr_add_shader_variant(cull compute CSMain)
mr_add_shader_variant(bloom_prefilter vertex VSMain)
mr_add_shader_variant(bloom_prefilter fragment PSMain)
mr_add_shader_variant(bloom_downsample vertex VSMain)
mr_add_shader_variant(bloom_downsample fragment PSMain)
mr_add_shader_variant(bloom_upsample vertex VSMain)
mr_add_shader_variant(bloom_upsample fragment PSMain)
mr_add_shader_variant(fxaa vertex VSMain)
mr_add_shader_variant(fxaa fragment PSMain)

add_custom_target(mr_shaders ALL DEPENDS ${MR_SHADER_OUTPUTS})

# ---------------------------------------------------------------------------
# Targets
# ---------------------------------------------------------------------------

add_library(mr_core STATIC
  src/asset/animation.cpp
  src/asset/draco.cpp
  src/asset/gltf.cpp
  src/asset/ktx2.cpp
  src/asset/loader.cpp
  src/asset/morph.cpp
  src/asset/skinning.cpp
  src/asset/texture.cpp
  src/asset/tinygltf_impl.cpp
  src/core/log.cpp
  src/gpu/device.cpp
  src/platform/window.cpp
  src/render/camera.cpp
  src/render/cull.cpp
  src/render/mip.cpp
  src/render/renderer.cpp
)
target_include_directories(mr_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(mr_core SYSTEM PRIVATE "${MR_TINYGLTF_INCLUDE_DIR}")
target_link_libraries(mr_core PUBLIC mr_build_options SDL3::SDL3 PRIVATE glm::glm KTX::ktx draco::draco)

add_executable(mr src/app/main.cpp)
target_link_libraries(mr PRIVATE mr_core)

# Offline KTX2 fixture encoder; not linked into the runtime.
add_executable(mr_ktx2_encode tools/ktx2_encode.cpp)
target_link_libraries(mr_ktx2_encode PRIVATE mr_build_options KTX::ktx)

# Offline Draco fixture encoder; the runtime only links the decoder.
add_executable(mr_draco_encode tools/draco_encode.cpp)
target_link_libraries(mr_draco_encode PRIVATE mr_build_options draco::draco)

add_custom_target(mr_runtime_assets ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${MR_SHADER_OUTPUT_DIR}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets"
  COMMENT "Copying shaders and assets next to mr"
  VERBATIM
)
add_dependencies(mr_runtime_assets mr_shaders)
add_dependencies(mr mr_runtime_assets)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

enable_testing()

add_executable(mr_tests tests/test_math.cpp)
target_link_libraries(mr_tests PRIVATE mr_build_options glm::glm)
target_include_directories(mr_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_test(NAME mr_math COMMAND mr_tests)

add_executable(mr_asset_tests tests/test_gltf.cpp)
target_link_libraries(mr_asset_tests PRIVATE mr_core glm::glm)
target_compile_definitions(mr_asset_tests PRIVATE
  MR_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
  MR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
)
add_test(NAME mr_gltf COMMAND mr_asset_tests)

add_executable(mr_render_tests tests/test_render.cpp)
target_link_libraries(mr_render_tests PRIVATE mr_core glm::glm)
add_test(NAME mr_render COMMAND mr_render_tests)

add_executable(mr_loader_tests tests/test_loader.cpp)
target_link_libraries(mr_loader_tests PRIVATE mr_core glm::glm)
target_compile_definitions(mr_loader_tests PRIVATE
  MR_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
)
add_test(NAME mr_loader COMMAND mr_loader_tests)
