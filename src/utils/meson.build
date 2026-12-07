utils_lib = static_library(
    'bof3_utils',
    'crc32.cpp',
    'fs.cpp',
    'strings.cpp',
    include_directories: 'include',
    cpp_args: port_warnings,
)
utils_dep = declare_dependency(
    include_directories: 'include',
    link_with: utils_lib,
)
