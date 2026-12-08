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

add_executable(base_test base/base_test.cpp)
target_link_libraries(base_test PRIVATE bof3_base bof3_warnings)
add_test(NAME base_test COMMAND base_test)

add_executable(frame_clock_test app/frame_clock_test.cpp)
target_link_libraries(frame_clock_test PRIVATE bof3_app bof3_warnings)
add_test(NAME frame_clock_test COMMAND frame_clock_test)

add_executable(snapshot_test psx/snapshot_test.cpp)
target_link_libraries(snapshot_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME snapshot_test COMMAND snapshot_test)

add_executable(
    interface_test
    game/interface_test.cpp
    game/interface_c_check.c
    $<TARGET_OBJECTS:bof3_game>
)
set_target_properties(
    interface_test
    PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
)
target_include_directories(interface_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(interface_test PRIVATE bof3_warnings)
add_test(NAME interface_test COMMAND interface_test)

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

if(BOF3_32BIT)
    add_executable(map_test psx/map_test.cpp)
    target_link_libraries(map_test PRIVATE bof3_psx bof3_warnings)
    if(WIN32)
        if(MSVC)
            target_link_options(map_test PRIVATE /LARGEADDRESSAWARE)
        else()
            target_link_options(map_test PRIVATE -Wl,--large-address-aware)
        endif()
    elseif(NOT APPLE)
        target_link_options(map_test PRIVATE -no-pie)
    endif()
    add_test(NAME map_test COMMAND map_test)
endif()

add_executable(disc_test psx/disc_test.cpp)
target_link_libraries(disc_test PRIVATE bof3_psx bof3_warnings)
add_test(NAME disc_test COMMAND disc_test)

if(BOF3_HAS_SDL)
    add_executable(app_test app/app_test.cpp)
    target_link_libraries(app_test PRIVATE bof3_app bof3_psx bof3_warnings)
    if(BOF3_32BIT)
        if(WIN32)
            if(MSVC)
                target_link_options(app_test PRIVATE /LARGEADDRESSAWARE)
            else()
                target_link_options(app_test PRIVATE -Wl,--large-address-aware)
            endif()
        elseif(NOT APPLE)
            target_link_options(app_test PRIVATE -no-pie)
        endif()
    endif()
    add_test(NAME app_test COMMAND app_test)

    add_executable(memcard_test psx/memcard_test.cpp)
    target_link_libraries(
        memcard_test
        PRIVATE bof3_psx bof3_psx_backend_headers bof3_warnings
    )
    add_test(NAME memcard_test COMMAND memcard_test)

    add_executable(audio_cd_vsync_test psx/audio_cd_vsync_test.cpp)
    target_link_libraries(audio_cd_vsync_test PRIVATE bof3_psx bof3_warnings)
    add_test(NAME audio_cd_vsync_test COMMAND audio_cd_vsync_test)
endif()
