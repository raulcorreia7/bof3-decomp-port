shim_dir = meson.current_source_dir() / 'compat'
prelude = meson.current_source_dir() / 'bof3_port.h'
resident_images = ['exe/slus_004_22', 'emi/etc/game/00']
gen_py = meson.project_source_root() / 'tools/gen.py'
gen_dir_py = meson.project_source_root() / 'tools/gen'

image_args = []
foreach image : resident_images
    image_args += ['--image', image]
endforeach
units = run_command(
    py,
    gen_py,
    'image',
    'units',
    '--decomp',
    decomp_dir,
    image_args,
    '--gen',
    meson.current_build_dir(),
    '--sym-prefix',
    sym_prefix,
    get_option('overlays') ? ['--overlays'] : [],
    check: true,
).stdout().strip().split('\n')

game_args = [
    '-w',
    '-funsigned-char',
    '-fwrapv',
    '-fno-strict-aliasing',
    '-fno-delete-null-pointer-checks',
    '-fno-aggressive-loop-optimizations',
    '-fno-tree-dse',
    '-fno-dse',
    '-fno-isolate-erroneous-paths-dereference',
    '-fno-pic',
    '-fkeep-static-functions',
    '-fdata-sections',
    '-DBOF3_PORT',
    '-DHAND_ASM_MODEL=1',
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

tables = custom_target(
    'tables',
    output: ['resident.ld', 'resident.json', 'sdk_names.txt'],
    command: [
        py,
        gen_py,
        'image',
        'tables',
        '--decomp',
        decomp_dir,
        image_args,
        '--images',
        meson.current_build_dir() / 'images',
        '--sym-prefix',
        sym_prefix,
        '--ld-out',
        '@OUTPUT0@',
        '--entries-out',
        '@OUTPUT1@',
        '--sdk-out',
        '@OUTPUT2@',
    ],
    depend_files: dep_files + files(
        gen_py,
        gen_dir_py / 'image.py',
        gen_dir_py / 'images.py',
        gen_dir_py / 'resident_statics.py',
        gen_dir_py / 'units.py',
    ),
)
resident_ld = tables[0]

cc_cmd = ';'.join(meson.get_compiler('c').cmd_array())
objcopy_prog = find_program('objcopy')
ar_prog = find_program('ar')
ov_depend_files = files(
    gen_py,
    gen_dir_py / 'prefix.py',
    gen_dir_py / 'images.py',
    gen_dir_py / 'elf32.py',
    gen_dir_py / 'coff32.py',
    gen_dir_py / 'static_data.py',
)
overlay_objects = []
overlay_jsons = []
foreach image, info : overlay_info
    name = info[0].replace('__', '')
    ov_toml = decomp_dir / 'config/symbols' / (
        image.replace('/', '+') + '.toml'
    )
    ov_deps = fs.exists(ov_toml) ? ov_depend_files + files(ov_toml) : ov_depend_files
    ov = custom_target(
        name,
        input: overlay_libs.get(image, []),
        output: [name + '.o', name + '.ld', name + '.json'],
        command: [
            py,
            gen_py,
            'prefix',
            '--header',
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
            objcopy_prog,
            '--ar',
            ar_prog,
            '--cc',
            cc_cmd,
            '--out',
            '@OUTDIR@' / name,
            '@INPUT@',
        ],
        depends: tables,
        depend_files: ov_deps,
    )
    overlay_objects += ov[0]
    overlay_jsons += ov
endforeach

dispatch = custom_target(
    'dispatch',
    input: overlay_jsons,
    output: ['program_images.cpp', 'overlays.ld'],
    command: [
        py,
        gen_py,
        'dispatch',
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
    depend_files: files(
        gen_py,
        gen_dir_py / 'dispatch.py',
    ),
)
program_images_cpp = dispatch[0]
overlays_ld = dispatch[1]

usa_interface_lib = static_library(
    'bof3_usa_interface',
    'usa_interface.cpp',
    include_directories: 'include',
    cpp_args: port_warnings,
)

game_objects = [usa_interface_lib.extract_all_objects(recursive: false)]
foreach lib : resident_libs
    game_objects += lib.extract_all_objects(recursive: false)
endforeach
