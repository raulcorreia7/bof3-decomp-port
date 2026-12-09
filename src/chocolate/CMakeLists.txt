# Minimal faithful Breath of Fire III port (bof3-chocolate).
# Links only platform -> core -> psx -> machine -> frontend (presentation) -> game -> code.
# Never links bof3_engine, bof3_game_cheats, bof3_game_save, bof3_sim, bof3_imgui, bof3_stb, or bof3_toml.

add_library(bof3_chocolate_config STATIC config.cpp)
target_sources(
    bof3_chocolate_config
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES config.h
)
target_link_libraries(
    bof3_chocolate_config
    PUBLIC bof3_core
    PRIVATE bof3_warnings
)
target_include_directories(bof3_chocolate_config PUBLIC "${PROJECT_SOURCE_DIR}/src")

if(NOT BOF3_BUILD_GAME)
    return()
endif()

add_executable(bof3-chocolate main.cpp input.cpp)
if(
    CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
    OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
)
    set(_chocolate_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend,bof3_frontend>")
else()
    set(_chocolate_psx_link bof3_psx bof3_psx_backend bof3_frontend)
endif()
target_link_libraries(
    bof3-chocolate
    PRIVATE
        bof3_chocolate_config
        bof3_game
        bof3_code
        bof3_machine
        bof3_frontend
        ${_chocolate_psx_link}
        SDL3::SDL3-static
        bof3_warnings
)

set(_chocolate_link_args "")
if(NOT MSVC AND NOT APPLE)
    list(APPEND _chocolate_link_args -static-libstdc++ -static-libgcc)
endif()
target_link_options(bof3-chocolate PRIVATE ${_chocolate_link_args})
