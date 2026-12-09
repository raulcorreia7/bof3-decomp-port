set(_sim_sources setup.cpp)
set(_sim_headers "")

if(BOF3_BUILD_GAME)
    list(APPEND _sim_sources game_setup.cpp)
    list(APPEND _sim_headers game_setup.h)
endif()

add_library(bof3_sim STATIC ${_sim_sources})
if(_sim_headers)
    target_sources(
        bof3_sim
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES ${_sim_headers}
    )
endif()
target_include_directories(
    bof3_sim
    SYSTEM
    PRIVATE "${PROJECT_SOURCE_DIR}/third_party/tomlplusplus/include"
)
target_link_libraries(
    bof3_sim
    PUBLIC bof3_machine
    PRIVATE bof3_warnings
)
if(BOF3_BUILD_GAME)
    target_compile_definitions(bof3_sim PRIVATE BOF3_HAS_DECOMP=1)
endif()
