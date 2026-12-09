find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_test(
    NAME gen_test
    COMMAND
        "${Python3_EXECUTABLE}"
        -m
        unittest
        discover
        -s
        "${PROJECT_SOURCE_DIR}/tools/tests"
)
set_tests_properties(gen_test PROPERTIES LABELS small)

add_test(
    NAME lockstep_test
    COMMAND
        "${Python3_EXECUTABLE}"
        -m
        unittest
        discover
        -s
        "${PROJECT_SOURCE_DIR}/tools/reference"
)
set_tests_properties(lockstep_test PROPERTIES LABELS small)

add_executable(core_test core/core_test.cpp)
target_link_libraries(core_test PRIVATE bof3_core bof3_warnings)
add_test(NAME core_test COMMAND core_test)
set_tests_properties(core_test PROPERTIES LABELS small)

add_executable(frame_clock_test engine/frame_clock_test.cpp)
target_link_libraries(frame_clock_test PRIVATE bof3_engine bof3_warnings)
add_test(NAME frame_clock_test COMMAND frame_clock_test)
set_tests_properties(frame_clock_test PROPERTIES LABELS small)

add_executable(flight_recorder_test engine/flight_recorder_test.cpp)
target_link_libraries(flight_recorder_test PRIVATE bof3_engine bof3_warnings)
add_test(NAME flight_recorder_test COMMAND flight_recorder_test)
set_tests_properties(flight_recorder_test PROPERTIES LABELS small)

add_executable(metrics_test engine/metrics_test.cpp)
target_link_libraries(metrics_test PRIVATE bof3_engine bof3_warnings)
add_test(NAME metrics_test COMMAND metrics_test)
set_tests_properties(metrics_test PROPERTIES LABELS small)

add_executable(console_test psx/console_test.cpp)
target_link_libraries(console_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME console_test COMMAND console_test)
set_tests_properties(console_test PROPERTIES LABELS small)

add_executable(arena_test psx/arena_test.cpp)
target_link_libraries(arena_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME arena_test COMMAND arena_test)
set_tests_properties(arena_test PROPERTIES LABELS small)

add_executable(disk_worker_test engine/disk_worker_test.cpp)
target_link_libraries(disk_worker_test PRIVATE bof3_engine bof3_warnings)
add_test(NAME disk_worker_test COMMAND disk_worker_test)
set_tests_properties(disk_worker_test PROPERTIES LABELS small)

add_executable(save_cli_test engine/save_cli_test.cpp)
target_link_libraries(save_cli_test PRIVATE bof3_engine bof3_warnings)
add_test(NAME save_cli_test COMMAND save_cli_test)
set_tests_properties(save_cli_test PROPERTIES LABELS small)

add_executable(snapshot_test psx/snapshot_test.cpp)
target_link_libraries(snapshot_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME snapshot_test COMMAND snapshot_test)
set_tests_properties(snapshot_test PROPERTIES LABELS small)

add_executable(audio_test psx/audio_test.cpp)
target_link_libraries(audio_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME audio_test COMMAND audio_test)
set_tests_properties(audio_test PROPERTIES LABELS small)

add_executable(psyq_compat_c_test compat/compat_headers_test.c)
set_target_properties(
    psyq_compat_c_test
    PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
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

add_executable(disc_test psx/disc_test.cpp)
target_link_libraries(disc_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME disc_test COMMAND disc_test)
set_tests_properties(disc_test PROPERTIES LABELS small)

if(BOF3_HAS_SDL)
    add_executable(digest_log_test engine/digest_log_test.cpp)
    target_link_libraries(digest_log_test PRIVATE bof3_engine bof3_warnings)
    add_test(NAME digest_log_test COMMAND digest_log_test)
    set_tests_properties(digest_log_test PROPERTIES LABELS small)

    add_executable(game_test game/game_test.cpp)
    target_link_libraries(game_test PRIVATE bof3_game bof3_warnings)
    add_test(NAME game_test COMMAND game_test)
    set_tests_properties(game_test PROPERTIES LABELS small)

    if(
        CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
        OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
            AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
    )
        set(_engine_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend>")
    else()
        set(_engine_psx_link bof3_psx bof3_psx_backend)
    endif()

    add_executable(engine_test engine/engine_test.cpp)
    target_link_libraries(engine_test PRIVATE bof3_engine ${_engine_psx_link} bof3_warnings)
    if(BOF3_SIM)
        target_compile_definitions(engine_test PRIVATE BOF3_WITH_SIM=1)
        target_link_libraries(engine_test PRIVATE bof3_sim)
    endif()
    add_test(NAME engine_test COMMAND engine_test)
    set_tests_properties(engine_test PROPERTIES LABELS small)

    add_executable(input_hotplug_test engine/input_hotplug_test.cpp)
    target_link_libraries(input_hotplug_test PRIVATE bof3_engine ${_engine_psx_link} bof3_warnings)
    add_test(NAME input_hotplug_test COMMAND input_hotplug_test)
    set_tests_properties(input_hotplug_test PROPERTIES LABELS small)

    add_executable(overlay_nav_test engine/overlay_nav_test.cpp)
    target_link_libraries(overlay_nav_test PRIVATE bof3_engine bof3_imgui bof3_warnings)
    add_test(NAME overlay_nav_test COMMAND overlay_nav_test)
    set_tests_properties(overlay_nav_test PROPERTIES LABELS small)

    add_executable(memcard_test psx/memcard_test.cpp)
    target_link_libraries(
        memcard_test
        PRIVATE bof3_psx bof3_psx_backend_headers bof3_warnings
    )
    add_test(NAME memcard_test COMMAND memcard_test)
    set_tests_properties(memcard_test PROPERTIES LABELS small)

    add_executable(audio_cd_vsync_test psx/audio_cd_vsync_test.cpp)
    target_link_libraries(audio_cd_vsync_test PRIVATE bof3_psx bof3_warnings)
    add_test(NAME audio_cd_vsync_test COMMAND audio_cd_vsync_test)
    set_tests_properties(audio_cd_vsync_test PROPERTIES LABELS small)

    add_executable(ot_abi_test psx/ot_abi_test.cpp)
    target_link_libraries(ot_abi_test PRIVATE ${_engine_psx_link} bof3_warnings)
    add_test(NAME ot_abi_test COMMAND ot_abi_test)
    set_tests_properties(ot_abi_test PROPERTIES LABELS small)

    add_executable(gpu_conformance_test psx/gpu_conformance_test.cpp)
    target_link_libraries(gpu_conformance_test PRIVATE ${_engine_psx_link} bof3_warnings)
    add_test(NAME gpu_conformance_test COMMAND gpu_conformance_test)
    set_tests_properties(
        gpu_conformance_test
        PROPERTIES
            LABELS medium
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
endif()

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
    endif()
endif()

if(BOF3_BUILD_GAME)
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
