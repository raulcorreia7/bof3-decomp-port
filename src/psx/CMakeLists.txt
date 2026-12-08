# Clean-room fixed-width PsyQ compatibility headers (header-only INTERFACE target).
add_library(bof3_psyq_compat INTERFACE)
target_include_directories(
    bof3_psyq_compat
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/psyq"
)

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
    override_disc.cpp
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
    override_disc.h
    pad_bits.h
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
        host_platform.cpp
        kernel.cpp
        movie.cpp
        psyq_ext.cpp
        vsync.cpp
    )
    list(
        APPEND _psx_headers
        audio.h
        backend.h
        host_platform.h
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
target_compile_definitions(bof3_psx PUBLIC PSYQ_PORTABLE_PTAG=1)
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
