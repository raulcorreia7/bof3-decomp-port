# Clean-room fixed-width PsyQ compatibility headers (header-only INTERFACE target).
add_library(bof3_psyq_compat INTERFACE)
target_include_directories(
    bof3_psyq_compat
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/psyq"
)

if(WIN32)
    set(_mem_src memory_windows.cpp)
else()
    set(_mem_src memory_posix.cpp)
endif()

set(_psx_sources
    address_space.cpp
    audio_resampler.cpp
    call_hooks.cpp
    cd_xa.cpp
    cue_image.cpp
    disc_path.cpp
    disc_source.cpp
    extracted_tree.cpp
    ${_mem_src}
    psx_exe.cpp
    snapshot.cpp
    spu.cpp
)

set(_psx_headers
    address_space.h
    audio_resampler.h
    call_hooks.h
    cd_xa.h
    disc_source.h
    memory.h
    psx_exe.h
    snapshot.h
    spu.h
)

if(BOF3_HAS_SDL)
    list(
        APPEND _psx_sources
        audio_stream.cpp
        backend.cpp
        cd.cpp
        cd_drive.cpp
        events.cpp
        gpu.cpp
        gpu_primitives.cpp
        gpu_sdl3.cpp
        kernel.cpp
        memcard.cpp
        movie.cpp
        psyq_ext.cpp
        vsync.cpp
    )
    list(
        APPEND _psx_headers
        audio.h
        backend.h
        cd.h
        kernel.h
        memcard.h
        movie.h
        psyq_ext.h
        vsync.h
    )
endif()

add_library(bof3_psx STATIC ${_psx_sources})
target_sources(
    bof3_psx
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_psx_headers}
)
target_link_libraries(
    bof3_psx
    PUBLIC bof3_core
    PRIVATE bof3_warnings
)
if(BOF3_HAS_SDL)
    target_link_libraries(
        bof3_psx
        PRIVATE
            bof3_psx_backend_headers
            SDL3::SDL3-static
            bof3_minicoro
    )
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_psx PRIVATE -Wno-array-bounds)
endif()
