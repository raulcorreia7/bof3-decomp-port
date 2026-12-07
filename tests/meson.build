test(
    'frame_clock',
    executable(
        'bof3_frame_clock_test',
        'core/frame_clock_test.cpp',
        dependencies: [core_dep],
        cpp_args: port_warnings,
    ),
)

test(
    'gen',
    py,
    args: [
        '-m',
        'unittest',
        'discover',
        '-s',
        meson.project_source_root() / 'tools/tests',
    ],
)

if is_32bit
    map_test = executable(
        'bof3_map_test',
        'os/map_test.cpp',
        dependencies: [core_dep, os_dep],
        cpp_args: port_warnings,
        link_args: is_windows ? ['-Wl,--large-address-aware'] : no_pie,
    )
    test('map', map_test)
endif

test(
    'interface',
    executable(
        'bof3_interface_test',
        'game/interface_test.cpp',
        'game/interface_c_check.c',
        '../src/game/usa_interface.cpp',
        include_directories: ['../src/game/include'],
        c_args: port_warnings,
        cpp_args: port_warnings,
        override_options: ['c_std=c11'],
    ),
)

if not is_windows
    test(
        'disc',
        executable(
            'bof3_disc_test',
            'disc/disc_test.cpp',
            dependencies: [disc_dep],
            cpp_args: port_warnings,
        ),
    )
    core_test_deps = is_32bit ? [core_dep, dev_dep, os_dep] : [core_dep, os_dep]
    test(
        'core',
        executable(
            'bof3_core_test',
            'core/core_test.cpp',
            dependencies: core_test_deps,
            cpp_args: port_warnings,
            link_args: is_32bit ? no_pie : [],
        ),
    )
    test(
        'memcard',
        executable(
            'bof3_memcard_test',
            'sdk/memcard_test.cpp',
            dependencies: [sdk_dep, psyz_headers],
            cpp_args: port_warnings,
        ),
    )
endif

test(
    'utils',
    executable(
        'bof3_utils_test',
        'utils/utils_test.cpp',
        dependencies: [utils_dep],
        cpp_args: port_warnings,
    ),
)

test(
    'snapshot',
    executable(
        'bof3_snapshot_test',
        'core/snapshot_test.cpp',
        dependencies: [core_dep],
        cpp_args: port_warnings,
    ),
)

compat_psyq_inc = include_directories('../src/game/compat/psyq', is_system: true)
test(
    'compat_headers_c',
    executable(
        'bof3_compat_headers_c_test',
        'compat/compat_headers_test.c',
        include_directories: compat_psyq_inc,
        c_args: ['-std=c11', '-Wall', '-Wextra', '-Wpedantic', '-Werror'],
    ),
)
test(
    'compat_headers_cxx',
    executable(
        'bof3_compat_headers_cxx_test',
        'compat/compat_headers_cxx_test.cpp',
        include_directories: compat_psyq_inc,
        cpp_args: ['-Wall', '-Wextra', '-Wpedantic', '-Werror'],
    ),
)
