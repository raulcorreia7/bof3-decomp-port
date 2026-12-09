find_package(Python3 REQUIRED COMPONENTS Interpreter)

function(bof3_add_test name source)
    cmake_parse_arguments(ARG "" "LABEL" "LIBS" ${ARGN})
    if(NOT ARG_LABEL)
        set(ARG_LABEL small)
    endif()
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS} bof3_warnings)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES LABELS ${ARG_LABEL})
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
bof3_add_test(chocolate_test chocolate/chocolate_test.cpp LIBS bof3_chocolate_config bof3_psx)
bof3_add_test(frame_clock_test engine/frame_clock_test.cpp LIBS bof3_engine)
bof3_add_test(flight_recorder_test engine/flight_recorder_test.cpp LIBS bof3_engine)
bof3_add_test(metrics_test engine/metrics_test.cpp LIBS bof3_engine)
bof3_add_test(disk_worker_test engine/disk_worker_test.cpp LIBS bof3_engine)
bof3_add_test(save_cli_test engine/save_cli_test.cpp LIBS bof3_engine bof3_game_save)
bof3_add_test(console_test psx/console_test.cpp LIBS bof3_psx)
bof3_add_test(arena_test psx/arena_test.cpp LIBS bof3_psx)
bof3_add_test(snapshot_test psx/snapshot_test.cpp LIBS bof3_psx)
bof3_add_test(audio_test psx/audio_test.cpp LIBS bof3_psx)
bof3_add_test(disc_test psx/disc_test.cpp LIBS bof3_psx)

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

    bof3_add_test(digest_log_test engine/digest_log_test.cpp LIBS bof3_engine)
    bof3_add_test(game_test game/game_test.cpp LIBS bof3_game)
    bof3_add_test(engine_test engine/engine_test.cpp LIBS bof3_engine ${_engine_psx_link})
    if(BOF3_SIM)
        target_compile_definitions(engine_test PRIVATE BOF3_WITH_SIM=1)
        target_link_libraries(engine_test PRIVATE bof3_sim)
    endif()
    bof3_add_test(input_hotplug_test engine/input_hotplug_test.cpp LIBS bof3_engine ${_engine_psx_link})
    bof3_add_test(overlay_ui_test engine/overlay_ui_test.cpp LIBS bof3_engine ${_engine_psx_link})
    bof3_add_test(memcard_test psx/memcard_test.cpp LIBS bof3_psx bof3_psx_backend_headers)
    bof3_add_test(audio_cd_vsync_test psx/audio_cd_vsync_test.cpp LIBS bof3_psx)
    bof3_add_test(ot_abi_test psx/ot_abi_test.cpp LIBS ${_engine_psx_link})
    bof3_add_test(gpu_conformance_test psx/gpu_conformance_test.cpp LIBS ${_engine_psx_link} LABEL medium)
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
        )
        set_tests_properties(chocolate_symbol_check PROPERTIES LABELS medium)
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

if(BOF3_BUILD_GAME AND DEFINED ENV{BOF3_DISC} AND EXISTS "$ENV{BOF3_DISC}")
    add_test(
        NAME dauna_parity
        COMMAND
            "$<TARGET_FILE:bof3>"
            --disc "$ENV{BOF3_DISC}"
            --vanilla
            --fast-cd-load
            --headless
            --mute-audio
            --frames 13300
            --until image:emi/world00/area002/09
            --input "${PROJECT_SOURCE_DIR}/tests/routes/dauna-exit.txt"
    )
    set_tests_properties(dauna_parity PROPERTIES LABELS big)
endif()
