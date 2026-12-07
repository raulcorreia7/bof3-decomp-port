map_test = executable(
    'bof3_map_test',
    'os/map_test.cpp',
    dependencies: [core_dep, os_dep],
    cpp_args: port_warnings,
    link_args: is_windows ? ['-Wl,--large-address-aware'] : no_pie,
)
test('map', map_test)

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
    test(
        'core',
        executable(
            'bof3_core_test',
            'core/core_test.cpp',
            dependencies: [core_dep, dev_dep, os_dep],
            cpp_args: port_warnings,
            link_args: no_pie,
        ),
    )
endif
