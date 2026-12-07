add_library(
    bof3_disc
    STATIC
    cue_image.cpp
    disc_path.cpp
    disc_source.cpp
    extracted_tree.cpp
    sha1.cpp
)
target_include_directories(bof3_disc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
    bof3_disc
    PUBLIC bof3_log
    PRIVATE bof3_port_warnings
)
