# Copyright (c) 2026, PostgreSQL Global Development Group

hint_adviser_sources = files(
    'hint_adviser.c',
    'hint_adviser_connection.c',
    'hint_adviser_hint.c',
    'hint_adviser_json.c',
)

if host_system == 'windows'
    hint_adviser_sources += rc_bin_gen.process(win32ver_rc, extra_args: [
        '--NAME', 'hint_adviser',
        '--FILEDESC', 'hint_adviser - generates optimizer hints for SQL',])
endif

hint_adviser = executable('hint_adviser',
    hint_adviser_sources,
    dependencies: [frontend_code, libpq],
    kwargs: default_bin_args,
)
contrib_targets += hint_adviser

tests += {
    'name': 'hint_adviser',
    'sd': meson.current_source_dir(),
    'bd': meson.current_build_dir(),
    'tap': {
        'tests': [
            't/001_basic.pl',
        ],
    },
}
