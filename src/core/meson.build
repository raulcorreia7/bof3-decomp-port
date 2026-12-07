# core: the address space model, the PS-X EXE loader, program images and their thunks, options.
# No SDL, no PsyZ, no OS headers; unit-tested.
core_lib = static_library(
    'bof3_core',
    'address_space.cpp',
    'call_hooks.cpp',
    'keybindings.cpp',
    'options.cpp',
    'overlay_registry.cpp',
    'psx_exe.cpp',
    include_directories: 'include',
    dependencies: toml_dep,
    cpp_args: port_warnings,
)
core_dep = declare_dependency(
    include_directories: 'include',
    link_with: core_lib,
)
