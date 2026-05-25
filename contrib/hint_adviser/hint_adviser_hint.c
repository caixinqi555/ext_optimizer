/*-------------------------------------------------------------------------
 *
 * hint_adviser_hint.c
 *    Generate independent rows hints from a lightweight plan tree.
 *
 *-------------------------------------------------------------------------
 */
/*
 * hint模块负责从PlanNode树生成GaussDB兼容rows hint.
 *
 * 重要入口:
 * hint_adviser_generate_hints()  从PlanNode根节点后序遍历生成rows(...)列表
 *
 * 读法:
 * 先看hint_adviser_generate_hints()理解递归遍历顺序和target如何向父节点透传,
 * 再看append_rows_hint()理解单个rows hint的字符串格式.
 *
 *   PlanNode tree
 *        |
 *        v
 * [postorder traversal]
 *        |
 *        v
 * scan target / join target
 *        |
 *        v
 * rows(a #N), rows(a b #N)
 */
#include "postgres_fe.h"

#include "common/logging.h"
#include "pqexpbuffer.h"

#include "hint_adviser_hint.h"

/*
 * Inputs: node - plan 节点
 * Return: true 表示是支持的 join 节点
 * Description: 判断节点是否是当前支持的简单 join
 */
static bool is_simple_join_node(const PlanNode *node)
{
    if (node->node_type == NULL) {
        return false;
    }

    return strcmp(node->node_type, "Nested Loop") == 0 ||
           strcmp(node->node_type, "Hash Join") == 0 ||
           strcmp(node->node_type, "Merge Join") == 0;
}

/*
 * Inputs: node - plan 节点
 * Return: alias 或 relation name
 * Description: 获取 scan 节点的 hint 目标名
 */
static const char * scan_target_name(const PlanNode *node)
{
    if (node->relation_name == NULL) {
        return NULL;
    }
    if (node->alias != NULL) {
        return node->alias;
    }
    return node->relation_name;
}

/*
 * Description: 判断 plan 节点是否已有目标名
 * Inputs: node - plan 节点; target - 目标名
 * Return: true 表示目标名已存在
 */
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

/*
 * Description: 给 plan 节点追加目标名
 * Inputs: node - plan 节点; target - 目标名
 * Outputs: node - 追加后的 plan 节点
 * Return: 无
 */
static void plan_add_target(PlanNode *node, const char *target)
{
    if (target == NULL || plan_has_target(node, target)) {
        return;
    }

    simple_string_list_append(&node->targets, target);
}

/*
 * Description: 统计 plan 节点目标名数量
 * Inputs: node - plan 节点
 * Return: 目标名数量
 */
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

/*
 * Description: 计算非 scan hint 行数
 * Inputs: node - plan 节点
 * Return: hint 行数
 */
static double plan_hint_rows(const PlanNode *node)
{
    if (!node->has_actual_loops) {
        return node->actual_rows;
    }

    return node->actual_rows * node->actual_loops;
}

/*
 * Description: 计算 scan hint 行数
 * Inputs: node - plan 节点
 * Return: hint 行数
 */
static double scan_hint_rows(const PlanNode *node)
{
    if (node->has_parallel_aware && node->parallel_aware) {
        return plan_hint_rows(node);
    }
    return node->actual_rows;
}

/*
 * Description: 生成一个 rows hint  
 * Inputs: hints - hint 列表; node - plan 节点; is_scan_hint - 是否是 scan hint  
 * Outputs: hints - 追加后的 hint 列表
 * Return: 无
 */
static void append_rows_hint(SimpleStringList *hints, PlanNode *node, bool is_scan_hint)
{
    PQExpBufferData hint;
    bool first_target = true;

    if (!node->has_actual_rows || plan_target_count(node) <= 0) {
        return;
    }

    initPQExpBuffer(&hint);
    appendPQExpBufferStr(&hint, "rows(");
    for (SimpleStringListCell *cell = node->targets.head;
         cell != NULL;
         cell = cell->next) {
        if (!first_target) {
            appendPQExpBufferChar(&hint, ' ');
        }
        appendPQExpBufferStr(&hint, cell->val);
        first_target = false;
    }
    appendPQExpBuffer(&hint, " #%.0f)",
                      is_scan_hint ? scan_hint_rows(node) : plan_hint_rows(node));

    if (PQExpBufferDataBroken(hint)) {
        pg_fatal("out of memory");
    }
    simple_string_list_append(hints, hint.data);
    termPQExpBuffer(&hint);
}

/*
 * Description: 后序遍历 plan 树并生成 rows hint
 * Inputs: node - plan 节点; suppress_scan_hint - 是否跳过 scan hint  
 * Outputs: hints - 追加后的 hint 列表
 * Return: 无
 * Description: 递归入口; main传false启动, 递归到Nested Loop内侧时传true,
 *              用于屏蔽参数化路径的单表rows hint.
 */
void hint_adviser_generate_hints(PlanNode *node,
                         SimpleStringList *hints,
                         bool suppress_scan_hint)
{
    if (node == NULL) {
        return;
    }

    int child_index = 0;

    for (SimplePtrListCell *child_cell = node->children.head;
         child_cell != NULL;
         child_cell = child_cell->next) {
        PlanNode *child = child_cell->ptr;
        bool child_suppress_scan_hint = suppress_scan_hint;

        /* NestLoop 内侧通常是参数化路径, 单表 rows hint 容易误导, 本场景禁用rowshint */
        if (node->node_type != NULL &&
            strcmp(node->node_type, "Nested Loop") == 0 &&
            child_index > 0) {
            child_suppress_scan_hint = true;
        }

        hint_adviser_generate_hints(child, hints, child_suppress_scan_hint);
        for (SimpleStringListCell *target_cell = child->targets.head;
             target_cell != NULL;
             target_cell = target_cell->next) {
            plan_add_target(node, target_cell->val);
        }
        child_index++;
    }

    const char *scan_target = scan_target_name(node);
    /* scan 节点生成单表 hint 并向父节点透传目标名 */
    if (scan_target != NULL) {
        plan_add_target(node, scan_target);
        /* 禁用nestloop内表 rowshint */
        if (!suppress_scan_hint) {
            append_rows_hint(hints, node, true);
        }
        return;
    }

    /* join 节点至少需要两个目标名才生成多表 hint */
    if (is_simple_join_node(node) && plan_target_count(node) >= 2) {
        append_rows_hint(hints, node, false);
    }
}
