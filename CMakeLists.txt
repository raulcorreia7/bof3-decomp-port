cmake_minimum_required(VERSION 3.21..3.31)

project(bof3_port LANGUAGES C CXX)

# The port reproduces the PS1 address space, so the host must be 32-bit:
# configure with -DCMAKE_TOOLCHAIN_FILE=cmake/i686-linux.cmake (see README).
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(
        FATAL_ERROR
        "bof3-port builds for a 32-bit host; use cmake/i686-linux.cmake"
    )
endif()

set(BOF3_DECOMP_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../bof3/decomp"
    CACHE PATH
    "The bof3-decomp checkout, configured and built (its build/meson holds the units and image ELFs)"
)
get_filename_component(BOF3_DECOMP_DIR "${BOF3_DECOMP_DIR}" ABSOLUTE)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)

# --- Layers (docs/architecture.md). Each target sees only the headers of what it links.
set(BOF3_WARNINGS
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Werror
)
set(BOF3_OS_SUFFIX $<IF:$<BOOL:${WIN32}>,windows,posix>)

# os: PS1 memory at fixed addresses and page protection; nothing else is OS-specific.
add_library(bof3_os STATIC src/os/memory_${BOF3_OS_SUFFIX}.cpp)
target_include_directories(bof3_os PUBLIC src/os/include)

# core: the address space model, the PS-X EXE loader, program images and their thunks,
# options. No SDL, no PsyZ, no OS headers; unit-tested.
add_library(
    bof3_core
    STATIC
    src/core/address_space.cpp
    src/core/call_hooks.cpp
    src/core/keybindings.cpp
    src/core/options.cpp
    src/core/overlay_registry.cpp
    src/core/psx_exe.cpp
)
target_include_directories(bof3_core PUBLIC src/core/include)
target_include_directories(
    bof3_core
    SYSTEM
    PRIVATE third_party/tomlplusplus/include
)

# disc: the game's disc from a CUE/BIN image or extracted files, and its identity check. No
# SDL, no PsyZ, no OS headers, no third-party code; unit-tested.
add_library(
    bof3_disc
    STATIC
    src/disc/cue_image.cpp
    src/disc/disc_path.cpp
    src/disc/disc_source.cpp
    src/disc/extracted_tree.cpp
    src/disc/sha1.cpp
)
target_include_directories(bof3_disc PUBLIC src/disc/include)

# dev: diagnostics behind the fault and trap hook (an unserved call named, the fallback
# install, low-pointer reads) and the differential test's capture.
add_library(
    bof3_dev
    STATIC
    src/dev/call_redirect.cpp
    src/dev/difftest.cpp
    src/dev/fault_${BOF3_OS_SUFFIX}.cpp
    src/dev/x86_operand.cpp
)
target_include_directories(bof3_dev PUBLIC src/dev/include)
target_link_libraries(bof3_dev PUBLIC bof3_core)

foreach(layer bof3_os bof3_core bof3_disc bof3_dev)
    target_compile_options(
        ${layer}
        PUBLIC -fno-exceptions -fno-rtti
        PRIVATE ${BOF3_WARNINGS}
    )
endforeach()

# The fixed mappings on this OS; CI runs it on Linux and Windows.
add_executable(bof3_map_test tests/map_test.cpp)
target_link_libraries(bof3_map_test PRIVATE bof3_core bof3_os)
target_compile_options(bof3_map_test PRIVATE ${BOF3_WARNINGS})
if(WIN32)
    target_link_options(bof3_map_test PRIVATE "LINKER:--large-address-aware")
else()
    target_link_options(bof3_map_test PRIVATE -no-pie)
endif()

if(NOT WIN32) # the tests fork to watch the trap end a process
    enable_testing()
    add_executable(
        bof3_core_tests
        tests/disc_test.cpp
        tests/images.cpp
        tests/main.cpp
        tests/options_test.cpp
        tests/program_images_test.cpp
        tests/psx_exe_test.cpp
        tests/static_handlers_test.cpp
    )
    target_link_libraries(
        bof3_core_tests
        PRIVATE bof3_core bof3_disc bof3_dev bof3_os
    )
    target_compile_options(bof3_core_tests PRIVATE ${BOF3_WARNINGS})
    target_link_options(bof3_core_tests PRIVATE -no-pie)
    add_test(NAME core COMMAND bof3_core_tests)
    add_test(NAME map COMMAND bof3_map_test)
endif()

# --- The game, when a built decomp is there ----------------------------------------------
if(EXISTS "${BOF3_DECOMP_DIR}/build/meson/compile_commands.json")
    include(cmake/game.cmake)
else()
    message(
        STATUS
        "No built decomp at ${BOF3_DECOMP_DIR}: the port core and its tests only "
        "(set BOF3_DECOMP_DIR to build the game)"
    )
endif()
