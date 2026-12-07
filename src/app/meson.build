# app: the entry, the generated image glue and the game, linked as one binary.
gen_cpp = [program_images_cpp, disc_layout_cpp]
link_args = no_pie + [
    '-static-libstdc++',
    '-static-libgcc',
    '-Wl,' + resident_ld.full_path(),
    '-Wl,' + overlays_ld.full_path(),
]
if is_windows
    # PS1 RAM sits at 0x80000000, above 2 GB: the process must be large-address-aware, and a
    # fixed image base keeps the executable clear of the PS1 ranges the port maps.
    link_args += ['-Wl,--large-address-aware', '-Wl,--disable-dynamicbase']
endif
bof3 = executable(
    'bof3',
    'diff_capture.cpp',
    'disc_prompt.cpp',
    'input_state.cpp',
    'main.cpp',
    'observe.cpp',
    'program_loader.cpp',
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
