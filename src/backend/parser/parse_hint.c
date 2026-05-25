/*-------------------------------------------------------------------------
 *
 * parse_hint.c
 *      GaussDB-compatible Rows hint support.
 *
 * Rows hint logic is ported from openGauss:
 * - parse_hint.cpp: HintStateCreate, get_hints_from_comment,
 *   create_hintstate, find_relid_aliasname, create_bms_of_relids,
 *   set_hint_relids, drop_duplicate_row_hint, transform_hints
 * - relnode.cpp: adjust_rows_according_to_hint
 *
 *-------------------------------------------------------------------------
 */
#include "postgres.h"

#include <ctype.h>

#include "nodes/makefuncs.h"
#include "optimizer/optimizer.h"
#include "optimizer/prep.h"
#include "parser/parse_hint.h"

#define NOTFOUNDRELNAME 0
#define AMBIGUOUSRELNAME -1

static char *get_hints_from_comment(const char *comment_str);
static int find_relid_aliasname(Query *parse, const char *aliasname);
static Relids create_bms_of_relids(PlannerInfo *root, Query *parse,
                                   RowsHint *hint);
static List *set_hint_relids(PlannerInfo *root, Query *parse, List *l);
static void drop_duplicate_row_hint(HintState *hstate);
static void append_hint_warning(HintState *hstate, const char *msg);

HintState *
HintStateCreate(void)
{
    HintState *hstate = makeNode(HintState);

    hstate->nall_hints = 0;
    hstate->row_hint = NIL;
    hstate->hint_warning = NIL;

    return hstate;
}

static char *
get_hints_from_comment(const char *comment_str)
{
    if (comment_str == NULL) {
        return NULL;
    }

    int comment_len = strlen(comment_str);
    int hint_start_len = strlen(HINT_START);

    if (strncmp(comment_str, HINT_START, hint_start_len) != 0) {
        return NULL;
    }

    int start_position;
    for (start_position = hint_start_len; start_position < comment_len; start_position++) {
        if (comment_str[start_position] == '\n' ||
            !isspace((unsigned char) comment_str[start_position])) {
            break;
        }
    }

    int end_position;
    for (end_position = comment_len - 1; end_position >= 0; end_position--) {
        if (comment_str[end_position] == '*') {
            break;
        }
    }

    int len = end_position - start_position;
    if (len <= 0) {
        return NULL;
    }

    char *head = palloc(len + 1);
    memcpy(head, comment_str + start_position, len);
    head[len] = '\0';

    return head;
}

HintState *
create_hintstate(const char *hints)
{
    char *hint_str = get_hints_from_comment(hints);

    if (hint_str == NULL) {
        return NULL;
    }

    hint_yy_extra_type yyextra;
    void *yyscanner = hint_scanner_init(hint_str, &yyextra);

    (void) hint_yyparse(yyscanner);
    hint_scanner_finish(yyscanner);

    HintState *hstate = HintStateCreate();
    hstate->row_hint = yyextra.hint_list;
    hstate->hint_warning = yyextra.hint_warning;
    hstate->nall_hints = list_length(hstate->row_hint);

    pfree(hint_str);

    if (hstate->nall_hints == 0 && hstate->hint_warning == NIL) {
        pfree(hstate);
        return NULL;
    }

    return hstate;
}

static void
append_hint_warning(HintState *hstate, const char *msg)
{
    hstate->hint_warning = lappend(hstate->hint_warning, makeString(pstrdup(msg)));
    ereport(WARNING, (errmsg_internal("%s", msg)));
}

static int
find_relid_aliasname(Query *parse, const char *aliasname)
{
    int i = 1;
    int found = NOTFOUNDRELNAME;
    Relids relids = get_relids_in_jointree((Node *) parse->jointree, false, false);
    ListCell *cell;

    foreach(cell, parse->rtable) {
        RangeTblEntry *rte = (RangeTblEntry *) lfirst(cell);

        if (bms_is_member(i, relids) &&
            rte->eref != NULL &&
            rte->eref->aliasname != NULL &&
            strcmp(aliasname, rte->eref->aliasname) == 0) {
            if (found == NOTFOUNDRELNAME) {
                found = i;
            } else {
                bms_free(relids);
                return AMBIGUOUSRELNAME;
            }
        }

        i++;
    }

    bms_free(relids);
    return found;
}

static Relids
create_bms_of_relids(PlannerInfo *root, Query *parse, RowsHint *hint)
{
    Relids relids = NULL;
    ListCell *lc;

    foreach(lc, hint->relnames) {
        char *relname = strVal(lfirst(lc));
        int relid = find_relid_aliasname(parse, relname);

        if (relid == NOTFOUNDRELNAME) {
            char msg[256];

            snprintf(msg, sizeof(msg),
                     "rows hint relation name \"%s\" is not found", relname);
            append_hint_warning(root->parse->hintState, msg);
            bms_free(relids);
            return NULL;
        } else if (relid == AMBIGUOUSRELNAME) {
            char msg[256];

            snprintf(msg, sizeof(msg),
                     "rows hint relation name \"%s\" is ambiguous", relname);
            append_hint_warning(root->parse->hintState, msg);
            bms_free(relids);
            return NULL;
        } else if (bms_is_member(relid, relids)) {
            char msg[256];

            snprintf(msg, sizeof(msg),
                     "rows hint relation name \"%s\" is duplicated", relname);
            append_hint_warning(root->parse->hintState, msg);
            bms_free(relids);
            return NULL;
        }

        relids = bms_add_member(relids, relid);
    }

    return relids;
}

static List *
set_hint_relids(PlannerInfo *root, Query *parse, List *l)
{
    ListCell *lc;

    foreach(lc, l) {
        RowsHint *hint = (RowsHint *) lfirst(lc);
        Relids relids = create_bms_of_relids(root, parse, hint);

        if (relids != NULL) {
            hint->joinrelids = relids;
        } else {
            l = foreach_delete_current(l, lc);
        }
    }

    return l;
}

static void
drop_duplicate_row_hint(HintState *hstate)
{
    bool hasError = false;
    ListCell *lc;

    foreach(lc, hstate->row_hint) {
        RowsHint *rowHint = (RowsHint *) lfirst(lc);

        if (rowHint->state != HINT_STATE_DUPLICATION) {
            ListCell *lc_next;

            for_each_from(lc_next, hstate->row_hint, foreach_current_index(lc) + 1) {
                RowsHint *row_hint = (RowsHint *) lfirst(lc_next);

                if (bms_equal(rowHint->joinrelids, row_hint->joinrelids)) {
                    row_hint->state = HINT_STATE_DUPLICATION;
                    hasError = true;
                }
            }
        }
    }

    if (hasError) {
        foreach(lc, hstate->row_hint) {
            RowsHint *rowHint = (RowsHint *) lfirst(lc);

            if (rowHint->state == HINT_STATE_DUPLICATION) {
                hstate->row_hint = foreach_delete_current(hstate->row_hint, lc);
            }
        }
    }
}

void
transform_hints(PlannerInfo *root, Query *parse, HintState *hstate)
{
    if (hstate == NULL) {
        return;
    }

    hstate->row_hint = set_hint_relids(root, parse, hstate->row_hint);
    drop_duplicate_row_hint(hstate);
}

void
adjust_rows_according_to_hint(HintState *hstate, RelOptInfo *rel,
                              Relids subrelids)
{
    if (hstate == NULL) {
        return;
    }

    Relids joinrelids = rel->relids;
    List *row_hints = NIL;
    ListCell *lc;

    foreach(lc, hstate->row_hint) {
        RowsHint *hint = (RowsHint *) lfirst(lc);
        bool available = false;
        bool allmatched = false;

        if (hint->joinrelids == NULL) {
            continue;
        }

        if (subrelids == NULL ||
            hint->value_type != RVT_MULTI ||
            bms_num_members(hint->joinrelids) != 2) {
            if (bms_equal(joinrelids, hint->joinrelids)) {
                available = true;
                allmatched = true;
            }
        } else if (bms_is_subset(hint->joinrelids, joinrelids) &&
                   bms_overlap(hint->joinrelids, subrelids) &&
                   !bms_is_subset(hint->joinrelids, subrelids)) {
            available = true;
        }

        if (available) {
            if (allmatched) {
                list_free(row_hints);
                row_hints = NIL;
            }
            row_hints = lappend(row_hints, hint);
            hint->state = HINT_STATE_USED;
            if (allmatched) {
                break;
            }
        }
    }

    foreach(lc, row_hints) {
        RowsHint *row_hint = (RowsHint *) lfirst(lc);

        switch (row_hint->value_type) {
            case RVT_ABSOLUTE:
                rel->rows = row_hint->rows;
                break;
            case RVT_ADD:
                rel->rows += row_hint->rows;
                break;
            case RVT_SUB:
                rel->rows -= row_hint->rows;
                break;
            case RVT_MULTI:
                rel->rows *= row_hint->rows;
                break;
            default:
                elog(WARNING, "unrecognized row hint type: %d",
                     (int) row_hint->value_type);
                break;
        }

        rel->rows = clamp_row_est(rel->rows);
    }

    list_free(row_hints);
}
