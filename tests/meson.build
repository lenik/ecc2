test_inc = include_directories('../src')

commons_test_exe = executable(
    'commons_test',
    [
        'commons_test.c',
        '../src/commons.c',
        '../src/format.c',
        '../src/xxh3.c',
    ],
    include_directories: test_inc,
    c_args: ['-D_FILE_OFFSET_BITS=64'],
    install: false,
)
test('commons', commons_test_exe)

xxh3_test_exe = executable(
    'xxh3_test',
    [
        'xxh3_test.c',
        '../src/xxh3.c',
    ],
    include_directories: test_inc,
    install: false,
)
test('xxh3', xxh3_test_exe)

bch_test_exe = executable(
    'bch_test',
    [
        'bch_test.c',
        '../src/bch.c',
        '../src/xxh3.c',
    ],
    include_directories: test_inc,
    install: false,
)
test('bch', bch_test_exe)

bash_prog = find_program('bash', required: false)
if bash_prog.found()
    test(
        'cli_e2e',
        bash_prog,
        args: [files('cli_test.sh'), ecc2_exe],
        timeout: 60,
    )
endif
