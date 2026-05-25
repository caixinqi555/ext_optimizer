/*-------------------------------------------------------------------------
 *
 * hint_adviser_connection.h
 *    Database connection helpers for hint_adviser.
 *
 * Copyright (c) 2026, PostgreSQL Global Development Group
 *
 * IDENTIFICATION
 *    contrib/hint_adviser/hint_adviser_connection.h
 *
 *-------------------------------------------------------------------------
 */
/*
 * connection模块对外接口.
 *
 * 重要结构:
 * HintAdviserOptions            命令行解析后的完整工具选项
 * HintAdviserConnectionOptions  libpq连接参数
 * HintAdviserQueryInput         一条SQL输入来源
 *
 * 重要入口:
 * hint_adviser_parse_options()
 * hint_adviser_read_query_input()
 * hint_adviser_connect_database()
 * hint_adviser_explain_analyze()
 * hint_adviser_build_hinted_sql()
 */
#ifndef HINT_ADVISER_CONNECTION_H
#define HINT_ADVISER_CONNECTION_H

#include "fe_utils/simple_list.h"
#include "libpq-fe.h"

typedef enum HintAdviserPasswordMode
{
    HINT_ADVISER_PASSWORD_DEFAULT = 0,
    HINT_ADVISER_PASSWORD_PROMPT,
    HINT_ADVISER_PASSWORD_NEVER
} HintAdviserPasswordMode;

typedef struct HintAdviserConnectionOptions
{
    char *host;
    char *database;
    char *port;
    char *user;
    char *connect_timeout;
    HintAdviserPasswordMode password_mode;
    const char *progname;
} HintAdviserConnectionOptions;

typedef enum HintAdviserQueryKind
{
    HINT_ADVISER_QUERY_TEXT = 0,
    HINT_ADVISER_QUERY_FILE
} HintAdviserQueryKind;

typedef struct HintAdviserQueryInput
{
    HintAdviserQueryKind kind;
    char *value;
} HintAdviserQueryInput;

typedef struct HintAdviserOptions
{
    HintAdviserConnectionOptions connection;
    HintAdviserQueryInput *queries;
    int query_count;
    int query_capacity;
} HintAdviserOptions;

extern void hint_adviser_parse_options(int argc,
                                       char **argv,
                                       HintAdviserOptions *options);
extern char *hint_adviser_read_query_input(const HintAdviserQueryInput *input);
extern PGconn *hint_adviser_connect_database(const HintAdviserConnectionOptions *options);
extern int hint_adviser_explain_analyze(PGconn *conn,
                                         const char *sql,
                                         char **explain_json);
extern char *hint_adviser_build_hinted_sql(const char *sql,
                                           const SimpleStringList *hints);

#endif                          /* HINT_ADVISER_CONNECTION_H */
