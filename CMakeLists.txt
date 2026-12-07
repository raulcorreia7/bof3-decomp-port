cmake_minimum_required(VERSION 3.28)

project(bof3-port VERSION 0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BOF3_CCACHE "Use ccache compiler launcher when available" ON)
if(
    BOF3_CCACHE
    AND NOT DEFINED CMAKE_C_COMPILER_LAUNCHER
    AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER
)
    find_program(_bof3_ccache ccache HINTS "$ENV{MSYSTEM_PREFIX}/../mingw64/bin" "C:/msys64/mingw64/bin")
    if(_bof3_ccache)
        set(CMAKE_C_COMPILER_LAUNCHER "${_bof3_ccache}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_bof3_ccache}")
    endif()
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(BOF3_32BIT TRUE)
    set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
else()
    set(BOF3_32BIT FALSE)
endif()

set(BOF3_GAME "AUTO" CACHE STRING "Build the game from the decomp: AUTO, ON, or OFF")
set_property(CACHE BOF3_GAME PROPERTY STRINGS AUTO ON OFF)

set(BOF3_PSX_BACKEND "psyz" CACHE STRING "PlayStation SDK backend: psyz, native, or mock")
set_property(CACHE BOF3_PSX_BACKEND PROPERTY STRINGS psyz native mock)

option(BOF3_DEV "Build 32-bit developer/difftest instrumentation" ${BOF3_32BIT})
option(BOF3_OVERLAYS "Build every overlay image (OFF: executable and GAME.EMI #0 only)" ON)
set(BOF3_DECOMP_DIR "" CACHE PATH "Path to bof3-decomp checkout (default: ../bof3/decomp)")

include(CTest)

string(TOLOWER "${BOF3_PSX_BACKEND}" _bof3_backend_lower)
if(_bof3_backend_lower STREQUAL "psyz")
    set(BOF3_PSX_BACKEND_NORMALIZED "psyz")
elseif(_bof3_backend_lower STREQUAL "native" OR _bof3_backend_lower STREQUAL "mock")
    message(
        FATAL_ERROR
        "BOF3_PSX_BACKEND='${_bof3_backend_lower}' is not implemented yet; "
        "currently only 'psyz' is available"
    )
else()
    message(
        FATAL_ERROR
        "Invalid BOF3_PSX_BACKEND='${BOF3_PSX_BACKEND}'; expected psyz, native, or mock"
    )
endif()

string(TOUPPER "${BOF3_GAME}" _bof3_game_upper)
if(_bof3_game_upper STREQUAL "ON" OR _bof3_game_upper STREQUAL "TRUE" OR _bof3_game_upper STREQUAL "1")
    set(_bof3_game_mode "ON")
elseif(_bof3_game_upper STREQUAL "OFF" OR _bof3_game_upper STREQUAL "FALSE" OR _bof3_game_upper STREQUAL "0")
    set(_bof3_game_mode "OFF")
elseif(_bof3_game_upper STREQUAL "AUTO")
    set(_bof3_game_mode "AUTO")
else()
    message(FATAL_ERROR "Invalid BOF3_GAME='${BOF3_GAME}'; expected AUTO, ON, or OFF")
endif()

if(_bof3_game_mode STREQUAL "ON" AND NOT BOF3_32BIT)
    message(
        FATAL_ERROR
        "BOF3_GAME=ON requires a 32-bit target: use the linux-i686 or windows-mingw32 preset "
        "(or pass -DBOF3_GAME=OFF for native 64-bit port layers)"
    )
endif()

if(BOF3_DEV AND NOT BOF3_32BIT)
    message(FATAL_ERROR "BOF3_DEV=ON requires a 32-bit target")
endif()

if(BOF3_DECOMP_DIR STREQUAL "")
    get_filename_component(_bof3_decomp_resolved "${CMAKE_CURRENT_SOURCE_DIR}/../bof3/decomp" ABSOLUTE)
else()
    get_filename_component(_bof3_decomp_resolved "${BOF3_DECOMP_DIR}" ABSOLUTE)
endif()

set(BOF3_HAS_DECOMP FALSE)
if(EXISTS "${_bof3_decomp_resolved}/tools/emit_images.py")
    set(BOF3_HAS_DECOMP TRUE)
endif()

if(_bof3_game_mode STREQUAL "ON" AND NOT BOF3_HAS_DECOMP)
    message(
        FATAL_ERROR
        "No decomp at ${_bof3_decomp_resolved}: set -DBOF3_DECOMP_DIR to a checkout holding tools/emit_images.py"
    )
endif()

set(BOF3_BUILD_GAME FALSE)
if(NOT _bof3_game_mode STREQUAL "OFF" AND BOF3_32BIT AND BOF3_HAS_DECOMP)
    set(BOF3_BUILD_GAME TRUE)
endif()

if(WIN32)
    set(BOF3_SYM_PREFIX "_")
else()
    set(BOF3_SYM_PREFIX "")
endif()

# Shared strict warnings for port C and C++ targets.
add_library(bof3_warnings INTERFACE)
target_compile_features(bof3_warnings INTERFACE cxx_std_20)
if(MSVC)
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:/W4 /WX /permissive->
            $<$<COMPILE_LANGUAGE:CXX>:/EHs-c- /GR->
    )
    target_compile_definitions(
        bof3_warnings
        INTERFACE
            _HAS_EXCEPTIONS=0
            _CRT_SECURE_NO_WARNINGS
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
else()
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(bof3_warnings INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-Wsign-conversion>)
    endif()
endif()

# Vendored dependencies (SYSTEM, header-set verification disabled around third_party).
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
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/psyz/external/SDL SYSTEM EXCLUDE_FROM_ALL)
    add_subdirectory(third_party)
endif()

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS "${_bof3_saved_verify_headers}")

if(BOF3_BUILD_GAME AND NOT BOF3_HAS_SDL)
    message(FATAL_ERROR "BOF3_GAME requires third_party/psyz/external/SDL; run tools/bootstrap.sh")
endif()

# 4 flat layers: base -> psx -> game -> app
add_subdirectory(src/base)
add_subdirectory(src/psx)
add_subdirectory(src/game)
add_subdirectory(src/app)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(NOT BOF3_BUILD_GAME AND NOT _bof3_game_mode STREQUAL "OFF")
    message(
        STATUS
        "No decomp at ${_bof3_decomp_resolved} (or 64-bit target): building port layers and tests only"
    )
endif()
