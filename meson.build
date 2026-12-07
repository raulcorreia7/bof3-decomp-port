project(
    'bof3-port',
    'c',
    'cpp',
    version: '0.1',
    meson_version: '>=1.3',
    default_options: [
        'cpp_std=c++20',
        'buildtype=debugoptimized',
        'b_ndebug=true',
        'b_pie=false',
        'b_staticpic=false',
        'warning_level=0',
        'default_library=static',
        'cpp_eh=none',
        'cpp_rtti=false',
    ],
)

# The port reproduces the PS1 address space, so the host is 32-bit (cross/i686-linux.ini).
if meson.get_compiler('c').sizeof('void*') != 4
    error(
        'bof3-port builds for a 32-bit host: use --cross-file cross/i686-linux.ini or cross/i686-mingw.ini',
    )
endif

fs = import('fs')
py = find_program('python3')
is_windows = host_machine.system() == 'windows'
sym_prefix = is_windows ? '_' : ''  # i386 PE/COFF spells every C symbol with a leading underscore

port_warnings = [
    '-Wall',
    '-Wextra',
    '-Wpedantic',
    '-Wshadow',
    '-Wconversion',
    '-Werror',
]
no_pie = is_windows ? [] : ['-no-pie']
toml_dep = declare_dependency(
    include_directories: include_directories(
        'third_party/tomlplusplus/include',
        is_system: true,
    ),
)

# Layers (docs/architecture.md): each declares what it offers; a layer sees only the
# dependencies it lists, so it cannot include or link what it may not use.
subdir('src/os')
subdir('src/core')
subdir('src/disc')
subdir('src/dev')
subdir('tests')

decomp_dir = get_option('decomp_dir')
if decomp_dir == ''
    decomp_dir = meson.project_source_root() / '../bof3/decomp'
endif
built = fs.exists(decomp_dir / 'build/meson/compile_commands.json')
if get_option('game').enabled() and not built
    error(
        'No built decomp at ' + decomp_dir + ': set -Ddecomp_dir (the decomp needs `make build`)',
    )
endif
if get_option('game').allowed() and built
    subdir('third_party')
    subdir('src/sdk')
    subdir('src/game')
    subdir('src/app')
else
    message(
        'No built decomp at ' + decomp_dir + ': the port layers and their tests only',
    )
endif
