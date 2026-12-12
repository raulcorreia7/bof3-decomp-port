if(NOT BOF3_BUILD_GAME)
    return()
endif()

add_executable(bof3-enhanced main.cpp)
if(BOF3_SIM)
    target_compile_definitions(bof3-enhanced PRIVATE BOF3_WITH_SIM=1)
    target_link_libraries(bof3-enhanced PRIVATE bof3_sim bof3_sim_glue)
endif()
if(BOF3_FEATURE_CHEATS OR BOF3_FEATURE_FAST_STORY)
    target_link_libraries(bof3-enhanced PRIVATE bof3_game_cheats)
endif()
if(
    CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
    OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
)
    set(_bof3_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend,bof3_frontend>")
else()
    set(_bof3_psx_link bof3_psx bof3_psx_backend bof3_frontend)
endif()
target_link_libraries(
    bof3-enhanced
    PRIVATE
        bof3_game
        bof3_game_save
        bof3_code_enhanced
        bof3_engine
        bof3_machine
        bof3_frontend
        ${_bof3_psx_link}
        SDL3::SDL3-static
        bof3_warnings
)

# MinGW links fully static (winpthread too) so a release needs no MSYS2 DLLs.
set(_bof3_link_args "")
if(NOT MSVC AND NOT APPLE)
    list(APPEND _bof3_link_args -static-libstdc++ -static-libgcc $<$<BOOL:${MINGW}>:-static>)
endif()
target_link_options(bof3-enhanced PRIVATE ${_bof3_link_args})
