# SDL3 (the pinned submodule PsyZ names, subprojects/SDL) through its own CMake build, and
# PsyZ from the source list in its CMakeLists.txt (tools/psyz.py), so nothing is listed twice.
# WrapDB's SDL3 does not cross-build here (it links the build machine's libusb; docs/status.md).
sdl_src = meson.project_source_root() / 'subprojects/SDL'
sdl_build = meson.project_build_root() / 'third_party/sdl'
sdl_toolchain = meson.project_source_root() / 'cross' / (
    is_windows ? 'i686-mingw.cmake' : 'i686-linux.cmake'
)
cmake = find_program('cmake')
ccache = find_program('ccache', required: false)
sdl_launcher = ccache.found() ? [
    '-DCMAKE_C_COMPILER_LAUNCHER=' + ccache.full_path(),
] : []
run_command(
    cmake,
    '-S',
    sdl_src,
    '-B',
    sdl_build,
    '-G',
    'Ninja',
    '-DCMAKE_TOOLCHAIN_FILE=' + sdl_toolchain,
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_POSITION_INDEPENDENT_CODE=OFF',
    '-DSDL_SHARED=OFF',
    '-DSDL_STATIC=ON',
    '-DSDL_TEST_LIBRARY=OFF',
    '-DSDL_TESTS=OFF',
    '-DSDL_INSTALL=OFF',
    '-DCMAKE_ARCHIVE_OUTPUT_DIRECTORY=' + meson.project_build_root() / 'third_party',
    sdl_launcher,
    check: true,
)
sdl_lib = custom_target(
    'sdl3',
    output: 'libSDL3.a',
    command: [cmake, '--build', sdl_build, '--target', 'SDL3-static'],
    depend_files: [
        sdl_src / 'CMakeLists.txt',
        sdl_src / 'include/SDL3/SDL_version.h',
    ],
    build_by_default: false,
)
sdl_libs = is_windows ? [] : [
    meson.get_compiler('c').find_library('m'),
    meson.get_compiler('c').find_library('dl'),
    dependency('threads'),
]
sdl_dep = declare_dependency(
    link_with: sdl_lib,
    include_directories: include_directories(
        '../subprojects/SDL/include',
        is_system: true,
    ),
    dependencies: sdl_libs,
)

psyz_root = meson.project_source_root() / 'third_party/psyz/psyz'
psyz_list = run_command(
    py,
    meson.project_source_root() / 'tools/psyz.py',
    'sources',
    psyz_root / 'CMakeLists.txt',
    check: true,
)
fs.read(psyz_root / 'CMakeLists.txt')  # re-run configure when PsyZ's list changes
psyz_sources = []
foreach s : psyz_list.stdout().strip().split('\n')
    psyz_sources += psyz_root / s
endforeach
psyz_sources += psyz_root / 'src/psyz/libgte_sw_sqrt.c'
platform_sources = [
    'sdl3_log.c',
    'sdl3_audio.c',
    'sdl3_os.c',
    'sdl3_gpu.c',
    'sdl3_software.c',
]
platform_sources += is_windows ? ['plat_win.c', 'module_win.c'] : [
    'plat_unix.c',
    'module_unix.c',
]
foreach s : platform_sources
    psyz_sources += psyz_root / 'src/platform' / s
endforeach
psyz_sources += psyz_root / 'src/psyz/psyz_spu.c'
psyz_sources += psyz_root / 'src/dbgserver/dbgserver.c'
psyz_includes = ['psyz/psyz/include']
psyz_libs = []
if is_windows
    psyz_includes += 'psyz/external/SDL/src/video/khronos'
    psyz_libs += meson.get_compiler('c').find_library('ws2_32')
else
    psyz_libs += meson.get_compiler('c').find_library('dl')
endif

psyz_lib = static_library(
    'psyz',
    psyz_sources,
    c_args: [
        '-D__psyz',
        '-D_FILE_OFFSET_BITS=64',
        '-fmacro-prefix-map=' + meson.project_source_root() / 'third_party/psyz/=',
    ],
    include_directories: include_directories(psyz_includes),
    dependencies: [sdl_dep, psyz_libs],
    override_options: ['c_std=gnu11'],
)

# The shim defines the PsyQ 3.7 entry points whose records differ from PsyZ's (GPU packets,
# ordering tables, DRAWENV). A renamed copy of libpsyz.a keeps PsyZ's own versions reachable
# as psyz_<name> and out of the way of the shim's.
psyz_renames = custom_target(
    'psyz_renames',
    input: meson.project_source_root() / 'src/sdk/psyz_renames.txt',
    output: 'psyz_renames.txt',
    command: [
        py,
        meson.project_source_root() / 'tools/psyz.py',
        'renames',
        '@INPUT@',
        '@OUTPUT@',
        sym_prefix,
    ],
)
psyz_port = custom_target(
    'psyz_port',
    input: [psyz_lib, psyz_renames],
    output: 'libpsyz_port.a',
    command: [
        py,
        meson.project_source_root() / 'tools/psyz.py',
        'rename-lib',
        find_program('objcopy'),
        find_program('ar'),
        '@INPUT1@',
        '@INPUT0@',
        '@OUTPUT@',
    ],
)
# What the port's own code includes of PsyZ's.
psyz_headers = declare_dependency(
    include_directories: include_directories(psyz_includes, is_system: true),
    compile_args: ['-D__psyz'],
)
psyz_dep = declare_dependency(
    link_with: psyz_port,
    dependencies: [sdl_dep, psyz_libs],
)
