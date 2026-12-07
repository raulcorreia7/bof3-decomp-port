# The game from the decomp, unmodified, as the 1997 compiler saw it. The decomp's own compile
# database lists its units; tools/gen_image.py groups them by compile line at configure (it
# reads the database and the units' objects and compiles nothing) and writes the shim headers.
# A unit that does not build stops the build: nothing is probed or dropped.
shim_dir = meson.current_source_dir() / 'compat'
prelude = meson.current_source_dir() / 'bof3_port.h'
resident_images = ['exe/slus_004_22', 'emi/etc/game/00']
gen_image = meson.project_source_root() / 'tools/gen_image.py'
fixes_file = meson.project_source_root() / 'src/game/unit_fixes.toml'
no_dse_file = meson.project_source_root() / 'src/game/inside_object_units.txt'
fs.read(decomp_dir / 'build/meson/compile_commands.json')  # re-run configure when the decomp's units change
fs.read(fixes_file)
fs.read(no_dse_file)

image_args = []
foreach image : resident_images
    image_args += ['--image', image]
endforeach
units = run_command(
    py,
    gen_image,
    'units',
    '--decomp',
    decomp_dir,
    image_args,
    '--gen',
    meson.current_build_dir(),
    get_option('overlays') ? ['--overlays'] : [],
    '--unit-fixes',
    fixes_file,
    '--no-dse-units',
    no_dse_file,
    check: true,
).stdout().strip().split('\n')

# PS1 C semantics: char is unsigned, overflow wraps, any pointer may alias, address 0 is RAM, and
# an index past an array's declared size reads the memory after it (retail loops do). -w: the
# 1997 sources trip hundreds of modern warnings. -fkeep-static-functions: handler tables in
# retail data reach static functions the C never calls by name.
game_args = [
    '-w',
    '-funsigned-char',
    '-fwrapv',
    '-fno-strict-aliasing',
    '-fno-delete-null-pointer-checks',
    '-fno-aggressive-loop-optimizations',
    '-fno-isolate-erroneous-paths-dereference',
    '-fno-pic',
    '-fkeep-static-functions',
    '-fdata-sections',
    '-DBOF3_PORT',
    '-DLANGUAGE_C',
    '-D_LANGUAGE_C',
    '-include',
    prelude,
    '-I' + shim_dir,
    '-I' + decomp_dir / 'src',
    '-I' + decomp_dir / 'include',
    '-isystem',
    decomp_dir / 'include/psyq',
]

dep_files = []
overlay_info = {}
overlay_libs = {}
resident_libs = []
foreach line : units
    f = line.split('|')
    if f[0] == 'DEP'
        dep_files += files(f[1])
    elif f[0] == 'OVERLAY'
        overlay_info += {f[1]: [f[2], f[3]]}
    else
        lib = static_library(
            f[0],
            files(f[3].split(';')),
            c_args: game_args + (f[2] == '' ? [] : f[2].split(';')),
            override_options: ['c_std=gnu89'],
        )
        if f[1] in resident_images
            resident_libs += lib
        else
            overlay_libs += {f[1]: overlay_libs.get(f[1], []) + [lib]}
        endif
    endif
endforeach

# The resident address script, the dispatch entries and the SDK names, from the decomp's ELFs.
tables = custom_target(
    'tables',
    output: ['resident.ld', 'resident.json', 'sdk_names.txt'],
    command: [
        py,
        gen_image,
        'tables',
        '--decomp',
        decomp_dir,
        image_args,
        '--sym-prefix',
        sym_prefix,
        '--ld-out',
        '@OUTPUT0@',
        '--entries-out',
        '@OUTPUT1@',
        '--sdk-out',
        '@OUTPUT2@',
    ],
    depend_files: dep_files + [files(gen_image)],
)
resident_ld = tables[0]

# Each overlay image: its units, then its own namespace and addresses (tools/prefix_image.py) as
# a static archive with a linker-script fragment and its dispatch entries.
overlay_archives = []
overlay_jsons = []
foreach image, info : overlay_info
    name = info[0].replace('__', '')
    ov = custom_target(
        name,
        input: overlay_libs.get(image, []),
        output: [name + '.a', name + '.ld', name + '.json'],
        command: [
            py,
            meson.project_source_root() / 'tools/prefix_image.py',
            '--elf',
            info[1],
            '--prefix',
            info[0],
            '--sym-prefix',
            sym_prefix,
            '--resident',
            resident_ld.full_path(),
            '--sdk',
            tables[2].full_path(),
            '--objcopy',
            find_program('objcopy'),
            '--ar',
            find_program('ar'),
            '--out',
            '@OUTDIR@' / name,
            '@INPUT@',
        ],
        depends: tables,
        depend_files: files(info[1]),
    )
    overlay_archives += ov[0]
    overlay_jsons += ov
endforeach

dispatch = custom_target(
    'dispatch',
    input: overlay_jsons,
    output: ['program_images.cpp', 'overlays.ld'],
    command: [
        py,
        meson.project_source_root() / 'tools/gen_dispatch.py',
        '--resident',
        tables[1].full_path(),
        '--table-out',
        '@OUTPUT0@',
        '--ld-out',
        '@OUTPUT1@',
        '--dir',
        meson.current_build_dir(),
    ],
    depends: tables,
)
program_images_cpp = dispatch[0]
overlays_ld = dispatch[1]
disc_layout_cpp = custom_target(
    'disc_layout',
    input: decomp_dir / 'config/disc.toml',
    output: 'disc_layout.cpp',
    command: [
        py,
        meson.project_source_root() / 'tools/gen_disc_layout.py',
        '@INPUT@',
        '@OUTPUT@',
    ],
)

game_objects = []
foreach lib : resident_libs
    game_objects += lib.extract_all_objects(recursive: false)
endforeach
