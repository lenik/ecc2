project(
    'ecc2',
    'c',
    version: run_command(
        'sh',
        '-c', '''
        v=$(
            command -v zfr >/dev/null 2>&1 && zfr version 2>/dev/null || true
        )
        if [ -z "$v" ] && [ -f VERSION ]; then
            v=$(head -n1 VERSION | tr -d '\r')
            v=${v#v}
        fi
        if [ -z "$v" ]; then
            v="0.0.0" # FIXED TO 0.0.0, DO NOT MODIFY
        fi
        printf '%s' "$v"
        ''',
        check: false,
    ).stdout().strip(),
    license: 'AGPL-3.0-or-later',
    default_options: [
        'c_std=c99',
        'warning_level=2',
    ],
)

project_author = 'Lenik'
project_email = 'ecc2@bodz.net'
project_year = 2026

asciidoctor = find_program('asciidoctor', required: true)
fs = import('fs')

prefix = get_option('prefix')
bindir = prefix / get_option('bindir')
datadir = prefix / get_option('datadir')
mandir = prefix / get_option('mandir')
localedir = prefix / get_option('localedir')
pkgdocdir = datadir / 'doc' / meson.project_name()

config_h = configuration_data()
config_h.set_quoted('PROJECT_VERSION', meson.project_version())
config_h.set_quoted('PROJECT_AUTHOR', project_author)
config_h.set_quoted('PROJECT_EMAIL', project_email)
config_h.set('PROJECT_YEAR', project_year)
config_h.set_quoted('LOCALEDIR', localedir)

bas_c_dep = dependency('bas-c', required: host_machine.system() != 'windows')
threads_dep = dependency('threads', required: true)
config_h.set('HAVE_BAS_C', bas_c_dep.found())

configure_file(
    output: 'config.h',
    configuration: config_h,
)

bas_args = [
    '-DLOGGER_NAME=' + meson.project_name(),
    '-DTEXT_DOMAIN=' + meson.project_name(),
    '-D_FILE_OFFSET_BITS=64',
]

inc = include_directories('src', '.')

app_sources = [
    'src/ecc2.c',
]

common_sources = [
    'src/commons.c',
    'src/xxh3.c',
    'src/bch.c',
    'src/format.c',
    'src/engine.c',
]

foreach source : app_sources
    name = fs.stem(source.split('/')[-1])
    ecc2_exe = executable(
        name,
        [source] + common_sources,
        include_directories: inc,
        dependencies: [bas_c_dep, threads_dep],
        c_args: bas_args,
        install: true,
        install_dir: bindir,
    )
endforeach

bash_files = [
    'ecc2.bash',
]

foreach file : bash_files
    name = fs.stem(file)
    install_data(
        file,
        install_dir: datadir / 'bash-completion' / 'completions',
        rename: name,
    )
endforeach

install_data(
    'magic/ecc2',
    install_dir: datadir / 'file' / 'magic',
)

install_data(
    'mime/ecc2.xml',
    install_dir: datadir / 'mime' / 'packages',
)

install_data(
    [
        'LICENSE',
        'README.md',
        'README-zh_CN.md',
    ],
    install_dir: pkgdocdir,
)

subdir('po')

custom_target(
    'ecc2-man',
    input: 'man/ecc2.adoc',
    output: 'ecc2.1',
    command: [
        asciidoctor,
        '-b', 'manpage',
        '-a', 'project-version=' + meson.project_version(),
        '-a', 'project-year=@0@'.format(project_year),
        '-a', 'project-author=' + project_author,
        '-a', 'project-email=' + project_email,
        '-o', '@OUTPUT@',
        '@INPUT@',
    ],
    build_by_default: true,
    install: true,
    install_dir: mandir / 'man1',
)

subdir('tests')

run_target(
    'posync',
    command: [
        find_program('zfr'),
        'translate',
        '--sync',
        '-C', meson.project_source_root(),
    ],
)

run_target(
    'look',
    command: [
        find_program('zfr'),
        'build',
        '--look',
        '-C', meson.project_source_root(),
        '-b', meson.project_build_root(),
    ],
)

run_target(
    'install-symlinks',
    command: [
        'bash',
        '-euc', '''
            prefix="@0@"
            bindir="@1@"
            datadir="@2@"
            mandir="@3@"
            mkdir -p "$bindir" "$datadir/bash-completion/completions" "$mandir/man1"
            sudo ln -sfn "@BUILD_ROOT@/ecc2" "$bindir/ecc2"
            sudo ln -sfn "@BUILD_ROOT@/ecc2.1" "$mandir/man1/ecc2.1"
            sudo ln -sfn "@SOURCE_ROOT@/ecc2.bash" "$datadir/bash-completion/completions/ecc2"
            printf "Symlinks installed under %s\n" "$prefix"
        '''.format(get_option('prefix'), bindir, datadir, mandir),
    ],
)

run_target(
    'uninstall-symlinks',
    command: [
        'bash',
        '-euc', '''
            for p in \
                "@1@/ecc2" \
                "@3@/man1/ecc2.1" \
                "@2@/bash-completion/completions/ecc2"
            do
                if [ -L "$p" ]; then
                    sudo rm -f "$p"
                    printf "Removed %s\n" "$p"
                else
                    printf "Skipped (not a symlink): %s\n" "$p"
                fi
            done
        '''.format(get_option('prefix'), bindir, datadir, mandir),
    ],
)
