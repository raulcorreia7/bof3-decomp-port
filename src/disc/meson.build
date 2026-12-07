# disc: the game's disc from a CUE/BIN image or extracted files, and its identity check. No SDL,
# no PsyZ, no OS headers, no third-party code; unit-tested.
disc_lib = static_library(
    'bof3_disc',
    'cue_image.cpp',
    'disc_path.cpp',
    'disc_source.cpp',
    'extracted_tree.cpp',
    'sha1.cpp',
    include_directories: 'include',
    cpp_args: port_warnings,
)
disc_dep = declare_dependency(
    include_directories: 'include',
    link_with: disc_lib,
)
