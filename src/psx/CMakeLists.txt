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
    arena.cpp
    audio_resampler.cpp
    call_hooks.cpp
    cd.cpp
    cd_xa.cpp
    console.cpp
    cue_image.cpp
    disc_path.cpp
    disc_source.cpp
    extracted_tree.cpp
    gfx_arena.cpp
    memcard.cpp
    ${_mem_src}
    psx_exe.cpp
    snapshot.cpp
    spu.cpp
)

set(_psx_headers
    address_space.h
    arena.h
    audio_resampler.h
    call_hooks.h
    cd.h
    cd_xa.h
    console.h
    disc_source.h
    gfx_arena.h
    memcard.h
    memory.h
    psx_exe.h
    snapshot.h
    spu.h
    vsync.h
)

if(BOF3_HAS_SDL)
    list(
        APPEND _psx_sources
        audio_stream.cpp
        backend.cpp
        events.cpp
        gpu.cpp
        gpu_primitives.cpp
        gpu_sdl3_device.cpp
        gpu_sdl3_draw.cpp
        gpu_sdl3_present.cpp
        gpu_sdl3_vram.cpp
        kernel.cpp
        movie.cpp
        psyq_ext.cpp
        vsync.cpp
    )
    list(
        APPEND _psx_headers
        audio.h
        backend.h
        kernel.h
        movie.h
        psyq_ext.h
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
if(NOT BOF3_32BIT)
    target_compile_definitions(bof3_psx PUBLIC PSYQ_PORTABLE_PTAG=1)
endif()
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
