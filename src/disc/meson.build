disc_lib = static_library(
    'bof3_disc',
    'cue_image.cpp',
    'disc_path.cpp',
    'disc_source.cpp',
    'extracted_tree.cpp',
    'sha1.cpp',
    include_directories: 'include',
    dependencies: [log_dep],
    cpp_args: port_warnings,
)
disc_dep = declare_dependency(
    dependencies: [log_dep],
    include_directories: 'include',
    link_with: disc_lib,
)
