set(PSYZ_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psyz/psyz")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PSYZ_ROOT}/CMakeLists.txt")

    file(READ "${PSYZ_ROOT}/CMakeLists.txt" _psyz_cmake_text)
    string(REGEX MATCH "set\\(PSYZ_SOURCES[ \t\r\n]+([^)]+)\\)" _psyz_match "${_psyz_cmake_text}")
    if(NOT _psyz_match)
        message(FATAL_ERROR "psyz: no PSYZ_SOURCES block in ${PSYZ_ROOT}/CMakeLists.txt")
    endif()
    string(REGEX MATCHALL "[^ \t\r\n]+" _psyz_raw_sources "${CMAKE_MATCH_1}")

    set(_psyz_excluded
        "src/psyz/kernel.c"
        "src/psyz/libcd.c"
        "src/psyz/libcard.c"
        "src/psyz/libgpu.c"
        "src/psyz/libsnd.c"
        "src/psyz/libgs.c"
        "src/psyz/libsn.c"
        "../decomp/src/libcd/cdread2.c"
        "../decomp/src/libcd/iso9660.c"
        "../decomp/src/libcd/toc.c"
        "../decomp/src/libcd/type.c"
        "../decomp/src/libgpu/ext.c"
        "../decomp/src/libgpu/font.c"
        "../decomp/src/libgpu/otag.c"
        "../decomp/src/libgpu/prim.c"
        "../decomp/src/libgpu/sys.c"
        "../decomp/src/libgpu/tmd.c"
        "../decomp/src/libgs/gs_002.c"
        "../decomp/src/libgs/gs_003.c"
        "../decomp/src/libsnd/ssstop.c"
        "../decomp/src/libsnd/decres.c"
        "../decomp/src/libsnd/vm_n2p.c"
        "../decomp/src/libsnd/vm_seq.c"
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
        "${PSYZ_ROOT}/src/psyz/libgte_sw_sqrt.c"
    )

    add_library(psyz STATIC ${PSYZ_SOURCES})
    set_target_properties(
        psyz
        PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS ON
    )
    target_compile_definitions(psyz PUBLIC __psyz PRIVATE _FILE_OFFSET_BITS=64)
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

    add_library(psyz_headers INTERFACE)
    target_include_directories(psyz_headers SYSTEM INTERFACE "${PSYZ_ROOT}/include")
    target_compile_definitions(psyz_headers INTERFACE __psyz)

    add_library(bof3_psx_backend ALIAS psyz)
    add_library(bof3_psx_backend_headers ALIAS psyz_headers)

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

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/lz4/lz4.c")
    add_library(bof3_lz4 STATIC "${CMAKE_CURRENT_SOURCE_DIR}/lz4/lz4.c")
    set_target_properties(
        bof3_lz4
        PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
    )
    if(MSVC)
        target_compile_options(bof3_lz4 PRIVATE /W0)
    else()
        target_compile_options(bof3_lz4 PRIVATE -w)
    endif()
    target_include_directories(bof3_lz4 SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lz4")
endif()
