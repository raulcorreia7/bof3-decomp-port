# os: PS1 memory at fixed addresses and page protection; nothing else is OS-specific.
os_lib = static_library(
    'bof3_os',
    'memory_@0@.cpp'.format(is_windows ? 'windows' : 'posix'),
    include_directories: 'include',
    cpp_args: port_warnings,
)
os_dep = declare_dependency(include_directories: 'include', link_with: os_lib)
