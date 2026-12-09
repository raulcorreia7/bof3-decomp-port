add_library(
    bof3_core
    STATIC
    arena.cpp
    clock.cpp
    codec.cpp
    fs.cpp
    log.cpp
    rewind.cpp
    strings.cpp
    sys_stats.cpp
)
target_sources(
    bof3_core
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            arena.h
            bits.h
            clock.h
            codec.h
            endian.h
            fs.h
            hash.h
            log.h
            profile.h
            raii.h
            rewind.h
            spsc_ring.h
            strings.h
            sys_stats.h
            triple_buffer.h
)
target_link_libraries(
    bof3_core
    PUBLIC bof3_platform
    PRIVATE bof3_warnings bof3_lz4
)
