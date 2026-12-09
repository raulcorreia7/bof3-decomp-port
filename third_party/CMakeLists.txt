set(PSYZ_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psyz/psyz")

    set(PSYZ_SOURCES
        "${PSYZ_ROOT}/src/platform/psyz.c"
        "${PSYZ_ROOT}/src/psyz/dma.c"
        "${PSYZ_ROOT}/src/psyz/libapi.c"
        "${PSYZ_ROOT}/src/psyz/libetc.c"
        "${PSYZ_ROOT}/../decomp/src/libcard/card.c"
        "${PSYZ_ROOT}/../decomp/src/libcard/init.c"
        "${PSYZ_ROOT}/../decomp/src/libgte/geo_03.c"
        "${PSYZ_ROOT}/../decomp/src/libgte/msc02.c"
        "${PSYZ_ROOT}/../decomp/src/libgte/sqrtbl.c"
        "${PSYZ_ROOT}/../decomp/src/libgte/ratan.c"
        "${PSYZ_ROOT}/src/psyz/libgte.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_002.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_003.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_004.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_005.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_007.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_008.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_009.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/c_010.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/cdrom.c"
        "${PSYZ_ROOT}/../decomp/src/libcd/sys.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_cb.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_crwa.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_dcb.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_f.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_gks.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_grmp.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_gtm.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_gva.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_gvv.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_i.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_ih.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_ini.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_it.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_itc.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m_f.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m_init.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m_int.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m_m.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m_util.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_m_wsa.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_n2p.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_q.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_r.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_rmp.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sav.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sca.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_si.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sia.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sic.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sk.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_snc.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_snv.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_splv.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sr.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sra.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_srd.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_srmp.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_srv.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_stc.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_stm.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_stsa.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_sva.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svara.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svdr.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svlsa.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svp.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svrra.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svsa.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svsl.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svsra.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_svv.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_w.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/s_wp.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/spu.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/sr_gaks.c"
        "${PSYZ_ROOT}/../decomp/src/libspu/sr_sv.c"
        "${PSYZ_ROOT}/src/psyz/libspu.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/cres.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/miditime.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/pause.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/play.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/playmode.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/replay.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sepinit.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/seqinit.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sscall.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssclose.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sscres.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssend.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssinit.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssinit_c.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssinit_h.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssloop.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssopenp.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssopenpj.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssopenq.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssopenqj.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssplay.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssquit.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sssattr.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sssmv.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssstart.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sssv.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ssvol.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sstable.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sstick.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/sstickcb.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_ako.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_autop.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_cadsr.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_gpa.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_gva.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_key.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_keyv.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_rdel.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_rdep.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_rev.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_roff.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_ron.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/ut_vvol.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vol.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_aloc1.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_aloc2.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_autop.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_doff.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_f.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_g.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_init.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_noff.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_nowof.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_nowon.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vm_vsu.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_mono.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_srv.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_vab.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_vh.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_vtb.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_vtbp.c"
        "${PSYZ_ROOT}/../decomp/src/libsnd/vs_vtc.c"
        "${PSYZ_ROOT}/../decomp/src/libc2/rand.c"
        "${PSYZ_ROOT}/../decomp/src/libpress/libpress.c"
        "${PSYZ_ROOT}/src/psyz/mdec.c"
        "${PSYZ_ROOT}/src/psyz/vlc.c"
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

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/stb/stb_impl.c")
    add_library(bof3_stb STATIC "${CMAKE_CURRENT_SOURCE_DIR}/stb/stb_impl.c")
    set_target_properties(
        bof3_stb
        PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
    )
    if(MSVC)
        target_compile_options(bof3_stb PRIVATE /W0)
    else()
        target_compile_options(bof3_stb PRIVATE -w)
    endif()
    target_include_directories(bof3_stb SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/stb")
endif()
