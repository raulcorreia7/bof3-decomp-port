set(_engine_sources
    build_info.cpp
    worker.cpp
    cheats.cpp
    crash.cpp
    clock.cpp
    keybindings.cpp
    metrics.cpp
    options.cpp
    overlay_registry.cpp
    save_cli.cpp
    saves.cpp
)

set(_engine_headers
    build_info.h
    worker.h
    cheats.h
    crash.h
    plugin.h
    clock.h
    game.h
    images.h
    input.h
    keybindings.h
    metrics.h
    options.h
    overlay_registry.h
    save_cli.h
    saves.h
)

if(BOF3_HAS_SDL)
    list(
        APPEND _engine_sources
        audio_out.cpp
        digest_log.cpp
        doctor.cpp
        input.cpp
        machine.cpp
        observe.cpp
        run.cpp
        spu_log.cpp
        ui/boot.cpp
        ui/canvas.cpp
        ui/fonts.cpp
        ui/fonts_data.cpp
        ui/hud.cpp
        ui/menu.cpp
        ui/overlay.cpp
        ui/prompts.cpp
        ui/radial.cpp
        ui/saves.cpp
        ui/settings.cpp
        ui/theme.cpp
        ui/views.cpp
    )
    list(
        APPEND _engine_headers
        digest_log.h
        doctor.h
        overlay.h
        ui/fonts.h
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
    PUBLIC bof3_psx bof3_core
    PRIVATE bof3_toml bof3_warnings
)
target_include_directories(bof3_engine PUBLIC "${PROJECT_SOURCE_DIR}/src")
set_source_files_properties(
    build_info.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "BOF3_GIT_COMMIT=\"${BOF3_GIT_COMMIT}\";BOF3_BUILD_TYPE=\"${BOF3_BUILD_TYPE_EXPR}\";BOF3_COMPILER=\"${BOF3_COMPILER_STRING}\""
)
if(BOF3_HAS_SDL)
    target_link_libraries(bof3_engine PRIVATE SDL3::SDL3-static bof3_imgui)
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
