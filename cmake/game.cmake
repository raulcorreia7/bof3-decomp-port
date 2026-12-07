# The game from the decomp, around the port core: PsyZ, the game units, the shim, the binary.
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)

# --- PsyZ, built as itself (its own headers and __psyz layouts) -------------------------
add_subdirectory(
    third_party/psyz/psyz
    "${CMAKE_BINARY_DIR}/psyz"
    EXCLUDE_FROM_ALL
)

# The shim defines the PsyQ 3.7 entry points whose records differ from PsyZ's (GPU
# packets, ordering tables, DRAWENV). A renamed copy of libpsyz.a keeps PsyZ's own
# versions reachable as psyz_<name> and out of the way of the shim's.
# i386 PE/COFF spells every C symbol with a leading underscore; ELF does not.
if(WIN32)
    set(BOF3_SYM_PREFIX "_")
else()
    set(BOF3_SYM_PREFIX "")
endif()
set(BOF3_PSYZ_RENAMES_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/sdk/psyz_renames.txt"
)
set(BOF3_PSYZ_RENAMES "${CMAKE_BINARY_DIR}/psyz_renames.txt")
file(STRINGS "${BOF3_PSYZ_RENAMES_SRC}" renames REGEX "^[A-Za-z_]")
list(
    TRANSFORM renames
    REPLACE "^([^ ]+) ([^ ]+)$" "${BOF3_SYM_PREFIX}\\1 ${BOF3_SYM_PREFIX}\\2"
)
list(JOIN renames "\n" renames)
file(CONFIGURE OUTPUT "${BOF3_PSYZ_RENAMES}" CONTENT "${renames}\n" @ONLY)
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS "${BOF3_PSYZ_RENAMES_SRC}"
)
set(BOF3_PSYZ_LIB "${CMAKE_BINARY_DIR}/libpsyz_port.a")
add_custom_command(
    OUTPUT "${BOF3_PSYZ_LIB}"
    COMMAND
        "${CMAKE_OBJCOPY}" "--redefine-syms=${BOF3_PSYZ_RENAMES}"
        "$<TARGET_FILE:psyz>" "${BOF3_PSYZ_LIB}"
    DEPENDS psyz "${BOF3_PSYZ_RENAMES}"
    COMMENT "Renaming the PsyZ entry points the shim replaces"
)
add_custom_target(psyz_port DEPENDS "${BOF3_PSYZ_LIB}")

# --- The game: decomp C, unmodified, as the 1997 compiler saw it -------------------------
option(
    BOF3_OVERLAYS
    "Build every overlay image (off: the executable and GAME.EMI #0 only)"
    ON
)
set(BOF3_SHIM_PSYQ37 "${CMAKE_CURRENT_SOURCE_DIR}/src/sdk/psyq37")
# LANGUAGE_C: the MIPS compiler predefined it and PsyQ's kernel.h hides its records without it.
# -w: the 1997 sources trip hundreds of modern warnings; the survey (tools/survey) counts them.
# PS1 C semantics: char is unsigned, overflow wraps, any pointer may alias, address 0 is RAM,
# and an index past an array's declared size reads the memory after it (retail loops do: the
# optimiser must not assume they stop inside the bounds, nor turn a null dereference into a trap).
# -fdata-sections: each datum in its own section, so tools/static_data.py can place an overlay's
# `static` data at its PS1 address like its globals.
# -fkeep-static-functions: handler tables in retail data reach static functions the C never
# calls by name; kept bodies also keep the standard calling convention the dispatcher needs.
set(BOF3_GAME_DEFINES BOF3_PORT LANGUAGE_C _LANGUAGE_C)
set(BOF3_GAME_OPTIONS
    -w
    -funsigned-char
    -fwrapv
    -fno-strict-aliasing
    -fno-delete-null-pointer-checks
    -fno-aggressive-loop-optimizations
    -fno-isolate-erroneous-paths-dereference
    -fno-pic
    -fkeep-static-functions
    -fdata-sections
)
set(BOF3_GAME_PRELUDE "${CMAKE_CURRENT_SOURCE_DIR}/src/game/bof3_port.h")
set(BOF3_GAME_INCLUDES
    "${BOF3_DECOMP_DIR}/src"
    "${BOF3_DECOMP_DIR}/include"
    "${BOF3_DECOMP_DIR}/include/psyq"
)

function(bof3_game_target target)
    set_target_properties(${target} PROPERTIES C_STANDARD 90 C_EXTENSIONS ON)
    target_include_directories(${target} BEFORE PRIVATE "${BOF3_SHIM_PSYQ37}")
    target_include_directories(${target} PRIVATE ${BOF3_GAME_INCLUDES})
    target_compile_definitions(${target} PRIVATE ${BOF3_GAME_DEFINES})
    target_compile_options(
        ${target}
        PRIVATE "SHELL:-include \"${BOF3_GAME_PRELUDE}\"" ${BOF3_GAME_OPTIONS}
    )
endfunction()

# --- Generated from the decomp: units, PS1 symbol addresses, dispatch entries -------------
set(BOF3_GEN "${CMAKE_BINARY_DIR}/gen")
set(BOF3_RESIDENT_IMAGES exe/slus_004_22 emi/etc/game/00)
set(BOF3_GEN_ARGS --decomp "${BOF3_DECOMP_DIR}")
foreach(image IN LISTS BOF3_RESIDENT_IMAGES)
    list(APPEND BOF3_GEN_ARGS --image ${image})
endforeach()
if(BOF3_OVERLAYS)
    list(APPEND BOF3_GEN_ARGS --overlays)
endif()
# Units that do not compile yet are left out (listed in gen/dropped_units.txt); their
# functions reach the dispatcher as PS1 addresses with no native body.
set(probe_flags
    -std=gnu89
    -include
    "${BOF3_GAME_PRELUDE}"
    ${BOF3_GAME_OPTIONS}
    -I${BOF3_SHIM_PSYQ37}
)
foreach(d IN LISTS BOF3_GAME_DEFINES)
    list(APPEND probe_flags -D${d})
endforeach()
foreach(i IN LISTS BOF3_GAME_INCLUDES)
    list(APPEND probe_flags -I${i})
endforeach()
set(probe_args)
foreach(flag IN LISTS probe_flags)
    list(APPEND probe_args "--probe-flag=${flag}")
endforeach()
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_image.py"
        ${BOF3_GEN_ARGS} "--sym-prefix=${BOF3_SYM_PREFIX}" --probe-cc
        "${CMAKE_C_COMPILER}" "--probe-flags=${CMAKE_C_FLAGS}" ${probe_args}
        --unit-fixes "${CMAKE_CURRENT_SOURCE_DIR}/cmake/unit_fixes.toml"
        --no-dse-units
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/inside_object_units.txt"
        --probe-report "${BOF3_GEN}/dropped_units.txt" --cmake-out
        "${BOF3_GEN}/units.cmake" --ld-out "${BOF3_GEN}/resident.ld"
        --entries-out "${BOF3_GEN}/resident.json" --sdk-out
        "${BOF3_GEN}/sdk_names.txt"
    RESULT_VARIABLE gen_result
)
if(NOT gen_result EQUAL 0)
    message(FATAL_ERROR "tools/gen_image.py failed")
endif()
file(
    GLOB BOF3_PATCHES
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/*.patch"
)
set_property(
    DIRECTORY
    APPEND
    PROPERTY
        CMAKE_CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_image.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/unit_fixes.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/inside_object_units.txt"
            "${BOF3_DECOMP_DIR}/build/meson/compile_commands.json"
            ${BOF3_PATCHES}
)

# Each overlay image: its units as an object library, then its own namespace and addresses
# (tools/prefix_image.py) as a static archive with a linker-script fragment.
function(bof3_add_overlay image prefix elf)
    string(REGEX REPLACE "__$" "" name "${prefix}")
    add_library(${name} OBJECT ${ARGN})
    bof3_game_target(${name})
    set(out "${BOF3_GEN}/ov/${name}")
    add_custom_command(
        OUTPUT "${out}.a" "${out}.ld" "${out}.json"
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/prefix_image.py" --elf "${elf}"
            --prefix ${prefix} "--sym-prefix=${BOF3_SYM_PREFIX}" --resident
            "${BOF3_GEN}/resident.ld" --sdk "${BOF3_GEN}/sdk_names.txt"
            --objcopy "${CMAKE_OBJCOPY}" --ar "${CMAKE_AR}" --out "${out}"
            "$<TARGET_OBJECTS:${name}>"
        DEPENDS
            ${name}
            "$<TARGET_OBJECTS:${name}>"
            "${elf}"
            "${BOF3_GEN}/resident.ld"
            "${BOF3_GEN}/sdk_names.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/prefix_image.py"
        COMMAND_EXPAND_LISTS
        COMMENT "Namespacing overlay ${image}"
    )
    set_property(GLOBAL APPEND PROPERTY BOF3_OVERLAY_ARCHIVES "${out}.a")
    set_property(GLOBAL APPEND PROPERTY BOF3_OVERLAY_ENTRIES "${out}.json")
    set_property(GLOBAL APPEND PROPERTY BOF3_OVERLAY_SCRIPTS "${out}.ld")
endfunction()

include("${BOF3_GEN}/units.cmake")
add_library(bof3_game OBJECT ${BOF3_GAME_UNITS})
bof3_game_target(bof3_game)

get_property(overlay_archives GLOBAL PROPERTY BOF3_OVERLAY_ARCHIVES)
get_property(overlay_entries GLOBAL PROPERTY BOF3_OVERLAY_ENTRIES)
string(JOIN "\n" overlay_entries_text ${overlay_entries})
file(
    CONFIGURE
    OUTPUT "${BOF3_GEN}/overlay_entries.txt"
    CONTENT "${overlay_entries_text}\n"
    @ONLY
)
get_property(overlay_scripts GLOBAL PROPERTY BOF3_OVERLAY_SCRIPTS)
add_custom_command(
    OUTPUT "${BOF3_GEN}/program_images.cpp" "${BOF3_GEN}/overlays.ld"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_dispatch.py" --resident
        "${BOF3_GEN}/resident.json" --table-out "${BOF3_GEN}/program_images.cpp"
        --ld-out "${BOF3_GEN}/overlays.ld" --entries-file
        "${BOF3_GEN}/overlay_entries.txt"
    DEPENDS
        "${BOF3_GEN}/resident.json"
        "${BOF3_GEN}/overlay_entries.txt"
        ${overlay_entries}
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_dispatch.py"
    COMMENT "Writing the program image table"
)
add_custom_command(
    OUTPUT "${BOF3_GEN}/disc_layout.cpp"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_disc_layout.py"
        "${BOF3_DECOMP_DIR}/config/disc.toml" "${BOF3_GEN}/disc_layout.cpp"
    DEPENDS
        "${BOF3_DECOMP_DIR}/config/disc.toml"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_disc_layout.py"
    COMMENT "Generating the disc layout"
)

# --- sdk: the SDK entry points PsyZ does not serve as the game needs them -----------------
add_library(
    bof3_sdk
    OBJECT
    src/sdk/cd.cpp
    src/sdk/gpu.cpp
    src/sdk/gpu_primitives.cpp
    src/sdk/kernel.cpp
    src/sdk/missing.cpp
)
add_dependencies(bof3_sdk psyz_port)
target_include_directories(bof3_sdk PUBLIC src/sdk/include)
target_include_directories(
    bof3_sdk
    SYSTEM
    PRIVATE third_party/psyz/psyz/include third_party/minicoro
)
target_compile_definitions(bof3_sdk PRIVATE __psyz)
target_compile_options(bof3_sdk PRIVATE ${BOF3_WARNINGS})
if(WIN32)
    # mingw-w64's __readfsdword (GetCurrentFiber, inlined from minicoro) is a known
    # -Warray-bounds false positive: the fs-segment read looks like a read of address 0.
    set_source_files_properties(
        src/sdk/kernel.cpp
        PROPERTIES COMPILE_OPTIONS -Wno-array-bounds
    )
endif()
target_link_libraries(bof3_sdk PUBLIC bof3_core bof3_disc)

# --- app: the entry, the generated image glue and the game, linked as one binary ---------
add_executable(
    bof3
    src/app/diff_capture.cpp
    src/app/disc_prompt.cpp
    src/app/input_state.cpp
    src/app/main.cpp
    src/app/observe.cpp
    src/app/program_loader.cpp
    src/app/window_state.cpp
    "${BOF3_GEN}/program_images.cpp"
    "${BOF3_GEN}/disc_layout.cpp"
    $<TARGET_OBJECTS:bof3_sdk>
    $<TARGET_OBJECTS:bof3_game>
)
add_dependencies(bof3 psyz_port)
target_include_directories(bof3 PRIVATE src/game/include)
target_include_directories(
    bof3
    SYSTEM
    PRIVATE third_party/psyz/psyz/include third_party/tomlplusplus/include
)
target_compile_options(bof3 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${BOF3_WARNINGS}>)
target_compile_definitions(bof3 PRIVATE __psyz)
if(WIN32)
    # PS1 RAM sits at 0x80000000, above 2 GB: the process must be large-address-aware.
    # A fixed image base keeps the executable clear of the PS1 ranges the port maps.
    target_link_options(
        bof3
        PRIVATE "LINKER:--large-address-aware" "LINKER:--disable-dynamicbase"
    )
    target_link_libraries(bof3 PRIVATE ws2_32)
endif()
# The game's globals resolve to their PS1 addresses through the generated scripts; a
# script assignment overrides the object's own definition.
target_link_options(
    bof3
    PRIVATE
        -no-pie
        "LINKER:${BOF3_GEN}/resident.ld"
        "LINKER:${BOF3_GEN}/overlays.ld"
)
if(overlay_archives)
    # A response file keeps the 412 archive paths under Windows' command-line limit.
    list(TRANSFORM overlay_archives PREPEND "\"" OUTPUT_VARIABLE rsp)
    list(TRANSFORM rsp APPEND "\"")
    list(JOIN rsp "\n" rsp)
    file(
        CONFIGURE
        OUTPUT "${BOF3_GEN}/overlays.rsp"
        CONTENT "-Wl,--whole-archive\n${rsp}\n-Wl,--no-whole-archive\n"
        @ONLY
    )
    target_link_options(bof3 PRIVATE "@${BOF3_GEN}/overlays.rsp")
endif()
target_link_libraries(
    bof3
    PRIVATE
        bof3_sdk
        bof3_core
        bof3_disc
        bof3_dev
        bof3_os
        "${BOF3_PSYZ_LIB}"
        SDL3::SDL3
        ${CMAKE_DL_LIBS}
        m
)
set_property(
    TARGET bof3
    APPEND
    PROPERTY
        LINK_DEPENDS
            "${BOF3_GEN}/resident.ld"
            "${BOF3_GEN}/overlays.ld"
            ${overlay_archives}
            ${overlay_scripts}
)
