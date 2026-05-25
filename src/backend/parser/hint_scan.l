%{
#include "postgres.h"

#include "hint_gram.h"
#include "parser/parse_hint.h"
#include "parser/scansup.h"
#include "utils/builtins.h"

#define YY_EXTRA_TYPE hint_yy_extra_type *
%}

%option 8bit
%option noyywrap
%option reentrant
%option bison-bridge
%option noinput
%option nounput
%option never-interactive
%option warn
%option prefix="hint_yy"

space           [ \t\n\r\f\v]
digit           [0-9]
integer         {digit}+
real            ({digit}+"."{digit}*|"."{digit}+)([Ee][-+]?{digit}+)?
identifier      [A-Za-z_][A-Za-z0-9_$]*

%%

{space}+        ;

[Rr][Oo][Ww][Ss]   {
                    return Rows_P;
                }

{real}          {
                    yylval->str = pstrdup(yytext);
                    return FCONST;
                }

{integer}       {
                    yylval->ival = pg_strtoint32(yytext);
                    return ICONST;
                }

{identifier}    {
                    yylval->str = downcase_truncate_identifier(yytext, yyleng, true);
                    return IDENT;
                }

"#"             {
                    return '#';
                }

"+"             {
                    return '+';
                }

"-"             {
                    return '-';
                }

"*"             {
                    return '*';
                }

"("             {
                    return '(';
                }

")"             {
                    return ')';
                }

.               {
                    return yytext[0];
                }

%%

void *
hint_scanner_init(const char *str, hint_yy_extra_type *yyext)
{
    yyscan_t scanner;

    if (hint_yylex_init(&scanner) != 0) {
        elog(ERROR, "hint_yylex_init() failed: %m");
    }

    hint_yyset_extra(yyext, scanner);
    yyext->hint_list = NIL;
    yyext->hint_warning = NIL;
    hint_yy_scan_string(str, scanner);

    return scanner;
}

void
hint_scanner_finish(void *scanner)
{
    hint_yylex_destroy(scanner);
}

void
hint_yyerror(void *scanner, const char *msg)
{
    hint_yy_extra_type *yyext = hint_yyget_extra(scanner);

    yyext->hint_warning = lappend(yyext->hint_warning, makeString(pstrdup(msg)));
}
