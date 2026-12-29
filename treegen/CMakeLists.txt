cmake_minimum_required(VERSION 3.25)
project(treegen_cpp VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# 内嵌中文字体资源，保证单个可执行文件不依赖外部字体文件
set(TG_RC_SOURCES)
if(WIN32)
    enable_language(RC)
    set(TG_FONT_FILE "")
    foreach(cand "$ENV{WINDIR}/Fonts/simhei.ttf" "C:/Windows/Fonts/simhei.ttf"
                 "$ENV{WINDIR}/Fonts/msyh.ttc" "C:/Windows/Fonts/msyh.ttc")
        if(EXISTS "${cand}")
            set(TG_FONT_FILE "${cand}")
            break()
        endif()
    endforeach()
    if(TG_FONT_FILE)
        string(REPLACE "/" "\\" TG_RC_FONT "${TG_FONT_FILE}")
        configure_file(treegen.rc.in "${CMAKE_CURRENT_BINARY_DIR}/treegen.rc" @ONLY)
        list(APPEND TG_RC_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/treegen.rc")
    else()
        message(WARNING "未找到可内嵌的中文字体，将回退到运行时系统字体")
    endif()
endif()

# 算法核心、导出器与编辑器全部链接进单一可执行文件
add_executable(TreeGenStudio
    src/TreeGen.cpp
    src/TreeExport.cpp
    src/main.cpp
    ${TG_RC_SOURCES}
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
