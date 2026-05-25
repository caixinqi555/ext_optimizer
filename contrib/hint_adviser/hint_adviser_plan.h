/*-------------------------------------------------------------------------
 *
 * hint_adviser_plan.h
 *    Plan tree representation shared by hint_adviser modules.
 *
 *-------------------------------------------------------------------------
 */
/*
 * PlanNode是json模块和hint模块之间的共享数据结构.
 *
 * 读法:
 * json模块只负责填充node_type/relation_name/alias/actual_rows等原始字段,
 * hint模块在遍历时填充targets, 并用children/parent表达plan树结构.
 */
#ifndef HINT_ADVISER_PLAN_H
#define HINT_ADVISER_PLAN_H

#include "fe_utils/simple_list.h"

typedef struct PlanNode
{
    char *node_type;
    char *relation_name;
    char *alias;
    double actual_rows;
    double actual_loops;
    bool parallel_aware;
    bool has_actual_rows;
    bool has_actual_loops;
    bool has_parallel_aware;
    SimplePtrList children;
    SimpleStringList targets;
    struct PlanNode *parent;
} PlanNode;

#endif                          /* HINT_ADVISER_PLAN_H */
