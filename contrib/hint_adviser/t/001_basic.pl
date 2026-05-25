# Copyright (c) 2026, PostgreSQL Global Development Group

use strict;
use warnings FATAL => 'all';

use PostgreSQL::Test::Utils;
use Test::More;

program_help_ok('hint_adviser');
program_version_ok('hint_adviser');
program_options_handling_ok('hint_adviser');

my $database = $ENV{HINT_ADVISER_TEST_DBNAME} || 'postgres';
my $port = $ENV{HINT_ADVISER_TEST_PORT} || '5432';
my $user = $ENV{HINT_ADVISER_TEST_USER} || $ENV{PGUSER} || 'postgres';
my @connection_options =
  ('-d', $database, '-p', $port, '-U', $user, '-w', '-t', '10');
my @psql_connection_options = ('-d', $database, '-p', $port, '-U', $user, '-w');

push @connection_options, ('-h', $ENV{HINT_ADVISER_TEST_HOST})
  if defined $ENV{HINT_ADVISER_TEST_HOST} && $ENV{HINT_ADVISER_TEST_HOST} ne '';
push @psql_connection_options, ('-h', $ENV{HINT_ADVISER_TEST_HOST})
  if defined $ENV{HINT_ADVISER_TEST_HOST} && $ENV{HINT_ADVISER_TEST_HOST} ne '';
$ENV{PGPASSFILE} = $ENV{HINT_ADVISER_TEST_PGPASSFILE}
  if defined $ENV{HINT_ADVISER_TEST_PGPASSFILE}
  && $ENV{HINT_ADVISER_TEST_PGPASSFILE} ne '';

my $cleanup_sql = 'drop table if exists ha_inner; drop table if exists ha_outer;';

# 基础功能验证: 验证 hint_adviser 能否正常连接数据库并执行简单 SQL。
command_checks_all(
    [ 'hint_adviser', @connection_options, '-c', 'select 1' ],
    0,
    [ qr/^select 1\s*$/ ],
    [ qr/^$/ ],
    'hint_adviser sends smoke SQL to existing server');

command_checks_all(
    [ 'hint_adviser', '-d', $database, '-p', '0' ],
    1,
    [qr/^$/],
    [qr/invalid port number/],
    'hint_adviser rejects invalid port number');

# 初始化测试环境: 创建两张表并分析, 形成可供 hint_adviser 识别的统计信息。
command_ok(
    [
        'psql',
        @psql_connection_options,
        '-v',
        'ON_ERROR_STOP=1',
        '-c',
        $cleanup_sql
          . q{
create table ha_outer(id int primary key, payload text);
create table ha_inner(id int primary key, outer_id int not null, payload text);
insert into ha_outer
select g, 'outer-' || g from generate_series(1, 20) g;
insert into ha_inner
select g, ((g - 1) % 20) + 1, 'inner-' || g from generate_series(1, 200) g;
create index ha_inner_outer_id_idx on ha_inner(outer_id);
analyze ha_outer;
analyze ha_inner;
}
    ],
    'hint_adviser test fixture is created');

my $single_scan_sql = 'select * from ha_outer o';
my $join_sql =
  'select * from ha_outer o join ha_inner i on o.id = i.outer_id';
my @single_scan_output = (
    qr{select\s*/\*\+.*rows\(o #\d+\).*\*/}is,
    qr{from\s+ha_outer\s+o}i,
    qr{^(?!.*"Plan").*$}s,
);
my @hinted_join_output = (
    qr{rows\(o #\d+\)}i,
    qr{rows\(i #\d+\)}i,
    qr{rows\((?:o i|i o) #\d+\)}i,
    qr{from\s+ha_outer\s+o\s+join\s+ha_inner\s+i\s+on\s+o\.id\s*=\s*i\.outer_id}i,
    qr{^(?!.*"Plan").*$}s,
);

# 单表 scan case: 验证 scan 节点能提取 alias 并生成单表 rows hint。
command_checks_all(
    [ 'hint_adviser', @connection_options, '-c', $single_scan_sql ],
    0,
    [@single_scan_output],
    [qr/^$/],
    'hint_adviser outputs rows hint for single table scan');

my $sqlfile = PostgreSQL::Test::Utils::tempdir . '/input.sql';
append_to_file($sqlfile, $join_sql);

# 文件输入 case: 验证 -f 读取普通 join SQL 并输出两张表和 join 的 rows hint。
command_checks_all(
    [ 'hint_adviser', @connection_options, '-f', $sqlfile ],
    0,
    [@hinted_join_output],
    [qr/^$/],
    'hint_adviser outputs hinted SQL for simple join');

# 命令行输入 case: 验证 -c 与 -f 走同一套 hint 生成逻辑。
command_checks_all(
    [ 'hint_adviser', @connection_options, '-c', $join_sql ],
    0,
    [@hinted_join_output],
    [qr/^$/],
    'hint_adviser accepts SQL from command line');

# Hash Join case: 通过 PGOPTIONS 控制 planner GUC, 预期能生成两个单表hint和一个join hint。
{
    local $ENV{PGOPTIONS} =
      '-c join_collapse_limit=1 -c enable_nestloop=off -c enable_mergejoin=off -c enable_hashjoin=on';
    command_checks_all(
        [ 'hint_adviser', @connection_options, '-c', $join_sql ],
        0,
        [@hinted_join_output],
        [qr/^$/],
        'hint_adviser outputs rows hints for hash join');
}

# Nested Loop case: 内侧表通常是参数化路径, 当前能力边界是不生成内侧单表 rows hint, 预期能生成外侧单表hint和一个join hint, 但不生成内侧单表hint。
{
    local $ENV{PGOPTIONS} =
      '-c join_collapse_limit=1 -c enable_hashjoin=off -c enable_mergejoin=off -c enable_nestloop=on';
    command_checks_all(
        [ 'hint_adviser', @connection_options, '-c', $join_sql ],
        0,
        [
            qr{rows\((?:o|i) #\d+\)}i,
            qr{rows\((?:o i|i o) #\d+\)}i,
            qr{\A(?!.*rows\(o #\d+\).*rows\(i #\d+\))(?!.*rows\(i #\d+\).*rows\(o #\d+\)).*\z}is,
            qr{^(?!.*"Plan").*$}s,
        ],
        [qr/^$/],
        'hint_adviser suppresses nested loop inner table rows hint');
}

# 错误输入 case: 验证 hint_adviser 对于不合法输入的容错能力, 包括多条 SQL
command_checks_all(
    [ 'hint_adviser', @connection_options, '-c', 'select 1; select 2' ],
    1,
    [qr/^$/],
    [qr/only a single SELECT statement is supported/],
    'hint_adviser rejects multiple statements');
#  错误输入case: -c 与 -f 同时使用。
command_checks_all(
    [
        'hint_adviser',
        @connection_options,
        '-c',
        'select 1',
        '-f',
        $sqlfile
    ],
    0,
    [
        qr{\Aselect\s+1\s+select\s*/\*\+}is,
        @hinted_join_output,
    ],
    [qr/^$/],
    'hint_adviser processes multiple inputs in order');

# 清理测试环境
command_ok(
    [ 'psql', @psql_connection_options, '-v', 'ON_ERROR_STOP=1', '-c', $cleanup_sql ],
    'hint_adviser test fixture is removed');

done_testing();
