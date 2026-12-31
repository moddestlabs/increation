cmake_minimum_required(VERSION 3.20)
project(increation VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

if(MSVC)
    add_compile_options(/W4 /O2 /permissive- /wd4244 /wd4267 /wd4324 /utf-8)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
elseif(EMSCRIPTEN)
    add_compile_options(-O3 -msimd128)
    add_compile_definitions(NOMINMAX)
else()
    add_compile_options(-Wall -Wextra -O3)
    add_compile_definitions(NOMINMAX)
endif()

# ---------------------------------------------------------------------------
# 1. Core Earth-History data schema & temporal evaluation library (zero GPU deps)
# ---------------------------------------------------------------------------
add_library(increation_core STATIC
    src/geo_projection.cpp
    src/earth_atlas.cpp
    src/chrono_timeline.cpp
    src/history_chronicle.cpp
)

target_include_directories(increation_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# ---------------------------------------------------------------------------
# 2. Vendored GLFW 3.4 & FetchContent (FreeType, HarfBuzz, nlohmann/json)
# ---------------------------------------------------------------------------
option(INCREATION_BUILD_APP "Build interactive & video-export Increation application" ON)

if(INCREATION_BUILD_APP)
    if(NOT EMSCRIPTEN)
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory(third_party/glfw EXCLUDE_FROM_ALL)
    endif()

    set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)

    FetchContent_Declare(
        freetype
        URL https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(freetype)

    set(HB_HAVE_FREETYPE ON CACHE BOOL "" FORCE)
    set(HB_HAVE_GLIB OFF CACHE BOOL "" FORCE)
    set(HB_HAVE_GOBJECT OFF CACHE BOOL "" FORCE)
    set(HB_HAVE_ICU OFF CACHE BOOL "" FORCE)
    set(HB_HAVE_GRAPHITE2 OFF CACHE BOOL "" FORCE)
    set(HB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(HB_BUILD_UTILS OFF CACHE BOOL "" FORCE)
    set(HB_BUILD_SUBSET OFF CACHE BOOL "" FORCE)
    set(HB_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(FREETYPE_INCLUDE_DIRS "${freetype_SOURCE_DIR}/include" CACHE PATH "" FORCE)
    set(FREETYPE_LIBRARIES freetype CACHE STRING "" FORCE)

    FetchContent_Declare(
        harfbuzz
        URL https://github.com/harfbuzz/harfbuzz/releases/download/10.2.0/harfbuzz-10.2.0.tar.xz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(harfbuzz)

    # -----------------------------------------------------------------------
    # 2b. Decoupled Eatscript VM (local ../eatscript or FetchContent fallback)
    # -----------------------------------------------------------------------
    set(EATSCRIPT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../eatscript" CACHE PATH "Path to decoupled Eatscript repository")
    set(EATSCRIPT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    if(EXISTS "${EATSCRIPT_DIR}/CMakeLists.txt")
        add_subdirectory("${EATSCRIPT_DIR}" "${CMAKE_BINARY_DIR}/_deps/eatscript" EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(
            eatscript
            GIT_REPOSITORY https://github.com/maddestlabs/eatscript.git
            GIT_TAG main
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(eatscript)
    endif()

    # -----------------------------------------------------------------------
    # 3. True-Scale WebGPU Cartographic & Video Engine Library
    # -----------------------------------------------------------------------
    set(INCREATION_ENGINE_SOURCES
        engine/core/wgpu_context.cpp
        engine/core/timeline.cpp
        engine/core/map_controller.cpp
        engine/script/script_engine.cpp
        src/chronicle_bridge.cpp
        engine/render/terrain_pass.cpp
        engine/render/tile_fetcher.cpp
        engine/render/tile_terrain_pass.cpp
        engine/render/globe_pass.cpp
        engine/render/cross_section_pass.cpp
        engine/render/ribbon_pass.cpp
        engine/render/postfx_pass.cpp
        engine/render/overlay_pass.cpp
        engine/text/text_engine.cpp
        third_party/stb/stb_image.c
    )
    if(NOT EMSCRIPTEN)
        list(APPEND INCREATION_ENGINE_SOURCES
            engine/core/video_exporter.cpp
            engine/core/audio_mixer.cpp
        )
    endif()

    add_library(increation_engine STATIC ${INCREATION_ENGINE_SOURCES})

    target_include_directories(increation_engine PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/engine
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb
        ${freetype_SOURCE_DIR}/include
        ${harfbuzz_SOURCE_DIR}/src
    )

    if(EMSCRIPTEN)
        target_compile_options(increation_engine PUBLIC --use-port=emdawnwebgpu)
        target_link_libraries(increation_engine PUBLIC
            increation_core
            eatscript::eatscript
            freetype
            harfbuzz
        )
    else()
        target_include_directories(increation_engine PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wgpu/include
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw/include
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniaudio
        )
        target_link_libraries(increation_engine PUBLIC
            increation_core
            eatscript::eatscript
            glfw
            freetype
            harfbuzz
        )
    endif()

    if(WIN32 AND NOT EMSCRIPTEN)
        set(WGPU_NATIVE_LIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wgpu/lib/wgpu_native.dll.lib")
        target_link_libraries(increation_engine PUBLIC ole32 winmm user32 gdi32 winhttp "${WGPU_NATIVE_LIB}")
    elseif(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
        target_link_libraries(increation_engine PUBLIC pthread dl m)
    endif()

    # -----------------------------------------------------------------------
    # 4. Increation Native Desktop / WebAssembly & WebGPU Executable
    # -----------------------------------------------------------------------
    add_executable(increation
        src/main.cpp
    )

    target_link_libraries(increation PRIVATE
        increation_engine
        increation_core
    )

    if(EMSCRIPTEN)
        set(INCREATION_PRELOAD_FLAGS "")
        set(INCREATION_PRELOAD_DEPS "")

        file(GLOB _wgsl_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/shaders/*.wgsl")
        foreach(_f IN LISTS _wgsl_files)
            get_filename_component(_name "${_f}" NAME)
            list(APPEND INCREATION_PRELOAD_DEPS "${_f}")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${_f}@/styles/map-explainer/shaders/${_name}\"")
        endforeach()

        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/assets/earth_s2_2016_web.jpg")
            list(APPEND INCREATION_PRELOAD_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/assets/earth_s2_2016_web.jpg")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/assets/earth_s2_2016_web.jpg@/styles/map-explainer/assets/earth_s2_2016.jpg\"")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/assets/earth_s2_2016.jpg")
            list(APPEND INCREATION_PRELOAD_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/assets/earth_s2_2016.jpg")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/assets/earth_s2_2016.jpg@/styles/map-explainer/assets/earth_s2_2016.jpg\"")
        endif()

        file(GLOB _font_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/styles/map-explainer/fonts/*.ttf")
        foreach(_f IN LISTS _font_files)
            get_filename_component(_name "${_f}" NAME)
            list(APPEND INCREATION_PRELOAD_DEPS "${_f}")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${_f}@/styles/map-explainer/fonts/${_name}\"")
        endforeach()

        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/data/biblical_world_chronicle.json")
            list(APPEND INCREATION_PRELOAD_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/data/biblical_world_chronicle.json")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${CMAKE_CURRENT_SOURCE_DIR}/data/biblical_world_chronicle.json@/data/biblical_world_chronicle.json\"")
        endif()

        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/data/earth_global.clim")
            list(APPEND INCREATION_PRELOAD_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/data/earth_global.clim")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${CMAKE_CURRENT_SOURCE_DIR}/data/earth_global.clim@/data/earth_global.clim\"")
        endif()

        file(GLOB _story_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/stories/*.eats")
        foreach(_f IN LISTS _story_files)
            get_filename_component(_name "${_f}" NAME)
            list(APPEND INCREATION_PRELOAD_DEPS "${_f}")
            list(APPEND INCREATION_PRELOAD_FLAGS "--preload-file \"${_f}@/stories/${_name}\"")
        endforeach()

        string(JOIN "\n" INCREATION_PRELOAD_RSP_CONTENT ${INCREATION_PRELOAD_FLAGS})
        set(INCREATION_PRELOAD_RSP_FILE "${CMAKE_BINARY_DIR}/preload_assets.rsp")
        file(WRITE "${INCREATION_PRELOAD_RSP_FILE}" "${INCREATION_PRELOAD_RSP_CONTENT}\n")

        target_compile_options(increation PRIVATE -O3 -msimd128 --use-port=emdawnwebgpu)
        target_compile_definitions(increation PRIVATE NDEBUG)

        set_target_properties(increation PROPERTIES
            SUFFIX ".html"
            LINK_FLAGS "-O3 -msimd128 --use-port=emdawnwebgpu -sUSE_GLFW=3 -sFETCH=1 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=134217728 -sSTACK_SIZE=2097152 -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=['addRunDependency','removeRunDependency'] @\"${INCREATION_PRELOAD_RSP_FILE}\" --shell-file \"${CMAKE_CURRENT_SOURCE_DIR}/web/index.html\""
            LINK_DEPENDS "${INCREATION_PRELOAD_DEPS};${INCREATION_PRELOAD_RSP_FILE};${CMAKE_CURRENT_SOURCE_DIR}/web/index.html"
        )

        add_custom_command(TARGET increation POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_BINARY_DIR}/increation.html"
                "${CMAKE_BINARY_DIR}/index.html"
            COMMENT "Copying increation.html -> index.html"
        )
    elseif(WIN32)
        add_custom_command(TARGET increation POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wgpu/lib/wgpu_native.dll"
                "$<TARGET_FILE_DIR:increation>/wgpu_native.dll"
            COMMENT "Copying wgpu_native.dll alongside increation.exe"
        )
    endif()
endif()
