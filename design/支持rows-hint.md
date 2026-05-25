
## Hint 框架规则

- 按完整 hint 框架设计，按最小特性落- V1 只实现 Rows；Scan、Join、Leading 后续接入同一分层，不提前放空结构。
- parser、hint state、transform、apply、warning 分层。
- 不使用 extension hook 替换核心优化器函数作为长期方案。
- 不从 SQL 文本手写扫描 hint；使用 parser/grammar 链路。

## 本次开发

- 起因：pg_hint_plan 不支持单表 rows hint，长期方案需要内置 GaussDB/openGauss 兼容 hint，不走 extension hook。
- 范围：只落 Rows hint；不接 Scan、Join、Leading、Stream、Skew、Predpush、Rewrite、Gather、Set、PlanCache。
- 语法入口：scanner 识别 SELECT 后的 `/*+ ... */`，grammar 生成 `SelectStmt.hintState`，analyze 传到 `Query.hintState`。
- 解析：新增 `hint_scan.l`、`hint_gram.y`、`parse_hint.c`，只解析 `rows(a #10)`、`rows(a +10)`、`rows(a -10)`、`rows(a *10)`、`rows(a b #10)`。
- 绑定：planner 早期把 hint 里的 alias 转成 relids，未匹配、歧义、重复给 warning 后失效。
- 生效：base rel、subquery rel、join rel 行数估算后调用 rows hint 调整，结果走 `clamp_row_est()`。
- 测试：新增 rows hint 回归，覆盖无 hint、四种操作符、join、alias 优先、未匹配 warning。
- `pg_hint_plan` 不作为依赖。
- 外置工具保留为 `contrib/hint_adviser`，负责从 `EXPLAIN (ANALYZE, FORMAT JSON)` 生成 GaussDB 兼容 rows hint SQL。
- JOB Python runner 只调用 `hint_adviser` 验证二进制结果，不实现第二套 hint 生成逻辑。

## 移植来源

- `scan.l`：抄 openGauss `src/common/backend/parser/scan.l` 的 hint comment 返回逻辑。
- `gram.y`：抄 openGauss `src/common/backend/parser/gram.y` 的 `hint_string` 和 `create_hintstate` 链路，裁剪到 SELECT。
- `hint_scan.l`：抄 openGauss `src/common/backend/parser/hint_scan.l` 的 hint keyword scanner，裁剪到 Rows。
- `hint_gram.y`：抄 openGauss `src/common/backend/parser/hint_gram.y` 的 Rows_P 四个产生式。
- `parse_hint.c`：抄 openGauss `parse_hint.cpp` 的 `HintStateCreate`、`get_hints_from_comment`、`create_hintstate`、`find_relid_aliasname`、`create_bms_of_relids`、`set_hint_relids`、`drop_duplicate_row_hint`、`transform_hints`。
- `allpaths.c`、`relnode.c`：抄 openGauss rows hint 生效点。
- `planner.c`：抄 openGauss planner 早期 `transform_hints` 调用点。

## 裁剪和适配

- `HintKeyword` 只保留 `HINT_KEYWORD_ROWS`，原因是其他 hint 没有语义实现。
- `HintState` 只保留 `row_hint` 和 `hint_warning`，原因是其他 list 只服务未实现 hint。
- `RowsHint` 去掉 openGauss 的通用 `Hint base` 嵌套，字段平铺，原因是 V1 没有其他 hint 共用 base。
- `find_relid_aliasname` 去掉 `find_in_rtable`，原因是 V1 只匹配 jointree 中实际出现的 alias。
- `create_bms_of_relids` 去掉嵌套 relname list，原因是 V1 不实现 Leading 类树形参数。
- `hint_scan.l` 去掉 openGauss allocator 选项，原因是 PG 当前没有配套 `hint_yyalloc` 等函数，Windows 链接会失败。
- `parse_hint.c` 用 scanner extra 传 `hint_list`，原因是 PG 不引入 openGauss 的线程局部全局变量。
- `parse_hint.c` warning 直接 `ereport(WARNING)`，原因是 PG 没有 openGauss 的 `root->glob->hint_warning`。
- `get_relids_in_jointree`、List 删除、Meson/Makefile、NodeTag 上限是 PG 构建和接口适配。
ar 链路。

## Rows Hint 规则

- 语法兼容 GaussDB/openGauss：
  - `rows(a #10)`
  - `rows(a +10)`
  - `rows(a -10)`
  - `rows(a *10)`
  - `rows(a b #10)`
- 行数生效逻辑优先 copy openGauss `adjust_rows_according_to_hint`。
- relname 到 relids 转换优先 copy openGauss `find_relid_aliasname`、`create_bms_of_relids`、`set_hint_relids`。
- 重复 hint 处理优先 copy openGauss `drop_duplicate_row_hint`。

## 本次修改范围

src/include/nodes/parsenodes.h
增加 Query.hintState、SelectStmt.hintState、RowsHint、HintState、HintKeyword、HintStatus、RowsValueType。
来源是 openGauss src/include/parser/parse_hint.h 里的 HintKeyword、HintStatus、RowsValueType、RowsHint，以及 src/include/nodes/parsenodes_common.h 里的 HintState。

src/include/parser/parse_hint.h
增加 rows hint 解析、transform、生效函数声明和 hint scanner extra。
来源是 openGauss src/include/parser/parse_hint.h。

src/backend/parser/scan.l
让 SELECT 后面的 /*+ ... */ comment 返回 HINT_COMMENT。
来源是 openGauss src/common/backend/parser/scan.l 里的 COMMENTSTRING 逻辑。

src/include/parser/scanner.h
增加 is_hint_str，用来标记下一段 comment 是否按 hint comment 返回。
来源是 openGauss scanner extra 里的 hint comment 状态。

src/backend/parser/parser.c
在 base_yylex 中只在 SELECT 后打开 is_hint_str。
openGauss 支持更多语句位置，本次只保留 SELECT，因为 rows hint V1 只验证 SELECT explain。

src/backend/parser/gram.y
增加 HINT_COMMENT token、hint_string 产生式，在 simple_select 中把 hint_string 转成 SelectStmt.hintState。
来源是 openGauss src/common/backend/parser/gram.y 里 SELECT hint_string 和 create_hintstate 调用。

src/backend/parser/hint_gram.y
新增 rows hint grammar，只保留 rows(a #10)、rows(a +10)、rows(a -10)、rows(a *10)、rows(a b #10)。
来源是 openGauss src/common/backend/parser/hint_gram.y 的 Rows_P 四个产生式。

src/backend/parser/hint_scan.l
新增 hint lexer，只识别 Rows、标识符、数字、#、+、-、*、括号。
来源是 openGauss src/common/backend/parser/hint_scan.l 的 hint keyword scanner。

src/backend/parser/parse_hint.c
新增 rows hint 解析和绑定逻辑。
来源函数是 openGauss src/common/backend/parser/parse_hint.cpp 的 HintStateCreate、get_hints_from_comment、create_hintstate/create_hintstate_worker、find_relid_aliasname、create_bms_of_relids、set_hint_relids、drop_duplicate_row_hint、transform_hints。

src/backend/parser/analyze.c
在 transformSelectStmt 中把 SelectStmt.hintState 复制到 Query.hintState。
来源是 openGauss analyze 链路里把语法树 hintState 带入 Query 的做法。

src/backend/optimizer/plan/planner.c
在 planner 早期调用 transform_hints。
来源是 openGauss src/gausskernel/optimizer/plan/planner.cpp 的 transform_hints(root, parse, parse->hintState)。

src/backend/optimizer/path/allpaths.c
在 base rel 和 subquery rel 行数估算后调用 adjust_rows_according_to_hint。
来源是 openGauss src/gausskernel/optimizer/path/allpaths.cpp 的 rows hint 生效点。

src/backend/optimizer/util/relnode.c
在 joinrel 行数估算后调用 adjust_rows_according_to_hint。
来源是 openGauss src/gausskernel/optimizer/util/relnode.cpp 的 joinrel 生效点和 adjust_rows_according_to_hint。

src/backend/parser/Makefile、src/backend/parser/meson.build
接入 hint_gram.y、hint_scan.l、parse_hint.c。
这是 PG 构建系统适配，不是 openGauss 逻辑。

src/backend/nodes/gen_node_support.pl
增加 nodetag 上限，让 RowsHint、HintState 参与 PG 节点生成。
这是 PG 节点生成适配，不是 openGauss 逻辑。

src/test/regress/sql/rows_hint.sql、src/test/regress/expected/rows_hint.out
增加 rows hint 回归。
覆盖无 hint、#、+、-、*、join、alias 优先、未匹配 warning。

删减内容

HintKeyword 只保留 HINT_KEYWORD_ROWS。
删掉 NestLoop、MergeJoin、HashJoin、Leading、Scan、Stream、BlockName、Skew、Predpush、Rewrite、Gather、Set、PlanCache、NoExpand、NoGpc。
原因是 V1 只实现 rows hint，保留其他 keyword 会制造未实现语义。

HintState 只保留 nall_hints、row_hint、hint_warning。
删掉 join_hint、leading_hint、stream_hint、block_name_hint、scan_hint、skew_hint、predpush_hint、rewrite_hint、gather_hint、set_hint、cache_plan_hint、no_expand_hint、no_gpc_hint、multi_node_hint、sql_ignore_hint、from_sql_patch。
原因是这些字段只服务其他 hint 或 openGauss 专有能力，V1 没有生效点。

RowsHint 去掉 openGauss 的 Hint base 嵌套结构，字段平铺为 relnames、hint_keyword、state、joinrelids、rows_str、value_type、rows。
原因是 PG 节点生成对当前最小结构更直接，且 V1 没有其他 hint 类型共享 base。

hint grammar 只保留 Rows_P 相关产生式。
删掉 join method、leading、scan、stream、block name、skew、predpush、rewrite、gather、set、plan cache 等产生式。
原因是这些 hint 没有 V1 语义实现。

transform_hints 只处理 row_hint。
删掉其他 hint list 的 set_hint_relids、block name、leading、stream、scan、skew、predpush、rewrite、gather、set、warning 输出等流程。
原因是这些流程依赖未移植的数据结构和生效点。

drop_duplicate_row_hint 只保留重复 relids 的 rows hint 删除。
删掉 openGauss 里 root/glob warning 的完整格式化链路。
原因是 PG 当前没有 openGauss 的 glob hint_warning 结构。

find_relid_aliasname 去掉 find_in_rtable 参数。
原因是 rows hint V1 只按 jointree 中实际出现的 alias 匹配，未移植 predpush 等需要查完整 rtable 的 hint。

create_bms_of_relids 去掉嵌套 relname list 处理。
原因是 rows hint V1 只支持平铺的 rows(a b #N)，未移植 Leading 类树形参数。

语法入口只接 SELECT。
openGauss 在 INSERT、UPDATE、DELETE、MERGE 等更多语句上有 hintState。
原因是 V1 只对 explain select 做 rows hint 验证，DML 字段会留下未实现语义。

新增适配点

HINT_COMMENT 是 PG 新 token 名，openGauss 叫 COMMENTSTRING。
原因是 PG 原 grammar 没有该 token，单独命名避免和普通 comment 语义混在一起。

parser.c 只在 SELECT 后设置 is_hint_str。
原因是 PG 原 scanner 会丢弃 comment，需要在 parser 侧告诉 scanner 哪个 comment 要返回；V1 不打开 DML。

hint_scan.l 没有使用 noyyalloc、noyyrealloc、noyyfree。
原因是 openGauss 有配套 allocator，当前 PG 移植文件没有；保留会在 Windows/MSVC 链接时报 hint_yyalloc、hint_yyrealloc、hint_yyfree 未定义。

parse_hint.c 使用 hint_yy_extra_type 承载 hint_list、hint_warning。
原因是 openGauss 用 THR_LOCAL 全局变量，PG 当前不引入线程局部全局状态。

append_hint_warning 直接 ereport(WARNING) 并写入 hstate->hint_warning。
原因是 openGauss 的 root->glob->hint_warning 和 hint warning 宏未移植。

create_bms_of_relids 调用 PG 版本 get_relids_in_jointree((Node *) parse->jointree, false, false)。
原因是 PG 和 openGauss 函数签名不同。

set_hint_relids 使用 PG 的 foreach_delete_current。
原因是适配 PG List API。

parse_hint.h 引入 nodes/pathnodes.h 和 nodes/plannodes.h。
原因是函数声明需要 PlannerInfo、RelOptInfo、Relids。

gen_node_support.pl 调整 nodetag 上限。
原因是 PG 自动生成节点支持代码需要覆盖新增 NodeTag。

contrib/Makefile、contrib/meson.build 删除 pg_stash_advice 入口。
原因是当前工作区没有该目录，Meson regenerate 会失败；这是构建修复，不属于 rows hint 语义。

contrib/Makefile、contrib/meson.build 接入 hint_adviser。
原因是 hint_adviser 是 rows hint 生成的唯一外置工具实现，JOB Python runner 只验证它。
