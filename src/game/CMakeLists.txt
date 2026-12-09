# Breath of Fire III game layer: game descriptor, EMI loader, and native 64-bit decomp code target.
add_library(
    bof3_game_save
    STATIC
    save_codec.cpp
)
target_sources(
    bof3_game_save
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            save_codec.h
)
target_link_libraries(
    bof3_game_save
    PUBLIC bof3_engine
    PRIVATE bof3_toml bof3_warnings
)

if(BOF3_HAS_SDL)
    add_library(
        bof3_game
        STATIC
        game.cpp
        emi.cpp
    )
    target_sources(
        bof3_game
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES
                game.h
                emi.h
    )
    target_link_libraries(
        bof3_game
        PUBLIC bof3_engine bof3_game_save
        PRIVATE bof3_warnings
    )
endif()

if(NOT BOF3_BUILD_GAME)
    return()
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(_prelude "${CMAKE_CURRENT_SOURCE_DIR}/port.h")
set(_resident_images "exe/slus_004_22" "emi/etc/game/00")
set(_gen_py "${PROJECT_SOURCE_DIR}/tools/gen.py")

set(_image_args "")
foreach(_img IN LISTS _resident_images)
    list(APPEND _image_args "--image" "${_img}")
endforeach()

set(_overlay_flag "")
if(BOF3_OVERLAYS)
    set(_overlay_flag "--overlays")
endif()

execute_process(
    COMMAND
        "${Python3_EXECUTABLE}"
        "${_gen_py}"
        image
        units
        --decomp "${_bof3_decomp_resolved}"
        ${_image_args}
        --gen "${CMAKE_CURRENT_BINARY_DIR}"
        --sym-prefix "${BOF3_SYM_PREFIX}"
        ${_overlay_flag}
    RESULT_VARIABLE _units_rc
    OUTPUT_VARIABLE _units_stdout
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT _units_rc EQUAL 0)
    message(FATAL_ERROR "tools/gen.py image units failed with exit code ${_units_rc}")
endif()

set(_game_c_args
    -w
    -funsigned-char
    -fwrapv
    -fno-strict-aliasing
    -fno-delete-null-pointer-checks
    -fdata-sections
    -fkeep-static-consts
    -DTARGET_PSX=0
    -DBOF3_PORT=1
    "SHELL:-include \"${_prelude}\""
    "-I${_bof3_decomp_resolved}/src"
    "-I${_bof3_decomp_resolved}/include"
)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    list(APPEND _game_c_args
        -fno-aggressive-loop-optimizations
        -fno-tree-dse
        -fno-dse
        -fno-isolate-erroneous-paths-dereference
        -fkeep-static-functions
    )
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
    list(APPEND _game_c_args
        -Wno-incompatible-pointer-types
        -Wno-incompatible-function-pointer-types
        -Wno-int-conversion
        -Wno-return-type
    )
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    list(APPEND _game_c_args -mno-sse)
endif()
if(CMAKE_C_FLAGS MATCHES "sanitize")
    list(APPEND _game_c_args -fno-sanitize=object-size,alignment)
endif()

string(REPLACE ";" "__BOF3_SEMI__" _units_escaped "${_units_stdout}")
string(REPLACE "\r\n" "\n" _units_escaped "${_units_escaped}")
string(REPLACE "\n" ";" _units_lines "${_units_escaped}")

set(_dep_files "")
set(_decomp_targets "")

foreach(_line IN LISTS _units_lines)
    if(_line STREQUAL "")
        continue()
    endif()
    string(REPLACE "|" ";" _fields "${_line}")
    list(GET _fields 0 _kind)
    if(_kind STREQUAL "DEP")
        list(GET _fields 1 _dep)
        list(APPEND _dep_files "${_dep}")
    else()
        list(GET _fields 2 _opts_esc)
        list(GET _fields 3 _files_esc)

        string(REPLACE "__BOF3_SEMI__" ";" _unit_files "${_files_esc}")
        string(REPLACE "__BOF3_SEMI__" ";" _raw_opts "${_opts_esc}")

        # Group -include <path> pairs with SHELL: so CMake never deduplicates -include.
        set(_unit_opts "")
        list(LENGTH _raw_opts _n_opts)
        set(_i 0)
        while(_i LESS _n_opts)
            list(GET _raw_opts ${_i} _opt)
            if(_opt STREQUAL "-include")
                math(EXPR _next "${_i} + 1")
                list(GET _raw_opts ${_next} _inc_file)
                list(APPEND _unit_opts "SHELL:-include \"${_inc_file}\"")
                math(EXPR _i "${_i} + 2")
            else()
                list(APPEND _unit_opts "${_opt}")
                math(EXPR _i "${_i} + 1")
            endif()
        endwhile()

        add_library(${_kind} OBJECT ${_unit_files})
        list(APPEND _decomp_targets "${_kind}")
        set_target_properties(
            ${_kind}
            PROPERTIES
                C_STANDARD 90
                C_STANDARD_REQUIRED ON
                C_EXTENSIONS ON
        )
        target_link_libraries(${_kind} PRIVATE bof3_psyq_compat)
        target_compile_options(${_kind} PRIVATE ${_game_c_args} ${_unit_opts})
    endif()
endforeach()

if(_dep_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_dep_files})
endif()

set(_resident_bss_c "${CMAKE_CURRENT_BINARY_DIR}/resident_bss.c")
set(_overlay_trampolines_c "${CMAKE_CURRENT_BINARY_DIR}/overlay_trampolines.c")
set(_overlay_windows_c "${CMAKE_CURRENT_BINARY_DIR}/overlay_windows.c")
set(_overlays_inl "${CMAKE_CURRENT_BINARY_DIR}/overlays.inl")
set(_program_images_cpp "${CMAKE_CURRENT_BINARY_DIR}/program_images.cpp")

add_custom_command(
    OUTPUT
        "${_resident_bss_c}"
        "${_overlay_trampolines_c}"
        "${_overlay_windows_c}"
        "${_overlays_inl}"
        "${_program_images_cpp}"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${_gen_py}"
        image
        native
        --decomp "${_bof3_decomp_resolved}"
        ${_image_args}
        --gen "${CMAKE_CURRENT_BINARY_DIR}"
        --sym-prefix "${BOF3_SYM_PREFIX}"
    DEPENDS
        ${_dep_files}
        "${CMAKE_CURRENT_BINARY_DIR}/ov_meta.json"
        "${_gen_py}"
    COMMENT "Generating native 64-bit resident BSS, overlay trampolines, and dispatch tables"
    VERBATIM
)

add_custom_target(
    bof3_game_gen
    DEPENDS
        "${_resident_bss_c}"
        "${_overlay_trampolines_c}"
        "${_overlay_windows_c}"
        "${_overlays_inl}"
        "${_program_images_cpp}"
)

set_source_files_properties(
    "${_resident_bss_c}"
    "${_overlay_trampolines_c}"
    "${_overlay_windows_c}"
    "${_overlays_inl}"
    "${_program_images_cpp}"
    PROPERTIES GENERATED TRUE
)

add_library(
    bof3_native_glue
    OBJECT
    "${_resident_bss_c}"
    "${_overlay_trampolines_c}"
    "${_overlay_windows_c}"
    cheats.c
)
if(BOF3_SIM)
    target_sources(bof3_native_glue PRIVATE "${PROJECT_SOURCE_DIR}/src/sim/save.c")
endif()
add_dependencies(bof3_native_glue bof3_game_gen)
set_target_properties(
    bof3_native_glue
    PROPERTIES
        C_STANDARD 90
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS ON
)
target_link_libraries(bof3_native_glue PRIVATE bof3_psyq_compat)
target_compile_options(bof3_native_glue PRIVATE $<$<COMPILE_LANGUAGE:C>:${_game_c_args}>)
if(BOF3_OVERLAYS)
    target_compile_definitions(bof3_native_glue PRIVATE BOF3_HAS_OVERLAYS=1)
endif()

set(_decomp_objs "")
foreach(_t IN LISTS _decomp_targets)
    list(APPEND _decomp_objs "$<TARGET_OBJECTS:${_t}>")
endforeach()

add_library(bof3_code INTERFACE)
target_sources(
    bof3_code
    INTERFACE
        "${_program_images_cpp}"
        $<TARGET_OBJECTS:bof3_native_glue>
        ${_decomp_objs}
)
add_dependencies(bof3_code bof3_game_gen)

add_executable(bof3 main.cpp)
if(BOF3_SIM)
    target_compile_definitions(bof3 PRIVATE BOF3_WITH_SIM=1)
    target_link_libraries(bof3 PRIVATE bof3_sim)
endif()
if(
    CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
    OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
)
    set(_bof3_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend>")
else()
    set(_bof3_psx_link bof3_psx bof3_psx_backend)
endif()
target_link_libraries(
    bof3
    PRIVATE
        bof3_game
        bof3_code
        bof3_engine
        ${_bof3_psx_link}
        SDL3::SDL3-static
        bof3_warnings
)

set(_bof3_link_args "")
if(NOT MSVC AND NOT APPLE)
    list(APPEND _bof3_link_args -static-libstdc++ -static-libgcc)
endif()
target_link_options(bof3 PRIVATE ${_bof3_link_args})
