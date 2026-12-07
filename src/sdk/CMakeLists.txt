add_library(
    bof3_sdk
    STATIC
    audio_stream.cpp
    cd.cpp
    cd_drive.cpp
    cd_xa.cpp
    gpu.cpp
    gpu_primitives.cpp
    kernel.cpp
    memcard.cpp
    missing.cpp
    movie.cpp
)
target_include_directories(bof3_sdk PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
    bof3_sdk
    PUBLIC bof3_core bof3_disc
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3-static
        bof3_minicoro
        bof3_port_warnings
)
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_sdk PRIVATE -Wno-array-bounds)
endif()
