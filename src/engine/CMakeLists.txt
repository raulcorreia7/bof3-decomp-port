set(_engine_sources
    disk_worker.cpp
    cheats.cpp
    crash_reporter.cpp
    frame_clock.cpp
    keybindings.cpp
    metrics.cpp
    options.cpp
    overlay_registry.cpp
    save_cli.cpp
    save_states.cpp
)

set(_engine_headers
    disk_worker.h
    cheats.h
    crash_reporter.h
    plugin.h
    frame_clock.h
    game.h
    images.h
    input_state.h
    keybindings.h
    metrics.h
    options.h
    overlay_registry.h
    save_cli.h
    save_states.h
)

if(BOF3_HAS_SDL)
    list(
        APPEND _engine_sources
        audio_out.cpp
        digest_log.cpp
        doctor.cpp
        input_state.cpp
        machine.cpp
        observe.cpp
        overlay.cpp
        overlay_boot.cpp
        overlay_hud.cpp
        overlay_radial.cpp
        overlay_saves.cpp
        overlay_views.cpp
        overlay_settings.cpp
        run.cpp
        spu_log.cpp
        ui_fonts.cpp
        ui_fonts_data.cpp
        ui/canvas.cpp
        ui/menu.cpp
        ui/prompts.cpp
        ui_theme.cpp
    )
    list(
        APPEND _engine_headers
        digest_log.h
        doctor.h
        overlay.h
        ui_fonts.h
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
