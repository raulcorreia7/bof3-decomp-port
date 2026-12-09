if(NOT BOF3_HAS_SDL)
    return()
endif()

add_library(
    bof3_frontend
    STATIC
    audio_out.cpp
    digest_log.cpp
    host.cpp
    pad_input.cpp
    gpu_sdl3_device.cpp
    gpu_sdl3_draw.cpp
    gpu_sdl3_present.cpp
    gpu_sdl3_texcache.cpp
    gpu_sdl3_vram.cpp
    ui2d_sdl3.cpp
)
target_sources(
    bof3_frontend
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            audio_out.h
            digest_log.h
            host.h
            pad_input.h
            ui2d_sdl3.h
            video_sdl3.h
)
target_link_libraries(
    bof3_frontend
    PUBLIC bof3_psx bof3_core
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3-static
        bof3_warnings
)
target_include_directories(bof3_frontend PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_frontend PRIVATE -Wno-array-bounds)
endif()

add_library(bof3_post_filters STATIC gpu_sdl3_filters.cpp)
target_link_libraries(
    bof3_post_filters
    PUBLIC bof3_frontend
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3-static
        bof3_warnings
)
target_include_directories(bof3_post_filters PUBLIC "${PROJECT_SOURCE_DIR}/src")

add_library(bof3_tex_upscale STATIC tex_upscale.cpp)
target_link_libraries(bof3_tex_upscale PUBLIC bof3_frontend PRIVATE bof3_warnings)
target_include_directories(bof3_tex_upscale PUBLIC "${PROJECT_SOURCE_DIR}/src")
