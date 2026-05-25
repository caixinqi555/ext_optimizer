/*-------------------------------------------------------------------------
 *
 * hint_adviser_json.c
 *    Convert EXPLAIN (ANALYZE, FORMAT JSON) output to a lightweight plan tree.
 *
 *-------------------------------------------------------------------------
 */
/*
 * json模块负责把EXPLAIN JSON转换成轻量PlanNode树.
 *
 * 重要入口:
 * hint_adviser_parse_explain_plan()  配置pg_parse_json回调, 返回PlanNode根节点
 *
 * 读法:
 * 先看下方"EXPLAIN JSON解析主流程"理解事件回调顺序, 再看object_start
 * 如何创建根/子PlanNode, 最后看scalar如何把字段写入current_plan.
 * 
 * 本文件用 ExplainJsonParseState 保存当前字段名、当前 PlanNode 和 JSON 栈.
 * object_start 根据当前字段名判断:
 *
 *   "Plan": {...}       创建根 PlanNode
 *   "Plans": [{...}]    为每个数组元素创建子 PlanNode
 *   其他 object         只压栈维持层级, 不进入 plan tree
 *
 * scalar 根据 current_field 只提取 rows hint 需要的字段:
 * Node Type、Relation Name、Alias、Actual Rows、Actual Loops、Parallel Aware.
 * 
 */
#include "postgres_fe.h"

#include "common/jsonapi.h"
#include "common/logging.h"
#include "mb/pg_wchar.h"

#include "hint_adviser_json.h"
/*
 * Brief: JSON 层级栈项
 * Description: pg_parse_json 只按事件通知当前 token, 这里记录一个 JSON
 *              object/array 层级的关键信息, 供后续回调恢复上下文.
 */
typedef struct JsonStackItem
{
    bool is_array;              /* 当前层是否是 JSON array */
    bool is_plans_array;        /* 当前层是否是 EXPLAIN plan 的 Plans 数组 */
    PlanNode *plan;             /* 当前 object 对应的 PlanNode; array 层和非 plan object 为 NULL */
} JsonStackItem;

/*
 * Brief: EXPLAIN JSON 解析状态
 * Description: 事件式 JSON parser 的当前读取上下文; 它不是 JSON DOM,
 *              只保存把 EXPLAIN JSON 转成 PlanNode 树所需的最小状态.
 */
typedef struct ExplainJsonParseState
{
    PlanNode *root;             /* 最终返回的 plan 根节点 */
    PlanNode *current_plan;     /* 当前正在填字段的 plan 节点 */
    char *current_field;        /* 最近读到的 JSON 字段名, 供 object/scalar 回调判断语义 */
    JsonStackItem *stack;       /* JSON object/array 层级栈 */
    int stack_count;            /* 当前栈元素数量 */
    int stack_capacity;         /* 当前栈数组容量 */
} ExplainJsonParseState;

/*
 * Brief: 创建 plan 节点
 * Inputs: parent - 父 plan 节点
 * Outputs: parent - 追加子节点后的父节点
 * Return: 新建的 plan 节点
 * Description: JSON 解析器识别到一个 EXPLAIN plan object 后, 用该函数创建
 *              工具内部的 PlanNode; 有父节点时同步建立 children 链接.
 */
static PlanNode * create_plan_node(PlanNode *parent)
{
    PlanNode *node = pg_malloc0(sizeof(PlanNode));

    node->actual_loops = 1;
    node->parent = parent;

    if (parent != NULL) {
        simple_ptr_list_append(&parent->children, node);
    }

    return node;
}

/*
 * Brief: 压入 JSON 解析栈
 * Inputs: state - JSON 解析状态; is_array - 是否数组; is_plans_array - 是否 Plans 数组; plan - plan 节点
 * Outputs: state - 更新后的 JSON 解析状态
 * Description: pg_parse_json 是事件式解析, 这里记录 object/array 层级,
 *              让后续回调能判断当前位置是不是 Plan 或 Plans 子树.
 */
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

/*
 * Brief: 弹出 JSON 解析栈
 * Inputs: state - JSON 解析状态
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: 弹出的栈项
 * Description: object/array 结束时恢复上一层 JSON 上下文; 若栈异常为空,
 *              返回空项, 让调用方走无 plan 的安全路径.
 */
static JsonStackItem pop_json_stack(ExplainJsonParseState *state)
{
    JsonStackItem empty = {0};

    if (state->stack_count <= 0) {
        return empty;
    }

    state->stack_count--;
    return state->stack[state->stack_count];
}

/*
 * Brief: 判断当前 JSON 字段名
 * Inputs: state - JSON 解析状态; field - 期望字段名
 * Return: true 表示当前字段名匹配
 * Description: 标量回调只拿到值, 不拿字段名; 解析状态保存最近字段名,
 *              该函数统一判断当前值属于哪个 EXPLAIN 字段.
 */
static bool current_field_is(ExplainJsonParseState *state, const char *field)
{
    return state->current_field != NULL &&
           strcmp(state->current_field, field) == 0;
}

/*
 * Brief: 判断当前位置是否在 Plans 数组内
 * Inputs: state - JSON 解析状态
 * Return: true 表示在 Plans 数组内
 * Description: EXPLAIN JSON 的子 plan 都出现在父节点的 Plans 数组里,
 *              该判断用于把数组元素 object 转成子 PlanNode.
 */
static bool inside_plans_array(ExplainJsonParseState *state)
{
    if (state->stack_count <= 0) {
        return false;
    }

    JsonStackItem *item = &state->stack[state->stack_count - 1];
    return item->is_array && item->is_plans_array;
}

/*
 * Brief: 处理 JSON object 起始事件
 * Inputs: state - JSON 解析状态
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: JSON 解析状态码
 * Description: 遇到 "Plan": {...} 时创建根 PlanNode; 遇到 Plans 数组里的
 *              object 时创建子 PlanNode; 其他 object 只压栈维持层级.
 */
static JsonParseErrorType explain_json_object_start(void *state)
{
    ExplainJsonParseState *parse = state;
    PlanNode *plan = NULL;

    /* EXPLAIN JSON 的根 plan 在第一层 Plan 字段下 */
    if (current_field_is(parse, "Plan")) {
        plan = create_plan_node(NULL);
        if (parse->root == NULL) {
            parse->root = plan;
        }
    } else if (inside_plans_array(parse)) {
        /* 子 plan 都挂在 Plans 数组里 */
        plan = create_plan_node(parse->current_plan);
    }

    push_json_stack(parse, false, false, plan);
    if (plan != NULL) {
        parse->current_plan = plan;
    }

    return JSON_SUCCESS;
}

/*
 * Brief: 处理 JSON object 结束事件
 * Inputs: state - JSON 解析状态
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: JSON 解析状态码
 * Description: object 结束时弹出 JSON 栈; 如果该 object 对应 PlanNode,
 *              current_plan 回退到父节点, 避免后续字段写错节点.
 */
static JsonParseErrorType explain_json_object_end(void *state)
{
    ExplainJsonParseState *parse = state;
    JsonStackItem item = pop_json_stack(parse);

    if (item.plan != NULL) {
        parse->current_plan = item.plan->parent;
    }

    return JSON_SUCCESS;
}

/*
 * Brief: 处理 JSON array 起始事件
 * Inputs: state - JSON 解析状态
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: JSON 解析状态码
 * Description: 进入数组时记录层级; 当前字段是 Plans 且已有 current_plan 时,
 *              标记该数组为子计划数组.
 */
static JsonParseErrorType explain_json_array_start(void *state)
{
    ExplainJsonParseState *parse = state;
    bool is_plans_array = current_field_is(parse, "Plans") &&
                          parse->current_plan != NULL;

    push_json_stack(parse, true, is_plans_array, NULL);
    return JSON_SUCCESS;
}

/*
 * Brief: 处理 JSON array 结束事件
 * Inputs: state - JSON 解析状态
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: JSON 解析状态码
 * Description: 数组结束时只恢复 JSON 层级; plan 节点本身在 object_end
 *              中回退.
 */
static JsonParseErrorType explain_json_array_end(void *state)
{
    ExplainJsonParseState *parse = state;

    (void) pop_json_stack(parse);
    return JSON_SUCCESS;
}

/*
 * Brief: 记录当前 JSON object 字段名
 * Inputs: state - JSON 解析状态; fname - 字段名; isnull - 字段是否为空
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: JSON 解析状态码
 * Description: 保存最近的字段名, 供 object_start 判断 Plan/Plans,
 *              也供 scalar 判断值应该写入 PlanNode 的哪个字段.
 */
static JsonParseErrorType explain_json_object_field_start(void *state, char *fname, bool isnull)
{
    ExplainJsonParseState *parse = state;

    (void) isnull;

    if (parse->current_field != NULL) {
        pg_free(parse->current_field);
    }
    parse->current_field = pg_strdup(fname);

    return JSON_SUCCESS;
}

/*
 * Brief: 提取当前 plan 节点需要的 JSON 标量字段
 * Inputs: state - JSON 解析状态; token - 标量文本; tokentype - 标量类型
 * Outputs: state - 更新后的 JSON 解析状态
 * Return: JSON 解析状态码
 * Description: 只读取 rows hint 需要的字段: Node Type、Relation Name、
 *              Alias、Actual Rows、Actual Loops、Parallel Aware; 其他
 *              EXPLAIN 字段不进入轻量 plan tree.
 */
static JsonParseErrorType explain_json_scalar(void *state, char *token, JsonTokenType tokentype)
{
    ExplainJsonParseState *parse = state;
    PlanNode *plan = parse->current_plan;

    if (plan == NULL || parse->current_field == NULL || token == NULL) {
        return JSON_SUCCESS;
    }

    /* 字符串字段只提取节点类型和对象名 */
    if (tokentype == JSON_TOKEN_STRING) {
        if (current_field_is(parse, "Node Type")) {
            plan->node_type = pg_strdup(token);
        } else if (current_field_is(parse, "Relation Name")) {
            plan->relation_name = pg_strdup(token);
        } else if (current_field_is(parse, "Alias")) {
            plan->alias = pg_strdup(token);
        }
    } else if (tokentype == JSON_TOKEN_NUMBER) {
        /* 数值字段只提取 Actual Rows 和 Actual Loops */
        char *endptr = NULL;

        errno = 0;
        double value = strtod(token, &endptr);
        if (errno == 0 && endptr != token && *endptr == '\0') {
            if (current_field_is(parse, "Actual Rows")) {
                plan->actual_rows = value;
                plan->has_actual_rows = true;
            } else if (current_field_is(parse, "Actual Loops")) {
                plan->actual_loops = value;
                plan->has_actual_loops = true;
            }
        }
    } else if (tokentype == JSON_TOKEN_TRUE || tokentype == JSON_TOKEN_FALSE) {
        /* Parallel Aware 决定 scan 行数是否要乘 loops */
        if (current_field_is(parse, "Parallel Aware")) {
            plan->parallel_aware = tokentype == JSON_TOKEN_TRUE;
            plan->has_parallel_aware = true;
        }
    }

    return JSON_SUCCESS;
}

/*
 * Brief: 解析 EXPLAIN JSON 为 plan 树
 * Inputs: json - EXPLAIN JSON 字符串
 * Return: plan 根节点
 * Description: 配置 pg_parse_json 的事件回调, 将 EXPLAIN JSON 第一项里的
 *              Plan/Plans 结构转换成 hint_adviser 使用的 PlanNode 树.
 */
PlanNode * hint_adviser_parse_explain_plan(const char *json)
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
    /*
     * pg_parse_json() 实际执行parse动作, 由parse框架调用上述回调:
     *
     *   遇到 {        -> explain_json_object_start()
     *   遇到 }        -> explain_json_object_end()
     *   遇到 [        -> explain_json_array_start()
     *   遇到 ]        -> explain_json_array_end()
     *   遇到字段名   -> explain_json_object_field_start()
     *   遇到普通值   -> explain_json_scalar()
     */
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

/*
 * Brief: 释放 EXPLAIN plan 树
 * Inputs: node - plan 节点
 * Description: 递归释放 JSON 层生成的 PlanNode 树及其字符串字段、target
 *              列表和 children 列表.
 */
void hint_adviser_free_explain_plan(PlanNode *node)
{
    if (node == NULL) {
        return;
    }

    for (SimplePtrListCell *cell = node->children.head;
         cell != NULL;
         cell = cell->next) {
        hint_adviser_free_explain_plan(cell->ptr);
    }

    pg_free(node->node_type);
    pg_free(node->relation_name);
    pg_free(node->alias);
    simple_string_list_destroy(&node->targets);
    simple_ptr_list_destroy(&node->children);
    pg_free(node);
}
