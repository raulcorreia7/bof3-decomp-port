# Decomp checkout discovery and configure-depends wiring.

set(BOF3_GAME "AUTO" CACHE STRING "Build the game from the decomp: AUTO, ON, or OFF")
set_property(CACHE BOF3_GAME PROPERTY STRINGS AUTO ON OFF)
set(BOF3_DECOMP_DIR "" CACHE PATH "Path to bof3-decomp checkout (default: third_party/bof3-decomp)")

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

set(_bof3_native_cmake "${_bof3_decomp_resolved}/cmake/native.cmake")
if(EXISTS "${_bof3_native_cmake}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_native_cmake}")
endif()

if(EXISTS "${_bof3_decomp_resolved}/.git")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_decomp_resolved}/.git")
    set(_bof3_gitdir "${_bof3_decomp_resolved}/.git")
    if(NOT IS_DIRECTORY "${_bof3_gitdir}")
        file(READ "${_bof3_gitdir}" _bof3_gitfile)
        if(_bof3_gitfile MATCHES "gitdir:[ \t]*([^\r\n]+)")
            get_filename_component(
                _bof3_gitdir
                "${CMAKE_MATCH_1}"
                ABSOLUTE
                BASE_DIR "${_bof3_decomp_resolved}"
            )
        endif()
    endif()
    foreach(_bof3_git_watch IN ITEMS "${_bof3_gitdir}/HEAD" "${_bof3_gitdir}/logs/HEAD" "${_bof3_gitdir}/index")
        if(EXISTS "${_bof3_git_watch}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_git_watch}")
        endif()
    endforeach()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp_python.py")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp_python.py"
    )
endif()

if(EXISTS "${_bof3_decomp_resolved}")
    file(
        GLOB_RECURSE _bof3_decomp_inputs
        CONFIGURE_DEPENDS
        "${_bof3_decomp_resolved}/config/emi/*"
        "${_bof3_decomp_resolved}/config/exe/*"
        "${_bof3_decomp_resolved}/src/*.c"
        "${_bof3_decomp_resolved}/src/*.h"
        "${_bof3_decomp_resolved}/include/*.h"
        "${_bof3_decomp_resolved}/tools/build/*.py"
    )
endif()

set(BOF3_HAS_DECOMP FALSE)
if(EXISTS "${_bof3_native_cmake}")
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
            "No decomp at ${_bof3_decomp_resolved}: set -DBOF3_DECOMP_DIR to a checkout holding cmake/native.cmake"
        )
    elseif(_bof3_decomp_present)
        message(
            FATAL_ERROR
            "Decomp directory ${_bof3_decomp_resolved} exists but lacks cmake/native.cmake. Run 'make update' or pass -DBOF3_GAME=OFF."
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
