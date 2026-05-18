# Copyright (c) 2026, PostgreSQL Global Development Group

use strict;
use warnings FATAL => 'all';

use PostgreSQL::Test::Utils;
use Test::More;

program_help_ok('rows_hint');
program_version_ok('rows_hint');
program_options_handling_ok('rows_hint');

my $database = $ENV{PGDATABASE} || 'postgres';
my $port = $ENV{PGPORT} || '5432';

command_like(
    [ 'rows_hint', '-d', $database, '-p', $port ],
    qr/PostgreSQL/,
    'rows_hint sends smoke SQL to existing server');

my $sqlfile = PostgreSQL::Test::Utils::tempdir . '/input.sql';
append_to_file(
    $sqlfile,
    'select * from pg_class c join pg_namespace n on c.relnamespace = n.oid');

command_checks_all(
    [ 'rows_hint', '-d', $database, '-p', $port, '-f', $sqlfile ],
    0,
    [
        qr{/\*\+.*Rows\(c \d+\).*Rows\(n \d+\).*Rows\(c n \d+\).*\*/}s,
        qr{select \* from pg_class c join pg_namespace n on c\.relnamespace = n\.oid},
        qr{^(?!.*"Plan").*$}s,
    ],
    [qr/^$/],
    'rows_hint outputs hinted SQL for simple join');

done_testing();
