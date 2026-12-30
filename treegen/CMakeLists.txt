cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(treegen_cpp VERSION 1.0.0 LANGUAGES CXX)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# 算法核心、导出器与编辑器全部链接进单一可执行文件；字体按名称从系统加载
add_executable(TreeGenStudio
    src/TreeGen.cpp
    src/PlantGen.cpp
    src/TreeExport.cpp
    src/main.cpp
)
target_include_directories(TreeGenStudio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(TreeGenStudio PRIVATE glm::glm nlohmann_json::nlohmann_json SDL3::SDL3)
if(WIN32)
    target_link_libraries(TreeGenStudio PRIVATE opengl32)
endif()
if(MSVC)
    target_compile_options(TreeGenStudio PRIVATE /W4 /permissive- /utf-8)
    set_property(TARGET TreeGenStudio PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
set_target_properties(TreeGenStudio PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist"
    OUTPUT_NAME "TreeGenStudio")

enable_testing()
add_test(NAME treegen_selftest COMMAND TreeGenStudio --selftest)
