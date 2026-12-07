os_lib = static_library(
    'bof3_os',
    'memory_@0@.cpp'.format(is_windows ? 'windows' : 'posix'),
    include_directories: 'include',
    dependencies: log_dep,
    cpp_args: port_warnings,
)
os_dep = declare_dependency(
    dependencies: log_dep,
    include_directories: 'include',
    link_with: os_lib,
)
