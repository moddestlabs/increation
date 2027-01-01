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
# 2. Decoupled SeasEngine (local ../seasengine or FetchContent fallback)
# ---------------------------------------------------------------------------
option(INCREATION_BUILD_APP "Build interactive & video-export Increation application" ON)

if(INCREATION_BUILD_APP)
    set(SEASENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../seasengine" CACHE PATH "Path to decoupled SeasEngine repository")
    if(EXISTS "${SEASENGINE_DIR}/CMakeLists.txt")
        add_subdirectory("${SEASENGINE_DIR}" "${CMAKE_BINARY_DIR}/_deps/seasengine" EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(
            seasengine
            GIT_REPOSITORY https://github.com/maddestlabs/seasengine.git
            GIT_TAG main
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(seasengine)
    endif()

    # -----------------------------------------------------------------------
    # 3. Increation Native Desktop / WebAssembly & WebGPU Executable
    # -----------------------------------------------------------------------
    add_executable(increation
        src/main.cpp
        src/chronicle_bridge.cpp
        src/chronicle_script_api.cpp
    )

    target_link_libraries(increation PRIVATE
        seas::seas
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
                "${SEAS_WGPU_NATIVE_DLL}"
                "$<TARGET_FILE_DIR:increation>/wgpu_native.dll"
            COMMENT "Copying wgpu_native.dll alongside increation.exe"
        )
    endif()
endif()
