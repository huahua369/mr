cmake_minimum_required(VERSION 3.25)

option(MR_EDITOR_RELEASE_ONLY "Configure only the standalone Windows editor release" OFF)
if(MR_EDITOR_RELEASE_ONLY)
  # A failed reconfigure must not leave the previous editor install manifest usable.
  file(REMOVE "${CMAKE_BINARY_DIR}/editor-payload.txt")
endif()

if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
endif()

if(MSVC)
  # Replace the default /W3 with /W4 (added on the interface target) and keep
  # the static CRT selection free of CMake's default /MD flag.
  set(CMAKE_CXX_FLAGS_INIT "/DWIN32 /D_WINDOWS /GR /EHsc")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Ninja records a header dependency only when cl's /showIncludes output language
# matches the prefix CMake bakes into the tree at configure time. A tree that is
# configured from one shell and built from another (a Chinese VS install answers
# in Chinese unless VSLANG is set) records nothing, and stale objects then get
# linked against new headers. Pin both sides to English: the launcher sets VSLANG
# for every compile, and the prefix is fixed again after project() because the
# detection that produces it does not go through the launcher.
if(CMAKE_GENERATOR STREQUAL "Ninja" AND CMAKE_HOST_WIN32)
  set(CMAKE_C_COMPILER_LAUNCHER
    "${CMAKE_COMMAND}" -E env VSLANG=1033 ${CMAKE_C_COMPILER_LAUNCHER})
  set(CMAKE_CXX_COMPILER_LAUNCHER
    "${CMAKE_COMMAND}" -E env VSLANG=1033 ${CMAKE_CXX_COMPILER_LAUNCHER})
endif()

project(mr VERSION 0.1.0 LANGUAGES C CXX)

if(MSVC AND CMAKE_GENERATOR STREQUAL "Ninja")
  set(CMAKE_CL_SHOWINCLUDES_PREFIX "Note: including file: ")
endif()

if(MR_EDITOR_RELEASE_ONLY AND
    (NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64"))
  message(FATAL_ERROR "MR_EDITOR_RELEASE_ONLY requires a Windows x64 compiler target.")
endif()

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
# vcpkg's package is KtxConfig.cmake; the import target is still KTX::ktx.
find_package(Ktx CONFIG REQUIRED)
find_package(draco CONFIG REQUIRED)

# Offline DXIL products are checked by the DirectX validator at build time.
if(WIN32)
  # Host packages do not live on the target triplet's package path.
  file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" MR_VCPKG_ROOT_CMAKE)
  find_package(directx-dxc CONFIG REQUIRED
    HINTS
      "${VCPKG_INSTALLED_DIR}/x64-windows/share/directx-dxc"
      "${MR_VCPKG_ROOT_CMAKE}/installed/x64-windows/share/directx-dxc"
  )
  # vcpkg's directx-dxc config misspells IMPORTED_LOCATION_RELEASE on
  # Microsoft::DXIL; both configurations name the same file, so read DEBUG.
  get_target_property(MR_DXIL_DLL Microsoft::DXIL IMPORTED_LOCATION_DEBUG)
  if(NOT MR_DXIL_DLL OR MR_DXIL_DLL MATCHES "-NOTFOUND$")
    get_target_property(MR_DXIL_DLL Microsoft::DXIL IMPORTED_LOCATION_RELEASE)
  endif()
  if(NOT MR_DXIL_DLL OR MR_DXIL_DLL MATCHES "-NOTFOUND$")
    message(FATAL_ERROR "dxil.dll was not exposed by directx-dxc's Microsoft::DXIL target.")
  endif()
  get_target_property(
    MR_DXC_INCLUDE_DIR Microsoft::DirectXShaderCompiler INTERFACE_INCLUDE_DIRECTORIES)
  message(STATUS "mr: dxil.dll = ${MR_DXIL_DLL}")
endif()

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

# Slang is a host dependency and is only used at build time. Host tools land
# under the host triplet, which is x64-windows on Windows and equals the target
# triplet everywhere else.
if(WIN32)
  set(MR_HOST_TRIPLET "x64-windows")
else()
  set(MR_HOST_TRIPLET "${VCPKG_TARGET_TRIPLET}")
endif()
if(NOT SLANGC_EXECUTABLE)
  find_program(SLANGC_EXECUTABLE
    NAMES slangc slangc.exe
    HINTS
      "${VCPKG_INSTALLED_DIR}/${MR_HOST_TRIPLET}/tools/shader-slang"
      "$ENV{VCPKG_ROOT}/installed/${MR_HOST_TRIPLET}/tools/shader-slang"
      "$ENV{VCPKG_ROOT}/packages/shader-slang_${MR_HOST_TRIPLET}/tools/shader-slang"
  )
endif()
if(NOT SLANGC_EXECUTABLE)
  message(FATAL_ERROR "slangc not found. Install the shader-slang host dependency through vcpkg.")
endif()
message(STATUS "mr: slangc = ${SLANGC_EXECUTABLE}")

# slangc lowers metallib through Xcode's downstream Metal compiler, so a
# missing toolchain has to fail at configure time instead of at build time.
if(APPLE)
  find_program(MR_XCRUN_EXECUTABLE xcrun)
  if(NOT MR_XCRUN_EXECUTABLE)
    message(FATAL_ERROR "xcrun not found. Install Xcode or the Command Line Tools (xcode-select --install) to build Metal shader products.")
  endif()
  execute_process(
    COMMAND "${MR_XCRUN_EXECUTABLE}" --find metal
    RESULT_VARIABLE MR_METAL_RESULT
    OUTPUT_VARIABLE MR_METAL_PATH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT MR_METAL_RESULT EQUAL 0 OR NOT MR_METAL_PATH)
    message(FATAL_ERROR "xcrun cannot find the Metal compiler. Install Xcode or the Command Line Tools (xcode-select --install); slangc needs the 'metal' downstream compiler to emit metallib products.")
  endif()
  message(STATUS "mr: metal compiler = ${MR_METAL_PATH}")
endif()

add_library(mr_build_options INTERFACE)
target_compile_features(mr_build_options INTERFACE cxx_std_23)
target_compile_definitions(mr_build_options INTERFACE GLM_FORCE_RADIANS GLM_FORCE_DEPTH_ZERO_TO_ONE)
if(MSVC)
  target_compile_options(mr_build_options INTERFACE /W4 /permissive- /utf-8)
endif()

if(WIN32)
  add_executable(mr_dxil_validate tools/dxil_validate.cpp)
  target_link_libraries(mr_dxil_validate PRIVATE mr_build_options)
  target_include_directories(mr_dxil_validate PRIVATE "${MR_DXC_INCLUDE_DIR}")
endif()

# ---------------------------------------------------------------------------
# Offline shader compilation
# ---------------------------------------------------------------------------

set(MR_SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(MR_SHADER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/shaders")
set(MR_SHADER_INCLUDE_DIR "${MR_SHADER_SOURCE_DIR}/include")
set(MR_SHADER_OUTPUTS)
set(MR_SHADER_DXIL_OUTPUTS)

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
  # slangc -target dxil exits 0 without writing a file off Windows, so the DXIL
  # products and their build-time validator stay Windows-only. Apple ships only
  # metallib: the Metal toolchain lives in Xcode, and there is no MSL-only
  # fallback (M4-03). Everything else builds SPIR-V.
  if(APPLE)
    set(format_targets metallib)
  elseif(WIN32)
    set(format_targets dxil spv)
  else()
    set(format_targets spv)
  endif()
  foreach(target_format IN ITEMS ${format_targets})
    if(target_format STREQUAL "dxil")
      set(slang_target dxil)
    elseif(target_format STREQUAL "spv")
      set(slang_target spirv)
    else()
      set(slang_target metallib)
    endif()

    set(output "${MR_SHADER_OUTPUT_DIR}/${shader_name}.${stage_suffix}.${target_format}")
    set(depfile "${output}.d")

    # Slang renames every SPIR-V entry point to "main"; SDL forwards
    # createInfo.entrypoint into VkPipelineShaderStageCreateInfo::pName, so the
    # SPIR-V products have to keep the source name. __HLSL__ is defined for both
    # targets, so the combined-sampler branch needs its own define. Metal keeps
    # the source entry name and uses separate [[texture]]/[[sampler]] bindings
    # by default; MR_METAL only renumbers the declarations whose Slang Metal
    # register index would otherwise collide with SDL's buffer/texture order.
    set(format_flags "")
    if(target_format STREQUAL "spv")
      set(format_flags -fvk-use-entrypoint-name -DMR_VULKAN)
    elseif(target_format STREQUAL "metallib")
      set(format_flags -DMR_METAL)
    endif()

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
        ${format_flags}
        ${MR_SHADER_DEBUG_FLAGS}
        -o "${output}"
        "${source}"
      DEPFILE "${depfile}"
      DEPENDS "${source}" ${MR_SHADER_HEADERS}
      COMMENT "slangc ${shader_name}.slang ${stage}/${entry} -> ${target_format}"
      VERBATIM
    )
    list(APPEND MR_SHADER_OUTPUTS "${output}")
    if(target_format STREQUAL "dxil")
      list(APPEND MR_SHADER_DXIL_OUTPUTS "${output}")
    endif()
  endforeach()
  set(MR_SHADER_OUTPUTS ${MR_SHADER_OUTPUTS} PARENT_SCOPE)
  set(MR_SHADER_DXIL_OUTPUTS ${MR_SHADER_DXIL_OUTPUTS} PARENT_SCOPE)
endfunction()

mr_add_shader_variant(scene vertex VSMain)
mr_add_shader_variant(scene_morph vertex VSMain)
mr_add_shader_variant(scene_skin vertex VSMain)
mr_add_shader_variant(scene_skin_morph vertex VSMain)
mr_add_shader_variant(scene fragment PSMain)
mr_add_shader_variant(oit fragment PSMain)
mr_add_shader_variant(transmission fragment PSMain)
mr_add_shader_variant(scene_fp fragment PSMain)
mr_add_shader_variant(oit_fp fragment PSMain)
mr_add_shader_variant(transmission_fp fragment PSMain)
# Material tiers (M6-04): the same scene fragment entry compiled with a short
# material prefix. The variant function takes no defines, so the tier rides in
# the wrapper's own #define, which is also what keeps the shipped scene.slang
# byte-identical to the pre-M6-04 products.
mr_add_shader_variant(scene_mat0 fragment PSMain)
mr_add_shader_variant(scene_mat1 fragment PSMain)
mr_add_shader_variant(shadow vertex VSMain)
mr_add_shader_variant(shadow_morph vertex VSMain)
mr_add_shader_variant(shadow_skin vertex VSMain)
mr_add_shader_variant(shadow_skin_morph vertex VSMain)
mr_add_shader_variant(shadow fragment PSMain)
# Screen-space ambient occlusion (M6-03): the depth-normal prepass fragment
# stage, the two compute stages, and the six fragment twins that read the
# visibility buffer. The entries that existed before M6-03 are unaffected
# because all AO code sits behind MR_SCREEN_AO / MR_FORWARD_PLUS guards.
mr_add_shader_variant(prepass fragment PSMain)
mr_add_shader_variant(scene_ao fragment PSMain)
mr_add_shader_variant(scene_fp_ao fragment PSMain)
mr_add_shader_variant(oit_ao fragment PSMain)
mr_add_shader_variant(oit_fp_ao fragment PSMain)
mr_add_shader_variant(transmission_ao fragment PSMain)
mr_add_shader_variant(transmission_fp_ao fragment PSMain)
mr_add_shader_variant(ssao compute CSMain)
mr_add_shader_variant(ao_blur compute CSMain)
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
mr_add_shader_variant(sprite vertex VSMain)
mr_add_shader_variant(sprite fragment PSMain)
mr_add_shader_variant(ibl_filter vertex VSMain)
mr_add_shader_variant(ibl_filter fragment PSMain)
mr_add_shader_variant(brdf_lut vertex VSMain)
mr_add_shader_variant(brdf_lut fragment PSMain)
mr_add_shader_variant(mip_filter compute CSMain)
mr_add_shader_variant(mip_copy vertex VSMain)
mr_add_shader_variant(mip_copy fragment FSMain)
mr_add_shader_variant(cull compute CSMain)
mr_add_shader_variant(cluster_build compute CSMain)
mr_add_shader_variant(bloom_prefilter vertex VSMain)
mr_add_shader_variant(bloom_prefilter fragment PSMain)
mr_add_shader_variant(bloom_downsample vertex VSMain)
mr_add_shader_variant(bloom_downsample fragment PSMain)
mr_add_shader_variant(bloom_upsample vertex VSMain)
mr_add_shader_variant(bloom_upsample fragment PSMain)
mr_add_shader_variant(fxaa vertex VSMain)
mr_add_shader_variant(fxaa fragment PSMain)
# M16-01 temporal anti-aliasing resolve (opt-in, default off; requires MSAA 1).
mr_add_shader_variant(taa vertex VSMain)
mr_add_shader_variant(taa fragment PSMain)
# M22 terrain: the main stage with legacy, Forward+, AO and Forward+AO
# fragment variants (14 samplers each), the shared depth-normal prepass stage
# and the depth-only shadow stage.
mr_add_shader_variant(terrain vertex VSMain)
mr_add_shader_variant(terrain fragment PSMain)
mr_add_shader_variant(terrain_fp fragment PSMain)
mr_add_shader_variant(terrain_ao fragment PSMain)
mr_add_shader_variant(terrain_fp_ao fragment PSMain)
mr_add_shader_variant(terrain_prepass fragment PSMain)
mr_add_shader_variant(terrain_shadow vertex VSMain)
mr_add_shader_variant(terrain_shadow fragment PSMain)
# M23 particles: instanced billboard / velocity-stretch vertex stage and the
# atlas / soft-depth / procedural precipitation fragment stage.
mr_add_shader_variant(particle vertex VSMain)
mr_add_shader_variant(particle fragment PSMain)
mr_add_shader_variant(water vertex VSMain)
mr_add_shader_variant(water fragment PSMain)
mr_add_shader_variant(water_fp fragment PSMain)
mr_add_shader_variant(water_depth_copy vertex VSMain)
mr_add_shader_variant(water_depth_copy fragment PSMain)
# TreeGenStudio vegetation channel: original wind contract + baked bark texture.
mr_add_shader_variant(vegetation vertex VSMain)
mr_add_shader_variant(vegetation fragment PSMain)
mr_add_shader_variant(motion vertex VSMain)
mr_add_shader_variant(motion fragment PSMain)
mr_add_shader_variant(motion_skin vertex VSMain)
mr_add_shader_variant(motion_skin fragment PSMain)
mr_add_shader_variant(motion_morph vertex VSMain)
mr_add_shader_variant(motion_morph fragment PSMain)
mr_add_shader_variant(motion_skin_morph vertex VSMain)
mr_add_shader_variant(motion_skin_morph fragment PSMain)
mr_add_shader_variant(hzb_build compute CSMain)
mr_add_shader_variant(hzb_cull compute CSMain)

# CI (M4-05) reads the registered product list and the dxil.dll the build
# validated with instead of globbing the shader dir or guessing vcpkg's layout;
# the build dir also holds retired products with no .slang source.
set(MR_SHADER_MANIFEST_TEXT "")
foreach(shader_output IN LISTS MR_SHADER_OUTPUTS)
  get_filename_component(shader_output_name "${shader_output}" NAME)
  string(APPEND MR_SHADER_MANIFEST_TEXT "${shader_output_name}\n")
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/shader-manifest.txt" "${MR_SHADER_MANIFEST_TEXT}")
if(WIN32)
  file(WRITE "${CMAKE_BINARY_DIR}/ci-info.txt"
    "slangc=${SLANGC_EXECUTABLE}\ndxil_dll=${MR_DXIL_DLL}\n")
endif()

# Slang 2026.7.1 emits DXIL validator metadata 1.10 while the vcpkg dxil.dll
# shipped here supports at most 1.9; keep the check opt-in until the validator
# library is upgraded (the Vulkan backend consumes SPIR-V, not DXIL).
option(MR_DXIL_VALIDATE "Validate generated DXIL containers with dxil.dll" OFF)
if(WIN32 AND MR_DXIL_VALIDATE)
  list(LENGTH MR_SHADER_DXIL_OUTPUTS MR_DXIL_COUNT)
  set(MR_DXIL_STAMP "${MR_SHADER_OUTPUT_DIR}/dxil-validated.stamp")
  add_custom_command(
    OUTPUT "${MR_DXIL_STAMP}"
    COMMAND "$<TARGET_FILE:mr_dxil_validate>"
      --dxil "${MR_DXIL_DLL}"
      --selftest
      ${MR_SHADER_DXIL_OUTPUTS}
    COMMAND "${CMAKE_COMMAND}" -E touch "${MR_DXIL_STAMP}"
    DEPENDS mr_dxil_validate ${MR_SHADER_DXIL_OUTPUTS}
    COMMENT "Validating ${MR_DXIL_COUNT} DXIL container(s)"
    VERBATIM
  )
  add_custom_target(mr_shaders ALL DEPENDS ${MR_SHADER_OUTPUTS} "${MR_DXIL_STAMP}")
else()
  add_custom_target(mr_shaders ALL DEPENDS ${MR_SHADER_OUTPUTS})
endif()

# ---------------------------------------------------------------------------
# Targets
# ---------------------------------------------------------------------------

set(MR_CORE_SOURCES
  src/asset/animation.cpp
  src/asset/draco.cpp
  src/asset/gltf.cpp
  src/asset/ktx2.cpp
  src/asset/loader.cpp
  src/asset/merge.cpp
  src/asset/morph.cpp
  src/asset/pack.cpp
  src/asset/path.cpp
  src/asset/registry.cpp
  src/asset/skinning.cpp
  src/asset/texture.cpp
  src/asset/tinygltf_impl.cpp
  src/core/failure.cpp
  src/core/incident.cpp
  src/core/log.cpp
  src/gpu/device.cpp
  src/gpu/ledger.cpp
  src/gpu/upload_probe.cpp
  src/platform/window.cpp
  src/render/camera.cpp
  src/render/cluster.cpp
  src/render/cull.cpp
  src/render/mip.cpp
  src/render/pass_environment.cpp
  src/render/pass_particle.cpp
  src/render/pass_post.cpp
  src/render/pass_shadow.cpp
  src/render/pass_terrain.cpp
  src/render/pass_water.cpp
  src/render/particle.cpp
  src/render/terrain.cpp
  src/render/animation.cpp
  src/render/instance_groups.cpp
  src/render/pass_motion.cpp
  src/render/pass_instances.cpp
  src/render/pass_hzb.cpp
  src/render/water.cpp
  src/render/renderer.cpp
  src/render/shadow.cpp
  src/asset/gltf_write.cpp
)
add_library(mr_core STATIC ${MR_CORE_SOURCES})
target_include_directories(mr_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(mr_core SYSTEM PRIVATE "${MR_TINYGLTF_INCLUDE_DIR}")
# v1.4: the glTF writer (src/asset/gltf_write.cpp) serializes with
# nlohmann/json — header-only, so this stays an include-path link.
target_link_libraries(mr_core PUBLIC mr_build_options SDL3::SDL3 PRIVATE glm::glm KTX::ktx draco::draco nlohmann_json::nlohmann_json)

# ---------------------------------------------------------------------------
# The DLL form shares the host's SDL (M15-02)
# ---------------------------------------------------------------------------
# MrDesc.interop hands SDL_Window and SDL_GPUDevice pointers across the C ABI,
# and a handle only means something to the SDL runtime that created it. mr_core
# above is compiled against the static triplet, so linking it into mr.dll would
# put a second, private SDL copy inside the module and no host handle could
# cross. The DLL therefore links SDL3's import library from the dynamic triplet
# instead: the module and the host both call into the one SDL3.dll this build
# ships. mr_core itself does not move -- mr.exe, the tests and the static SDK
# keep the zero-DLL static form, so the frozen run package cannot change here.
if(WIN32 AND NOT MR_EDITOR_RELEASE_ONLY)
  set(MR_SDL3_DYNAMIC_ROOT "")
  foreach(candidate
      "${VCPKG_INSTALLED_DIR}/x64-windows"
      "$ENV{VCPKG_ROOT}/installed/x64-windows")
    if(EXISTS "${candidate}/lib/SDL3.lib" AND EXISTS "${candidate}/bin/SDL3.dll")
      set(MR_SDL3_DYNAMIC_ROOT "${candidate}")
      break()
    endif()
  endforeach()
  if(NOT MR_SDL3_DYNAMIC_ROOT)
    message(FATAL_ERROR
      "SDL3's dynamic triplet (x64-windows) was not found next to the static one. "
      "mr.dll links SDL3.dll so the module and its host can share one SDL runtime "
      "(MrDesc.interop); install SDL3 for the x64-windows triplet.")
  endif()
  # The env-derived candidate can carry backslashes; a raw "\s" inside the path
  # breaks the generated cmake_install.cmake's string escapes at install time.
  cmake_path(SET MR_SDL3_DYNAMIC_ROOT NORMALIZE "${MR_SDL3_DYNAMIC_ROOT}")
  add_library(mr_sdl3_dynamic UNKNOWN IMPORTED)
  set_target_properties(mr_sdl3_dynamic PROPERTIES
    IMPORTED_LOCATION "${MR_SDL3_DYNAMIC_ROOT}/lib/SDL3.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${MR_SDL3_DYNAMIC_ROOT}/include")
  set(MR_SDL3_DLL "${MR_SDL3_DYNAMIC_ROOT}/bin/SDL3.dll")
  message(STATUS "mr: SDL3.dll = ${MR_SDL3_DLL}")

  add_library(mr_core_dll STATIC ${MR_CORE_SOURCES})
  target_include_directories(mr_core_dll PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_include_directories(mr_core_dll SYSTEM PRIVATE "${MR_TINYGLTF_INCLUDE_DIR}")
  target_link_libraries(mr_core_dll PUBLIC mr_build_options mr_sdl3_dynamic
    PRIVATE glm::glm KTX::ktx draco::draco)
  set(MR_LIBMR_CORE mr_core_dll)
else()
  set(MR_LIBMR_CORE mr_core)
endif()

# ---------------------------------------------------------------------------
# vgui — embedded as a subdirectory.  We build it with the SDL3 backend and
# editor kit, but never its samples or install rules; the host exe links the
# static libs directly.  The submodule finds its own SDL3/glm/etc. targets
# through vcpkg's CMake configs, which this project already configures.
set(VGUI_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(VGUI_INSTALL OFF CACHE BOOL "" FORCE)
# editor kit is ON by default; chart is optional, keep ON for now (harfbuzz
# already pulled in).
if(MR_EDITOR_RELEASE_ONLY)
  set(VGUI_BUILD_CHART OFF)
  set(VGUI_BUILD_UI_DESIGN OFF)
  set(OVG_ENABLE_SAMPLE OFF)
endif()
add_subdirectory(external/vgui)
if(MR_EDITOR_RELEASE_ONLY)
  # The pinned OVG submodule otherwise writes its archive into its source tree.
  set_target_properties(libovg PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/external/vgui/third_party/ovg")
endif()
# The vendored ovg SDL3 renderer (third_party/ovg, compiled into both libovg
# and libvgui) emits two narrowing-warning families (C4267/C4838) under the
# SDL3 backend; the submodule ships as-is, so quiet those two IDs on its two
# targets only -- mr's own targets keep the full warning set.
if(MSVC)
  target_compile_options(libovg PRIVATE /wd4267 /wd4838)
  target_compile_options(libvgui PRIVATE /wd4267 /wd4838)
elseif(APPLE OR UNIX)
  # vgui/OVG upstream (071bf1e / c617885, synced 2026-12-28) now carries the
  # non-Windows guards (<dlfcn.h>, portable win_core/mapView, tess2 include
  # case and std::isnan qualification), so the old pinned-tree shims are gone.
  # Keep only the benign suppression flags that both GCC and Clang accept;
  # -Wno-absolute-value is dropped because GCC warns on it for C++ TUs.
  foreach(_vgui_target libovg libvgui)
    target_compile_options(${_vgui_target} PRIVATE
      -Wno-c++11-narrowing
      -Wno-braced-scalar-init
      -Wno-unused-value
      -Wno-nonportable-include-path
      -Wno-switch)
  endforeach()
  # Apple libc++ lacks floating-point std::from_chars, which the pinned vgui
  # editor kit uses to round-trip a to_chars-formatted offset. Probe the
  # toolchain and inject the shim only for that target when needed (M4-03).
  if(APPLE AND TARGET vgui_editor_kit)
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("
      #include <charconv>
      int main() {
        double value = 0.0;
        const char text[] = \"0.5\";
        return std::from_chars(text, text + 3, value).ec != std::errc{};
      }" MR_LIBCPP_HAS_FLOAT_FROM_CHARS)
    if(NOT MR_LIBCPP_HAS_FLOAT_FROM_CHARS)
      target_compile_options(vgui_editor_kit PRIVATE
        "-include" "${CMAKE_CURRENT_SOURCE_DIR}/tools/compat/libcxx_charconv.h")
    endif()
  endif()
endif()

# Temporary diagnostics (2026-11-22, MR_EDITOR_RTC_DIAG): ASAN instrumentation
# for the vgui 0c36451 property-grid UAF hunt. Build a separate tree with
# -DMR_EDITOR_RTC_DIAG=1 + the ASAN triplet (out/vcpkg-asan-triplet); remove
# once the UAF is fixed and re-verified.
if(MR_EDITOR_RTC_DIAG AND NOT MR_EDITOR_RELEASE_ONLY)
    foreach(_asan_tgt libvgui vgui_editor_kit mr_core mr_core_dll)
        target_compile_options(${_asan_tgt} PRIVATE /fsanitize=address)
    endforeach()
endif()

# The CLI lives under sample/ because the host owns the window and the event
# loop (M7-00 decision 2): this executable is an example host, not library code.
if(NOT MR_EDITOR_RELEASE_ONLY)
add_executable(mr sample/app/main.cpp)
target_link_libraries(mr PRIVATE mr_core)
# PROJECT_VERSION is the only hand-written version number in the tree; the log
# line and the PE resource below both derive from it.
target_compile_definitions(mr PRIVATE "MR_VERSION_STRING=\"${PROJECT_VERSION}\"")

if(WIN32)
  # rc.exe is only on PATH inside a Visual Studio environment (VsDevCmd or
  # vcvars64); every build entry point in out/ already goes through one.
  enable_language(RC)
  set(MR_RC_FILEFLAGS "0x0L")
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(MR_RC_FILEFLAGS "VS_FF_DEBUG")
  endif()
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/sample/app/mr.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/mr.rc" @ONLY)
  target_sources(mr PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mr.rc")
endif()
# The incident block records frames as mr.exe+0xoffset, which only becomes a
# function name through the link map. Release carries no usable PDB next to the
# shipped binary, so /MAP writes bin/mr.map; it adds a text file to bin/ and no
# library to the link line, which is what the license census reads.
if(MSVC)
  target_link_options(mr PRIVATE $<$<CONFIG:Release>:/MAP>)
endif()
endif()

# ---------------------------------------------------------------------------
# mr_editor — scenario editor host, E01+ milestone.
#
# A single SDL3 window hosts both the mr renderer (attached form,
# MR_PRESENT_HOST so mr hands back FBO textures) and the vgui editor kit
# (shell/outliner/property/viewport/command_stack).  The exe links mr_core
# and the two vgui static libs; no DLL mirror is shipped — the editor is
# a self-contained dev tool that always uses the static CRT form.
# The scene snapshot (v1.1) serializes with nlohmann/json; the imported
# target is directory-scoped to external/vgui, so the root re-finds it.
find_package(nlohmann_json CONFIG REQUIRED)
add_executable(mr_editor
  sample/editor/main.cpp
  sample/editor/outliner_bridge.cpp
  sample/editor/inspector_bridge.cpp
  sample/editor/gizmo_bridge.cpp
  sample/editor/commands.cpp
  sample/editor/asset_bridge.cpp
  sample/editor/timeline_bridge.cpp
  sample/editor/scene_document.cpp
  sample/editor/physics_bridge.cpp
)
target_link_libraries(mr_editor
  PRIVATE
    mr_core
    vgui::vgui
    vgui::editor_kit
    nlohmann_json::nlohmann_json
)
if(WIN32)
  # Release is a GUI-subsystem executable so launching the standalone editor
  # does not open a black console window behind it. Debug keeps the console
  # subsystem for terminal diagnostics. On Windows SDL_main.h emits the WinMain
  # entry point into main.cpp (SDL_RunApp -> SDL_main), so no entry change is
  # needed: /SUBSYSTEM:WINDOWS simply selects it instead of mainCRTStartup.
  set_target_properties(mr_editor PROPERTIES
    WIN32_EXECUTABLE "$<CONFIG:Release>")
endif()
if(APPLE)
  # The vendored ovg link interface carries both harfbuzz::harfbuzz and
  # PkgConfig::HARFBUZZ_RASTER, so Apple's linker repeats several static
  # archives on mr_editor's link line. ld keeps the first copy; silence that
  # duplicate-library diagnostic without changing the link interface (M4-03).
  target_link_options(mr_editor PRIVATE -Wl,-no_warn_duplicate_libraries)
endif()
if(MR_EDITOR_RTC_DIAG)
    target_compile_options(mr_editor PRIVATE /fsanitize=address)
    target_link_options(mr_editor PRIVATE /INFERASANLIBS)
endif()
# The editor resolves shaders/ and assets/ next to its own exe, exactly like
# the CLI does, so it shares the same staged runtime directory.
add_dependencies(mr_editor mr_runtime_assets)

# Offline KTX2 fixture encoder; not linked into the runtime.
if(NOT MR_EDITOR_RELEASE_ONLY)
add_executable(mr_ktx2_encode tools/ktx2_encode.cpp)
target_link_libraries(mr_ktx2_encode PRIVATE mr_build_options KTX::ktx)

# Offline Draco fixture encoder; the runtime only links the decoder.
add_executable(mr_draco_encode tools/draco_encode.cpp)
target_link_libraries(mr_draco_encode PRIVATE mr_build_options draco::draco)
# M20-01: .mrpkg pack/verify/extract tool over src/asset/pack (mr_core).
add_executable(mr_pack tools/pack_main.cpp)
target_link_libraries(mr_pack PRIVATE mr_build_options mr_core)
endif()

add_custom_target(mr_runtime_assets ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${MR_SHADER_OUTPUT_DIR}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets"
  COMMENT "Copying shaders and assets next to mr"
  VERBATIM
)
add_dependencies(mr_runtime_assets mr_shaders)
if(NOT MR_EDITOR_RELEASE_ONLY)
  add_dependencies(mr mr_runtime_assets)
endif()

# ---------------------------------------------------------------------------
# Public C ABI (M7-00 spike)
# ---------------------------------------------------------------------------
if(NOT MR_EDITOR_RELEASE_ONLY)
# The ABI number the public header publishes is derived here, never written by
# hand: 0.x only ever adds functions and trailing struct fields, so the number
# stays 0 until 1.0 freezes it.
if(PROJECT_VERSION_MAJOR LESS 1)
  set(MR_ABI_VERSION 0)
else()
  set(MR_ABI_VERSION "${PROJECT_VERSION_MAJOR}")
endif()
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/include/mr/mr_version.h.in"
  "${CMAKE_CURRENT_BINARY_DIR}/include/mr/mr_version.h" @ONLY)

# The export table is a frozen record, derived here and never hand-written:
# tools/check_capi.py compares api-manifest.txt against the declarations in
# include/mr/mr.h and against the exports of the built mr.dll, the same
# single-source shape shader-manifest.txt above uses for shader products.
set(MR_CAPI_SYMBOLS
  mr_create
  mr_begin_frame
  mr_destroy
  mr_get_last_error
  mr_capture
  mr_set_post_params
  mr_get_post_params
  mr_set_shadow_params
  mr_get_shadow_params
  mr_set_ao_params
  mr_get_ao_params
  mr_set_lod_params
  mr_get_lod_params
  mr_set_playback_params
  mr_get_playback_params
  mr_reset_animation
  mr_set_camera_params
  mr_get_camera_params
  mr_mark_camera_user_adjusted
  mr_set_diagnostics_params
  mr_get_diagnostics_params
  mr_set_batching_params
  mr_get_batching_params
  mr_set_load_tuning_params
  mr_get_load_tuning_params
  mr_load_model
  mr_is_scene_ready
  mr_is_pending_load
  mr_load_failed
  mr_scene_stats
  mr_set_pass_toggle_params
  mr_get_pass_toggle_params
  mr_set_scene_resource_params
  mr_get_scene_resource_params
  mr_set_animation_params
  mr_get_animation_params
  mr_select_animation
  mr_get_animation_selection
  mr_set_overlay_params
  mr_get_overlay_params
  mr_set_light_tuning_params
  mr_get_light_tuning_params
  mr_set_pipeline_params
  mr_get_pipeline_params
  mr_push_event
  mr_notify_resize
  mr_notify_focus
  mr_notify_minimize
  mr_get_native_window
  mr_get_native_device
  mr_entity_count
  mr_entity_get_transform
  mr_entity_set_transform
  mr_set_present_mode
  mr_get_present_mode
  mr_viewport_create
  mr_viewport_destroy
  mr_viewport_resize
  mr_viewport_set_view
  mr_viewport_render
  mr_viewport_get_color_texture
  mr_viewport_get_depth_texture
  mr_viewport_wait
  mr_world_generation
  mr_scene_node_count
  mr_scene_node_info
  mr_scene_node_name
  mr_scene_primitive_count
  mr_scene_primitive_info
  mr_material_count
  mr_material_info
  mr_material_name
  mr_material_get_params
  mr_material_set_params
  mr_query_ray
  mr_query_box
  mr_overlay_set_lines
  mr_overlay_clear
  mr_set_camera_view
  mr_get_camera_view
  mr_reset_camera_view
  mr_entity_set_visible
  mr_entity_get_visible
  mr_light_count
  mr_light_get_params
  mr_light_set_params
  mr_sprite_set_texture
  mr_sprite_set_instances
  mr_sprite_clear
  mr_scene_primitive_set_material
  mr_scene_primitive_reset_material
  mr_light_add
  mr_light_remove
  mr_world_load_add
  mr_world_load_remove
  mr_world_source_count
  mr_world_source_info
  mr_set_tick_params
  mr_get_tick_params
  mr_system_register
  mr_system_unregister
  mr_tick_count
  mr_entity_add
  mr_entity_duplicate
  mr_entity_remove
  mr_entity_reparent
  mr_entity_clip_info
  mr_entity_clip_bind
  mr_entity_clip_set_playback
  mr_entity_clip_unbind
  mr_pack_mount
  mr_pack_unmount
  mr_pack_entry_count
  mr_pack_entry_info
  mr_pack_source_add
  mr_terrain_create
  mr_terrain_destroy
  mr_terrain_set_params
  mr_terrain_get_params
  mr_terrain_sample_height
  mr_terrain_raycast
  mr_set_fog_params
  mr_get_fog_params
  mr_set_weather_params
  mr_get_weather_params
  mr_particle_emitter_create
  mr_particle_emitter_set_params
  mr_particle_emitter_destroy
  mr_particle_emit
  mr_particle_stats
  mr_set_sky_params
  mr_get_sky_params
  mr_sky_bake
  mr_sky_status
  mr_water_create
  mr_water_destroy
  mr_water_set_params
  mr_water_get_params
  mr_water_sample
  mr_set_taa_params
  mr_get_taa_params
  mr_entity_clip_layer_set
  mr_entity_clip_layer_clear
  mr_entity_clip_crossfade
  mr_clip_event_add
  mr_entity_clip_poll_events
  mr_instance_group_create
  mr_instance_group_destroy
  mr_instance_group_set_transforms
  mr_instance_group_update_transforms
  mr_instance_group_set_visible)
set(MR_CAPI_MANIFEST_TEXT "")
foreach(capi_symbol IN LISTS MR_CAPI_SYMBOLS)
  string(APPEND MR_CAPI_MANIFEST_TEXT "${capi_symbol}\n")
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/api-manifest.txt" "${MR_CAPI_MANIFEST_TEXT}")

# The shared form of the library. bin/ is the directory the zero-DLL census
# measures (M4-04 package, M4-06 license check), so the DLL, its import library
# and the spike host live in abi/ and nothing new ever lands next to mr.exe.
add_library(libmr SHARED src/api/capi.cpp)
set_target_properties(libmr PROPERTIES
  OUTPUT_NAME mr
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi"
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi")
target_include_directories(libmr PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_BINARY_DIR}/include")
target_compile_definitions(libmr PRIVATE MR_BUILD_SHARED)
# mr_core stays a private implementation detail of the DLL: its PUBLIC SDL face
# must not reach a host that only includes mr.h. MR_LIBMR_CORE is the archive
# compiled against the dynamic SDL triplet on Windows (M15-02), so the module
# imports SDL3.dll instead of carrying its own copy and a host handle can cross.
target_link_libraries(libmr PRIVATE ${MR_LIBMR_CORE} glm::glm)
if(WIN32)
  # The DLL loads SDL3.dll by name; the test hosts and the smoke runs live in
  # abi/ too, so the module is copied next door rather than onto PATH.
  add_custom_command(TARGET libmr POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${MR_SDL3_DLL}"
      "${CMAKE_BINARY_DIR}/abi/SDL3.dll"
    COMMENT "Copying SDL3.dll next to mr.dll"
    VERBATIM)
endif()

if(MR_EDITOR_RTC_DIAG)
    target_compile_options(libmr PRIVATE /fsanitize=address)
    target_link_options(libmr PRIVATE /INFERASANLIBS)
endif()


# The spike host: C11, the public header and the import library are the only
# things it can see. It still loads bytecode from its own directory by default,
# so the shader products are copied next to it; since S4 the ABI also carries an
# explicit MrDesc.shader_dir for hosts whose executable directory is not their
# own (an FFI binding runs inside the scripting host's process).
add_executable(mr_api_host sample/api/host.c)
set_target_properties(mr_api_host PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi")
target_link_libraries(mr_api_host PRIVATE libmr)
target_compile_definitions(mr_api_host PRIVATE
  "MR_HOST_ASSET_ROOT=\"${CMAKE_RUNTIME_OUTPUT_DIRECTORY}\"")
# abi/shaders is filled once, by mr_interop_host's POST_BUILD below: two
# POST_BUILD copies into one directory race in a clean parallel build
# (copy_directory: Permission denied), so this host only orders after it.
add_dependencies(mr_api_host mr_shaders mr_runtime_assets mr_interop_host)

# ---------------------------------------------------------------------------
# The static form of the same facade, and the host that adopts SDL handles
# ---------------------------------------------------------------------------
# mr_interop.h lets a host hand the library its own SDL_Window and
# SDL_GPUDevice. Those pointers only mean something to the SDL that made them,
# so the sharing host and the library must resolve to one SDL runtime. The
# dynamic form does that through SDL3.dll (M15-02 above); this archive is the
# other way to share: capi.cpp and mr_core land in the host image next to the
# same SDL3::SDL3 they already carry, so a host that wants one self-contained
# image links no module at all. The exported-symbol census keeps measuring
# mr.dll, which this target does not touch.
add_library(libmr_static STATIC src/api/capi.cpp)
set_target_properties(libmr_static PROPERTIES
  OUTPUT_NAME mr_static
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi")
target_include_directories(libmr_static PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_BINARY_DIR}/include")
# No MR_BUILD_SHARED: the declarations land as plain names in this archive.
# mr_core is PUBLIC here, unlike the DLL above, because the host has to link
# the very SDL that owns the handles it is about to pass in.
target_link_libraries(libmr_static PUBLIC mr_core PRIVATE glm::glm)

if(MR_EDITOR_RTC_DIAG)
    target_compile_options(libmr_static PRIVATE /fsanitize=address)
endif()


# The interop host is the proof: it creates the window and the device itself,
# hands them over, and destroys them only after mr_destroy, so the ownership
# rule in mr_interop.h is exercised rather than asserted.
add_executable(mr_interop_host sample/interop/host.c)
set_target_properties(mr_interop_host PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi")
target_link_libraries(mr_interop_host PRIVATE libmr_static)
target_compile_definitions(mr_interop_host PRIVATE
  "MR_HOST_ASSET_ROOT=\"${CMAKE_RUNTIME_OUTPUT_DIRECTORY}\"")
add_dependencies(mr_interop_host mr_shaders mr_runtime_assets)
add_custom_command(TARGET mr_interop_host POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${MR_SHADER_OUTPUT_DIR}" "${CMAKE_BINARY_DIR}/abi/shaders"
  COMMENT "Copying shader products next to mr_interop_host"
  VERBATIM)
endif()

# ---------------------------------------------------------------------------
# Optional physics backend (M10-00)
# ---------------------------------------------------------------------------
# Decision 6 says both physics builds are opt-in parameters, so this branch has
# to stay out of the default configure: the license census, the package
# whitelist and CTest all read the tree that a default build produces. The
# vcpkg side is the non-default feature "jolt", which is why the failure text
# names the second variable instead of guessing that one implies the other.
option(MR_PHYSICS_JOLT "Build the Jolt-backed physics probe and step host (needs the vcpkg feature 'jolt')" OFF)
if(MR_PHYSICS_JOLT)
  find_package(Jolt CONFIG QUIET)
  if(NOT Jolt_FOUND)
    message(FATAL_ERROR
      "MR_PHYSICS_JOLT is ON but package Jolt was not found. Enable the vcpkg feature on the same "
      "configure command: -DVCPKG_MANIFEST_FEATURES=jolt (vcpkg.json declares joltphysics there).")
  endif()
  if(MR_EDITOR_RELEASE_ONLY)
    # The Release location checks must match the binaries CMake actually links.
    foreach(editor_import IN ITEMS Jolt::Jolt SDL3::SDL3)
      get_property(editor_map_set TARGET ${editor_import} PROPERTY MAP_IMPORTED_CONFIG_RELEASE SET)
      if(editor_map_set)
        get_property(editor_release_map TARGET ${editor_import} PROPERTY MAP_IMPORTED_CONFIG_RELEASE)
        string(TOUPPER "${editor_release_map}" editor_release_map)
        if(NOT editor_release_map STREQUAL "RELEASE")
          message(FATAL_ERROR "MR_EDITOR_RELEASE_ONLY requires the Release configuration of ${editor_import}.")
        endif()
      endif()
    endforeach()
    get_target_property(editor_jolt_type Jolt::Jolt TYPE)
    get_target_property(editor_jolt_location Jolt::Jolt IMPORTED_LOCATION_RELEASE)
    file(REAL_PATH "${editor_jolt_location}" editor_jolt_lib)
    file(REAL_PATH "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib/Jolt.lib" editor_triplet_jolt_lib)
    if(NOT editor_jolt_type STREQUAL "STATIC_LIBRARY" OR
        NOT editor_jolt_lib STREQUAL editor_triplet_jolt_lib)
      message(FATAL_ERROR "MR_EDITOR_RELEASE_ONLY requires static Jolt from the editor triplet.")
    endif()
  endif()
  message(STATUS "mr: Jolt config = ${Jolt_CONFIG}")
  if(NOT MR_EDITOR_RELEASE_ONLY)
    add_executable(mr_jolt_probe sample/physics/probe.cpp)
    target_link_libraries(mr_jolt_probe PRIVATE Jolt::Jolt mr_build_options)

    # M10-03: the step host is the first consumer that links the product facade and
    # Jolt in one process. It is a host-side MrSystem, not a renderer entry.
    add_executable(mr_physics_step sample/physics/step_host.cpp)
    target_link_libraries(mr_physics_step PRIVATE libmr_static Jolt::Jolt mr_build_options)
    add_dependencies(mr_physics_step mr_shaders mr_runtime_assets)
  endif()

  # v1.3: the editor's Play mode runs the same host-side Jolt world (a
  # physics_bridge pimpl; the default OFF tree keeps the license census still).
  target_link_libraries(mr_editor PRIVATE Jolt::Jolt)
  target_compile_definitions(mr_editor PRIVATE MR_EDITOR_PHYSICS=1)
endif()

# ---------------------------------------------------------------------------
# Optional self-authored narrow phase (M10-01)
# ---------------------------------------------------------------------------
# The other backend decision 6 asks for: AABB / sphere / capsule, written in
# this repository. That means no port, no license text and no package entry, so
# this branch configures against the default install root -- unlike the optional
# third-party one above. The two switches are independent on purpose: turning
# this one on does not satisfy the other, and both stay off by default so the
# census, the package whitelist and CTest keep reading the default tree.
option(MR_PHYSICS_NARROW "Build the self-authored minimal narrow-phase probe (no third-party dependency)" OFF)
if(MR_PHYSICS_NARROW AND NOT MR_EDITOR_RELEASE_ONLY)
  message(STATUS "mr: minimal narrow phase = AABB/sphere/capsule, capsule axis pinned to world Y")
  add_executable(mr_narrow_probe sample/physics/narrow_probe.cpp)
  target_link_libraries(mr_narrow_probe PRIVATE mr_build_options)
endif()

# ---------------------------------------------------------------------------
# Release package layout (M4-04)
# ---------------------------------------------------------------------------
# Install rules are a whitelist, not a directory copy. The build shader dir
# also holds four retired ibl_env.* products with no .slang source; packaging
# MR_SHADER_OUTPUTS ships only the registered products (Windows 106 = 53 variants
# x 2 formats, Apple 53 metallib) and leaves the orphans where they are.
if(NOT MR_EDITOR_RELEASE_ONLY)
install(TARGETS mr RUNTIME DESTINATION .)
install(FILES "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/mr.map" DESTINATION . OPTIONAL)
install(FILES ${MR_SHADER_OUTPUTS} DESTINATION shaders)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/" DESTINATION assets
  PATTERN ".gitkeep" EXCLUDE)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/" DESTINATION LICENSES)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/docs/third-party-licenses.md" DESTINATION .)

# ---------------------------------------------------------------------------
# C ABI SDK layout (M15-00)
# ---------------------------------------------------------------------------
# The run package above stays frozen at 134 files.
# The SDK is a separate artifact for hosts that embed the
# C surface: the shared module, its import library, the two public headers plus
# the generated version header, the frozen symbol manifest, the shader products
# the module loads at runtime, and the same license texts. COMPONENT sdk keeps
# every rule out of an install that asks for "Unspecified" -- out/m4-04-install.bat
# does, so the frozen run package cannot grow by accident. M15-01 also ships the
# static form: mr_static.lib + mr_core.lib plus the third-party static archives
# and the SDL3 headers, so a host can link the same SDL runtime and use
# MrDesc.interop without building this tree. The third-party archives are staged
# by out/m15-01-stage-static.py because their paths come from the active
# toolchain, not from this project.
install(TARGETS libmr
  RUNTIME DESTINATION bin COMPONENT sdk
  LIBRARY DESTINATION lib COMPONENT sdk
  ARCHIVE DESTINATION lib COMPONENT sdk)
# M15-02: the dynamic form's SDL. bin/SDL3.dll is the module mr.dll loads at
# runtime, and lib/SDL3.lib is the import library a host links when it wants to
# create the window or device itself and pass the handles in. Both come from the
# dynamic triplet, so there is exactly one SDL runtime in a host process.
if(WIN32)
  install(FILES "${MR_SDL3_DLL}" DESTINATION bin COMPONENT sdk)
  install(FILES "${MR_SDL3_DYNAMIC_ROOT}/lib/SDL3.lib" DESTINATION lib COMPONENT sdk)
endif()
install(TARGETS mr_core libmr_static
  ARCHIVE DESTINATION lib/static COMPONENT sdk)
install(FILES
  "${CMAKE_CURRENT_SOURCE_DIR}/include/mr/mr.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/mr/mr_interop.h"
  "${CMAKE_CURRENT_BINARY_DIR}/include/mr/mr_version.h"
  DESTINATION include/mr
  COMPONENT sdk)
install(FILES "${CMAKE_BINARY_DIR}/api-manifest.txt" DESTINATION . COMPONENT sdk)
install(FILES ${MR_SHADER_OUTPUTS} DESTINATION shaders COMPONENT sdk)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/" DESTINATION LICENSES
  COMPONENT sdk)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/docs/third-party-licenses.md"
  DESTINATION . COMPONENT sdk)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/docs/sdk-readme.md"
  DESTINATION . RENAME README.md COMPONENT sdk)
endif()

# Standalone Windows editor candidate. Keep its payload and extra license
# notices out of both the legacy runtime and SDK installation components.
set(editor_triplet "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
set(editor_payload "")
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8
    AND NOT CMAKE_CONFIGURATION_TYPES AND CMAKE_BUILD_TYPE STREQUAL "Release"
    AND NOT MR_EDITOR_RTC_DIAG AND MR_PHYSICS_JOLT
    AND VCPKG_MANIFEST_MODE AND VCPKG_MANIFEST_INSTALL
    AND VCPKG_TARGET_TRIPLET STREQUAL "x64-windows-static"
    AND "jolt" IN_LIST VCPKG_MANIFEST_FEATURES)
  # The pinned vcpkg wrapper uses this cache entry as the Release library.
  file(REAL_PATH "${Fontconfig_LIBRARY_RELEASE}" editor_fontconfig_lib)
  file(REAL_PATH "${editor_triplet}/lib/fontconfig.lib" editor_triplet_fontconfig_lib)
  get_target_property(editor_sdl_type SDL3::SDL3 TYPE)
  get_target_property(editor_sdl_location SDL3::SDL3 IMPORTED_LOCATION_RELEASE)
  file(REAL_PATH "${editor_sdl_location}" editor_sdl_lib)
  file(REAL_PATH "${editor_triplet}/lib/SDL3-static.lib" editor_triplet_sdl_lib)
  if(NOT editor_sdl_type STREQUAL "STATIC_LIBRARY" OR NOT editor_sdl_lib STREQUAL editor_triplet_sdl_lib)
    message(STATUS "Editor packaging disabled: SDL3 is not static from the editor triplet")
  elseif(NOT editor_fontconfig_lib STREQUAL editor_triplet_fontconfig_lib)
    message(STATUS "Editor packaging disabled: Fontconfig is not from the editor triplet")
  else()
    # One registration per file drives both CMake staging and exact ZIP validation.
    function(mr_install_editor_file source name)
      get_filename_component(dir "${name}" DIRECTORY)
      get_filename_component(base "${name}" NAME)
      if(NOT dir)
        set(dir .)
      endif()
      install(FILES "${source}" DESTINATION "${dir}" RENAME "${base}"
        COMPONENT editor EXCLUDE_FROM_ALL)
      string(APPEND editor_payload "${name}\t${source}\n")
      set(editor_payload "${editor_payload}" PARENT_SCOPE)
    endfunction()

    install(TARGETS mr_editor RUNTIME DESTINATION bin COMPONENT editor EXCLUDE_FROM_ALL)
    set(editor_payload "bin/mr_editor.exe\t$<TARGET_FILE:mr_editor>\n")
    foreach(shader IN LISTS MR_SHADER_OUTPUTS)
      if(shader MATCHES "\\.spv$")
        get_filename_component(name "${shader}" NAME)
        mr_install_editor_file("${shader}" "bin/shaders/${name}")
      endif()
    endforeach()

    set(editor_src "${CMAKE_CURRENT_SOURCE_DIR}")
    foreach(model IN ITEMS pbr_showcase.glb animation_showcase.glb minimal_cube.glb)
      mr_install_editor_file("${editor_src}/assets/models/${model}" "bin/assets/models/${model}")
    endforeach()

    include("${editor_src}/tools/editor-package-inputs.cmake")
    mr_install_editor_file("${editor_triplet}/etc/fonts/fonts.conf" "etc/fonts/fonts.conf")
    foreach(rule IN LISTS editor_font_rules)
      mr_install_editor_file("${editor_triplet}/${rule}" "${rule}")
    endforeach()

    foreach(notice IN LISTS editor_notices)
      mr_install_editor_file("${editor_src}/${notice}" "${notice}")
    endforeach()
    mr_install_editor_file("${editor_src}/docs/editor-package-readme.md" "README.md")
    mr_install_editor_file("${editor_src}/docs/third-party-licenses.md" "third-party-licenses.md")
    mr_install_editor_file("${editor_src}/external/vgui/LICENSE.txt" "LICENSES/vgui.txt")
    set(editor_ovg "${editor_src}/external/vgui/third_party/ovg")
    mr_install_editor_file("${editor_ovg}/LICENSE.txt" "LICENSES/ovg.txt")
    # The vendored tessellator has its notice in its source, not a separate file.
    mr_install_editor_file("${editor_ovg}/ovg/tess2/include/tesselator.h" "LICENSES/ovg-tess2-notice.txt")
    mr_install_editor_file("${editor_triplet}/share/joltphysics/copyright" "LICENSES/joltphysics.txt")
  endif()
endif()
if(editor_payload)
  file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/editor-payload.txt" CONTENT "${editor_payload}")
else()
  file(REMOVE "${CMAKE_BINARY_DIR}/editor-payload.txt")
  if(MR_EDITOR_RELEASE_ONLY)
    message(FATAL_ERROR
      "MR_EDITOR_RELEASE_ONLY requires the standalone Windows x64 Jolt Release editor component. "
      "See docs/editor-candidate-build.md for the required static vcpkg configuration.")
  endif()
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

if(NOT MR_EDITOR_RELEASE_ONLY)
enable_testing()

add_executable(mr_tests tests/test_math.cpp)
target_link_libraries(mr_tests PRIVATE mr_core glm::glm)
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

add_executable(mr_registry_tests tests/test_registry.cpp)
target_link_libraries(mr_registry_tests PRIVATE mr_core glm::glm)
target_compile_definitions(mr_registry_tests PRIVATE
  MR_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
  MR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
)
add_test(NAME mr_registry COMMAND mr_registry_tests)

# The sixth test is the ABI's: C11, the public header and the import library are
# the whole world it can see, and nothing it asserts opens a device, so it runs
# on a GPU-free runner. It sits in abi/ because the module it loads is the
# mr.dll CMake just linked it against, next door rather than copied again.
add_executable(mr_capi_tests tests/test_capi.c)
set_target_properties(mr_capi_tests PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/abi")
target_link_libraries(mr_capi_tests PRIVATE libmr)
add_test(NAME mr_capi COMMAND mr_capi_tests)

# The C spike host calls sqrtf/fabsf itself; glibc keeps libm out of the default
# link, so Linux has to name it. Windows has no separate math library.
if(NOT WIN32)
  target_link_libraries(mr_api_host PRIVATE m)
endif()

# Static link so this test can inject C++ allocation failures without hooks
# in the shipping library. The default arm does not create a GPU device.
add_executable(mr_pack_failure_tests tests/test_pack_failures.cpp)
target_link_libraries(mr_pack_failure_tests PRIVATE libmr_static)
add_test(NAME mr_pack_failures COMMAND mr_pack_failure_tests)

add_executable(mr_pack_format_tests tests/test_pack.cpp)
target_link_libraries(mr_pack_format_tests PRIVATE mr_core)
add_test(NAME mr_pack_format COMMAND mr_pack_format_tests)
endif()

# libmr.so links this archive on Linux; its objects must be position independent
# or the shared link fails on thread-local references. MSVC ignores this property.
set_target_properties(mr_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# treegen-native — the original TreeGen as a C++ library, plus its PBR
# material module (treegen_pbr). Only the libraries and the PBR module are
# built here; the samples and the JavaScript golden comparison stay off, and
# the targets (treegen, treegen_pbr) are available to every mr target.
# ---------------------------------------------------------------------------
option(MR_TREEGEN_NATIVE "Build the treegen-native library and its PBR module" ON)
if(MR_TREEGEN_NATIVE)
  set(TREEGEN_SAMPLES OFF CACHE BOOL "" FORCE)
  set(TREEGEN_TESTS OFF CACHE BOOL "" FORCE)
  set(TREEGEN_PBR ON CACHE BOOL "" FORCE)
  add_subdirectory(external/treegen-native)
  if(MSVC)
    # Upstream uk_blades.cpp leaves dead branches after an always-true guard in
    # Debug and trips /W4 C4702; the submodule ships as-is, so quiet that one
    # warning ID on the vendored core target only.
    target_compile_options(treegen_core PRIVATE /wd4702)
  endif()
  message(STATUS "mr: treegen-native targets: treegen, treegen_pbr")
endif()

# TreeGenStudio: standalone tree/plant generator editor (also builds on its own
# from treegen/CMakeLists.txt). Registered here so VS CMake presets pick it up
# as a first-class launch target alongside mr_editor.
add_subdirectory(treegen)
