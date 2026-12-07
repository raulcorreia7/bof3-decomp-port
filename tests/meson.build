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
