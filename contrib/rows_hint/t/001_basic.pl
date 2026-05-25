# Copyright (c) 2026, PostgreSQL Global Development Group

use strict;
use warnings FATAL => 'all';

use PostgreSQL::Test::Utils;
use Test::More;

program_help_ok('rows_hint');
program_version_ok('rows_hint');
program_options_handling_ok('rows_hint');

my $database = $ENV{ROWS_HINT_TEST_DBNAME} || 'postgres';
my $port = $ENV{ROWS_HINT_TEST_PORT} || '5432';
my @connection_options =
  ('-d', $database, '-p', $port, '-w', '--connect-timeout', '10');
my $join_sql =
  'select * from pg_class c join pg_namespace n on c.relnamespace = n.oid';
my @hinted_join_output = (
    qr{/\*\+.*Rows\(c \d+\).*Rows\(n \d+\).*Rows\(c n \d+\).*\*/}s,
    qr{\Q$join_sql\E},
    qr{^(?!.*"Plan").*$}s,
);

push @connection_options, ('-h', $ENV{ROWS_HINT_TEST_HOST})
  if defined $ENV{ROWS_HINT_TEST_HOST} && $ENV{ROWS_HINT_TEST_HOST} ne '';
push @connection_options, ('-U', $ENV{ROWS_HINT_TEST_USER})
  if defined $ENV{ROWS_HINT_TEST_USER} && $ENV{ROWS_HINT_TEST_USER} ne '';

$ENV{PGPASSFILE} = $ENV{ROWS_HINT_TEST_PGPASSFILE}
  if defined $ENV{ROWS_HINT_TEST_PGPASSFILE}
  && $ENV{ROWS_HINT_TEST_PGPASSFILE} ne '';

command_like(
    [ 'rows_hint', @connection_options ],
    qr/PostgreSQL/,
    'rows_hint sends smoke SQL to existing server');

command_checks_all(
    [ 'rows_hint', '-d', $database, '-p', '0' ],
    1,
    [qr/^$/],
    [qr/invalid port number/],
    'rows_hint rejects invalid port number');

command_checks_all(
    [ 'rows_hint', '-d', $database, '--target-time-ms=0' ],
    1,
    [qr/^$/],
    [qr/invalid value for --target-time-ms/],
    'rows_hint rejects zero target time');

command_checks_all(
    [ 'rows_hint', '-d', $database, '--target-time-ms=-1' ],
    1,
    [qr/^$/],
    [qr/invalid value for --target-time-ms/],
    'rows_hint rejects negative target time');

command_checks_all(
    [ 'rows_hint', '-d', $database, '--target-time-ms=abc' ],
    1,
    [qr/^$/],
    [qr/invalid value for --target-time-ms/],
    'rows_hint rejects non-numeric target time');

command_checks_all(
    [ 'rows_hint', '-d', $database, '--max-iterations=0' ],
    1,
    [qr/^$/],
    [qr/invalid value for --max-iterations/],
    'rows_hint rejects zero max iterations');

my $sqlfile = PostgreSQL::Test::Utils::tempdir . '/input.sql';
append_to_file($sqlfile, $join_sql);

command_checks_all(
    [ 'rows_hint', @connection_options, '-f', $sqlfile ],
    0,
    [@hinted_join_output],
    [qr/^$/],
    'rows_hint outputs hinted SQL for simple join');

command_checks_all(
    [ 'rows_hint', @connection_options, '-c', $join_sql ],
    0,
    [@hinted_join_output],
    [qr/^$/],
    'rows_hint accepts SQL from command line');

command_checks_all(
    [
        'rows_hint',
        @connection_options,
        '--target-time-ms=1000000',
        '--max-iterations=5',
        '-c',
        $join_sql
    ],
    0,
    [ qr{^\Q$join_sql\E\s*$}s, qr{^(?!.*"Plan").*$}s ],
    [qr/^rows_hint: iterations=1 final_execution_time_ms=\d+(?:\.\d+)?\n$/],
    'rows_hint feedback loop stops when target time is already satisfied');

command_checks_all(
    [
        'rows_hint',
        @connection_options,
        '--target-time-ms=0.000001',
        '--max-iterations=2',
        '-c',
        $join_sql
    ],
    0,
    [
        qr{\Q$join_sql\E},
        qr{^(?!.*Rows\(c n \d+\).*Rows\(c n \d+\)).*$}s,
        qr{^(?!.*"Plan").*$}s
    ],
    [qr/^rows_hint: iterations=2 final_execution_time_ms=\d+(?:\.\d+)?\n$/],
    'rows_hint feedback loop stops normally at max iterations');

command_checks_all(
    [
        'rows_hint',
        @connection_options,
        '-c',
        'select 1',
        '-f',
        $sqlfile
    ],
    0,
    [
        qr{select 1\s+/\*\+.*Rows\(c \d+\).*Rows\(n \d+\).*Rows\(c n \d+\).*\*/}s,
        qr{\Q$join_sql\E},
        qr{^(?!.*"Plan").*$}s,
    ],
    [qr/^$/],
    'rows_hint processes multiple inputs in order');

done_testing();
