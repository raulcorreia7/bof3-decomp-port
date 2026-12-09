# Breath of Fire III game layer: game descriptor, EMI loader, and decomp native target integration.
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
    PUBLIC bof3_machine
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
                native_runtime.h
    )
    target_link_libraries(
        bof3_game
        PUBLIC bof3_machine
        PRIVATE bof3_warnings
    )
endif()

if(NOT BOF3_BUILD_GAME)
    return()
endif()

set(_prelude "${CMAKE_CURRENT_SOURCE_DIR}/port.h")

set(_native_game_opts
    -fwrapv
    -fno-strict-aliasing
)
if(CMAKE_C_FLAGS MATCHES "sanitize")
    # 64-bit O_TAG / u8* accesses in 4-byte-aligned PS1 arenas (area_cell_tiles.c:359,
    # scena00/00/scene_frame.c:1010, ui_message_run_script.c:68).
    list(APPEND _native_game_opts -fno-sanitize=alignment)
endif()

set(REBOF3_NATIVE_PSYQ_TARGET "bof3_psyq_compat" CACHE STRING "" FORCE)
set(REBOF3_NATIVE_PRELUDE "${_prelude}" CACHE FILEPATH "" FORCE)
set(REBOF3_NATIVE_COMPILE_DEFS "BOF3_PORT=1" CACHE STRING "" FORCE)
set(REBOF3_NATIVE_COMPILE_OPTIONS "${_native_game_opts}" CACHE STRING "" FORCE)

if(NOT REBOF3_PYTHON)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    set(_bof3_py_candidates "")
    if(Python3_EXECUTABLE)
        list(APPEND _bof3_py_candidates "${Python3_EXECUTABLE}")
    endif()
    find_program(_bof3_sys_python3 NAMES python3 PATHS /usr/bin /usr/local/bin NO_DEFAULT_PATH)
    if(_bof3_sys_python3)
        list(APPEND _bof3_py_candidates "${_bof3_sys_python3}")
    endif()
    foreach(_py IN LISTS _bof3_py_candidates)
        execute_process(
            COMMAND "${_py}" -c "import yaml"
            RESULT_VARIABLE _yaml_rc
            OUTPUT_QUIET
            ERROR_QUIET
        )
        if(_yaml_rc EQUAL 0)
            set(REBOF3_PYTHON "${_py}" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp" FORCE)
            break()
        endif()
    endforeach()
endif()

add_subdirectory("${_bof3_decomp_resolved}" "${CMAKE_CURRENT_BINARY_DIR}/decomp" EXCLUDE_FROM_ALL)

# Decomp units have cross-TU prototype mismatches (e.g. Actor_RequestRoute) that GCC LTO flags.
set_target_properties(
    native_game
    native_slots
    PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
)

set(_port_game_c_args
    -funsigned-char
    -fwrapv
    -fno-strict-aliasing
    -DTARGET_PSX=0
    -DBOF3_PORT=1
    "SHELL:-include \"${_prelude}\""
    "-I${_bof3_decomp_resolved}/src"
    "-I${_bof3_decomp_resolved}/include"
)

add_library(bof3_game_cheats OBJECT cheats.c)
set_target_properties(
    bof3_game_cheats
    PROPERTIES
        C_STANDARD 90
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS ON
)
target_link_libraries(bof3_game_cheats PRIVATE bof3_psyq_compat)
target_compile_options(bof3_game_cheats PRIVATE ${_port_game_c_args})
target_compile_definitions(bof3_game_cheats PRIVATE BOF3_HAS_OVERLAYS=1)

if(BOF3_SIM)
    add_library(bof3_sim_glue OBJECT "${PROJECT_SOURCE_DIR}/src/sim/save.c")
    set_target_properties(
        bof3_sim_glue
        PROPERTIES
            C_STANDARD 90
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS ON
    )
    target_link_libraries(bof3_sim_glue PRIVATE bof3_psyq_compat)
    target_compile_options(bof3_sim_glue PRIVATE ${_port_game_c_args})
endif()

add_library(bof3_native_bindings OBJECT native_bindings.c)
set_target_properties(
    bof3_native_bindings
    PROPERTIES
        C_STANDARD 90
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS ON
)
target_link_libraries(bof3_native_bindings PRIVATE bof3_psyq_compat)
target_compile_options(bof3_native_bindings PRIVATE ${_port_game_c_args})

add_library(bof3_native_runtime OBJECT native_runtime.cpp)
target_link_libraries(
    bof3_native_runtime
    PRIVATE
        bof3_game
        native_slots
        bof3_warnings
)

add_library(bof3_code INTERFACE)
target_sources(
    bof3_code
    INTERFACE
        $<TARGET_OBJECTS:bof3_native_bindings>
        $<TARGET_OBJECTS:bof3_native_runtime>
        $<TARGET_OBJECTS:native_game>
        $<TARGET_OBJECTS:native_slots>
)
