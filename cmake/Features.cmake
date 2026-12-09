set(
    BOF3_FEATURES
    "all"
    CACHE STRING
    "Feature module preset (all or none; sets defaults for BOF3_FEATURE_* options)"
)
set_property(CACHE BOF3_FEATURES PROPERTY STRINGS all none)

if(NOT BOF3_FEATURES STREQUAL "all" AND NOT BOF3_FEATURES STREQUAL "none")
    message(FATAL_ERROR "BOF3_FEATURES must be 'all' or 'none' (got '${BOF3_FEATURES}')")
endif()

set(_bof3_feature_default ON)
if(BOF3_FEATURES STREQUAL "none")
    set(_bof3_feature_default OFF)
endif()

set(BOF3_FEATURE_NAMES
    CHEATS
    FAST_STORY
    REWIND
    FAST_FORWARD
    BATTLE_FAST_FORWARD
    HUD
    INPUT_DISPLAY
    SCREENSHOT
    CRASH_RECORDER
    CRASH_BACKUP
    AUTO_SAVE_AREA
    SKIP_LOGO
    FAST_CD_LOAD
    WIDESCREEN
    VIDEO_FILTERS
    TEXTURE_SCALE
    AUDIO_FILTERS
)

if(DEFINED _BOF3_FEATURES_PREV AND NOT _BOF3_FEATURES_PREV STREQUAL BOF3_FEATURES)
    foreach(_feat IN LISTS BOF3_FEATURE_NAMES)
        unset(BOF3_FEATURE_${_feat} CACHE)
    endforeach()
endif()
set(_BOF3_FEATURES_PREV "${BOF3_FEATURES}" CACHE INTERNAL "Last BOF3_FEATURES preset")

add_library(bof3_feature_flags INTERFACE)
foreach(_feat IN LISTS BOF3_FEATURE_NAMES)
    option(BOF3_FEATURE_${_feat} "Compile in the ${_feat} feature module" ${_bof3_feature_default})
    if(BOF3_FEATURE_${_feat})
        target_compile_definitions(bof3_feature_flags INTERFACE BOF3_FEATURE_${_feat}=1)
    else()
        target_compile_definitions(bof3_feature_flags INTERFACE BOF3_FEATURE_${_feat}=0)
    endif()
endforeach()
