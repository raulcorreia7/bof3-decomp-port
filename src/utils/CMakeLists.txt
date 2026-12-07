add_library(
    bof3_utils
    STATIC
    crc32.cpp
    fs.cpp
    strings.cpp
)
target_include_directories(bof3_utils PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(bof3_utils PRIVATE bof3_port_warnings)
