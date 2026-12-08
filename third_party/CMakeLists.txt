if(BOF3_PSX_BACKEND_NORMALIZED STREQUAL "psyz")
    set(PSYZ_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psyz/psyz")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PSYZ_ROOT}/CMakeLists.txt")

    file(READ "${PSYZ_ROOT}/CMakeLists.txt" _psyz_cmake_text)
    string(REGEX MATCH "set\\(PSYZ_SOURCES[ \t\r\n]+([^)]+)\\)" _psyz_match "${_psyz_cmake_text}")
    if(NOT _psyz_match)
        message(FATAL_ERROR "psyz: no PSYZ_SOURCES block in ${PSYZ_ROOT}/CMakeLists.txt")
    endif()
    string(REGEX MATCHALL "[^ \t\r\n]+" _psyz_raw_sources "${CMAKE_MATCH_1}")

    set(_psyz_excluded
        "src/psyz/libcd.c"
        "src/psyz/libcard.c"
        "src/psyz/libsnd.c"
        "../decomp/src/libsnd/ssstop.c"
        "../decomp/src/libsnd/decres.c"
        "src/dbgserver/dbgserver.c"
    )

    set(PSYZ_SOURCES "")
    foreach(_src IN LISTS _psyz_raw_sources)
        if(NOT _src IN_LIST _psyz_excluded)
            list(APPEND PSYZ_SOURCES "${PSYZ_ROOT}/${_src}")
        endif()
    endforeach()

    list(
        APPEND PSYZ_SOURCES
        "${PROJECT_SOURCE_DIR}/src/psx/snd/libsnd.c"
        "${PROJECT_SOURCE_DIR}/src/psx/snd/spu.c"
        "${PSYZ_ROOT}/src/psyz/libgte_sw_sqrt.c"
        "${PSYZ_ROOT}/src/platform/sdl3_log.c"
        "${PSYZ_ROOT}/src/platform/sdl3_os.c"
    )

    if(WIN32)
        list(APPEND PSYZ_SOURCES "${PSYZ_ROOT}/src/platform/module_win.c")
    else()
        list(APPEND PSYZ_SOURCES "${PSYZ_ROOT}/src/platform/module_unix.c")
    endif()

    add_library(psyz STATIC ${PSYZ_SOURCES})
    set_target_properties(
        psyz
        PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS ON
    )
    target_compile_definitions(psyz PUBLIC __psyz PRIVATE _FILE_OFFSET_BITS=64)
    if(BOF3_32BIT)
        target_compile_definitions(psyz PRIVATE GTE_64BIT)
    endif()
    target_include_directories(psyz SYSTEM PUBLIC "${PSYZ_ROOT}/include")
    target_include_directories(
        psyz
        SYSTEM
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/psyz/decomp/src/libsnd"
            "${PSYZ_ROOT}/src/psyz"
    )

    if(MSVC)
        target_compile_options(psyz PRIVATE "/FI${PROJECT_SOURCE_DIR}/src/psx/psyz_renames.h")
    else()
        target_compile_options(
            psyz
            PRIVATE
                "SHELL:-include \"${PROJECT_SOURCE_DIR}/src/psx/psyz_renames.h\""
                "-fmacro-prefix-map=${PROJECT_SOURCE_DIR}/third_party/psyz/="
        )
    endif()

    if(WIN32)
        target_include_directories(
            psyz
            SYSTEM
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/psyz/external/SDL/src/video/khronos"
        )
    endif()

    target_link_libraries(psyz PUBLIC SDL3::SDL3-static)
    if(NOT WIN32)
        target_link_libraries(psyz PUBLIC ${CMAKE_DL_LIBS})
    endif()

    add_library(psyz_headers INTERFACE)
    target_include_directories(psyz_headers SYSTEM INTERFACE "${PSYZ_ROOT}/include")
    target_compile_definitions(psyz_headers INTERFACE __psyz)

    add_library(bof3_psx_backend ALIAS psyz)
    add_library(bof3_psx_backend_headers ALIAS psyz_headers)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/imgui/imgui.cpp")
    set(IMGUI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/imgui")
    add_library(
        bof3_imgui
        STATIC
        "${IMGUI_ROOT}/imgui.cpp"
        "${IMGUI_ROOT}/imgui_draw.cpp"
        "${IMGUI_ROOT}/imgui_tables.cpp"
        "${IMGUI_ROOT}/imgui_widgets.cpp"
        "${IMGUI_ROOT}/backends/imgui_impl_sdl3.cpp"
        "${IMGUI_ROOT}/backends/imgui_impl_sdlgpu3.cpp"
    )
    target_compile_features(bof3_imgui PUBLIC cxx_std_20)
    if(MSVC)
        target_compile_options(bof3_imgui PRIVATE /EHs-c- /GR- /W0)
        target_compile_definitions(bof3_imgui PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(bof3_imgui PRIVATE -fno-exceptions -fno-rtti -w)
    endif()
    target_compile_definitions(bof3_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_include_directories(
        bof3_imgui
        SYSTEM
        PUBLIC "${IMGUI_ROOT}" "${IMGUI_ROOT}/backends"
    )
    target_link_libraries(bof3_imgui PUBLIC SDL3::SDL3-static)
endif()
