cmake_minimum_required(VERSION 3.28)
project(bof3-port VERSION 0.1 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(BOF3_SIM "Build optional simulation harness library (src/sim)" ON)
option(BOF3_TRACY "Enable Tracy profiler instrumentation when Tracy is installed" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Toolchain)
include(Features)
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
            SDL_RENDER_GPU
            SDL_RENDER_VULKAN
            SDL_DISKAUDIO
            SDL_FRIBIDI
            SDL_LIBTHAI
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
add_subdirectory(src/app)
add_subdirectory(src/chocolate)

# Edition build entry points. Keep historical executable names until packaging, CI,
# launchers and downstream consumers can migrate together.
if(TARGET bof3-chocolate)
    add_custom_target(bof3-classic DEPENDS bof3-chocolate)
endif()
if(TARGET bof3)
    add_custom_target(bof3-enhanced DEPENDS bof3)
endif()
if(TARGET chocolate-psx)
    add_custom_target(bof3-classic-psx DEPENDS chocolate-psx)
endif()

foreach(_hot_target IN ITEMS bof3_core bof3_psx bof3_frontend psyz bof3_lz4)
    bof3_enable_hot_opt(${_hot_target})
endforeach()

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
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(_generated_notice "${CMAKE_CURRENT_BINARY_DIR}/NOTICE")
set(_notice_deps "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/LICENSE.txt")
    list(APPEND _notice_deps "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/LICENSE.txt")
endif()
add_custom_command(
    OUTPUT "${_generated_notice}"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
        --repo "${CMAKE_CURRENT_SOURCE_DIR}"
        --output "${_generated_notice}"
    DEPENDS ${_notice_deps}
    COMMENT "Generating third-party software and font NOTICE"
    VERBATIM
)
add_custom_target(bof3_notice ALL DEPENDS "${_generated_notice}")

if(BOF3_BUILD_GAME)
    add_dependencies(bof3 bof3_notice)
    install(TARGETS bof3 RUNTIME DESTINATION .)
    install(TARGETS bof3-chocolate RUNTIME DESTINATION . COMPONENT chocolate EXCLUDE_FROM_ALL)
    install(FILES docs/chocolate.md DESTINATION . COMPONENT chocolate EXCLUDE_FROM_ALL)
    install(FILES LICENSE DESTINATION . OPTIONAL COMPONENT chocolate EXCLUDE_FROM_ALL)
endif()
install(FILES README.md "${_generated_notice}" DESTINATION .)
install(FILES LICENSE DESTINATION . OPTIONAL)

if(WIN32)
    set(_cpack_os "windows")
elseif(APPLE)
    set(_cpack_os "macos")
else()
    set(_cpack_os "linux")
endif()
if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES ";")
    set(_cpack_arch "universal")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|X64)$")
    set(_cpack_arch "x64")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64|arm64)$")
    set(_cpack_arch "arm64")
else()
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _cpack_arch)
endif()

set(CPACK_PACKAGE_NAME "bof3")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${_cpack_os}-${_cpack_arch}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Breath of Fire III native port")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
