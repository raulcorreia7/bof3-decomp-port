set(_app_sources
    audio_out.cpp
    diff_capture.cpp
    disc_prompt.cpp
    input_state.cpp
    machine.cpp
    main.cpp
    observe.cpp
    program_loader.cpp
    sdl_log.cpp
    spu_log.cpp
    window_state.cpp
)

set(_app_deps
    bof3_game_api
    bof3_sdk
    bof3_core
    bof3_disc
    bof3_os
    bof3_psx_backend
    bof3_psx_backend_headers
    bof3_toml
)
if(BOF3_DEV)
    list(APPEND _app_deps bof3_dev)
endif()

add_library(bof3_app OBJECT ${_app_sources})
target_link_libraries(
    bof3_app
    PUBLIC ${_app_deps}
    PRIVATE bof3_port_warnings
)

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
        "${BOF3_GAME_PROGRAM_IMAGES_CPP}"
        ${BOF3_GAME_OVERLAY_OBJECTS}
        ${_resident_objs}
    )
    add_dependencies(bof3 bof3_game_gen)
    target_link_libraries(
        bof3
        PRIVATE
            bof3_app
            "$<LINK_GROUP:RESCAN,bof3_sdk,bof3_psx_backend>"
            bof3_port_warnings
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
