set(_machine_sources overlay_registry.cpp)

set(_machine_headers
    game.h
    images.h
    overlay_registry.h
    save_codec.h
    ui_skin.h
)

if(BOF3_HAS_SDL)
    list(APPEND _machine_sources machine.cpp)
    list(APPEND _machine_headers machine.h)
endif()

add_library(bof3_machine STATIC ${_machine_sources})
target_sources(
    bof3_machine
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_machine_headers}
)
target_link_libraries(
    bof3_machine
    PUBLIC bof3_psx bof3_core
    PRIVATE bof3_warnings
)
target_include_directories(bof3_machine PUBLIC "${PROJECT_SOURCE_DIR}/src")
