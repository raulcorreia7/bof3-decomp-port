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

if(MSVC)
    set(_native_game_opts "")
else()
    set(_native_game_opts
        -fwrapv
    )
endif()

set(BOF3_DECOMP_NATIVE_PSYQ_TARGET "bof3_psyq_compat" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_PRELUDE "${_prelude}" CACHE FILEPATH "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_DEFS "BOF3_PORT=1" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_OPTIONS "${_native_game_opts}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN "${BOF3_FEATURE_WIDESCREEN}" CACHE BOOL "" FORCE)

set(BOF3_DECOMP_PYTHON "" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp")
if(NOT BOF3_DECOMP_PYTHON)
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
            set(BOF3_DECOMP_PYTHON "${_py}" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp" FORCE)
            break()
        endif()
    endforeach()
endif()

set(BOF3_NATIVE_EMIT_CACHE
    "${PROJECT_SOURCE_DIR}/build/.cache/native-emit"
    CACHE PATH
    "Folder that keeps native.py emit output by input key; empty runs it on every configure"
)
if(BOF3_DECOMP_PYTHON AND BOF3_NATIVE_EMIT_CACHE)
    set(_bof3_launcher_args
        "\"${BOF3_DECOMP_PYTHON}\" \"${PROJECT_SOURCE_DIR}/tools/decomp_python.py\" --cache \"${BOF3_NATIVE_EMIT_CACHE}\""
    )
    if(CMAKE_HOST_WIN32)
        set(_bof3_launcher "${CMAKE_CURRENT_BINARY_DIR}/decomp-python.cmd")
        file(CONFIGURE OUTPUT "${_bof3_launcher}" CONTENT "@${_bof3_launcher_args} %*\r\n" @ONLY)
    else()
        set(_bof3_launcher "${CMAKE_CURRENT_BINARY_DIR}/decomp-python")
        file(CONFIGURE OUTPUT "${_bof3_launcher}" CONTENT "#!/bin/sh\nexec ${_bof3_launcher_args} \"$@\"\n" @ONLY)
        file(CHMOD "${_bof3_launcher}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    endif()
    set(BOF3_DECOMP_GENERATOR_PYTHON "${_bof3_launcher}" CACHE FILEPATH "" FORCE)
else()
    set(BOF3_DECOMP_GENERATOR_PYTHON "${BOF3_DECOMP_PYTHON}" CACHE FILEPATH "" FORCE)
endif()

add_subdirectory("${_bof3_decomp_resolved}" "${CMAKE_CURRENT_BINARY_DIR}/decomp" EXCLUDE_FROM_ALL)

# Older checkouts silently select the standalone SDK when they ignore the port's settings.
get_target_property(_native_links native_game LINK_LIBRARIES)
if(NOT BOF3_DECOMP_NATIVE_PSYQ_TARGET IN_LIST _native_links)
    message(FATAL_ERROR
        "Decomp at ${_bof3_decomp_resolved} did not select ${BOF3_DECOMP_NATIVE_PSYQ_TARGET}. "
        "Run 'git submodule update --init third_party/bof3-decomp' or update BOF3_DECOMP_DIR."
    )
endif()

# Decomp units have cross-TU prototype mismatches (e.g. Actor_RequestRoute) that GCC LTO flags.
set_target_properties(
    native_game
    native_slots
    PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
        UNITY_BUILD OFF
)

if(BOF3_FEATURE_WIDESCREEN)
    set_target_properties(
        native_game_widescreen
        PROPERTIES
            INTERPROCEDURAL_OPTIMIZATION OFF
            INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
            UNITY_BUILD OFF
    )
endif()

if(MSVC)
    set(_port_game_c_args
        /J
        ${_native_game_opts}
        -DTARGET_PSX=0
        -DBOF3_PORT=1
        "/FI${_prelude}"
        "-I${_bof3_decomp_resolved}/src"
        "-I${_bof3_decomp_resolved}/include"
    )
else()
    set(_port_game_c_args
        -funsigned-char
        ${_native_game_opts}
        -DTARGET_PSX=0
        -DBOF3_PORT=1
        "SHELL:-include \"${_prelude}\""
        "-I${_bof3_decomp_resolved}/src"
        "-I${_bof3_decomp_resolved}/include"
    )
endif()

add_library(bof3_game_cheats OBJECT cheats.c)
set_target_properties(
    bof3_game_cheats
    PROPERTIES
        C_STANDARD 17
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        UNITY_BUILD OFF
)
target_link_libraries(bof3_game_cheats PRIVATE bof3_psyq_compat)
target_compile_options(bof3_game_cheats PRIVATE ${_port_game_c_args})
target_compile_definitions(bof3_game_cheats PRIVATE BOF3_HAS_OVERLAYS=1)

if(BOF3_SIM)
    add_library(bof3_sim_glue OBJECT "${PROJECT_SOURCE_DIR}/src/sim/save.c")
    set_target_properties(
        bof3_sim_glue
        PROPERTIES
            C_STANDARD 17
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS OFF
            UNITY_BUILD OFF
    )
    target_link_libraries(bof3_sim_glue PRIVATE bof3_psyq_compat)
    target_compile_options(bof3_sim_glue PRIVATE ${_port_game_c_args})
endif()

add_library(bof3_native_bindings OBJECT native_bindings.c)
set_target_properties(
    bof3_native_bindings
    PROPERTIES
        C_STANDARD 17
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        UNITY_BUILD OFF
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

# Enhanced alone links the widescreen-enabled native game variant.
add_library(bof3_code_enhanced INTERFACE)
if(BOF3_FEATURE_WIDESCREEN)
    target_sources(
        bof3_code_enhanced
        INTERFACE
            $<TARGET_OBJECTS:bof3_native_bindings>
            $<TARGET_OBJECTS:bof3_native_runtime>
            $<TARGET_OBJECTS:native_game_widescreen>
            $<TARGET_OBJECTS:native_slots>
    )
else()
    target_link_libraries(bof3_code_enhanced INTERFACE bof3_code)
endif()
