set(_engine_sources
    build_info.cpp
    worker.cpp
    features.cpp
    input_script.cpp
    keybindings.cpp
    metrics.cpp
    options.cpp
    save_cli.cpp
    saves.cpp
    settings_io.cpp
    settings_table.cpp
)

if(BOF3_FEATURE_CHEATS)
    list(APPEND _engine_sources cheats.cpp)
endif()
if(BOF3_FEATURE_CRASH_RECORDER)
    list(APPEND _engine_sources crash.cpp crash_symbolize.cpp)
endif()

set(_engine_headers run.h)

if(BOF3_HAS_SDL)
    list(
        APPEND _engine_sources
        audio_recorder.cpp
        doctor.cpp
        input.cpp
        observe.cpp
        run.cpp
        session_boot.cpp
        session_loop.cpp
        spu_log.cpp
        ui/backend.cpp
        ui/boot.cpp
        ui/canvas.cpp
        ui/console.cpp
        ui/font_atlas.cpp
        ui/fonts.cpp
        ui/fonts_data.cpp
        ui/hud.cpp
        ui/menu.cpp
        ui/overlay.cpp
        ui/prompts.cpp
        ui/radial.cpp
        ui/saves.cpp
        ui/settings.cpp
        ui/skin_atlas.cpp
        ui/views.cpp
        ui/widgets.cpp
    )
endif()

add_library(bof3_engine STATIC ${_engine_sources})
target_sources(
    bof3_engine
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_engine_headers}
)
target_link_libraries(
    bof3_engine
    PUBLIC bof3_machine bof3_psx bof3_core bof3_feature_flags
    PRIVATE bof3_toml bof3_warnings
)
target_include_directories(bof3_engine PUBLIC "${PROJECT_SOURCE_DIR}/src")
find_package(Git QUIET)
set(BOF3_GIT_COMMIT "unknown")
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        OUTPUT_VARIABLE _bof3_git_hash
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _bof3_git_rc
    )
    if(_bof3_git_rc EQUAL 0 AND NOT _bof3_git_hash STREQUAL "")
        set(BOF3_GIT_COMMIT "${_bof3_git_hash}")
    endif()
endif()
set(BOF3_BUILD_TYPE_EXPR "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>")
set(BOF3_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
set_source_files_properties(
    build_info.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "BOF3_VERSION=\"${PROJECT_VERSION}\";BOF3_GIT_COMMIT=\"${BOF3_GIT_COMMIT}\";BOF3_BUILD_TYPE=\"${BOF3_BUILD_TYPE_EXPR}\";BOF3_COMPILER=\"${BOF3_COMPILER_STRING}\""
)
if(BOF3_HAS_SDL)
    target_link_libraries(bof3_engine PUBLIC bof3_frontend PRIVATE SDL3::SDL3-static bof3_stb)
    if(BOF3_FEATURE_VIDEO_FILTERS)
        target_link_libraries(bof3_engine PRIVATE bof3_post_filters)
    endif()
    if(BOF3_FEATURE_TEXTURE_SCALE)
        target_link_libraries(bof3_engine PRIVATE bof3_tex_upscale)
    endif()
endif()
if(NOT CMAKE_DISABLE_PRECOMPILE_HEADERS AND NOT CMAKE_CXX_CLANG_TIDY)
    target_precompile_headers(
        bof3_engine
        PRIVATE
            <algorithm>
            <cstdint>
            <memory>
            <string>
            <string_view>
            <vector>
    )
endif()
