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

#include <ctype.h>

#include "common/jsonapi.h"
#include "common/logging.h"
#include "common/string.h"
#include "fe_utils/simple_list.h"
#include "getopt_long.h"
#include "libpq-fe.h"
#include "mb/pg_wchar.h"
#include "pg_getopt.h"
#include "pqexpbuffer.h"
#include "rows_hint_connection.h"

typedef enum RowsHintQueryKind
{
	ROWS_HINT_QUERY_TEXT = 0,
	ROWS_HINT_QUERY_FILE
} RowsHintQueryKind;

typedef struct RowsHintQueryInput
{
	RowsHintQueryKind kind;
	char *value;
} RowsHintQueryInput;

typedef struct RowsHintOptions
{
	RowsHintConnectionOptions connection;
	RowsHintQueryInput *queries;
	int query_count;
	int query_capacity;
} RowsHintOptions;

typedef struct PlanNode
{
    char *node_type;
    char *relation_name;
    char *alias;
    double actual_rows;
    bool has_actual_rows;
    SimplePtrList children;
    SimpleStringList targets;
    struct PlanNode *parent;
} PlanNode;

typedef struct JsonStackItem
{
    bool is_array;
    bool is_plans_array;
    PlanNode *plan;
} JsonStackItem;

typedef struct ExplainJsonParseState
{
    PlanNode *root;
    PlanNode *current_plan;
    char *current_field;
    JsonStackItem *stack;
    int stack_count;
    int stack_capacity;
} ExplainJsonParseState;

static JsonParseErrorType explain_json_object_start(void *state);
static JsonParseErrorType explain_json_object_end(void *state);
static JsonParseErrorType explain_json_array_start(void *state);
static JsonParseErrorType explain_json_array_end(void *state);
static JsonParseErrorType explain_json_object_field_start(void *state,
                                                          char *fname,
                                                          bool isnull);
static JsonParseErrorType explain_json_scalar(void *state, char *token,
                                              JsonTokenType tokentype);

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
	printf("      --connect-timeout=S   connection timeout in seconds\n");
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

static PlanNode *create_plan_node(PlanNode *parent)
{
    PlanNode *node = pg_malloc0(sizeof(PlanNode));
    node->actual_rows = 0;
    node->parent = parent;

    if (parent != NULL) {
        simple_ptr_list_append(&parent->children, node);
    }

    return node;
}

static void push_json_stack(ExplainJsonParseState *state,
                            bool is_array,
                            bool is_plans_array,
                            PlanNode *plan)
{
    if (state->stack_count >= state->stack_capacity) {
        state->stack_capacity =
            state->stack_capacity == 0 ? 16 : state->stack_capacity * 2;
        state->stack = pg_realloc_array(state->stack,
                                        JsonStackItem,
                                        state->stack_capacity);
    }

    state->stack[state->stack_count].is_array = is_array;
    state->stack[state->stack_count].is_plans_array = is_plans_array;
    state->stack[state->stack_count].plan = plan;
    state->stack_count++;
}

static JsonStackItem pop_json_stack(ExplainJsonParseState *state)
{
    JsonStackItem empty = {0};

    if (state->stack_count <= 0) {
        return empty;
    }

    state->stack_count--;
    return state->stack[state->stack_count];
}

static bool current_field_is(ExplainJsonParseState *state, const char *field)
{
    return state->current_field != NULL &&
           strcmp(state->current_field, field) == 0;
}

static bool inside_plans_array(ExplainJsonParseState *state)
{
    if (state->stack_count <= 0) {
        return false;
    }

    JsonStackItem *item = &state->stack[state->stack_count - 1];
    return item->is_array && item->is_plans_array;
}

static JsonParseErrorType explain_json_object_start(void *state)
{
    ExplainJsonParseState *parse = state;
    PlanNode *plan = NULL;

    if (current_field_is(parse, "Plan")) {
        plan = create_plan_node(NULL);
        if (parse->root == NULL) {
            parse->root = plan;
        }
    } else if (inside_plans_array(parse)) {
        plan = create_plan_node(parse->current_plan);
    }

    push_json_stack(parse, false, false, plan);
    if (plan != NULL) {
        parse->current_plan = plan;
    }

    return JSON_SUCCESS;
}

static JsonParseErrorType explain_json_object_end(void *state)
{
    ExplainJsonParseState *parse = state;
    JsonStackItem item = pop_json_stack(parse);

    if (item.plan != NULL) {
        parse->current_plan = item.plan->parent;
    }

    return JSON_SUCCESS;
}

static JsonParseErrorType explain_json_array_start(void *state)
{
    ExplainJsonParseState *parse = state;
    bool is_plans_array = current_field_is(parse, "Plans") &&
                          parse->current_plan != NULL;

    push_json_stack(parse, true, is_plans_array, NULL);
    return JSON_SUCCESS;
}

static JsonParseErrorType explain_json_array_end(void *state)
{
    ExplainJsonParseState *parse = state;

    (void) pop_json_stack(parse);
    return JSON_SUCCESS;
}

static JsonParseErrorType explain_json_object_field_start(void *state,
                                                          char *fname,
                                                          bool isnull)
{
    ExplainJsonParseState *parse = state;

    (void) isnull;

    if (parse->current_field != NULL) {
        pg_free(parse->current_field);
    }
    parse->current_field = pg_strdup(fname);

    return JSON_SUCCESS;
}

static JsonParseErrorType explain_json_scalar(void *state, char *token,
                                              JsonTokenType tokentype)
{
    ExplainJsonParseState *parse = state;
    PlanNode *plan = parse->current_plan;

    if (plan == NULL || parse->current_field == NULL || token == NULL) {
        return JSON_SUCCESS;
    }

    if (tokentype == JSON_TOKEN_STRING) {
        if (current_field_is(parse, "Node Type")) {
            plan->node_type = pg_strdup(token);
        } else if (current_field_is(parse, "Relation Name")) {
            plan->relation_name = pg_strdup(token);
        } else if (current_field_is(parse, "Alias")) {
            plan->alias = pg_strdup(token);
        }
    } else if (tokentype == JSON_TOKEN_NUMBER &&
               current_field_is(parse, "Actual Rows")) {
        char *endptr = NULL;

        errno = 0;
        double actual_rows = strtod(token, &endptr);
        if (errno == 0 && endptr != token && *endptr == '\0') {
            plan->actual_rows = actual_rows;
            plan->has_actual_rows = true;
        }
    }

    return JSON_SUCCESS;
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

static void append_query_input(RowsHintOptions *options,
							   RowsHintQueryKind kind,
							   const char *value)
{
	RowsHintQueryInput *queries;

	if (options->query_count >= options->query_capacity) {
		options->query_capacity =
			options->query_capacity == 0 ? 4 : options->query_capacity * 2;
		queries = pg_realloc_array(options->queries,
								   RowsHintQueryInput,
								   options->query_capacity);
		options->queries = queries;
	}

	options->queries[options->query_count].kind = kind;
	options->queries[options->query_count].value = pg_strdup(value);
	options->query_count++;
}

static char *read_sql_file(const char *path)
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

static const char *skip_leading_space_and_comments(const char *sql)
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

static void validate_select_sql(const char *sql)
{
	const char *cursor;
	static const char keyword[] = "select";
	int i;

	if (sql == NULL || sql[0] == '\0') {
		pg_fatal("SQL text is required");
	}

	cursor = skip_leading_space_and_comments(sql);
	if (*cursor == '\0') {
		pg_fatal("SQL text is empty after leading comments");
	}

	for (i = 0; keyword[i] != '\0'; i++) {
		if (tolower((unsigned char) cursor[i]) != keyword[i]) {
			pg_fatal("only SELECT statements are supported");
		}
	}

	if (isalnum((unsigned char) cursor[i]) || cursor[i] == '_') {
		pg_fatal("only SELECT statements are supported");
	}
}

static bool is_simple_join_node(const PlanNode *node)
{
    if (node->node_type == NULL) {
        return false;
    }

    return strcmp(node->node_type, "Nested Loop") == 0 ||
           strcmp(node->node_type, "Hash Join") == 0 ||
           strcmp(node->node_type, "Merge Join") == 0;
}

static const char *scan_target_name(const PlanNode *node)
{
    if (node->alias != NULL) {
        return node->alias;
    }
    return node->relation_name;
}

static bool plan_has_target(const PlanNode *node, const char *target)
{
    for (SimpleStringListCell *cell = node->targets.head;
         cell != NULL;
         cell = cell->next) {
        if (strcmp(cell->val, target) == 0) {
            return true;
        }
    }

    return false;
}

static void plan_add_target(PlanNode *node, const char *target)
{
    if (target == NULL || plan_has_target(node, target)) {
        return;
    }

    simple_string_list_append(&node->targets, target);
}

static int plan_target_count(const PlanNode *node)
{
    int count = 0;

    for (SimpleStringListCell *cell = node->targets.head;
         cell != NULL;
         cell = cell->next) {
        count++;
    }

    return count;
}

static void append_rows_hint(PQExpBufferData *hints, PlanNode *node)
{
    if (!node->has_actual_rows || plan_target_count(node) <= 0) {
        return;
    }

    if (hints->len > 0) {
        appendPQExpBufferChar(hints, ' ');
    }

    appendPQExpBufferStr(hints, "Rows(");
    bool first_target = true;
    for (SimpleStringListCell *cell = node->targets.head;
         cell != NULL;
         cell = cell->next) {
        if (!first_target) {
            appendPQExpBufferChar(hints, ' ');
        }
        appendPQExpBufferStr(hints, cell->val);
        first_target = false;
    }
    appendPQExpBuffer(hints, " %.0f)", node->actual_rows);
}

static void generate_hints_from_plan(PlanNode *node, PQExpBufferData *hints)
{
    for (SimplePtrListCell *child_cell = node->children.head;
         child_cell != NULL;
         child_cell = child_cell->next) {
        PlanNode *child = child_cell->ptr;

        generate_hints_from_plan(child, hints);
        for (SimpleStringListCell *target_cell = child->targets.head;
             target_cell != NULL;
             target_cell = target_cell->next) {
            plan_add_target(node, target_cell->val);
        }
    }

    const char *scan_target = scan_target_name(node);
    if (scan_target != NULL) {
        plan_add_target(node, scan_target);
        append_rows_hint(hints, node);
        return;
    }

    if (is_simple_join_node(node) && plan_target_count(node) >= 2) {
        append_rows_hint(hints, node);
    }
}

static PlanNode *parse_explain_plan(const char *json)
{
    JsonLexContext *lex = makeJsonLexContextCstringLen(NULL,
                                                       json,
                                                       strlen(json),
                                                       PG_UTF8,
                                                       true);
    ExplainJsonParseState parse = {0};
    JsonSemAction sem = {0};

    setJsonLexContextOwnsTokens(lex, true);

    sem.semstate = &parse;
    sem.object_start = explain_json_object_start;
    sem.object_end = explain_json_object_end;
    sem.array_start = explain_json_array_start;
    sem.array_end = explain_json_array_end;
    sem.object_field_start = explain_json_object_field_start;
    sem.scalar = explain_json_scalar;

    JsonParseErrorType err = pg_parse_json(lex, &sem);
    if (err != JSON_SUCCESS) {
        pg_fatal("could not parse EXPLAIN JSON: %s",
                 json_errdetail(err, lex));
    }

    freeJsonLexContext(lex);
    if (parse.current_field != NULL) {
        pg_free(parse.current_field);
    }
    if (parse.stack != NULL) {
        pg_free(parse.stack);
    }

    return parse.root;
}

static char *build_hinted_sql(const char *sql, const char *explain_json)
{
    PlanNode *root = parse_explain_plan(explain_json);
    PQExpBufferData hints;
    PQExpBufferData output;

    initPQExpBuffer(&hints);
    if (root != NULL) {
        generate_hints_from_plan(root, &hints);
    }

    initPQExpBuffer(&output);
    if (hints.len > 0) {
        appendPQExpBuffer(&output, "/*+ %s */\n", hints.data);
    }
    appendPQExpBufferStr(&output, sql);
    if (output.len == 0 || output.data[output.len - 1] != '\n') {
        appendPQExpBufferChar(&output, '\n');
    }

    if (PQExpBufferDataBroken(hints) || PQExpBufferDataBroken(output)) {
        pg_fatal("out of memory");
    }

    termPQExpBuffer(&hints);
    return output.data;
}

static int run_query_inputs(const RowsHintOptions *options)
{
	PGconn *conn = rows_hint_connect_database(&options->connection);
	int i;

	if (conn == NULL) {
		return 1;
	}

	for (i = 0; i < options->query_count; i++) {
		RowsHintQueryInput *input = &options->queries[i];
		char *sql;
		char *explain_json;
		char *hinted_sql;
		int rc;

		if (input->kind == ROWS_HINT_QUERY_TEXT) {
			sql = pg_strdup(input->value);
		} else {
			sql = read_sql_file(input->value);
		}

		validate_select_sql(sql);
		rc = rows_hint_explain_analyze(conn, sql, &explain_json);
		if (rc != 0) {
			pg_free(sql);
			PQfinish(conn);
			return rc;
		}

		hinted_sql = build_hinted_sql(sql, explain_json);
		pg_free(explain_json);
		pg_free(sql);

		if (i > 0) {
			putchar('\n');
		}
		printf("%s", hinted_sql);
		pg_free(hinted_sql);
	}

	PQfinish(conn);
	return 0;
}

int main(int argc, char **argv)
{
    pg_logging_init(argv[0]);
    const char *progname = get_progname(argv[0]);

    RowsHintOptions options = {
		.connection = {
			.host = NULL,
			.database = NULL,
			.port = NULL,
			.user = NULL,
			.connect_timeout = NULL,
			.password_mode = ROWS_HINT_PASSWORD_DEFAULT,
			.progname = progname
		}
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
		{"host", required_argument, NULL, 'h'},
        {"dbname", required_argument, NULL, 'd'},
		{"username", required_argument, NULL, 'U'},
		{"command", required_argument, NULL, 'c'},
        {"file", required_argument, NULL, 'f'},
        {"port", required_argument, NULL, 'p'},
		{"password", no_argument, NULL, 'W'},
		{"no-password", no_argument, NULL, 'w'},
		{"connect-timeout", required_argument, NULL, 1000},
        {"version", no_argument, NULL, 'V'},
        {"help", no_argument, NULL, '?'},
        {NULL, 0, NULL, 0}
    };
    int optindex = 0;
    int c;
	while ((c = getopt_long(argc, argv, "h:p:U:d:Wwc:f:V", long_options, &optindex)) != -1) {
        switch (c) {
			case 'h':
				options.connection.host = pg_strdup(optarg);
				break;
			case 'd':
				options.connection.database = pg_strdup(optarg);
				break;
			case 'U':
				options.connection.user = pg_strdup(optarg);
				break;
			case 'c':
				append_query_input(&options, ROWS_HINT_QUERY_TEXT, optarg);
				break;
            case 'f':
				append_query_input(&options, ROWS_HINT_QUERY_FILE, optarg);
                break;
			case 'p':
				validate_port(optarg);
				options.connection.port = pg_strdup(optarg);
				break;
			case 'W':
				options.connection.password_mode = ROWS_HINT_PASSWORD_PROMPT;
				break;
			case 'w':
				options.connection.password_mode = ROWS_HINT_PASSWORD_NEVER;
				break;
			case 1000:
				options.connection.connect_timeout = pg_strdup(optarg);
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

	if (options.connection.database == NULL) {
        pg_log_error("missing required option: -d DBNAME");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }
    if (optind < argc) {
        pg_log_error("too many command-line arguments");
        pg_log_error_hint("Try \"%s --help\" for more information.", progname);
        exit(1);
    }

	if (options.query_count > 0) {
		return run_query_inputs(&options);
    }
	return rows_hint_run_smoke_sql(&options.connection);
}
