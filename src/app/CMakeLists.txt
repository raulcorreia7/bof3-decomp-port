set(_app_sources
    frame_clock.cpp
    keybindings.cpp
    options.cpp
    overlay_registry.cpp
    save_states.cpp
)

set(_app_headers
    frame_clock.h
    keybindings.h
    options.h
    overlay_registry.h
    save_states.h
)

if(BOF3_DEV)
    if(WIN32)
        set(_fault_src fault_windows.cpp)
    else()
        set(_fault_src fault_posix.cpp)
    endif()
    list(
        APPEND _app_sources
        call_redirect.cpp
        difftest.cpp
        ${_fault_src}
        x86_operand.cpp
    )
    list(
        APPEND _app_headers
        call_redirect.h
        difftest.h
        fault.h
    )
endif()

if(BOF3_HAS_SDL)
    list(
        APPEND _app_sources
        audio_out.cpp
        diff_capture.cpp
        disc_prompt.cpp
        input_state.cpp
        machine.cpp
        observe.cpp
        overlay.cpp
        overlay_hud.cpp
        overlay_views.cpp
        program_loader.cpp
        sdl_log.cpp
        spu_log.cpp
        ui_fonts.cpp
        ui_theme.cpp
        window_state.cpp
    )
    list(
        APPEND _app_headers
        disc_prompt.h
        overlay.h
        ui_fonts.h
    )
endif()

add_library(bof3_app STATIC ${_app_sources})
target_sources(
    bof3_app
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_app_headers}
)
target_link_libraries(
    bof3_app
    PUBLIC bof3_psx bof3_base
    PRIVATE bof3_toml bof3_warnings
)
target_include_directories(bof3_app PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(BOF3_HAS_SDL)
    target_link_libraries(bof3_app PRIVATE SDL3::SDL3-static bof3_imgui)

    add_library(bof3_main OBJECT main.cpp)
    target_link_libraries(
        bof3_main
        PRIVATE bof3_app SDL3::SDL3-static bof3_warnings
    )
endif()

if(BOF3_BUILD_GAME)
    set(_resident_objs "")
    foreach(_t IN LISTS BOF3_GAME_RESIDENT_TARGETS)
        list(APPEND _resident_objs "$<TARGET_OBJECTS:${_t}>")
    endforeach()

    set_source_files_properties(
        "${BOF3_GAME_PROGRAM_IMAGES_CPP}"
        ${BOF3_GAME_OVERLAY_OBJECTS}
        PROPERTIES GENERATED TRUE
    )
    set_source_files_properties(
        ${BOF3_GAME_OVERLAY_OBJECTS}
        PROPERTIES EXTERNAL_OBJECT TRUE
    )

    add_executable(
        bof3
        $<TARGET_OBJECTS:bof3_main>
        "${BOF3_GAME_PROGRAM_IMAGES_CPP}"
        ${BOF3_GAME_OVERLAY_OBJECTS}
        ${_resident_objs}
    )
    add_dependencies(bof3 bof3_game_gen)
    target_link_libraries(
        bof3
        PRIVATE
            bof3_app
            "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend>"
            SDL3::SDL3-static
            bof3_warnings
    )

    set(_bof3_link_args
        "-Wl,${BOF3_GAME_RESIDENT_LD}"
        "-Wl,${BOF3_GAME_OVERLAYS_LD}"
        "-Wl,--wrap=Psyz_SpuWrite"
    )
    if(NOT MSVC)
        list(APPEND _bof3_link_args -static-libstdc++ -static-libgcc)
    endif()
    if(WIN32 AND NOT MSVC)
        list(APPEND _bof3_link_args -Wl,--large-address-aware -Wl,--disable-dynamicbase)
    elseif(NOT WIN32 AND NOT APPLE)
        list(APPEND _bof3_link_args -no-pie)
    endif()
    target_link_options(bof3 PRIVATE ${_bof3_link_args})
    set_property(
        TARGET bof3
        APPEND PROPERTY LINK_DEPENDS
            "${BOF3_GAME_RESIDENT_LD}"
            "${BOF3_GAME_OVERLAYS_LD}"
    )
endif()
