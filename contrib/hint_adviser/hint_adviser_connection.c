/*-------------------------------------------------------------------------
 *
 * hint_adviser_connection.c
 *    Database connection and SQL text helpers for hint_adviser.
 *
 * Copyright (c) 2026, PostgreSQL Global Development Group
 *
 * IDENTIFICATION
 *    contrib/hint_adviser/hint_adviser_connection.c
 *
 *-------------------------------------------------------------------------
 */
/*
 * connection模块负责所有数据库连接和SQL文本边界处理.
 *
 * 重要入口:
 * hint_adviser_parse_options()      解析命令行参数, 生成连接参数和SQL输入列表
 * hint_adviser_read_query_input()   从-c文本或-f文件读取一条SQL
 * hint_adviser_connect_database()   建立libpq连接并处理密码策略
 * hint_adviser_explain_analyze()    校验单条SELECT, 拼接并执行EXPLAIN ANALYZE, 返回JSON
 * hint_adviser_build_hinted_sql()   将hint注释放入SELECT和target list之间
 *
 * 读法:
 * 先看parse_options了解CLI, 再看explain_analyze了解SQL如何发往server,
 * 最后看build_hinted_sql了解hint如何回写原SQL.
 */
#include "postgres_fe.h"

#include <ctype.h>

#include "common/connect.h"
#include "common/logging.h"
#include "common/string.h"
#include "fe_utils/psqlscan.h"
#include "getopt_long.h"
#include "mb/pg_wchar.h"
#include "pg_getopt.h"
#include "pqexpbuffer.h"

#include "hint_adviser_connection.h"

/*
 * Description: 打印工具的使用方法
 * Inputs: progname - 程序名称
 */
static void usage(const char *progname)
{
    printf("%s generates rows hints from EXPLAIN ANALYZE JSON output.\n\n", progname);
    printf("Usage:\n");
    printf("  %s [connection options] [(-c SQL | -f FILE) ...]\n\n", progname);
    printf("Connection options:\n");
    printf("  -h, --host=HOST           database server host\n");
    printf("  -p, --port=PORT           database server port\n");
    printf("  -U, --username=USER       database user name\n");
    printf("  -d, --dbname=DBNAME       database name, URI, or keyword connection string\n");
    printf("  -W, --password            force password prompt\n");
    printf("  -w, --no-password         never prompt for password\n");
    printf("  -t, --connect-timeout=S   connection timeout in seconds\n");
    printf("\n");
    printf("Options:\n");
    printf("  -c, --command=SQL         execute one SELECT statement\n");
    printf("  -f, --file=SQLFILE        SQL file path\n");
    printf("  -V, --version             output version information, then exit\n");
    printf("  -?, --help                show this help, then exit\n");
    printf("\n");
    printf("Report bugs to <%s>.\n", PACKAGE_BUGREPORT);
    printf("%s home page: <%s>\n", PACKAGE_NAME, PACKAGE_URL);
}

/*
 * Description: 校验端口参数是否合法
 * Inputs: port - 端口字符串
 */
static void validate_port(const char *port)
{
    char *endptr = NULL;

    errno = 0;
    long portnum = strtol(port, &endptr, 10);
    if (errno != 0 || endptr == port || *endptr != '\0' ||
        portnum < 1 || portnum > 65535) {
        pg_fatal("invalid port number: %s", port);
    }
}

/*
 * Description: 追加一个 SQL 输入来源
 * Inputs: options - 工具选项; kind - 输入类型; value - SQL 文本或文件路径
 * Outputs: options - 追加后的工具选项
 */
static void append_query_input(HintAdviserOptions *options,
                   HintAdviserQueryKind kind,
                   const char *value)
{
    if (options->query_count >= options->query_capacity) {
        options->query_capacity =
            options->query_capacity == 0 ? 4 : options->query_capacity * 2;
        options->queries = pg_realloc_array(options->queries,
                                            HintAdviserQueryInput,
                                            options->query_capacity);
    }

    options->queries[options->query_count].kind = kind;
    options->queries[options->query_count].value = pg_strdup(value);
    options->query_count++;
}

/*
 * Description: 读取 SQL 文件内容
 * Inputs: path - SQL 文件路径
 * Return: SQL 文件内容
 */
static char * read_sql_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        pg_fatal("could not open file \"%s\": %m", path);
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        pg_fatal("could not seek in file \"%s\": %m", path);
    }

    long file_size = ftell(file);
    if (file_size < 0) {
        pg_fatal("could not determine size of file \"%s\": %m", path);
    }

    if (fseek(file, 0, SEEK_SET) != 0) {
        pg_fatal("could not seek in file \"%s\": %m", path);
    }

    char *sql = pg_malloc(file_size + 1);
    size_t bytes_read = fread(sql, 1, file_size, file);
    if (bytes_read != (size_t) file_size) {
        pg_fatal("could not read file \"%s\": %m", path);
    }
    sql[bytes_read] = '\0';

    if (fclose(file) != 0) {
        pg_fatal("could not close file \"%s\": %m", path);
    }

    if (bytes_read == 0) {
        pg_fatal("SQL file \"%s\" is empty", path);
    }

    return sql;
}

/*
 * Description: 解析命令行选项
 * Inputs: argc - 参数个数; argv - 参数数组
 * Outputs: options - 解析后的工具选项
 */
void hint_adviser_parse_options(int argc, char **argv, HintAdviserOptions *options)
{
    const char *progname = get_progname(argv[0]);

    options->connection.password_mode = HINT_ADVISER_PASSWORD_DEFAULT;
    options->connection.progname = progname;

    if (argc > 1) {
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-?") == 0) {
            usage(progname);
            exit(0);
        }
        if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0) {
            puts("hint_adviser (PostgreSQL) " PG_VERSION);
            exit(0);
        }
    }

    static struct option long_options[] = {
        {"host", required_argument, NULL, 'h'},
        {"dbname", required_argument, NULL, 'd'},
        {"username", required_argument, NULL, 'U'},
        {"command", required_argument, NULL, 'c'},
        {"file", required_argument, NULL, 'f'},
        {"port", required_argument, NULL, 'p'},
        {"password", no_argument, NULL, 'W'},
        {"no-password", no_argument, NULL, 'w'},
        {"connect-timeout", required_argument, NULL, 't'},
        {"version", no_argument, NULL, 'V'},
        {"help", no_argument, NULL, '?'},
        {NULL, 0, NULL, 0}
    };

    int optindex = 0;
    int c;
    while ((c = getopt_long(argc, argv, "h:p:U:d:Wwc:f:t:V", long_options, &optindex)) != -1) {
        switch (c) {
            case 'h':
                options->connection.host = pg_strdup(optarg);
                break;
            case 'd':
                options->connection.database = pg_strdup(optarg);
                break;
            case 'U':
                options->connection.user = pg_strdup(optarg);
                break;
            case 'c':
                append_query_input(options, HINT_ADVISER_QUERY_TEXT, optarg);
                break;
            case 'f':
                append_query_input(options, HINT_ADVISER_QUERY_FILE, optarg);
                break;
            case 'p':
                validate_port(optarg);
                options->connection.port = pg_strdup(optarg);
                break;
            case 'W':
                options->connection.password_mode = HINT_ADVISER_PASSWORD_PROMPT;
                break;
            case 'w':
                options->connection.password_mode = HINT_ADVISER_PASSWORD_NEVER;
                break;
            case 't':
                options->connection.connect_timeout = pg_strdup(optarg);
                break;
            case 'V':
                puts("hint_adviser (PostgreSQL) " PG_VERSION);
                exit(0);
            default:
                pg_log_error_hint("Try \"%s --help\" for more information.",
                                  progname);
                exit(1);
        }
    }

    if (options->connection.database == NULL) {
        pg_log_error("missing required option: -d DBNAME");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }
    if (optind < argc) {
        pg_log_error("too many command-line arguments");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }
}

/*
 * Description: 读取一个 SQL 输入
 * Inputs: input - SQL 输入来源
 * Return: SQL 文本
 */
char * hint_adviser_read_query_input(const HintAdviserQueryInput *input)
{
    if (input->kind == HINT_ADVISER_QUERY_TEXT) {
        return pg_strdup(input->value);
    }
    return read_sql_file(input->value);
}

/*
 * Description: 按给定密码尝试建立一次数据库连接
 * Inputs: options - 连接选项; password - 密码
 * Return: 数据库连接
 */
static PGconn * connect_once(const HintAdviserConnectionOptions *options, const char *password)
{
    const char *keywords[] = {
        "dbname",
        "host",
        "port",
        "user",
        "connect_timeout",
        "password",
        "fallback_application_name",
        NULL
    };
    const char *values[] = {
        options->database,
        options->host,
        options->port,
        options->user,
        options->connect_timeout,
        password,
        options->progname,
        NULL
    };

    return PQconnectdbParams(keywords, values, true);
}

/*
 * Description: 建立数据库连接并按需处理密码提示
 * Inputs: options - 连接选项
 * Return: 数据库连接
 */
PGconn * hint_adviser_connect_database(const HintAdviserConnectionOptions *options)
{
    char *password = NULL;
    if (options->password_mode == HINT_ADVISER_PASSWORD_PROMPT) {
        password = simple_prompt("Password: ", false);
    }

    PGconn *conn = connect_once(options, password);
    if (conn == NULL) {
        free(password);
        pg_log_error("connection to database failed: out of memory");
        return NULL;
    }

    if (PQstatus(conn) != CONNECTION_OK &&
        options->password_mode == HINT_ADVISER_PASSWORD_DEFAULT &&
        password == NULL &&
        PQconnectionNeedsPassword(conn)) {
        PQfinish(conn);
        password = simple_prompt("Password: ", false);
        conn = connect_once(options, password);
        if (conn == NULL) {
            free(password);
            pg_log_error("connection to database failed: out of memory");
            return NULL;
        }
    }

    free(password);

    if (PQstatus(conn) != CONNECTION_OK) {
        pg_log_error("%s", PQerrorMessage(conn));
        PQfinish(conn);
        return NULL;
    }

    return conn;
}

/*
 * Description: 设置安全 search_path
 * Inputs: conn - 数据库连接
 * Return: 0 表示成功,1 表示失败
 */
static int set_secure_search_path(PGconn *conn)
{
    PGresult *res = PQexec(conn, ALWAYS_SECURE_SEARCH_PATH_SQL);
    if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK) {
        pg_log_error("could not set secure search_path: %s",
                     PQerrorMessage(conn));
        PQclear(res);
        return 1;
    }
    PQclear(res);
    return 0;
}

/*
 * Description: 跳过 SQL 开头的空白和注释
 * Inputs: sql - SQL 文本
 * Return: 第一个有效字符位置
 */
static const char * skip_leading_space_and_comments(const char *sql)
{
    const char *cursor = sql;

    for (;;) {
        while (*cursor != '\0' && isspace((unsigned char) *cursor)) {
            cursor++;
        }

        if (cursor[0] == '-' && cursor[1] == '-') {
            cursor += 2;
            while (*cursor != '\0' && *cursor != '\n') {
                cursor++;
            }
            continue;
        }

        if (cursor[0] == '/' && cursor[1] == '*') {
            cursor += 2;
            while (*cursor != '\0' && !(cursor[0] == '*' && cursor[1] == '/')) {
                cursor++;
            }
            if (*cursor == '\0') {
                return cursor;
            }
            cursor += 2;
            continue;
        }

        return cursor;
    }
}

/*
 * Description: 判断 SQL 是否以 SELECT 开头
 * Inputs: sql - SQL 文本; select_end - SELECT 关键字结束位置
 * Outputs: select_end - SELECT 关键字结束位置
 * Return: true 表示以 SELECT 开头
 */
static bool is_select_start(const char *sql, const char **select_end)
{
    const char *pos = skip_leading_space_and_comments(sql);

    if (pg_strncasecmp(pos, "select", 6) != 0) {
        return false;
    }
    if (isalnum((unsigned char) pos[6]) || pos[6] == '_') {
        return false;
    }

    if (select_end != NULL) {
        *select_end = pos + 6;
    }
    return true;
}

/*
 * Description: 判断扫描片段里是否还有有效 SQL
 * Inputs: sql - SQL 片段
 * Return: true 表示片段包含非注释内容
 */
static bool scan_buffer_has_sql(const char *sql)
{
    return *skip_leading_space_and_comments(sql) != '\0';
}

/*
 * Description: 判断 SQL 是否只有一条语句
 * Inputs: sql - SQL 文本
 * Return: true 表示没有第二条语句
 */
static bool is_single_statement(const char *sql)
{
    PsqlScanState scan_state = psql_scan_create(NULL);
    PQExpBufferData scan_buf;
    bool single_statement = true;
    bool statement_ended = false;

    initPQExpBuffer(&scan_buf);
    psql_scan_setup(scan_state, sql, strlen(sql), PG_UTF8, true);

    for (;;) {
        promptStatus_t prompt;
        PsqlScanResult result;

        resetPQExpBuffer(&scan_buf);
        result = psql_scan(scan_state, &scan_buf, &prompt);
        if (PQExpBufferDataBroken(scan_buf)) {
            pg_fatal("out of memory");
        }

        /* 已遇到第一条语句结尾后,后续只能是空白或注释 */
        if (statement_ended && scan_buffer_has_sql(scan_buf.data)) {
            single_statement = false;
            break;
        }

        /* slash command 不属于本工具支持的单条 SQL */
        if (result == PSCAN_BACKSLASH) {
            single_statement = false;
            break;
        }

        if (result == PSCAN_SEMICOLON) {
            statement_ended = true;
        } else if (result == PSCAN_EOL || result == PSCAN_INCOMPLETE) {
            break;
        }
    }

    psql_scan_finish(scan_state);
    psql_scan_destroy(scan_state);
    termPQExpBuffer(&scan_buf);
    return single_statement;
}

/*
 * Description: 校验 SQL 是否是单条 SELECT
 * Inputs: sql - SQL 文本
 */
static void validate_select_sql(const char *sql)
{
    if (sql == NULL || sql[0] == '\0') {
        pg_fatal("SQL text is required");
    }

    if (!is_select_start(sql, NULL)) {
        pg_fatal("only SELECT statements are supported");
    }
    if (!is_single_statement(sql)) {
        pg_fatal("only a single SELECT statement is supported");
    }
}

/*
 * Description: 追加 hint 注释
 * Inputs: output - 输出缓冲区; hints - hint 列表
 * Outputs: output - 追加 hint 后的输出缓冲区
 */
static void append_hint_comment(PQExpBufferData *output, const SimpleStringList *hints)
{
    bool first_hint = true;

    appendPQExpBufferStr(output, "/*+ ");
    for (SimpleStringListCell *cell = hints->head;
         cell != NULL;
         cell = cell->next) {
        if (!first_hint) {
            appendPQExpBufferChar(output, ' ');
        }
        appendPQExpBufferStr(output, cell->val);
        first_hint = false;
    }
    appendPQExpBufferStr(output, " */");
}

/*
 * Description: 将 hint 插入原 SQL
 * Inputs: sql - 原 SQL; hints - hint 列表
 * Return: 带 hint 的 SQL
 */
char * hint_adviser_build_hinted_sql(const char *sql, const SimpleStringList *hints)
{
    PQExpBufferData output;
    const char *select_end = NULL;

    initPQExpBuffer(&output);
    /* 无 hint 时保持原 SQL 输出 */
    if (hints == NULL || hints->head == NULL) {
        appendPQExpBufferStr(&output, sql);
    } else if (!is_select_start(sql, &select_end)) {
        /* 理论上前面已校验 SELECT,这里保留兜底拼接 */
        append_hint_comment(&output, hints);
        appendPQExpBufferChar(&output, '\n');
        appendPQExpBufferStr(&output, sql);
    } else {
        /* hint 固定插入 SELECT 与 target list 之间 */
        appendBinaryPQExpBuffer(&output, sql, select_end - sql);
        appendPQExpBufferChar(&output, '\n');
        append_hint_comment(&output, hints);
        appendPQExpBufferChar(&output, '\n');

        while (*select_end != '\0' && isspace((unsigned char) *select_end)) {
            select_end++;
        }
        appendPQExpBufferStr(&output, select_end);
    }

    if (output.len == 0 || output.data[output.len - 1] != '\n') {
        appendPQExpBufferChar(&output, '\n');
    }
    if (PQExpBufferDataBroken(output)) {
        pg_fatal("out of memory");
    }

    return output.data;
}


/*
 * Description: 执行 EXPLAIN ANALYZE 并返回 JSON
 * Inputs: conn - 数据库连接; sql - 待分析 SQL
 * Outputs: explain_json - EXPLAIN JSON 字符串
 * Return: 0 表示成功,1 表示失败
 */
int hint_adviser_explain_analyze(PGconn *conn, const char *sql, char **explain_json)
{
    *explain_json = NULL;
    validate_select_sql(sql);

    PQExpBufferData explain_sql;
    initPQExpBuffer(&explain_sql);
    appendPQExpBufferStr(&explain_sql, "EXPLAIN (ANALYZE, FORMAT JSON) ");
    appendPQExpBufferStr(&explain_sql, sql);

    if (PQExpBufferDataBroken(explain_sql)) {
        pg_fatal("out of memory");
    }

    PGresult *res = PQexec(conn, explain_sql.data);
    termPQExpBuffer(&explain_sql);
    if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK ||
        PQntuples(res) != 1 || PQnfields(res) != 1) {
        pg_log_error("EXPLAIN ANALYZE failed: msg %s Status %d ntuples %d nfields %d",
                     PQerrorMessage(conn),
                     res == NULL ? -1 : PQresultStatus(res),
                     res == NULL ? -1 : PQntuples(res),
                     res == NULL ? -1 : PQnfields(res));
        if (res != NULL) {
            PQclear(res);
        }
        return 1;
    }

    *explain_json = pg_strdup(PQgetvalue(res, 0, 0));
    PQclear(res);
    return 0;
}
