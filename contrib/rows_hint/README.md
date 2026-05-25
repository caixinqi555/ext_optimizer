# rows_hint 使用说明

`rows_hint` 是一个 PostgreSQL 源码树内的 frontend executable。它会把输入 SQL 包装成：

```sql
EXPLAIN (ANALYZE, FORMAT JSON) <SQL>
```

然后从 EXPLAIN ANALYZE JSON 中读取 `Actual Rows` 和顶层 `Execution Time`，生成或迭代生成 `pg_hint_plan` 风格的 `Rows(...)` hint。

> 注意：`EXPLAIN ANALYZE` 会真实执行 SQL。因此请优先用于 `SELECT` 查询，避免对有副作用的语句使用。

## 构建

在 PostgreSQL 源码树根目录执行：

```bash
make -C contrib/rows_hint
```

运行时如果使用源码树内刚编译出的 `libpq`，通常需要设置：

```bash
LD_LIBRARY_PATH=$PWD/src/interfaces/libpq
```

## 连接参数

常用参数：

```text
-h HOST                 数据库主机
-p PORT                 数据库端口
-U USER                 数据库用户
-d DBNAME_OR_CONNINFO   数据库名或 conninfo
-W                      强制提示输入密码
-w                      不提示输入密码
--connect-timeout S     连接超时时间，单位秒
-c SQL                  输入一条 SQL
-f FILE                 从文件读取 SQL
```

可以按顺序传入多个 `-c` / `-f`，工具会按顺序逐条处理。

密码建议通过环境变量或 `.pgpass` 提供，例如：

```bash
PGPASSWORD='<DB_PASSWORD>' \
LD_LIBRARY_PATH=$PWD/src/interfaces/libpq \
./contrib/rows_hint/rows_hint \
  -h 127.0.0.1 -p 5432 -U pgah_test -d imdb -w \
  --connect-timeout 5 \
  -c 'select 1;'
```

## 单轮模式

不传 `--target-time-ms` 时，工具进入单轮模式。

流程：

```text
原始 SQL
  -> 执行一次 EXPLAIN ANALYZE
  -> 从当前计划提取 Actual Rows
  -> 生成 Rows(...) hint
  -> 输出 hinted SQL
```

示例：

```bash
PGPASSWORD='<DB_PASSWORD>' \
LD_LIBRARY_PATH=$PWD/src/interfaces/libpq \
./contrib/rows_hint/rows_hint \
  -h 127.0.0.1 -p 5432 -U pgah_test -d imdb -w \
  --connect-timeout 5 \
  -c "select t.title, n.name
      from title t
      join cast_info ci on ci.movie_id = t.id
      join name n on n.id = ci.person_id
      join role_type rt on rt.id = ci.role_id
      where t.production_year = 2005
        and rt.role = 'actor'
      limit 100;"
```

输出契约：

```text
stdout: 生成后的 SQL，通常带 /*+ Rows(...) */ hint
stderr: 成功时为空
```

示例输出：

```sql
/*+ Rows(t 19) Rows(ci 13) Rows(t ci 244) Rows(rt 1) Rows(t ci rt 100) Rows(n 1) Rows(t ci rt n 100) */
select t.title, n.name
from title t
join cast_info ci on ci.movie_id = t.id
join name n on n.id = ci.person_id
join role_type rt on rt.id = ci.role_id
where t.production_year = 2005
  and rt.role = 'actor'
limit 100;
```

如果当前计划里没有可生成 hint 的节点，stdout 可能只输出原始 SQL。

## 多轮模式

传入 `--target-time-ms` 时，工具进入多轮反馈优化模式。

新增参数：

```text
--target-time-ms MS     目标执行时间，单位毫秒；必须 > 0
--max-iterations N      最大执行轮次；默认 5，必须 >= 1
```

流程：

```text
原始 SQL
  -> 第 1 轮 EXPLAIN ANALYZE
  -> 生成/合并 RowsHintSet
  -> 注入 hint 后进入下一轮
  -> 每轮继续用最新 Actual Rows 覆盖或补充 hint
  -> 达到目标时间或最大轮次后停止
  -> 输出 best tested SQL
```

Hint 合并规则：

```text
新 relation-set       -> 新增 hint
已有 relation-set     -> 用本轮 Actual Rows 覆盖旧值
本轮未出现的历史 hint -> 保留
同一个 relation-set   -> 最终只输出一个 Rows(...)
```

示例：

```bash
PGPASSWORD='<DB_PASSWORD>' \
LD_LIBRARY_PATH=$PWD/src/interfaces/libpq \
./contrib/rows_hint/rows_hint \
  -h 127.0.0.1 -p 5432 -U pgah_test -d imdb -w \
  --connect-timeout 5 \
  --target-time-ms 100 \
  --max-iterations 5 \
  -c "select t.title, n.name
      from title t
      join cast_info ci on ci.movie_id = t.id
      join name n on n.id = ci.person_id
      join role_type rt on rt.id = ci.role_id
      where t.production_year = 2005
        and rt.role = 'actor'
      limit 100;"
```

输出契约：

```text
stdout: 最终 SQL，只包含 SQL 本身
stderr: 多轮统计信息
```

stderr 示例：

```text
rows_hint: iterations=2 final_execution_time_ms=0.969
```

字段含义：

```text
iterations               实际执行的 EXPLAIN ANALYZE 轮次
final_execution_time_ms  stdout 中最终 SQL 对应的最佳已验证执行时间，单位毫秒
```

这里的“最终 SQL”是 **best tested SQL**，即已经真实执行验证过的最佳 SQL。它不是最后一轮刚生成、但还没有执行验证的新候选 SQL。

因此，多轮模式下 stdout 可能不带 hint。例如第一轮原始 SQL 已经满足：

```text
Execution Time <= --target-time-ms
```

工具会立即停止，并输出原始 SQL；stderr 会显示：

```text
rows_hint: iterations=1 final_execution_time_ms=<time>
```

如果你只是想观察是否能生成 `Rows(...)` hint，请使用单轮模式；如果你想观察反馈优化闭环，请使用多轮模式。

## stdout / stderr 重定向

只保存最终 SQL：

```bash
./contrib/rows_hint/rows_hint ... > result.sql
```

保存 SQL 和多轮统计信息到不同文件：

```bash
./contrib/rows_hint/rows_hint ... > result.sql 2> stats.log
```

把所有输出保存到同一个文件：

```bash
./contrib/rows_hint/rows_hint ... > all.log 2>&1
```

## 常见问题

### 为什么多轮模式输出没有 hint？

常见原因有两个：

1. 第一轮原始 SQL 已经满足 `--target-time-ms`，工具停止并输出原始 SQL。
2. 多轮执行后，原始 SQL 仍然是已验证过的最快 SQL，所以最终输出原始 SQL。

如果只是想看 hint 生成结果，去掉 `--target-time-ms` 即可。

### 为什么提示 `-h: command not found`？

通常是环境变量换行写法不对。例如下面这样是错的：

```bash
PGPASSWORD='<DB_PASSWORD>'\
./contrib/rows_hint/rows_hint \
  -h 127.0.0.1 ...
```

正确写法是在环境变量后保留空格再换行：

```bash
PGPASSWORD='<DB_PASSWORD>' \
./contrib/rows_hint/rows_hint \
  -h 127.0.0.1 ...
```
