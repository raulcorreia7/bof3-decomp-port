log_lib = static_library(
    'bof3_log',
    'log.cpp',
    include_directories: 'include',
    cpp_args: port_warnings,
)
log_dep = declare_dependency(
    include_directories: 'include',
    link_with: log_lib,
)
core_lib = static_library(
    'bof3_core',
    'address_space.cpp',
    'call_hooks.cpp',
    'disc_sentence.cpp',
    'frame_clock.cpp',
    'keybindings.cpp',
    'options.cpp',
    'overlay_registry.cpp',
    'psx_exe.cpp',
    'snapshot.cpp',
    include_directories: 'include',
    dependencies: [toml_dep, log_dep],
    cpp_args: port_warnings,
)
core_dep = declare_dependency(
    dependencies: log_dep,
    include_directories: 'include',
    link_with: core_lib,
)
