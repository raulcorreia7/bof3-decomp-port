add_library(bof3_log STATIC log.cpp)
target_include_directories(bof3_log PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(bof3_log PRIVATE bof3_port_warnings)

add_library(
    bof3_core
    STATIC
    address_space.cpp
    call_hooks.cpp
    disc_sentence.cpp
    frame_clock.cpp
    keybindings.cpp
    options.cpp
    overlay_registry.cpp
    psx_exe.cpp
    snapshot.cpp
)
target_include_directories(bof3_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
    bof3_core
    PUBLIC bof3_log
    PRIVATE bof3_toml bof3_port_warnings
)
