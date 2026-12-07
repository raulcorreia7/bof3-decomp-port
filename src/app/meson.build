gen_cpp = [program_images_cpp, disc_layout_cpp]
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
    gen_cpp,
    include_directories: ['../game/include'],
    objects: [game_objects],
    dependencies: [
        sdk_dep,
        core_dep,
        disc_dep,
        dev_dep,
        os_dep,
        psyz_headers,
        toml_dep,
        psyz_dep,
    ],
    link_whole: overlay_archives,
    link_args: link_args,
    link_depends: [resident_ld, overlays_ld],
    cpp_args: port_warnings,
)
