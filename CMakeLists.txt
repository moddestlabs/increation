cmake_minimum_required(VERSION 3.20)
project(increation VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(MSVC)
    add_compile_options(/W4 /O2 /permissive- /wd4244 /wd4267 /wd4324)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
elseif(EMSCRIPTEN)
    add_compile_options(-Wall -Wextra -O3 -fexceptions)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    add_compile_options(-Wall -Wextra -O3)
endif()

# 1. Core Earth-History data schema & temporal evaluation library
add_library(increation_core STATIC
    src/geo_projection.cpp
    src/earth_atlas.cpp
    src/history_chronicle.cpp
)

target_include_directories(increation_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 2. Encharted 2.5D Living Cartography Engine & WebGPU Renderer (sibling repo)
if(NOT DEFINED ENCHARTED_DIR OR "${ENCHARTED_DIR}" STREQUAL "")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../encharted/include/eatsbits/ui/glyph/terminus_aa_font.hpp")
        set(_DEFAULT_ENCHARTED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../encharted")
    else()
        file(GLOB _SIBLING_CMAKES "${CMAKE_CURRENT_SOURCE_DIR}/../*/CMakeLists.txt")
        foreach(_SC ${_SIBLING_CMAKES})
            get_filename_component(_SDIR "${_SC}" DIRECTORY)
            if(EXISTS "${_SDIR}/include/encharted/chart_world.hpp" AND EXISTS "${_SDIR}/include/eatsbits/ui/glyph/terminus_aa_font.hpp")
                set(_DEFAULT_ENCHARTED_DIR "${_SDIR}")
                break()
            endif()
        endforeach()
        if(NOT DEFINED _DEFAULT_ENCHARTED_DIR)
            set(_DEFAULT_ENCHARTED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../encharted")
        endif()
    endif()
endif()
set(ENCHARTED_DIR "${_DEFAULT_ENCHARTED_DIR}" CACHE PATH "Path to sibling Encharted repository")
option(INCREATION_BUILD_APP "Build interactive Increation application linked against Encharted" ON)

if(INCREATION_BUILD_APP AND EXISTS "${ENCHARTED_DIR}/CMakeLists.txt")
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory("${ENCHARTED_DIR}" "${CMAKE_BINARY_DIR}/encharted_sub" EXCLUDE_FROM_ALL)

    add_executable(increation
        src/landmark_mesh.cpp
        src/command_palette.cpp
        src/increation_session.cpp
        src/main.cpp
    )
    target_link_libraries(increation PRIVATE
        increation_core
        encharted_render
    )

    if(EMSCRIPTEN)
        target_compile_options(increation PRIVATE -O3 -fexceptions)
        target_compile_definitions(increation PRIVATE NDEBUG)
        set_target_properties(increation PROPERTIES
            OUTPUT_NAME "increation"
            SUFFIX ".html"
            LINK_FLAGS "-O3 -sSTACK_SIZE=4194304 -sINITIAL_MEMORY=134217728 -sALLOW_MEMORY_GROWTH=1 -sNO_EXIT_RUNTIME=1 -fexceptions --use-port=emdawnwebgpu -sUSE_GLFW=3 --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/scenes/biblical_world.eats@/scenes/biblical_world.eats --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/data/earth_global.dem16@/data/earth_global.dem16 --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/data/earth_global.clim@/data/earth_global.clim --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/data/earth_global.rivers@/data/earth_global.rivers --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/data/biblical_world_chronicle.json@/data/biblical_world_chronicle.json --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/web/index.html"
        )
        add_custom_command(TARGET increation POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_BINARY_DIR}/increation.html"
                "${CMAKE_BINARY_DIR}/index.html"
        )
    elseif(WIN32)
        add_custom_command(TARGET increation POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ENCHARTED_DIR}/third_party/wgpu/lib/wgpu_native.dll"
                "$<TARGET_FILE_DIR:increation>/wgpu_native.dll"
        )
    endif()
endif()
