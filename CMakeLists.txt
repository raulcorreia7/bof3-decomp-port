cmake_minimum_required(VERSION 3.28)
project(bof3-port VERSION 0.1 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(BOF3_OVERLAYS "Build every overlay image (OFF: executable and GAME.EMI #0 only)" ON)
option(BOF3_SIM "Build optional simulation harness library (src/sim)" ON)
option(BOF3_TRACY "Enable Tracy profiler instrumentation when Tracy is installed" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Toolchain)
include(Decomp)
include(CTest)

# ==============================================================================
# Third-Party Dependencies
# ==============================================================================
set(_bof3_saved_verify_headers "${CMAKE_VERIFY_INTERFACE_HEADER_SETS}")
set(CMAKE_VERIFY_INTERFACE_HEADER_SETS OFF)

add_library(bof3_toml INTERFACE)
target_include_directories(
    bof3_toml
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/include"
)

add_library(bof3_minicoro INTERFACE)
target_include_directories(
    bof3_minicoro
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minicoro"
)

set(BOF3_HAS_SDL FALSE)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/psyz/external/SDL/CMakeLists.txt")
    set(BOF3_HAS_SDL TRUE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    foreach(
        _sdl_off
        IN
        ITEMS
            SDL_SHARED
            SDL_TEST_LIBRARY
            SDL_TESTS
            SDL_EXAMPLES
            SDL_INSTALL
            SDL_CAMERA
            SDL_SENSOR
            SDL_TRAY
            SDL_POWER
            SDL_LOCALE
            SDL_HAPTIC
            SDL_OPENGL
            SDL_OPENGLES
            SDL_KMSDRM
    )
        set(${_sdl_off} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory(third_party/psyz/external/SDL SYSTEM EXCLUDE_FROM_ALL)
    add_subdirectory(third_party)
endif()

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS "${_bof3_saved_verify_headers}")

if(BOF3_BUILD_GAME AND NOT BOF3_HAS_SDL)
    message(FATAL_ERROR "BOF3_GAME requires third_party/psyz/external/SDL; run tools/bootstrap.sh")
endif()

# ==============================================================================
# Targets (platform -> core -> psx -> machine -> [frontend] -> engine -> [sim] -> game -> bof3)
# ==============================================================================
add_subdirectory(src/platform)
add_subdirectory(src/core)
if(BOF3_TRACY)
    find_package(Tracy REQUIRED)
    target_compile_definitions(bof3_core PUBLIC BOF3_ENABLE_TRACY=1)
    target_link_libraries(bof3_core PUBLIC Tracy::TracyClient)
endif()
add_subdirectory(src/psx)
add_subdirectory(src/machine)
add_subdirectory(src/frontend)
add_subdirectory(src/engine)
if(BOF3_SIM)
    add_subdirectory(src/sim)
endif()
add_subdirectory(src/game)
include(src/frontend/app.cmake)
add_subdirectory(src/chocolate)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(NOT BOF3_BUILD_GAME AND NOT _bof3_game_mode STREQUAL "OFF")
    message(
        STATUS
        "No decomp at ${_bof3_decomp_resolved} (or 64-bit target): building port layers and tests only"
    )
endif()

# ==============================================================================
# Packaging (CPack)
# ==============================================================================
if(BOF3_BUILD_GAME)
    install(TARGETS bof3 RUNTIME DESTINATION .)
    install(TARGETS bof3-chocolate RUNTIME DESTINATION . COMPONENT chocolate EXCLUDE_FROM_ALL)
    install(FILES docs/chocolate.md DESTINATION . COMPONENT chocolate EXCLUDE_FROM_ALL)
    install(FILES LICENSE DESTINATION . OPTIONAL COMPONENT chocolate EXCLUDE_FROM_ALL)
endif()
install(FILES README.md DESTINATION .)
install(FILES LICENSE DESTINATION . OPTIONAL)

set(CPACK_PACKAGE_NAME "bof3")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Breath of Fire III native port")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
