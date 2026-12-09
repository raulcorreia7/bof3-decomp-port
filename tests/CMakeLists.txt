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

add_executable(
    compat_tests
    compat/compat_tests_main.cpp
    compat/compat_headers_test.c
    compat/compat_headers_cxx_test.cpp
)
set_target_properties(
    compat_tests
    PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
)
target_include_directories(compat_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(compat_tests PRIVATE bof3_psyq_compat)
if(MSVC)
    target_compile_options(
        compat_tests
        PRIVATE
            $<$<COMPILE_LANGUAGE:C>:/W4 /WX>
            $<$<COMPILE_LANGUAGE:CXX>:/W4 /WX /permissive- /EHs-c- /GR->
    )
else()
    target_compile_options(
        compat_tests
        PRIVATE
            $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Wpedantic -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti>
    )
endif()
foreach(_compat_suite IN ITEMS psyq_compat_c_test psyq_compat_cpp_test)
    add_test(NAME "${_compat_suite}" COMMAND compat_tests "${_compat_suite}")
    set_tests_properties("${_compat_suite}" PROPERTIES LABELS small)
endforeach()

add_executable(
    psx_tests
    psx/psx_tests_main.cpp
    psx/console_test.cpp
    psx/arena_test.cpp
    psx/snapshot_test.cpp
    psx/audio_test.cpp
    psx/disc_test.cpp
    psx/audio_cd_vsync_test.cpp
)
target_include_directories(psx_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(psx_tests PRIVATE bof3_psx bof3_warnings)
foreach(
    _psx_suite
    IN
    ITEMS
        console_test
        arena_test
        snapshot_test
        audio_test
        disc_test
        audio_cd_vsync_test
)
    add_test(NAME "${_psx_suite}" COMMAND psx_tests "${_psx_suite}")
    set_tests_properties("${_psx_suite}" PROPERTIES LABELS small)
endforeach()

add_executable(memcard_test psx/memcard_test.cpp)
target_link_libraries(memcard_test PRIVATE bof3_psx bof3_warnings)
if(BOF3_HAS_SDL)
    target_link_libraries(memcard_test PRIVATE bof3_psx_backend_headers)
endif()
add_test(NAME memcard_test COMMAND memcard_test)
set_tests_properties(memcard_test PROPERTIES LABELS small)

add_executable(
    engine_tests
    engine/engine_tests_main.cpp
    engine/frame_clock_test.cpp
    engine/flight_recorder_test.cpp
    engine/metrics_test.cpp
    engine/disk_worker_test.cpp
    engine/save_cli_test.cpp
)
target_include_directories(engine_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(engine_tests PRIVATE bof3_engine bof3_warnings)
foreach(
    _engine_suite
    IN
    ITEMS
        frame_clock_test
        flight_recorder_test
        metrics_test
        disk_worker_test
        save_cli_test
)
    add_test(NAME "${_engine_suite}" COMMAND engine_tests "${_engine_suite}")
    set_tests_properties("${_engine_suite}" PROPERTIES LABELS small)
endforeach()

if(BOF3_HAS_SDL)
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

    target_sources(
        engine_tests
        PRIVATE
            engine/digest_log_test.cpp
            engine/overlay_nav_test.cpp
            engine/engine_test.cpp
            engine/input_hotplug_test.cpp
    )
    target_compile_definitions(engine_tests PRIVATE BOF3_TEST_HAS_SDL=1)
    target_link_libraries(engine_tests PRIVATE bof3_imgui ${_engine_psx_link})
    if(BOF3_SIM)
        target_compile_definitions(engine_tests PRIVATE BOF3_WITH_SIM=1)
        target_link_libraries(engine_tests PRIVATE bof3_sim)
    endif()
    foreach(
        _engine_sdl_suite
        IN
        ITEMS
            digest_log_test
            overlay_nav_test
            engine_test
            input_hotplug_test
    )
        add_test(NAME "${_engine_sdl_suite}" COMMAND engine_tests "${_engine_sdl_suite}")
        set_tests_properties("${_engine_sdl_suite}" PROPERTIES LABELS small)
    endforeach()

    add_executable(
        psx_backend_tests
        psx/psx_backend_tests_main.cpp
        psx/ot_abi_test.cpp
        psx/gpu_conformance_test.cpp
    )
    target_include_directories(psx_backend_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(psx_backend_tests PRIVATE ${_engine_psx_link} bof3_warnings)
    add_test(NAME ot_abi_test COMMAND psx_backend_tests ot_abi_test)
    set_tests_properties(ot_abi_test PROPERTIES LABELS small)
    add_test(NAME gpu_conformance_test COMMAND psx_backend_tests gpu_conformance_test)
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
