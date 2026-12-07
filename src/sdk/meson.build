# sdk: the SDK entry points PsyZ does not serve as the game needs them (PsyQ 3.7 records, CD,
# kernel). Sees PsyZ's headers and the core and disc layers; never the game or the app.
# mingw-w64's __readfsdword (GetCurrentFiber, inlined from minicoro) is a known -Warray-bounds
# false positive: the fs-segment read looks like a read of address 0.
sdk_lib = static_library(
    'bof3_sdk',
    'cd.cpp',
    'gpu.cpp',
    'gpu_primitives.cpp',
    'kernel.cpp',
    'missing.cpp',
    include_directories: 'include',
    dependencies: [
        core_dep,
        disc_dep,
        psyz_headers,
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
