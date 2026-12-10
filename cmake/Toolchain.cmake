# Toolchain acceleration (ccache, fast linker, unity build, LTO) and shared compiler warnings.

option(BOF3_CCACHE "Use ccache compiler launcher when available" ON)
option(BOF3_UNITY_BUILD "Enable CMake UNITY_BUILD for faster Release/non-tidy builds" OFF)
option(BOF3_LTO "Enable IPO/LTO for Release builds when supported" ON)
option(BOF3_FAST_LINKER "Use mold or lld linker on Linux when available" ON)

if(
    BOF3_CCACHE
    AND NOT DEFINED CMAKE_C_COMPILER_LAUNCHER
    AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER
)
    find_program(_bof3_ccache ccache HINTS "$ENV{MSYSTEM_PREFIX}/../mingw64/bin" "C:/msys64/mingw64/bin")
    if(_bof3_ccache)
        set(CMAKE_C_COMPILER_LAUNCHER "${_bof3_ccache}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_bof3_ccache}")
    endif()
endif()

if(
    BOF3_FAST_LINKER
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
    AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_SHARED_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_MODULE_LINKER_FLAGS MATCHES "-fuse-ld="
)
    include(CheckLinkerFlag)
    foreach(_bof3_ld_candidate IN ITEMS "mold:mold" "lld:ld.lld")
        string(REPLACE ":" ";" _bof3_ld_pair "${_bof3_ld_candidate}")
        list(GET _bof3_ld_pair 0 _bof3_ld_name)
        list(GET _bof3_ld_pair 1 _bof3_ld_bin)
        find_program(_bof3_ld_${_bof3_ld_name} "${_bof3_ld_bin}")
        if(_bof3_ld_${_bof3_ld_name})
            check_linker_flag(CXX "-fuse-ld=${_bof3_ld_name}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                add_link_options("-fuse-ld=${_bof3_ld_name}")
                message(STATUS "bof3 fast linker: ${_bof3_ld_name}")
                break()
            endif()
        endif()
    endforeach()
endif()

if(
    BOF3_UNITY_BUILD
    AND NOT CMAKE_CXX_CLANG_TIDY
    AND NOT CMAKE_C_CLANG_TIDY
    AND CMAKE_BUILD_TYPE STREQUAL "Release"
)
    set(CMAKE_UNITY_BUILD ON)
endif()

if(BOF3_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _bof3_ipo_supported OUTPUT _bof3_ipo_error)
    if(_bof3_ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
endif()

add_library(bof3_warnings INTERFACE)
target_compile_features(bof3_warnings INTERFACE cxx_std_23)
if(MSVC)
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:/W4 /WX /permissive->
            $<$<COMPILE_LANGUAGE:CXX>:/EHs-c- /GR->
    )
    target_compile_definitions(
        bof3_warnings
        INTERFACE
            _HAS_EXCEPTIONS=0
            _CRT_SECURE_NO_WARNINGS
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
else()
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough -Wundef -Wframe-larger-than=65536 -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -Wnon-virtual-dtor -Woverloaded-virtual>
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(bof3_warnings INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-Wsign-conversion>)
    endif()
endif()
