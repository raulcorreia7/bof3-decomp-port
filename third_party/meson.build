# SDL3 as the pinned submodule PsyZ names (subprojects/SDL), through its own CMake build, and
# PsyZ from the source list in its CMakeLists.txt (tools/psyz.py), so nothing is listed twice.
# CMake is needed only for SDL3: WrapDB's SDL3 does not cross-build here (it links the build
# machine's libusb; docs/status.md).
cmake = import('cmake')
sdl_options = cmake.subproject_options()
sdl_options.add_cmake_defines({
    'SDL_SHARED': false,
    'SDL_STATIC': true,
    'SDL_TEST_LIBRARY': false,
    'SDL_TESTS': false,
    'SDL_INSTALL': false,
    'CMAKE_BUILD_TYPE': 'Release',
    'CMAKE_POSITION_INDEPENDENT_CODE': false,
})
sdl_dep = cmake.subproject('SDL', options: sdl_options).dependency('SDL3-static')

psyz_root = meson.project_source_root() / 'third_party/psyz/psyz'
psyz_list = run_command(py, meson.project_source_root() / 'tools/psyz.py', 'sources', psyz_root / 'CMakeLists.txt', check: true)
fs.read(psyz_root / 'CMakeLists.txt') # re-run configure when PsyZ's list changes
psyz_sources = []
foreach s : psyz_list.stdout().strip().split('\n')
    psyz_sources += psyz_root / s
endforeach
psyz_sources += psyz_root / 'src/psyz/libgte_sw_sqrt.c'
platform_sources = ['sdl3_log.c', 'sdl3_audio.c', 'sdl3_os.c', 'sdl3_gpu.c', 'sdl3_software.c']
platform_sources += is_windows ? ['plat_win.c', 'module_win.c'] : ['plat_unix.c', 'module_unix.c']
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
    c_args: ['-D__psyz', '-D_FILE_OFFSET_BITS=64', '-fmacro-prefix-map=' + meson.project_source_root() / 'third_party/psyz/='],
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
    command: [py, meson.project_source_root() / 'tools/psyz.py', 'renames', '@INPUT@', '@OUTPUT@', sym_prefix],
)
psyz_port = custom_target(
    'psyz_port',
    input: [psyz_lib, psyz_renames],
    output: 'libpsyz_port.a',
    command: [py, meson.project_source_root() / 'tools/psyz.py', 'rename-lib', find_program('objcopy'), find_program('ar'), '@INPUT1@', '@INPUT0@', '@OUTPUT@'],
)
# What the port's own code includes of PsyZ's.
psyz_headers = declare_dependency(include_directories: include_directories(psyz_includes, is_system: true), compile_args: ['-D__psyz'])
psyz_dep = declare_dependency(link_with: psyz_port, dependencies: [sdl_dep, psyz_libs])
