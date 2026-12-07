# The fixed mappings on this OS; CI runs it on Linux and Windows.
map_test = executable(
    'bof3_map_test',
    'map_test.cpp',
    dependencies: [core_dep, os_dep],
    cpp_args: port_warnings,
    link_args: is_windows ? ['-Wl,--large-address-aware'] : no_pie,
)
test('map', map_test)

if not is_windows  # the tests fork to watch the trap end a process
    core_tests = executable(
        'bof3_core_tests',
        'disc_test.cpp',
        'images.cpp',
        'main.cpp',
        'options_test.cpp',
        'program_images_test.cpp',
        'psx_exe_test.cpp',
        'static_handlers_test.cpp',
        dependencies: [core_dep, disc_dep, dev_dep, os_dep],
        cpp_args: port_warnings,
        link_args: no_pie,
    )
    test('core', core_tests)
endif
