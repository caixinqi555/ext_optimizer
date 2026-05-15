/*-------------------------------------------------------------------------
 *
 * rows_hint.c
 *    Frontend tool skeleton for generating rows hints.
 *
 * Copyright (c) 2026, PostgreSQL Global Development Group
 *
 * IDENTIFICATION
 *    contrib/rows_hint/rows_hint.c
 *
 *-------------------------------------------------------------------------
 */
#include "postgres_fe.h"

#include "common/connect.h"
#include "common/logging.h"
#include "getopt_long.h"
#include "libpq-fe.h"
#include "pg_getopt.h"

typedef struct RowsHintOptions
{
    char *database;
    char *port;
    const char *progname;
} RowsHintOptions;

static void usage(const char *progname)
{
    printf("%s sends SQL to a server and prints the result.\n\n", progname);
    printf("Usage:\n");
    printf("  %s -d DBNAME -p PORT\n\n", progname);
    printf("Options:\n");
    printf("  -d, --dbname=DBNAME       database name\n");
    printf("  -p, --port=PORT           database server port\n");
    printf("  -V, --version             output version information, then exit\n");
    printf("  -?, --help                show this help, then exit\n");
    printf("\n");
    printf("Report bugs to <%s>.\n", PACKAGE_BUGREPORT);
    printf("%s home page: <%s>\n", PACKAGE_NAME, PACKAGE_URL);
}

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

static int run_smoke_sql(const RowsHintOptions *options)
{
    const char *keywords[] = {
        "port",
        "dbname",
        "fallback_application_name",
        NULL
    };
    const char *values[] = {
        options->port,
        options->database,
        options->progname,
        NULL
    };

    PGconn *conn = PQconnectdbParams(keywords, values, true);
    if (conn == NULL) {
        pg_log_error("connection to database \"%s\" failed",
                     options->database);
        return 1;
    }

    if (PQstatus(conn) != CONNECTION_OK) {
        pg_log_error("%s", PQerrorMessage(conn));
        PQfinish(conn);
        return 1;
    }

    PGresult *res = PQexec(conn, ALWAYS_SECURE_SEARCH_PATH_SQL);
    if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK) {
        pg_log_error("could not set secure search_path: %s",
                     PQerrorMessage(conn));
        PQclear(res);
        PQfinish(conn);
        return 1;
    }
    PQclear(res);

    res = PQexec(conn, "select version()");
    if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK ||
        PQntuples(res) != 1 || PQnfields(res) != 1) {
        pg_log_error("smoke SQL failed: %s", PQerrorMessage(conn));
        PQclear(res);
        PQfinish(conn);
        return 1;
    }

    printf("%s\n", PQgetvalue(res, 0, 0));

    PQclear(res);
    PQfinish(conn);
    return 0;
}

int main(int argc, char **argv)
{
    pg_logging_init(argv[0]);
    const char *progname = get_progname(argv[0]);

    RowsHintOptions options = {
        .database = NULL,
        .port = NULL,
        .progname = progname
    };

    if (argc > 1) {
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-?") == 0) {
            usage(progname);
            exit(0);
        }
        if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0) {
            puts("rows_hint (PostgreSQL) " PG_VERSION);
            exit(0);
        }
    }

    static struct option long_options[] = {
        {"dbname", required_argument, NULL, 'd'},
        {"port", required_argument, NULL, 'p'},
        {"version", no_argument, NULL, 'V'},
        {"help", no_argument, NULL, '?'},
        {NULL, 0, NULL, 0}
    };
    int optindex = 0;
    int c;
    while ((c = getopt_long(argc, argv, "d:p:V", long_options, &optindex)) != -1) {
        switch (c) {
            case 'd':
                options.database = pg_strdup(optarg);
                break;
            case 'p':
                validate_port(optarg);
                options.port = pg_strdup(optarg);
                break;
            case 'V':
                puts("rows_hint (PostgreSQL) " PG_VERSION);
                exit(0);
            default:
                pg_log_error_hint("Try \"%s --help\" for more information.",
                                  progname);
                exit(1);
        }
    }

    if (options.database == NULL) {
        pg_log_error("missing required option: -d DBNAME");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }
    if (options.port == NULL) {
        pg_log_error("missing required option: -p PORT");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }
    if (optind < argc) {
        pg_log_error("too many command-line arguments");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }

    return run_smoke_sql(&options);
}
