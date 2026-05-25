%{
#include "postgres.h"

#include "nodes/makefuncs.h"
#include "parser/parse_hint.h"

extern void hint_yyerror(void *yyscanner, const char *msg);

static double convert_to_numeric(Node *value);

#define YYMALLOC palloc
#define YYFREE pfree
%}

%code requires {
#include "nodes/nodes.h"
#include "nodes/pg_list.h"
}

%code provides {
extern int hint_yylex(YYSTYPE *yylval_param, void *yyscanner);
}

%pure-parser
%expect 0
%name-prefix="hint_yy"

%parse-param {void *yyscanner}
%lex-param   {void *yyscanner}

%union
{
    int ival;
    char *str;
    List *list;
    Node *node;
}

%type <list> hint_list ident_list
%type <node> hint_item row_hint expr_const
%token <str> IDENT FCONST
%token <ival> ICONST
%token Rows_P

%%

hint_list:
            hint_item hint_list
                {
                    $$ = lcons($1, $2);
                    hint_yyget_extra(yyscanner)->hint_list = $$;
                }
            | /*EMPTY*/
                {
                    $$ = NIL;
                }
        ;

hint_item:
            row_hint
                {
                    $$ = $1;
                }
        ;

row_hint:
            Rows_P '(' ident_list '#' expr_const ')'
                {
                    RowsHint *rowHint = makeNode(RowsHint);
                    rowHint->relnames = $3;
                    rowHint->hint_keyword = HINT_KEYWORD_ROWS;
                    rowHint->state = HINT_STATE_NOTUSED;
                    rowHint->value_type = RVT_ABSOLUTE;
                    rowHint->rows = convert_to_numeric($5);
                    if (IsA($5, Float))
                        rowHint->rows_str = strVal($5);
                    $$ = (Node *) rowHint;
                }
            | Rows_P '(' ident_list '+' expr_const ')'
                {
                    RowsHint *rowHint = makeNode(RowsHint);
                    rowHint->relnames = $3;
                    rowHint->hint_keyword = HINT_KEYWORD_ROWS;
                    rowHint->state = HINT_STATE_NOTUSED;
                    rowHint->value_type = RVT_ADD;
                    rowHint->rows = convert_to_numeric($5);
                    if (IsA($5, Float))
                        rowHint->rows_str = strVal($5);
                    $$ = (Node *) rowHint;
                }
            | Rows_P '(' ident_list '-' expr_const ')'
                {
                    RowsHint *rowHint = makeNode(RowsHint);
                    rowHint->relnames = $3;
                    rowHint->hint_keyword = HINT_KEYWORD_ROWS;
                    rowHint->state = HINT_STATE_NOTUSED;
                    rowHint->value_type = RVT_SUB;
                    rowHint->rows = convert_to_numeric($5);
                    if (IsA($5, Float))
                        rowHint->rows_str = strVal($5);
                    $$ = (Node *) rowHint;
                }
            | Rows_P '(' ident_list '*' expr_const ')'
                {
                    RowsHint *rowHint = makeNode(RowsHint);
                    rowHint->relnames = $3;
                    rowHint->hint_keyword = HINT_KEYWORD_ROWS;
                    rowHint->state = HINT_STATE_NOTUSED;
                    rowHint->value_type = RVT_MULTI;
                    rowHint->rows = convert_to_numeric($5);
                    if (IsA($5, Float))
                        rowHint->rows_str = strVal($5);
                    $$ = (Node *) rowHint;
                }
        ;

ident_list:
            IDENT
                {
                    $$ = list_make1(makeString($1));
                }
            | ident_list IDENT
                {
                    $$ = lappend($1, makeString($2));
                }
        ;

expr_const:
            ICONST
                {
                    $$ = (Node *) makeInteger($1);
                }
            | FCONST
                {
                    $$ = (Node *) makeFloat($1);
                }
        ;

%%

static double
convert_to_numeric(Node *value)
{
    if (IsA(value, Integer)) {
        return intVal(value);
    }
    if (IsA(value, Float)) {
        return strtod(strVal(value), NULL);
    }

    elog(ERROR, "unrecognized rows hint value node type: %d",
         (int) nodeTag(value));
    return 0;
}
