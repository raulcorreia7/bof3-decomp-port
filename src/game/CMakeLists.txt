# Breath of Fire III game layer: USA descriptor, EMI loader, and decomp code target.
if(BOF3_HAS_SDL)
    add_library(
        bof3_game
        STATIC
        emi_loader.cpp
        usa_game.cpp
    )
    target_sources(
        bof3_game
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES
                emi_loader.h
                usa_game.h
    )
    target_link_libraries(
        bof3_game
        PUBLIC bof3_engine
        PRIVATE bof3_warnings
    )
endif()

if(NOT BOF3_BUILD_GAME)
    return()
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(_objcopy_candidates objcopy)
if(CMAKE_OBJCOPY)
    list(PREPEND _objcopy_candidates "${CMAKE_OBJCOPY}")
endif()
find_program(BOF3_OBJCOPY NAMES ${_objcopy_candidates} REQUIRED)

set(_ar_candidates ar)
if(CMAKE_AR)
    list(PREPEND _ar_candidates "${CMAKE_AR}")
endif()
find_program(BOF3_AR NAMES ${_ar_candidates} REQUIRED)

set(_prelude "${CMAKE_CURRENT_SOURCE_DIR}/bof3_port.h")
set(_resident_images "exe/slus_004_22" "emi/etc/game/00")
set(_gen_py "${PROJECT_SOURCE_DIR}/tools/gen.py")
set(_gen_dir_py "${PROJECT_SOURCE_DIR}/tools/gen")

set(_image_args "")
foreach(_img IN LISTS _resident_images)
    list(APPEND _image_args "--image" "${_img}")
endforeach()

set(_overlay_flag "")
if(BOF3_OVERLAYS)
    set(_overlay_flag "--overlays")
endif()

execute_process(
    COMMAND
        "${Python3_EXECUTABLE}"
        "${_gen_py}"
        image
        units
        --decomp "${_bof3_decomp_resolved}"
        ${_image_args}
        --gen "${CMAKE_CURRENT_BINARY_DIR}"
        --sym-prefix "${BOF3_SYM_PREFIX}"
        ${_overlay_flag}
    RESULT_VARIABLE _units_rc
    OUTPUT_VARIABLE _units_stdout
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT _units_rc EQUAL 0)
    message(FATAL_ERROR "tools/gen.py image units failed with exit code ${_units_rc}")
endif()

set(_game_c_args
    -w
    -funsigned-char
    -fwrapv
    -fno-strict-aliasing
    -fno-delete-null-pointer-checks
    -fno-aggressive-loop-optimizations
    -fno-tree-dse
    -fno-dse
    -fno-isolate-erroneous-paths-dereference
    -fno-pic
    -fkeep-static-functions
    -fdata-sections
    -DTARGET_PSX=0
    "SHELL:-include \"${_prelude}\""
    "-I${_bof3_decomp_resolved}/src"
    "-I${_bof3_decomp_resolved}/include"
)

string(REPLACE ";" "__BOF3_SEMI__" _units_escaped "${_units_stdout}")
string(REPLACE "\r\n" "\n" _units_escaped "${_units_escaped}")
string(REPLACE "\n" ";" _units_lines "${_units_escaped}")

set(_dep_files "")
set(_overlay_names "")
set(_resident_targets "")

foreach(_line IN LISTS _units_lines)
    if(_line STREQUAL "")
        continue()
    endif()
    string(REPLACE "|" ";" _fields "${_line}")
    list(GET _fields 0 _kind)
    if(_kind STREQUAL "DEP")
        list(GET _fields 1 _dep)
        list(APPEND _dep_files "${_dep}")
    elseif(_kind STREQUAL "OVERLAY")
        list(GET _fields 1 _ov_img)
        list(GET _fields 2 _ov_prefix)
        list(GET _fields 3 _ov_header)
        list(APPEND _overlay_names "${_ov_img}")
        set(_ov_prefix_${_ov_img} "${_ov_prefix}")
        set(_ov_header_${_ov_img} "${_ov_header}")
    else()
        list(GET _fields 1 _img)
        list(GET _fields 2 _opts_esc)
        list(GET _fields 3 _files_esc)

        string(REPLACE "__BOF3_SEMI__" ";" _unit_files "${_files_esc}")
        string(REPLACE "__BOF3_SEMI__" ";" _raw_opts "${_opts_esc}")

        # Group -include <path> pairs with SHELL: so CMake never deduplicates -include.
        set(_unit_opts "")
        list(LENGTH _raw_opts _n_opts)
        set(_i 0)
        while(_i LESS _n_opts)
            list(GET _raw_opts ${_i} _opt)
            if(_opt STREQUAL "-include")
                math(EXPR _next "${_i} + 1")
                list(GET _raw_opts ${_next} _inc_file)
                list(APPEND _unit_opts "SHELL:-include \"${_inc_file}\"")
                math(EXPR _i "${_i} + 2")
            else()
                list(APPEND _unit_opts "${_opt}")
                math(EXPR _i "${_i} + 1")
            endif()
        endwhile()

        if(_img IN_LIST _resident_images)
            add_library(${_kind} OBJECT ${_unit_files})
            list(APPEND _resident_targets "${_kind}")
        else()
            add_library(${_kind} STATIC ${_unit_files})
            list(APPEND _ov_libs_${_img} "${_kind}")
        endif()
        set_target_properties(
            ${_kind}
            PROPERTIES
                C_STANDARD 90
                C_STANDARD_REQUIRED ON
                C_EXTENSIONS ON
        )
        target_link_libraries(${_kind} PRIVATE bof3_psyq_compat)
        target_compile_options(${_kind} PRIVATE ${_game_c_args} ${_unit_opts})
    endif()
endforeach()

set(_resident_ld "${CMAKE_CURRENT_BINARY_DIR}/resident.ld")
set(_resident_json "${CMAKE_CURRENT_BINARY_DIR}/resident.json")
set(_sdk_names_txt "${CMAKE_CURRENT_BINARY_DIR}/sdk_names.txt")

add_custom_command(
    OUTPUT "${_resident_ld}" "${_resident_json}" "${_sdk_names_txt}"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${_gen_py}"
        image
        tables
        --decomp "${_bof3_decomp_resolved}"
        ${_image_args}
        --images "${CMAKE_CURRENT_BINARY_DIR}/images"
        --sym-prefix "${BOF3_SYM_PREFIX}"
        --ld-out "${_resident_ld}"
        --entries-out "${_resident_json}"
        --sdk-out "${_sdk_names_txt}"
    DEPENDS
        ${_dep_files}
        "${_gen_py}"
        "${_gen_dir_py}/image.py"
        "${_gen_dir_py}/images.py"
        "${_gen_dir_py}/resident_statics.py"
        "${_gen_dir_py}/units.py"
    COMMENT "Generating resident game linker script and symbol tables"
    VERBATIM
)

set(_cc_parts "${CMAKE_C_COMPILER}")
if(CMAKE_C_COMPILER_ARG1)
    string(STRIP "${CMAKE_C_COMPILER_ARG1}" _cc_arg1)
    if(_cc_arg1)
        list(APPEND _cc_parts "${_cc_arg1}")
    endif()
endif()
if(CMAKE_C_FLAGS MATCHES "(^|[ \t])-m32([ \t]|$)")
    list(APPEND _cc_parts "-m32")
endif()

set(_ov_tool_deps
    "${_gen_py}"
    "${_gen_dir_py}/prefix.py"
    "${_gen_dir_py}/images.py"
    "${_gen_dir_py}/elf32.py"
    "${_gen_dir_py}/coff32.py"
    "${_gen_dir_py}/static_data.py"
)

set(_overlay_objects "")
set(_overlay_outputs "")
foreach(_ov_img IN LISTS _overlay_names)
    set(_ov_prefix "${_ov_prefix_${_ov_img}}")
    set(_ov_header "${_ov_header_${_ov_img}}")
    string(REPLACE "__" "" _ov_name "${_ov_prefix}")

    set(_ov_lib_files "")
    foreach(_lib IN LISTS _ov_libs_${_ov_img})
        list(APPEND _ov_lib_files "$<TARGET_FILE:${_lib}>")
    endforeach()

    string(REPLACE "/" "+" _ov_toml_name "${_ov_img}")
    set(_ov_toml "${_bof3_decomp_resolved}/config/symbols/${_ov_toml_name}.toml")
    set(_ov_extra_deps "")
    if(EXISTS "${_ov_toml}")
        list(APPEND _ov_extra_deps "${_ov_toml}")
    endif()

    set(_ov_o "${CMAKE_CURRENT_BINARY_DIR}/${_ov_name}.o")
    set(_ov_ld "${CMAKE_CURRENT_BINARY_DIR}/${_ov_name}.ld")
    set(_ov_json "${CMAKE_CURRENT_BINARY_DIR}/${_ov_name}.json")

    add_custom_command(
        OUTPUT "${_ov_o}" "${_ov_ld}" "${_ov_json}"
        COMMAND
            "${Python3_EXECUTABLE}"
            "${_gen_py}"
            prefix
            --header "${_ov_header}"
            --prefix "${_ov_prefix}"
            --sym-prefix "${BOF3_SYM_PREFIX}"
            --resident "${_resident_ld}"
            --sdk "${_sdk_names_txt}"
            --objcopy "${BOF3_OBJCOPY}"
            --ar "${BOF3_AR}"
            --cc "${_cc_parts}"
            --out "${CMAKE_CURRENT_BINARY_DIR}/${_ov_name}"
            ${_ov_lib_files}
        DEPENDS
            ${_ov_libs_${_ov_img}}
            "${_resident_ld}"
            "${_sdk_names_txt}"
            "${_ov_header}"
            ${_ov_tool_deps}
            ${_ov_extra_deps}
        COMMENT "Prefixing overlay ${_ov_name}"
        VERBATIM
    )

    list(APPEND _overlay_objects "${_ov_o}")
    list(APPEND _overlay_outputs "${_ov_o}" "${_ov_ld}" "${_ov_json}")
endforeach()

set(_program_images_cpp "${CMAKE_CURRENT_BINARY_DIR}/program_images.cpp")
set(_overlays_ld "${CMAKE_CURRENT_BINARY_DIR}/overlays.ld")

add_custom_command(
    OUTPUT "${_program_images_cpp}" "${_overlays_ld}"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${_gen_py}"
        dispatch
        --resident "${_resident_json}"
        --table-out "${_program_images_cpp}"
        --ld-out "${_overlays_ld}"
        --dir "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS
        "${_resident_json}"
        ${_overlay_outputs}
        "${_gen_py}"
        "${_gen_dir_py}/dispatch.py"
    COMMENT "Generating overlay dispatch table and linker script"
    VERBATIM
)

add_custom_target(
    bof3_game_gen
    DEPENDS
        "${_resident_ld}"
        "${_resident_json}"
        "${_sdk_names_txt}"
        "${_program_images_cpp}"
        "${_overlays_ld}"
        ${_overlay_outputs}
)

set(_resident_objs "")
foreach(_t IN LISTS _resident_targets)
    list(APPEND _resident_objs "$<TARGET_OBJECTS:${_t}>")
endforeach()

set_source_files_properties(
    "${_program_images_cpp}"
    ${_overlay_objects}
    PROPERTIES GENERATED TRUE
)
set_source_files_properties(
    ${_overlay_objects}
    PROPERTIES EXTERNAL_OBJECT TRUE
)

add_library(bof3_code INTERFACE)
target_sources(
    bof3_code
    INTERFACE
        "${_program_images_cpp}"
        ${_overlay_objects}
        ${_resident_objs}
)
add_dependencies(bof3_code bof3_game_gen)
target_link_options(
    bof3_code
    INTERFACE
        "-Wl,${_resident_ld}"
        "-Wl,${_overlays_ld}"
        "-Wl,--wrap=Psyz_SpuWrite"
)

add_executable(bof3 main.cpp)
target_link_libraries(
    bof3
    PRIVATE
        bof3_game
        bof3_code
        bof3_engine
        "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend>"
        SDL3::SDL3-static
        bof3_warnings
)

set(_bof3_link_args "")
if(NOT MSVC)
    list(APPEND _bof3_link_args -static-libstdc++ -static-libgcc)
endif()
if(WIN32 AND NOT MSVC)
    list(APPEND _bof3_link_args -Wl,--large-address-aware -Wl,--disable-dynamicbase)
elseif(NOT WIN32 AND NOT APPLE)
    list(APPEND _bof3_link_args -no-pie)
endif()
target_link_options(bof3 PRIVATE ${_bof3_link_args})
set_property(
    TARGET bof3
    APPEND PROPERTY LINK_DEPENDS
        "${_resident_ld}"
        "${_overlays_ld}"
)
