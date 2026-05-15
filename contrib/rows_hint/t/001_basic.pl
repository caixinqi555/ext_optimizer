# Copyright (c) 2026, PostgreSQL Global Development Group

use strict;
use warnings FATAL => 'all';

use PostgreSQL::Test::Cluster;
use PostgreSQL::Test::Utils;
use Test::More;

program_help_ok('rows_hint');
program_version_ok('rows_hint');
program_options_handling_ok('rows_hint');

my $node = PostgreSQL::Test::Cluster->new('main');
$node->init(extra => [ '--locale=C' ]);
$node->start;

$node->command_like(
    [ 'rows_hint', '-d', 'postgres', '-p', $node->port ],
    qr/PostgreSQL/,
    'rows_hint sends smoke SQL');

done_testing();
