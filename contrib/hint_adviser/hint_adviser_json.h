/*-------------------------------------------------------------------------
 *
 * hint_adviser_json.h
 *    EXPLAIN JSON parser for hint_adviser.
 *
 *-------------------------------------------------------------------------
 */
/*
 * json模块对外接口.
 *
 * 重要入口:
 * hint_adviser_parse_explain_plan()  EXPLAIN JSON字符串 -> PlanNode树
 * hint_adviser_free_explain_plan()   释放PlanNode树
 */
#ifndef HINT_ADVISER_JSON_H
#define HINT_ADVISER_JSON_H

#include "hint_adviser_plan.h"

extern PlanNode *hint_adviser_parse_explain_plan(const char *json);
extern void hint_adviser_free_explain_plan(PlanNode *node);

#endif                          /* HINT_ADVISER_JSON_H */
