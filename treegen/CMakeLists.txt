cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR
        "TreeGenStudio now uses vgui and the mr renderer; configure from the mr "
        "root with --preset x64-debug or --preset x64-release.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Algorithm core, exporter and the vgui + mr editor host in one executable.
add_executable(TreeGenStudio
    src/TreeGen.cpp
    src/PlantGen.cpp
    src/TreeExport.cpp
    src/NativeGen.cpp
    src/main.cpp
)
target_include_directories(TreeGenStudio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(TreeGenStudio PRIVATE
    mr_core
    vgui::vgui
    vgui::editor_kit
    glm::glm
    nlohmann_json::nlohmann_json
    SDL3::SDL3
    treegen
)
if(MSVC)
    target_compile_options(TreeGenStudio PRIVATE /W4 /permissive- /utf-8)
    set_property(TARGET TreeGenStudio PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
set_target_properties(TreeGenStudio PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/dist/debug"
    OUTPUT_NAME "TreeGenStudio")
if(WIN32)
    # Release uses the GUI subsystem so launching the editor does not open a
    # black console window; Debug keeps the console for diagnostics. SDL_main.h
    # supplies WinMain, so /SUBSYSTEM:WINDOWS needs no entry-point change.
    set_target_properties(TreeGenStudio PROPERTIES WIN32_EXECUTABLE "$<CONFIG:Release>")
endif()
add_dependencies(TreeGenStudio mr_shaders treegen)
add_custom_command(TARGET TreeGenStudio POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/leaf"
        "$<TARGET_FILE_DIR:TreeGenStudio>/leaf"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/plant"
        "$<TARGET_FILE_DIR:TreeGenStudio>/plant"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:treegen>"
        "$<TARGET_FILE_DIR:TreeGenStudio>/")

enable_testing()
add_test(NAME treegen_selftest COMMAND TreeGenStudio --selftest)
