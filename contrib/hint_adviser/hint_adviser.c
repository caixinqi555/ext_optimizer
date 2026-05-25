/*-------------------------------------------------------------------------
 *
 * hint_adviser.c
 *    Frontend tool for generating optimizer hints.
 *
 * Copyright (c) 2026, PostgreSQL Global Development Group
 *
 * IDENTIFICATION
 *    contrib/hint_adviser/hint_adviser.c
 *
 *-------------------------------------------------------------------------
 */
/*
 * 模块分为:连接connection、JSON解析json、hint生成hint三部分, 流程在main->process_one_query函数中串联.
 *
 * 重要入口:
 * main()              解析参数、建立连接、逐条处理输入SQL
 * process_one_query() 单条SQL的主流程: EXPLAIN JSON -> PlanNode -> rows hint -> hinted SQL
 *
 * connection模块负责处理命令行参数、建立数据库连接、执行EXPLAIN ANALYZE并获取JSON结果
 * json模块负责将EXPLAIN JSON解析成PlanNode树
 * hint模块负责从PlanNode树生成rows hint列表
 * connection模块负责把hint列表拼回原SQL
 *
 *   argv
 *    |
 *    v
 * [connection] parse options
 *    |
 *    v
 * [connection] -- SQL --> server
 *    |                    |
 *    |<---- EXPLAIN JSON -+
 *    v
 * [json]  JSON -> PlanNode tree
 *    |
 *    v
 * [hint]  PlanNode tree -> rows(...) list
 *    |
 *    v
 * [connection] SQL + hints -> hinted SQL
 *    |
 *    v
 *  stdout
 */
#include "postgres_fe.h"

#include "common/logging.h"
#include "fe_utils/simple_list.h"
#include "libpq-fe.h"

#include "hint_adviser_connection.h"
#include "hint_adviser_hint.h"
#include "hint_adviser_json.h"

/*
 * Description: 处理单条 SQL 并输出带 hint 的 SQL
 * Inputs: conn - 数据库连接; sql - 原 SQL
 * Return: 0 表示成功,非 0 表示失败
 */
static int process_one_query(PGconn *conn, const char *sql)
{
    char *explain_json = NULL;
    int rc = hint_adviser_explain_analyze(conn, sql, &explain_json);
    if (rc != 0) {
        return rc;
    }

    PlanNode *plan = hint_adviser_parse_explain_plan(explain_json);
    pg_free(explain_json);

    SimpleStringList hints = {0};
    hint_adviser_generate_hints(plan, &hints, false);

    char *hinted_sql = hint_adviser_build_hinted_sql(sql, &hints);
    printf("%s", hinted_sql);
    pg_free(hinted_sql);
    simple_string_list_destroy(&hints);
    hint_adviser_free_explain_plan(plan);

    return 0;
}

/*
 * Description: 工具入口
 * Inputs: argc - 参数个数; argv - 参数数组
 * Return: 0 表示成功,非 0 表示失败
 */
int main(int argc, char **argv)
{
    pg_logging_init(argv[0]);

    HintAdviserOptions options = {0};
    hint_adviser_parse_options(argc, argv, &options);
    /* 没有 SQL 输入时直接退出 */
    if (options.query_count == 0) {
        return 1;
    }
    PGconn *conn = hint_adviser_connect_database(&options.connection);
    if (conn == NULL) {
        return 1;
    }

    for (int i = 0; i < options.query_count; i++) {
        char *sql = hint_adviser_read_query_input(&options.queries[i]);
        /* 多输入之间用空行分隔,避免 SQL 粘连 */
        if (i > 0) {
            putchar('\n');
        }

        int rc = process_one_query(conn, sql);
        pg_free(sql);
        if (rc != 0) {
            PQfinish(conn);
            return rc;
        }
    }

    PQfinish(conn);
    return 0;
}
