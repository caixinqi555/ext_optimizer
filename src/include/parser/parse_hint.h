/*-------------------------------------------------------------------------
 *
 * parse_hint.h
 *	  GaussDB-compatible optimizer hint support.
 *
 *-------------------------------------------------------------------------
 */
#ifndef PARSE_HINT_H
#define PARSE_HINT_H

#include "nodes/pathnodes.h"
#include "nodes/plannodes.h"

#define HINT_START "/*+"
#define HINT_END "*/"

typedef struct hint_yy_extra_type
{
    List       *hint_list;
    List       *hint_warning;
} hint_yy_extra_type;

extern HintState *HintStateCreate(void);
extern HintState *create_hintstate(const char *hints);
extern void transform_hints(PlannerInfo *root, Query *parse,
							HintState *hstate);
extern void adjust_rows_according_to_hint(HintState *hstate,
										  RelOptInfo *rel,
										  Relids subrelids);
extern void *hint_scanner_init(const char *str, hint_yy_extra_type *yyext);
extern void hint_scanner_finish(void *scanner);
extern int hint_yyparse(void *scanner);
extern hint_yy_extra_type *hint_yyget_extra(void *scanner);

#endif							/* PARSE_HINT_H */
