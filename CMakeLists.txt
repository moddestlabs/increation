cmake_minimum_required(VERSION 3.20)
project(increation VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(MSVC)
    add_compile_options(/W4 /O2 /permissive- /wd4244 /wd4267 /wd4324)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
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

# 2. Eatscharted 2.5D Living Cartography Engine & WebGPU Renderer (sibling repo)
set(EATSCHARTED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../eatscharted" CACHE PATH "Path to sibling eatscharted repository")
option(INCREATION_BUILD_APP "Build interactive Increation application linked against Eatscharted" ON)

if(INCREATION_BUILD_APP AND EXISTS "${EATSCHARTED_DIR}/CMakeLists.txt")
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory("${EATSCHARTED_DIR}" "${CMAKE_BINARY_DIR}/eatscharted_sub" EXCLUDE_FROM_ALL)

    add_executable(increation
        src/landmark_mesh.cpp
        src/command_palette.cpp
        src/increation_session.cpp
        src/main.cpp
    )
    target_link_libraries(increation PRIVATE
        increation_core
        eatscharted_render
    )

    if(WIN32)
        add_custom_command(TARGET increation POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${EATSCHARTED_DIR}/third_party/wgpu/lib/wgpu_native.dll"
                "$<TARGET_FILE_DIR:increation>/wgpu_native.dll"
        )
    endif()
endif()
