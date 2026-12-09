find_package(Python3 REQUIRED COMPONENTS Interpreter)

function(bof3_add_test name)
    cmake_parse_arguments(ARG "" "LABEL" "SOURCES;LIBS" ${ARGN})
    if(NOT ARG_SOURCES)
        set(ARG_SOURCES ${ARG_UNPARSED_ARGUMENTS})
    endif()
    if(NOT ARG_LABEL)
        set(ARG_LABEL small)
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS} bof3_warnings)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(
        ${name}
        PROPERTIES
            LABELS ${ARG_LABEL}
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
    )
endfunction()

# Python unit tests
add_test(
    NAME gen_test
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/tests"
)
set_tests_properties(gen_test PROPERTIES LABELS small)

add_test(
    NAME lockstep_test
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/reference"
)
set_tests_properties(lockstep_test PROPERTIES LABELS small)

# Core, PSX & Engine unit tests (no SDL required)
bof3_add_test(core_test core/core_test.cpp LIBS bof3_core)
set(_engine_host_test_sources
    engine/engine_host_test.cpp
    engine/disk_worker_test.cpp
    engine/save_cli_test.cpp
)
if(BOF3_FEATURE_CRASH_RECORDER)
    list(APPEND _engine_host_test_sources engine/flight_recorder_test.cpp)
endif()
bof3_add_test(
    engine_host_test
    SOURCES ${_engine_host_test_sources}
    LIBS bof3_engine bof3_game_save
)

set(_psx_test_sources
    psx/psx_test.cpp
    psx/console_test.cpp
    psx/arena_test.cpp
    psx/snapshot_test.cpp
    psx/audio_test.cpp
    psx/disc_test.cpp
)
set(_psx_test_libs bof3_psx)
if(BOF3_HAS_SDL)
    list(APPEND _psx_test_sources psx/audio_cd_vsync_test.cpp psx/memcard_test.cpp)
    list(APPEND _psx_test_libs bof3_psx_backend_headers)
endif()
bof3_add_test(psx_test SOURCES ${_psx_test_sources} LIBS ${_psx_test_libs})
if(BOF3_HAS_SDL)
    target_compile_definitions(psx_test PRIVATE BOF3_TEST_HAS_SDL=1)
endif()

# PsyQ C11 / C++20 header compatibility tests
add_executable(psyq_compat_c_test compat/compat_headers_test.c)
set_target_properties(
    psyq_compat_c_test
    PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
)
target_link_libraries(psyq_compat_c_test PRIVATE bof3_psyq_compat)
if(MSVC)
    target_compile_options(psyq_compat_c_test PRIVATE /W4 /WX)
else()
    target_compile_options(psyq_compat_c_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME psyq_compat_c_test COMMAND psyq_compat_c_test)
set_tests_properties(psyq_compat_c_test PROPERTIES LABELS small)

add_executable(psyq_compat_cpp_test compat/compat_headers_cxx_test.cpp)
target_link_libraries(psyq_compat_cpp_test PRIVATE bof3_psyq_compat)
if(MSVC)
    target_compile_options(psyq_compat_cpp_test PRIVATE /W4 /WX /permissive- /EHs-c- /GR-)
else()
    target_compile_options(
        psyq_compat_cpp_test
        PRIVATE -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti
    )
endif()
add_test(NAME psyq_compat_cpp_test COMMAND psyq_compat_cpp_test)
set_tests_properties(psyq_compat_cpp_test PROPERTIES LABELS small)

# SDL-backed unit & conformance tests
if(BOF3_HAS_SDL)
    if(
        CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
        OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
            AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
    )
        set(_engine_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend,bof3_frontend>")
    else()
        set(_engine_psx_link bof3_psx bof3_psx_backend bof3_frontend)
    endif()

    bof3_add_test(chocolate_test chocolate/chocolate_test.cpp LIBS bof3_chocolate_config ${_engine_psx_link})
    bof3_add_test(game_test game/game_test.cpp LIBS bof3_game)
    bof3_add_test(
        engine_test
        SOURCES engine/engine_test.cpp engine/input_hotplug_test.cpp
        LIBS bof3_engine ${_engine_psx_link}
    )
    if(BOF3_SIM)
        target_compile_definitions(engine_test PRIVATE BOF3_WITH_SIM=1)
        target_link_libraries(engine_test PRIVATE bof3_sim)
    endif()
    if(BOF3_FEATURES STREQUAL "all")
        bof3_add_test(overlay_ui_test engine/overlay_ui_test.cpp LIBS bof3_engine ${_engine_psx_link})
    endif()
    bof3_add_test(ot_abi_test psx/ot_abi_test.cpp LIBS ${_engine_psx_link})
    bof3_add_test(
        gpu_conformance_test
        psx/gpu_conformance_test.cpp
        LIBS bof3_post_filters bof3_tex_upscale ${_engine_psx_link}
        LABEL medium
    )
    set_tests_properties(gpu_conformance_test PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

# Game symbol & determinism integration tests
if(BOF3_BUILD_GAME AND BOF3_OVERLAYS AND NOT WIN32)
    find_program(_bof3_nm nm)
    if(_bof3_nm)
        add_test(
            NAME symbol_check
            COMMAND
                "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tools/gen.py"
                check-symbols
                --decomp "${_bof3_decomp_resolved}"
                --gen "${CMAKE_BINARY_DIR}/src/game"
                --binary "$<TARGET_FILE:bof3>"
                --sym-prefix "${BOF3_SYM_PREFIX}"
                --nm "${_bof3_nm}"
        )
        set_tests_properties(symbol_check PROPERTIES LABELS medium)

        add_test(
            NAME chocolate_symbol_check
            COMMAND
                "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tools/check_chocolate_symbols.py"
                --binary "$<TARGET_FILE:bof3-chocolate>"
                --nm "${_bof3_nm}"
                --source-dir "${PROJECT_SOURCE_DIR}/src/chocolate"
                --max-lines 440
        )
        set_tests_properties(chocolate_symbol_check PROPERTIES LABELS medium)

        if(BOF3_FEATURES STREQUAL "none")
            add_test(
                NAME none_features_symbol_check
                COMMAND
                    "${Python3_EXECUTABLE}"
                    "${PROJECT_SOURCE_DIR}/tools/check_chocolate_symbols.py"
                    --mode none
                    --binary "$<TARGET_FILE:bof3>"
                    --nm "${_bof3_nm}"
            )
            set_tests_properties(none_features_symbol_check PROPERTIES LABELS medium)
        endif()
    endif()
endif()

if(BOF3_BUILD_GAME)
    bof3_add_test(
        machine_test
        machine/machine_test.cpp
        LIBS bof3_game bof3_code bof3_machine ${_engine_psx_link} SDL3::SDL3-static
        LABEL medium
    )
    set_tests_properties(
        machine_test
        PROPERTIES
            SKIP_RETURN_CODE 77
            TIMEOUT 300
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(chocolate_parity_test chocolate/chocolate_parity_test.cpp)
    target_link_libraries(
        chocolate_parity_test
        PRIVATE bof3_chocolate_config bof3_game bof3_code bof3_machine ${_engine_psx_link}
                SDL3::SDL3-static bof3_warnings
    )
    add_test(
        NAME chocolate_parity_test
        COMMAND chocolate_parity_test --bof3 "$<TARGET_FILE:bof3>"
    )
    set_tests_properties(
        chocolate_parity_test
        PROPERTIES
            LABELS medium
            SKIP_RETURN_CODE 77
            TIMEOUT 300
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )

    add_test(
        NAME determinism_test
        COMMAND
            "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/tools/reference/lockstep.py"
            --mode self
            --skip-without-disc
            --port-bin "$<TARGET_FILE:bof3>"
            --frames 2400
            --min-vblanks 2000
    )
    set_tests_properties(
        determinism_test
        PROPERTIES
            LABELS big
            SKIP_RETURN_CODE 77
            TIMEOUT 900
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )

    add_test(
        NAME save_state_determinism_test
        COMMAND
            "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/tools/reference/lockstep.py"
            --mode save-state
            --skip-without-disc
            --port-bin "$<TARGET_FILE:bof3>"
            --frames 2400
            --snapshot-at 450
            --min-vblanks 1900
    )
    set_tests_properties(
        save_state_determinism_test
        PROPERTIES
            LABELS big
            SKIP_RETURN_CODE 77
            TIMEOUT 900
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endif()
