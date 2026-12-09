# ==============================================================================
# Project & Toolchain
# ==============================================================================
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

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_link_options("-Wl,--build-id")
endif()

set(BOF3_GIT_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --short HEAD
        RESULT_VARIABLE _bof3_git_rc
        OUTPUT_VARIABLE _bof3_git_out
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(_bof3_git_rc EQUAL 0 AND NOT _bof3_git_out STREQUAL "")
        set(BOF3_GIT_COMMIT "${_bof3_git_out}")
    endif()
    foreach(_bof3_git_item IN ITEMS "HEAD" "logs/HEAD")
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --git-path "${_bof3_git_item}"
            RESULT_VARIABLE _bof3_git_path_rc
            OUTPUT_VARIABLE _bof3_git_path_out
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(_bof3_git_path_rc EQUAL 0 AND NOT _bof3_git_path_out STREQUAL "")
            get_filename_component(
                _bof3_abs_git_path
                "${_bof3_git_path_out}"
                ABSOLUTE
                BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
            )
            if(EXISTS "${_bof3_abs_git_path}")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_abs_git_path}")
            endif()
        endif()
    endforeach()
endif()
set(BOF3_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
set(BOF3_BUILD_TYPE_EXPR "$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,${CMAKE_BUILD_TYPE}>")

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

# ==============================================================================
# Build Options
# ==============================================================================
set(BOF3_GAME "AUTO" CACHE STRING "Build the game from the decomp: AUTO, ON, or OFF")
set_property(CACHE BOF3_GAME PROPERTY STRINGS AUTO ON OFF)

option(BOF3_OVERLAYS "Build every overlay image (OFF: executable and GAME.EMI #0 only)" ON)
option(BOF3_SIM "Build optional simulation harness library (src/sim)" ON)
option(BOF3_TRACY "Enable Tracy profiler instrumentation when Tracy is installed" OFF)
option(BOF3_UNITY_BUILD "Enable CMake UNITY_BUILD for faster Release/non-tidy builds" OFF)
option(BOF3_LTO "Enable IPO/LTO for Release builds when supported" ON)
option(BOF3_FAST_LINKER "Use mold or lld linker on Linux when available" ON)
set(BOF3_DECOMP_DIR "" CACHE PATH "Path to bof3-decomp checkout (default: third_party/bof3-decomp)")

if(
    BOF3_FAST_LINKER
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
    AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_SHARED_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_MODULE_LINKER_FLAGS MATCHES "-fuse-ld="
)
    include(CheckLinkerFlag)
    foreach(_bof3_ld_candidate IN ITEMS "mold:mold" "lld:ld.lld")
        string(REPLACE ":" ";" _bof3_ld_pair "${_bof3_ld_candidate}")
        list(GET _bof3_ld_pair 0 _bof3_ld_name)
        list(GET _bof3_ld_pair 1 _bof3_ld_bin)
        find_program(_bof3_ld_${_bof3_ld_name} "${_bof3_ld_bin}")
        if(_bof3_ld_${_bof3_ld_name})
            check_linker_flag(CXX "-fuse-ld=${_bof3_ld_name}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                add_link_options("-fuse-ld=${_bof3_ld_name}")
                message(STATUS "bof3 fast linker: ${_bof3_ld_name}")
                break()
            endif()
        endif()
    endforeach()
endif()

if(
    BOF3_UNITY_BUILD
    AND NOT CMAKE_CXX_CLANG_TIDY
    AND NOT CMAKE_C_CLANG_TIDY
    AND CMAKE_BUILD_TYPE STREQUAL "Release"
)
    set(CMAKE_UNITY_BUILD ON)
endif()

if(BOF3_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _bof3_ipo_supported OUTPUT _bof3_ipo_error)
    if(_bof3_ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
endif()

include(CTest)

# ==============================================================================
# Decomp Discovery
# ==============================================================================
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

if(BOF3_DECOMP_DIR STREQUAL "")
    get_filename_component(_bof3_decomp_resolved "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bof3-decomp" ABSOLUTE)
else()
    get_filename_component(_bof3_decomp_resolved "${BOF3_DECOMP_DIR}" ABSOLUTE)
endif()

set(_bof3_manifest "${_bof3_decomp_resolved}/exports/port_manifest.json")
if(EXISTS "${_bof3_manifest}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_manifest}")
endif()
if(EXISTS "${_bof3_decomp_resolved}/.git")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_decomp_resolved}/.git")
    if(NOT IS_DIRECTORY "${_bof3_decomp_resolved}/.git")
        file(READ "${_bof3_decomp_resolved}/.git" _bof3_gitfile)
        if(_bof3_gitfile MATCHES "gitdir:[ \t]*([^\r\n]+)")
            get_filename_component(
                _bof3_gitdir
                "${CMAKE_MATCH_1}"
                ABSOLUTE
                BASE_DIR "${_bof3_decomp_resolved}"
            )
            if(EXISTS "${_bof3_gitdir}/HEAD")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_gitdir}/HEAD")
            endif()
            if(EXISTS "${_bof3_gitdir}/logs/HEAD")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_gitdir}/logs/HEAD")
            endif()
        endif()
    elseif(EXISTS "${_bof3_decomp_resolved}/.git/HEAD")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_decomp_resolved}/.git/HEAD")
        if(EXISTS "${_bof3_decomp_resolved}/.git/logs/HEAD")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_decomp_resolved}/.git/logs/HEAD")
        endif()
    endif()
endif()

set(BOF3_HAS_DECOMP FALSE)
if(EXISTS "${_bof3_manifest}")
    set(BOF3_HAS_DECOMP TRUE)
endif()

set(_bof3_decomp_present FALSE)
if(EXISTS "${_bof3_decomp_resolved}")
    file(GLOB _bof3_decomp_entries "${_bof3_decomp_resolved}/*")
    if(_bof3_decomp_entries)
        set(_bof3_decomp_present TRUE)
    endif()
endif()

if(NOT _bof3_game_mode STREQUAL "OFF" AND NOT BOF3_HAS_DECOMP)
    if(_bof3_game_mode STREQUAL "ON")
        message(
            FATAL_ERROR
            "No decomp at ${_bof3_decomp_resolved}: set -DBOF3_DECOMP_DIR to a checkout holding exports/port_manifest.json"
        )
    elseif(_bof3_decomp_present)
        message(
            FATAL_ERROR
            "Decomp directory ${_bof3_decomp_resolved} exists but lacks exports/port_manifest.json. Run 'make update' or pass -DBOF3_GAME=OFF."
        )
    endif()
endif()

set(BOF3_BUILD_GAME FALSE)
if(NOT _bof3_game_mode STREQUAL "OFF" AND BOF3_HAS_DECOMP)
    set(BOF3_BUILD_GAME TRUE)
endif()
message(
    STATUS
    "bof3 game target: ${BOF3_BUILD_GAME} (BOF3_GAME=${_bof3_game_mode}, decomp=${_bof3_decomp_resolved})"
)

if(APPLE OR (WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4))
    set(BOF3_SYM_PREFIX "_")
else()
    set(BOF3_SYM_PREFIX "")
endif()

# ==============================================================================
# Compiler Warnings
# ==============================================================================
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
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough -Wundef -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -Wnon-virtual-dtor -Woverloaded-virtual>
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(bof3_warnings INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-Wsign-conversion>)
    endif()
endif()

# ==============================================================================
# Dependencies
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
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
    set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
    set(SDL_TRAY OFF CACHE BOOL "" FORCE)
    set(SDL_POWER OFF CACHE BOOL "" FORCE)
    set(SDL_LOCALE OFF CACHE BOOL "" FORCE)
    set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
    set(SDL_OPENGL OFF CACHE BOOL "" FORCE)
    set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
    set(SDL_KMSDRM OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/psyz/external/SDL SYSTEM EXCLUDE_FROM_ALL)
    add_subdirectory(third_party)
endif()

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS "${_bof3_saved_verify_headers}")

if(BOF3_BUILD_GAME AND NOT BOF3_HAS_SDL)
    message(FATAL_ERROR "BOF3_GAME requires third_party/psyz/external/SDL; run tools/bootstrap.sh")
endif()

# ==============================================================================
# Targets (5 flat layers: platform -> core -> psx -> engine -> game)
# ==============================================================================
add_subdirectory(src/platform)
add_subdirectory(src/core)
if(BOF3_TRACY)
    find_package(Tracy REQUIRED)
    target_compile_definitions(bof3_core PUBLIC BOF3_ENABLE_TRACY=1)
    target_link_libraries(bof3_core PUBLIC Tracy::TracyClient)
endif()
add_subdirectory(src/psx)
add_subdirectory(src/engine)
if(BOF3_SIM)
    add_subdirectory(src/sim)
endif()
add_subdirectory(src/game)
if(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE)
    # Decomp C units carry intentional cross-TU type mismatches that GCC LTO rejects; keep LTO on port/third-party targets.
    get_property(_bof3_game_targets DIRECTORY src/game PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _bof3_game_targets)
        get_target_property(_t_type "${_t}" TYPE)
        if(_t_type STREQUAL "OBJECT_LIBRARY")
            set_property(TARGET "${_t}" PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
        endif()
    endforeach()
endif()

# ==============================================================================
# Testing
# ==============================================================================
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
endif()
install(FILES README.md DESTINATION .)
install(FILES LICENSE DESTINATION . OPTIONAL)

set(CPACK_PACKAGE_NAME "bof3")
set(CPACK_PACKAGE_VENDOR "bof3-decomp-port")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Breath of Fire III native port")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(_bof3_package_arch "x86")
else()
    set(_bof3_package_arch "${CMAKE_SYSTEM_PROCESSOR}")
endif()
set(CPACK_PACKAGE_FILE_NAME
    "bof3-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${_bof3_package_arch}"
)
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
include(CPack)
