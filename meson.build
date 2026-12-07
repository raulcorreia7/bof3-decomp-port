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

is_32bit = meson.get_compiler('c').sizeof('void*') == 4
if get_option('game').enabled() and not is_32bit
    error(
        'the current game target requires a 32-bit host: use --cross-file cross/i686-linux.ini or cross/i686-mingw.ini (or pass -Dgame=disabled for native 64-bit port layers)',
    )
endif

fs = import('fs')
py = find_program('python3')
is_windows = host_machine.system() == 'windows'
sym_prefix = is_windows ? '_' : ''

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

subdir('src/utils')
subdir('src/core')
subdir('src/os')
subdir('src/disc')
if is_32bit
    subdir('src/dev')
endif
if fs.exists(
    meson.project_source_root() / 'third_party/psyz/external/SDL/CMakeLists.txt',
)
    subdir('third_party')
    subdir('src/sdk')
endif
subdir('tests')

decomp_dir = get_option('decomp_dir')
if decomp_dir == ''
    decomp_dir = meson.project_source_root() / '../bof3/decomp'
endif
built = fs.exists(decomp_dir / 'tools/emit_images.py')
if get_option('game').enabled() and not built
    error(
        'No decomp at ' + decomp_dir + ': set -Ddecomp_dir to a checkout holding tools/emit_images.py',
    )
endif
build_game = get_option('game').allowed() and is_32bit and built
if build_game
    subdir('src/game')
    subdir('src/app')
else
    if fs.exists(
        meson.project_source_root() / 'third_party/psyz/external/SDL/CMakeLists.txt',
    )
        subdir('src/app')
    endif
    if not get_option('game').allowed()
        message(
            'Game disabled (-Dgame=disabled): the port layers and their tests only',
        )
    elif not is_32bit
        message('64-bit host: the port layers and their tests only')
    else
        message(
            'No decomp at ' + decomp_dir + ': the port layers and their tests only',
        )
    endif
endif
