# Copyright (c) 2026, PostgreSQL Global Development Group

rows_hint_sources = files(
    'rows_hint.c',
)

if host_system == 'windows'
    rows_hint_sources += rc_bin_gen.process(win32ver_rc, extra_args: [
        '--NAME', 'rows_hint',
        '--FILEDESC', 'rows_hint - generates rows hints for SQL',])
endif

rows_hint = executable('rows_hint',
    rows_hint_sources,
    dependencies: [frontend_code, libpq],
    kwargs: default_bin_args,
)
contrib_targets += rows_hint

tests += {
    'name': 'rows_hint',
    'sd': meson.current_source_dir(),
    'bd': meson.current_build_dir(),
    'tap': {
        'tests': [
            't/001_basic.pl',
        ],
    },
}
