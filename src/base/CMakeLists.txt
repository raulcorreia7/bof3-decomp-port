add_library(
    bof3_base
    STATIC
    crc32.cpp
    fs.cpp
    log.cpp
    platform.cpp
    strings.cpp
)
target_sources(
    bof3_base
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            bits.h
            crc32.h
            endian.h
            fs.h
            log.h
            platform.h
            strings.h
)
target_link_libraries(bof3_base PRIVATE bof3_warnings)
