sdk_lib = static_library(
    'bof3_sdk',
    'audio_stream.cpp',
    'cd.cpp',
    'cd_drive.cpp',
    'cd_xa.cpp',
    'gpu.cpp',
    'gpu_primitives.cpp',
    'kernel.cpp',
    'memcard.cpp',
    'missing.cpp',
    'movie.cpp',
    include_directories: 'include',
    dependencies: [
        core_dep,
        disc_dep,
        psyz_headers,
        sdl_dep,
        declare_dependency(
            include_directories: include_directories(
                '../../third_party/minicoro',
                is_system: true,
            ),
        ),
    ],
    cpp_args: port_warnings + (is_windows ? ['-Wno-array-bounds'] : []),
)
sdk_dep = declare_dependency(
    include_directories: 'include',
    link_with: sdk_lib,
    dependencies: [core_dep, disc_dep],
)
