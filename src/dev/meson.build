# dev: diagnostics behind the fault and trap hook and the differential test's capture.
dev_lib = static_library(
    'bof3_dev',
    'call_redirect.cpp',
    'difftest.cpp',
    'fault_@0@.cpp'.format(is_windows ? 'windows' : 'posix'),
    'x86_operand.cpp',
    include_directories: 'include',
    dependencies: core_dep,
    cpp_args: port_warnings,
)
dev_dep = declare_dependency(
    include_directories: 'include',
    link_with: dev_lib,
    dependencies: core_dep,
)
