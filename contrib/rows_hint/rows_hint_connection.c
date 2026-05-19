/*-------------------------------------------------------------------------
 *
 * rows_hint_connection.c
 *    Database connection helpers for rows_hint.
 *
 * Copyright (c) 2026, PostgreSQL Global Development Group
 *
 * IDENTIFICATION
 *    contrib/rows_hint/rows_hint_connection.c
 *
 *-------------------------------------------------------------------------
 */
#include "postgres_fe.h"

#include "common/connect.h"
#include "common/logging.h"
#include "common/string.h"
#include "pqexpbuffer.h"
#include "rows_hint_connection.h"

static PGconn *
connect_once(const RowsHintConnectionOptions *options, const char *password)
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

PGconn *
rows_hint_connect_database(const RowsHintConnectionOptions *options)
{
	PGconn	   *conn;
	char	   *password = NULL;

	if (options->password_mode == ROWS_HINT_PASSWORD_PROMPT)
		password = simple_prompt("Password: ", false);

	conn = connect_once(options, password);
	if (conn == NULL)
	{
		free(password);
		pg_log_error("connection to database failed: out of memory");
		return NULL;
	}

	if (PQstatus(conn) != CONNECTION_OK &&
		options->password_mode == ROWS_HINT_PASSWORD_DEFAULT &&
		password == NULL &&
		PQconnectionNeedsPassword(conn))
	{
		PQfinish(conn);
		password = simple_prompt("Password: ", false);
		conn = connect_once(options, password);
		if (conn == NULL)
		{
			free(password);
			pg_log_error("connection to database failed: out of memory");
			return NULL;
		}
	}

	free(password);

	if (PQstatus(conn) != CONNECTION_OK)
	{
		pg_log_error("%s", PQerrorMessage(conn));
		PQfinish(conn);
		return NULL;
	}

	return conn;
}

static int
set_secure_search_path(PGconn *conn)
{
	PGresult   *res;

	res = PQexec(conn, ALWAYS_SECURE_SEARCH_PATH_SQL);
	if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		pg_log_error("could not set secure search_path: %s",
					 PQerrorMessage(conn));
		PQclear(res);
		return 1;
	}
	PQclear(res);
	return 0;
}

int
rows_hint_run_smoke_sql(const RowsHintConnectionOptions *options)
{
	PGconn	   *conn;
	PGresult   *res;

	conn = rows_hint_connect_database(options);
	if (conn == NULL)
		return 1;

	if (set_secure_search_path(conn) != 0)
	{
		PQfinish(conn);
		return 1;
	}

	res = PQexec(conn, "select version()");
	if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK ||
		PQntuples(res) != 1 || PQnfields(res) != 1)
	{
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

int
rows_hint_explain_analyze(PGconn *conn, const char *sql, char **explain_json)
{
	PQExpBufferData explain_sql;
	PGresult   *res;

	*explain_json = NULL;

	initPQExpBuffer(&explain_sql);
	appendPQExpBufferStr(&explain_sql, "EXPLAIN (ANALYZE, FORMAT JSON) ");
	appendPQExpBufferStr(&explain_sql, sql);

	if (PQExpBufferDataBroken(explain_sql))
		pg_fatal("out of memory");

	res = PQexec(conn, explain_sql.data);
	termPQExpBuffer(&explain_sql);
	if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK ||
		PQntuples(res) != 1 || PQnfields(res) != 1)
	{
		pg_log_error("EXPLAIN ANALYZE failed: msg %s Status %d ntuples %d nfields %d",
					 PQerrorMessage(conn),
					 res == NULL ? -1 : PQresultStatus(res),
					 res == NULL ? -1 : PQntuples(res),
					 res == NULL ? -1 : PQnfields(res));
		if (res != NULL)
			PQclear(res);
		return 1;
	}

	*explain_json = pg_strdup(PQgetvalue(res, 0, 0));
	PQclear(res);
	return 0;
}
