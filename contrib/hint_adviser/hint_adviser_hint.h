/*-------------------------------------------------------------------------
 *
 * hint_adviser_hint.h
 *    Rows hint generator for hint_adviser.
 *
 *-------------------------------------------------------------------------
 */
/*
 * hint模块对外接口.
 *
 * 重要入口:
 * hint_adviser_generate_hints()  PlanNode树 -> SimpleStringList rows hint列表
 */
#ifndef HINT_ADVISER_HINT_H
#define HINT_ADVISER_HINT_H

#include "fe_utils/simple_list.h"

#include "hint_adviser_plan.h"

extern void hint_adviser_generate_hints(PlanNode *node,
                                        SimpleStringList *hints,
                                        bool suppress_scan_hint);

#endif                          /* HINT_ADVISER_HINT_H */
