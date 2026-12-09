add_library(bof3_platform STATIC platform.cpp symbolize.cpp)
target_sources(
    bof3_platform
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES platform.h
)
target_link_libraries(bof3_platform PRIVATE bof3_warnings)
if(WIN32)
    target_link_libraries(bof3_platform PRIVATE psapi)
endif()
