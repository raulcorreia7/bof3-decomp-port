app_sources = [
    'audio_out.cpp',
    'diff_capture.cpp',
    'disc_prompt.cpp',
    'input_state.cpp',
    'machine.cpp',
    'main.cpp',
    'observe.cpp',
    'program_loader.cpp',
    'sdl_log.cpp',
    'spu_log.cpp',
    'window_state.cpp',
]
app_deps = [
    sdk_dep,
    core_dep,
    disc_dep,
    os_dep,
    psyz_headers,
    toml_dep,
    psyz_dep,
]
if is_32bit
    app_deps += [dev_dep]
endif
app_lib = static_library(
    'bof3_app',
    app_sources,
    include_directories: ['../game/include'],
    dependencies: app_deps,
    cpp_args: port_warnings,
)

if is_32bit and built
    gen_cpp = [program_images_cpp]
    link_args = no_pie + [
        '-static-libstdc++',
        '-static-libgcc',
        '-Wl,' + resident_ld.full_path(),
        '-Wl,' + overlays_ld.full_path(),
        '-Wl,--wrap=Psyz_SpuWrite',
    ]
    if is_windows
        link_args += ['-Wl,--large-address-aware', '-Wl,--disable-dynamicbase']
    endif
    bof3 = executable(
        'bof3',
        gen_cpp,
        overlay_objects,
        include_directories: ['../game/include'],
        objects: [app_lib.extract_all_objects(recursive: false), game_objects],
        dependencies: app_deps,
        link_args: link_args,
        link_depends: [resident_ld, overlays_ld],
        cpp_args: port_warnings,
    )
endif
