add_library(
    bof3_core
    STATIC
    crc32.cpp
    fs.cpp
    log.cpp
    platform.cpp
    strings.cpp
    sys_stats.cpp
)
target_sources(
    bof3_core
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            bits.h
            crc32.h
            endian.h
            fs.h
            hash.h
            log.h
            platform.h
            profile.h
            strings.h
            sys_stats.h
)
target_link_libraries(bof3_core PRIVATE bof3_warnings)
if(WIN32)
    target_link_libraries(bof3_core PRIVATE psapi)
endif()
