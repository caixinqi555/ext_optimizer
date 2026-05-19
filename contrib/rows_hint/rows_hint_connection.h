/*-------------------------------------------------------------------------
 *
 * rows_hint_connection.h
 *    Database connection helpers for rows_hint.
 *
 * Copyright (c) 2026, PostgreSQL Global Development Group
 *
 * IDENTIFICATION
 *    contrib/rows_hint/rows_hint_connection.h
 *
 *-------------------------------------------------------------------------
 */
#ifndef ROWS_HINT_CONNECTION_H
#define ROWS_HINT_CONNECTION_H

#include "libpq-fe.h"

typedef enum RowsHintPasswordMode
{
	ROWS_HINT_PASSWORD_DEFAULT = 0,
	ROWS_HINT_PASSWORD_PROMPT,
	ROWS_HINT_PASSWORD_NEVER
} RowsHintPasswordMode;

typedef struct RowsHintConnectionOptions
{
	char *host;
	char *database;
	char *port;
	char *user;
	char *connect_timeout;
	RowsHintPasswordMode password_mode;
	const char *progname;
} RowsHintConnectionOptions;

extern PGconn *rows_hint_connect_database(const RowsHintConnectionOptions *options);
extern int	rows_hint_run_smoke_sql(const RowsHintConnectionOptions *options);
extern int	rows_hint_explain_analyze(PGconn *conn, const char *sql,
									  char **explain_json);

#endif							/* ROWS_HINT_CONNECTION_H */
