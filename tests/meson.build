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
endif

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
