#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "am_object.h"
#include "am_ast.h"
#include "am_list.h"
#include "am_map.h"
#include "am_vocab.h"
#include "am_compiler.h"
#include "am_module.h"


// ===============================================================================
// 内部辅助函数
// ===============================================================================

// AST节点类型分类（用于编译器内部的节点类型判断）
#define AM_COMPILER_NODE_KIND_UNKNOWN   (-1)
#define AM_COMPILER_NODE_KIND_LAMBDA    (0)
#define AM_COMPILER_NODE_KIND_APPLICATION (1)
#define AM_COMPILER_NODE_KIND_QUOTE     (2)
#define AM_COMPILER_NODE_KIND_QUASIQUOTE (3)
#define AM_COMPILER_NODE_KIND_UNQUOTE   (4)
#define AM_COMPILER_NODE_KIND_STRING    (5)
#define AM_COMPILER_NODE_KIND_UNQUOTE_SPLICING (6)

// 编译器视角的值的类型分类
#define AM_COMPILER_VALUE_TYPE_HANDLE   (0)
#define AM_COMPILER_VALUE_TYPE_VARID    (1)
#define AM_COMPILER_VALUE_TYPE_SYMBOL   (2)
#define AM_COMPILER_VALUE_TYPE_NUMBER   (3)
#define AM_COMPILER_VALUE_TYPE_BOOLEAN  (4)
#define AM_COMPILER_VALUE_TYPE_NULL     (5)
#define AM_COMPILER_VALUE_TYPE_UNDEFINED (6)
#define AM_COMPILER_VALUE_TYPE_WCHAR    (8)
#define AM_COMPILER_VALUE_TYPE_OTHER    (9)


static int32_t compiler_value_type(am_value_t v) {
    if (am_value_is_handle(v))    return AM_COMPILER_VALUE_TYPE_HANDLE;
    if (am_value_is_varid(v))     return AM_COMPILER_VALUE_TYPE_VARID;
    if (am_value_is_symbol(v))    return AM_COMPILER_VALUE_TYPE_SYMBOL;
    if (am_value_is_number(v))    return AM_COMPILER_VALUE_TYPE_NUMBER;
    if (am_value_is_boolean(v))   return AM_COMPILER_VALUE_TYPE_BOOLEAN;
    if (am_value_is_null(v))      return AM_COMPILER_VALUE_TYPE_NULL;
    if (am_value_is_undefined(v)) return AM_COMPILER_VALUE_TYPE_UNDEFINED;
    if (am_value_is_wchar(v))     return AM_COMPILER_VALUE_TYPE_WCHAR;
    return AM_COMPILER_VALUE_TYPE_OTHER;
}


static int32_t compiler_node_kind(am_compiler_ctx_t *ctx, am_handle_t h) {
    am_value_t v = am_ast_get_node(ctx->ast, h);
    if (!am_value_is_ptr(v)) return AM_COMPILER_NODE_KIND_UNKNOWN;

    am_object_t *obj = am_value_to_ptr(v);
    if (obj->type == AM_OBJECT_TYPE_WSTRING) {
        return AM_COMPILER_NODE_KIND_STRING;
    }
    if (obj->type == AM_OBJECT_TYPE_LIST) {
        am_list_t *lst = (am_list_t *)obj;
        switch (lst->type) {
            case AM_LIST_TYPE_LAMBDA:      return AM_COMPILER_NODE_KIND_LAMBDA;
            case AM_LIST_TYPE_APPLICATION: return AM_COMPILER_NODE_KIND_APPLICATION;
            case AM_LIST_TYPE_QUOTE:       return AM_COMPILER_NODE_KIND_QUOTE;
            case AM_LIST_TYPE_QUASIQUOTE:  return AM_COMPILER_NODE_KIND_QUASIQUOTE;
            case AM_LIST_TYPE_UNQUOTE:     return AM_COMPILER_NODE_KIND_UNQUOTE;
            case AM_LIST_TYPE_UNQUOTE_SPLICING: return AM_COMPILER_NODE_KIND_UNQUOTE_SPLICING;
            default: break;
        }
    }
    return AM_COMPILER_NODE_KIND_UNKNOWN;
}


static am_uint_t compiler_lambda_param_count(am_list_t *lambda) {
    if (!lambda || lambda->length < 2) return 0;
    am_value_t n = lambda->children[1];
    if (!am_value_is_uint(n)) return 0;
    return am_value_to_uint(n);
}


static int32_t compiler_is_tailcall(am_compiler_ctx_t *ctx, am_handle_t handle) {
    if (!ctx || !ctx->ast) return -1;

    // 惰性构建"尾调用节点把柄集合"：只在第一次查询时扫描一次 tailcall_handles，
    // 之后每个 application 的尾调用判定都是 O(1) 哈希查找，避免 O(应用数 × 尾调用数) 的线性扫描。
    if (!ctx->tailcall_set) {
        am_map_t *set = am_map_create(ctx->ast->alloc, 32);
        if (!set) return -1;

        if (ctx->ast->tailcall_handles) {
            for (size_t i = 0; i < ctx->ast->tailcall_handles->length; i++) {
                am_value_t hv = am_list_get(ctx->ast->alloc, ctx->ast->tailcall_handles, i);
                if (!am_value_is_handle(hv)) continue;
                am_map_t *new_set = am_map_set(ctx->ast->alloc, set, hv,
                                               am_make_value_of_boolean(1));
                if (!new_set) {
                    am_map_destroy(ctx->ast->alloc, set);
                    return -1;
                }
                set = new_set;
            }
        }
        ctx->tailcall_set = set;
    }

    return am_map_contains(ctx->ast->alloc, ctx->tailcall_set,
                            am_make_value_of_handle(handle)) == 0 ? 0 : -1;
}


// 建立每 varid 的 builtin 下标 / native 标记缓存。
// 说明：字符串查内建名是 37 次 wcscmp、native 判定还要拆前缀查词典；
//       这些分类在编译期间对同一 varid 是不变的，因此只在入口做一次。
static void compiler_build_var_cache(am_compiler_ctx_t *ctx) {
    if (!ctx || !ctx->ast || !ctx->ast->var_vocab) return;

    size_t n = ctx->ast->var_vocab->length;
    if (n == 0) return;

    int16_t *builtin = (int16_t *)am_malloc(ctx->ast->alloc, n * sizeof(int16_t));
    uint8_t *is_native = (uint8_t *)am_malloc(ctx->ast->alloc, n * sizeof(uint8_t));
    if (!builtin || !is_native) {
        if (builtin) am_free(ctx->ast->alloc, builtin);
        if (is_native) am_free(ctx->ast->alloc, is_native);
        return; // 缓存失败：全部走字符串回退路径
    }

    for (size_t i = 0; i < n; i++) {
        wchar_t *name = am_vocab_get(ctx->ast->alloc, ctx->ast->var_vocab, &i);
        size_t bi = name ? am_ast_find_builtin_var_index(name) : SIZE_MAX;
        builtin[i] = (bi == SIZE_MAX) ? (int16_t)-1 : (int16_t)bi;

        int native = 0;
        am_value_t tv = (ctx->ast->var_type && i < ctx->ast->var_type->length)
                            ? am_list_get(ctx->ast->alloc, ctx->ast->var_type, i)
                            : AM_VALUE_UNDEFINED;
        if (am_value_is_uint(tv) && am_value_to_uint(tv) == AM_VAR_TYPE_NATIVE_REF) {
            native = 1;
        }
        if (!native && ctx->ast->natives &&
            am_map_contains(ctx->ast->alloc, ctx->ast->natives, am_make_value_of_varid(i)) == 0) {
            native = 1; // native 库名本身（如 Math）
        }
        if (!native && name && wcschr(name, L'.') &&
            am_ast_check_native_ref(ctx->ast, (am_varid_t)i) == 0) {
            native = 1; // 兼容未被类型标记的 dotted native ref
        }
        is_native[i] = (uint8_t)(native ? 1 : 0);
    }

    ctx->var_builtin_idx = builtin;
    ctx->var_is_native = is_native;
    ctx->var_cache_len = n;
}


static int32_t compiler_is_native_ref(am_compiler_ctx_t *ctx, am_value_t v) {
    if (!am_value_is_varid(v)) return -1;
    am_varid_t varid = am_value_to_varid(v);
    if (ctx && ctx->var_cache_len && (size_t)varid < ctx->var_cache_len) {
        return ctx->var_is_native[varid] ? 0 : -1;
    }
    return am_ast_check_native_ref(ctx->ast, varid);
}


// 返回 varid 对应的 builtin 下标；非内建或缓存未命中返回 -1。
static int32_t compiler_builtin_index_for_varid(am_compiler_ctx_t *ctx, am_varid_t varid) {
    if (!ctx || !ctx->ast || !ctx->ast->var_vocab) return -1;
    if (ctx->var_builtin_idx && (size_t)varid < ctx->var_cache_len) {
        return ctx->var_builtin_idx[varid];
    }
    wchar_t *name = am_vocab_get(ctx->ast->alloc, ctx->ast->var_vocab, &varid);
    if (!name) return -1;
    size_t idx = am_ast_find_builtin_var_index(name);
    if (idx == SIZE_MAX) return -1;
    return (int32_t)idx;
}


static int32_t compiler_builtin_opcode_for_varid(am_compiler_ctx_t *ctx, am_varid_t varid) {
    int32_t idx = compiler_builtin_index_for_varid(ctx, varid);
    if (idx < 0) return -1;
    return AM_BUILTIN_OPCODE_MAP[idx];
}


// 功能说明：查询某 varid 对应的内建变量元数（引数个数）。
// 设计说明：元数表与 AM_GLOBAL_BUILTIN_VAR / AM_BUILTIN_OPCODE_MAP 同在 am_ast.c，
// 编译器不另建清单，避免三处漂移。只有拼写与内置名完全相同的 varid 才命中：
// 被 ARN 换名的同名形参（如 (lambda (+) ...)）带模块/作用域前缀，不会误判。
// 实现说明：返回非负数为固定元数；返回-1 表示不是内建变量（元数不受本表约束）。
static int32_t compiler_builtin_arity_for_varid(am_compiler_ctx_t *ctx, am_varid_t varid) {
    int32_t idx = compiler_builtin_index_for_varid(ctx, varid);
    if (idx < 0) return -1;
    return AM_BUILTIN_ARITY_MAP[idx];
}


// 功能说明：编译期元数检查（工单 #35）。
// 设计说明：内建过程一律固定元数（doc/manual.md §6），参数个数不符是非法程序。
// 由于 VM 指令按下标从操作数栈弹取固定个数的操作数，多传或少传都不会在运行期报错，
// 只会静默污染操作数栈（后续指令取错值）。因此在生成任何代码之前就拒绝。
// 实现说明：返回0表示元数合法或该 varid 不是内建变量；返回-1表示元数不符（已打印诊断）。
static int32_t compiler_check_builtin_arity(am_compiler_ctx_t *ctx, am_varid_t varid, size_t argc) {
    int32_t arity = compiler_builtin_arity_for_varid(ctx, varid);
    if (arity < 0) return 0;
    if ((size_t)arity == argc) return 0;

    wchar_t *name = am_vocab_get(ctx->ast->alloc, ctx->ast->var_vocab, &varid);
    fwprintf(stderr, L"[Compiler] 编译错误: 内建过程 %ls 只接受 %d 个参数，实际传入 %zu 个\n",
             name ? name : L"?", arity, argc);
    return -1;
}


static int32_t compiler_is_break_continue(am_value_t v, int *is_break) {
    if (!am_value_is_symbol(v)) return -1;
    am_symbol_t sym = am_value_to_symbol(v);
    if (sym == am_value_to_symbol(AM_VALUE_KW_break)) {
        if (is_break) *is_break = 1;
        return 0;
    }
    if (sym == am_value_to_symbol(AM_VALUE_KW_continue)) {
        if (is_break) *is_break = 0;
        return 0;
    }
    return -1;
}


// emit_instruction 前向声明（定义见下文“工具函数”一节）
static int32_t emit_instruction(am_compiler_ctx_t *ctx, uint32_t opcode, am_value_t operand);


// ===============================================================================
// 单值栈纪律（方案A：编译期单值纪律）辅助函数
//
// 纪律：任何表达式求值结束后，恰好在 opstack 上留下 1 个值；任何语句序列执行完后，
// 栈深恢复到序列开始时的水平。语句形式（define/set!/display/newline/push/set_item!/
// while/单臂if的假分支/cond全部落空/空begin）的值统一为 #undefined。
// 以下辅助函数用于在代码生成时维持该纪律。VM 指令语义不变。
// ===============================================================================

// 功能说明：判断编译某个AST值之后，是否会在opstack上产生恰好1个值。
// 设计说明：绝大多数形式都是产值的；不产生值的“零效应形式”只有两类——
//   ① 编译期声明/宏形式（import/native/define-syntax/let-syntax/letrec-syntax/syntax-rules），
//      compile_application 对它们不发射任何指令；
//   ② 裸符号 break/continue（编译为 goto，无栈效应）。
// 实现说明：返回0表示产生1个值；返回-1表示不产生值。
static int32_t compiler_check_produces_value(am_compiler_ctx_t *ctx, am_value_t v) {
    if (am_value_is_symbol(v)) {
        int is_break;
        if (compiler_is_break_continue(v, &is_break) == 0) return -1;
        return 0;
    }
    if (am_value_is_handle(v)) {
        am_handle_t h = am_value_to_handle(v);
        if (compiler_node_kind(ctx, h) == AM_COMPILER_NODE_KIND_APPLICATION) {
            am_value_t node_val = am_ast_get_node(ctx->ast, h);
            if (!am_value_is_ptr(node_val)) return 0;
            am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
            if (node->length == 0) return -1;
            am_value_t first = am_list_get(ctx->ast->alloc, node, 0);
            if (am_value_is_symbol(first)) {
                am_symbol_t sym = am_value_to_symbol(first);
                if (sym == am_value_to_symbol(AM_VALUE_KW_import)        ||
                    sym == am_value_to_symbol(AM_VALUE_KW_native)        ||
                    sym == am_value_to_symbol(AM_VALUE_KW_define_syntax) ||
                    sym == am_value_to_symbol(AM_VALUE_KW_let_syntax)    ||
                    sym == am_value_to_symbol(AM_VALUE_KW_letrec_syntax) ||
                    sym == am_value_to_symbol(AM_VALUE_KW_syntax_rules)) {
                    return -1;
                }
            }
        }
        return 0;
    }
    return 0;
}


// 功能说明：语句型内建（builtin）清单——查询某 builtin 指令执行后在 opstack 上残留的参数个数。
// 设计说明：语句型 builtin 对应的 VM 指令执行后不在 opstack 上留下值（display/newline/
// list_push/set_item 弹光全部参数；read/write 是空操作，参数残留在栈上；fork 执行即报错）。
// 该清单与 AM_BUILTIN_OPCODE_MAP 并列维护，集中处理而非散落各点。
// 实现说明：返回非负数表示是语句型 builtin（数值为指令执行后栈上残留的参数个数）；
// 返回-1表示表达式型 builtin（指令自身净 +1，无需补偿）。
static int32_t compiler_statement_builtin_residue(int32_t opcode) {
    switch (opcode) {
        case AM_VM_OP_display:    // 弹 1 压 0
        case AM_VM_OP_newline:    // 不动栈（0 参数）
        case AM_VM_OP_list_push:  // 弹 2 压 0
        case AM_VM_OP_set_item:   // 弹 3 压 0
        case AM_VM_OP_read:       // 空操作（0 参数，无残留）
        case AM_VM_OP_fork:       // 执行即报错（不可达补偿，仅为静态纪律一致）
            return 0;
        case AM_VM_OP_write:      // 空操作，2 个参数残留在栈上
            return 2;
        default:
            return -1;
    }
}


// 功能说明：语句型内建的补偿代码生成——先弹掉全部残留参数，再压入 #undefined 作为该语句形式的值，
// 使“任何调用形式净 +1”的单值纪律成立。
// 实现说明：成功返回0；失败返回-1。表达式型 builtin 不发射任何指令，直接返回0。
static int32_t compiler_emit_statement_builtin_compensation(am_compiler_ctx_t *ctx, int32_t opcode) {
    int32_t residue = compiler_statement_builtin_residue(opcode);
    if (residue < 0) return 0;
    for (int32_t i = 0; i < residue; i++) {
        if (emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED) != 0) return -1;
    }
    return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
}


// ===============================================================================
// while 标签栈操作
// ===============================================================================

static int32_t while_tag_stack_push(am_compiler_ctx_t *ctx, am_value_t cond_tag, am_value_t end_tag) {
    if (!ctx || !ctx->while_tag_stack) return -1;
    am_list_t *lst = am_list_push(ctx->ast->alloc, ctx->while_tag_stack, cond_tag);
    if (!lst) return -1;
    ctx->while_tag_stack = lst;
    lst = am_list_push(ctx->ast->alloc, ctx->while_tag_stack, end_tag);
    if (!lst) return -1;
    ctx->while_tag_stack = lst;
    return 0;
}


static int32_t while_tag_stack_top(am_compiler_ctx_t *ctx, am_value_t *cond_tag, am_value_t *end_tag) {
    if (!ctx || !ctx->while_tag_stack || ctx->while_tag_stack->length < 2) return -1;
    size_t len = ctx->while_tag_stack->length;
    if (cond_tag) *cond_tag = am_list_get(ctx->ast->alloc, ctx->while_tag_stack, len - 2);
    if (end_tag)  *end_tag  = am_list_get(ctx->ast->alloc, ctx->while_tag_stack, len - 1);
    return 0;
}


static int32_t while_tag_stack_pop(am_compiler_ctx_t *ctx) {
    if (!ctx || !ctx->while_tag_stack || ctx->while_tag_stack->length < 2) return -1;
    ctx->while_tag_stack->length -= 2;
    return 0;
}


// ===============================================================================
// 工具函数：指令添加、标签构造/定位/解析、临时变量
// ===============================================================================

// 功能说明：向am_compiler_ctx_t的ilcode中，增加一个am_instruction_t，并更新icount。
// 实现说明：成功返回0；失败返回-1
#define AM_ILCODE_POSFLAG_TARGET (0x01) // 该 iaddr 是跳转目标
// call_argc 侧表的“未知”哨兵：分析遇到未知时退回保守估计（与旧行为等价）。
#define AM_COMPILER_CALL_ARGC_UNKNOWN (0xFFu)
// call_argc 可记录的最大实参数（0..254；超过即按未知处理）。
#define AM_COMPILER_CALL_ARGC_MAX (254u)

// 确保 ilcode 与其平行数组（位置标志、调用点 argc）的容量至少为 need（同步扩容）。
// 说明：位置标志用于 peephole 的保护——跳转目标处的指令不得被删除；
//       call_argc 用于静态栈深分析还原每个调用点的实参数。
static int32_t compiler_ensure_ilcode_capacity(am_compiler_ctx_t *ctx, am_iaddr_t need) {
    if (!ctx) return -1;
    if (ctx->ilcode_capacity >= need) return 0;

    am_iaddr_t new_cap = ctx->ilcode_capacity;
    while (new_cap < need) new_cap = new_cap ? new_cap * 2 : 64;

    am_instruction_t *new_ilcode = (am_instruction_t *)am_realloc(
        ctx->ast->alloc, ctx->ilcode, (size_t)new_cap * sizeof(am_instruction_t));
    if (!new_ilcode) return -1;
    ctx->ilcode = new_ilcode;

    uint8_t *new_flags = (uint8_t *)am_realloc(
        ctx->ast->alloc, ctx->ilcode_posflags, (size_t)new_cap * sizeof(uint8_t));
    if (!new_flags) return -1;
    ctx->ilcode_posflags = new_flags;
    memset(ctx->ilcode_posflags + ctx->ilcode_capacity, 0,
           (size_t)(new_cap - ctx->ilcode_capacity) * sizeof(uint8_t));

    uint8_t *new_argc = (uint8_t *)am_realloc(
        ctx->ast->alloc, ctx->call_argc, (size_t)new_cap * sizeof(uint8_t));
    if (!new_argc) return -1;
    ctx->call_argc = new_argc;
    memset(ctx->call_argc + ctx->ilcode_capacity, AM_COMPILER_CALL_ARGC_UNKNOWN,
           (size_t)(new_cap - ctx->ilcode_capacity) * sizeof(uint8_t));

    ctx->ilcode_capacity = new_cap;
    return 0;
}

// 指令发射。内含一条 peephole：
//   相邻的 push #undefined; pop 相互抵消（单值栈纪律为语句型 define/set!/内建调用补出的
//   push #undefined，在外层“非末尾子表达式”处会立刻被 pop 掉，是纯浪费）。
//   为保证跳转不错位，若该 push 是跳转目标则不可删。
static int32_t emit_instruction(am_compiler_ctx_t *ctx, uint32_t opcode, am_value_t operand) {
    if (!ctx) return -1;
    if (compiler_ensure_ilcode_capacity(ctx, ctx->icount + 1) != 0) return -1;

    // peephole：push #undefined; pop → 两条都删掉
    // 保护：① 被删的 push 不得是跳转目标；② pop 自身不得是跳转目标
    //       （删掉 pop 会使该跳转目标地址落到下一条指令上，造成错位）。
    if (opcode == AM_VM_OP_pop && ctx->icount > 0) {
        am_iaddr_t prev = ctx->icount - 1;
        if (ctx->ilcode[prev].opcode == AM_VM_OP_push &&
            ctx->ilcode[prev].operand == AM_VALUE_UNDEFINED &&
            (ctx->ilcode_posflags[prev] & AM_ILCODE_POSFLAG_TARGET) == 0 &&
            (ctx->ilcode_posflags[ctx->icount] & AM_ILCODE_POSFLAG_TARGET) == 0) {
            ctx->icount = prev;
            return 0;
        }
    }

    ctx->ilcode[ctx->icount].opcode = opcode;
    ctx->ilcode[ctx->icount].operand = operand;
    // 每个槽位先置为“未知”：peephole 回退 icount 后复用槽位时不会残留上一条指令的 argc。
    ctx->call_argc[ctx->icount] = (uint8_t)AM_COMPILER_CALL_ARGC_UNKNOWN;
    ctx->icount++;
    return 0;
}


// 记录“刚发射的那条 call/tailcall 指令”的实参数（供静态栈深分析使用）。
// 说明：必须在对应的 emit_instruction 之后立即调用（写入 iaddr = icount-1 的侧表项）。
//       未登记的调用点在分析阶段按“未知”处理，退回旧的保守估计，不会错。（安全性优先级高于精度）
static void compiler_note_call_argc(am_compiler_ctx_t *ctx, size_t argc) {
    if (!ctx || !ctx->call_argc || ctx->icount == 0) return;
    ctx->call_argc[ctx->icount - 1] = (argc <= AM_COMPILER_CALL_ARGC_MAX)
                                          ? (uint8_t)argc
                                          : (uint8_t)AM_COMPILER_CALL_ARGC_UNKNOWN;
}


// 功能说明：标签构造——根据给定的索引TPV（index_value），构造标签（am_value_t）。
// 实现说明：基于任意TPV（一般是handle、varid，称为“索引”TPV）构造一个新的标签TPV（AM_VALUE_TYPE_LABEL）。如果相同索引TPV的标签已存在，则获取已构造的标签TPV，以便后面加入指令的operand。由于编译过程中存在先使用后出现的情况，因此对于同一索引的标签，第一次调用本函数，是从无到有地创建标签，后续调用则是返回已创建的同一标签。只要用于构造标签的索引TPV相等，则构造出来的标签就是同一个标签，这种判定原则与symbol类似。成功返回标签TPV，失败返回AM_VALUE_NULL。
static am_value_t am_compiler_make_label(am_compiler_ctx_t *ctx, am_value_t index_value) {
    if (!ctx || !ctx->value_label_mapping) return AM_VALUE_NULL;

    am_value_t existing = am_map_get(ctx->ast->alloc, ctx->value_label_mapping, index_value);
    if (am_value_is_label(existing)) {
        return existing;
    }

    am_label_t new_label_id = ctx->label_counter++;
    am_value_t label = am_make_value_of_label(new_label_id);

    am_map_t *new_map = am_map_set(ctx->ast->alloc, ctx->value_label_mapping, index_value, label);
    if (!new_map) return AM_VALUE_NULL;
    ctx->value_label_mapping = new_map;
    return label;
}


// 确保 label_iaddr 数组容量至少为 need（新增槽位初始化为 SIZE_MAX，表示尚未定位）。
static int32_t compiler_ensure_label_iaddr_capacity(am_compiler_ctx_t *ctx, size_t need) {
    if (!ctx) return -1;
    if (ctx->label_iaddr_capacity >= need) return 0;

    size_t new_cap = ctx->label_iaddr_capacity ? ctx->label_iaddr_capacity : 16;
    while (new_cap < need) new_cap *= 2;

    am_iaddr_t *p = (am_iaddr_t *)am_realloc(ctx->ast->alloc, ctx->label_iaddr,
                                              new_cap * sizeof(am_iaddr_t));
    if (!p) return -1;
    ctx->label_iaddr = p;
    for (size_t i = ctx->label_iaddr_capacity; i < new_cap; i++) {
        ctx->label_iaddr[i] = SIZE_MAX;
    }
    ctx->label_iaddr_capacity = new_cap;
    return 0;
}


// 功能说明：标签定位——为标签指定iaddr。
// 实现说明：标签 id 由 label_counter 连续生成，因此 label -> iaddr 直接用数组索引，
//           避免每次定位/解析都做一次通用哈希查找。成功返回0，失败返回-1。
static int32_t am_compiler_locate_label(am_compiler_ctx_t *ctx, am_value_t index_value, am_iaddr_t iaddr) {
    if (!ctx || !ctx->value_label_mapping) return -1;

    am_value_t label = am_map_get(ctx->ast->alloc, ctx->value_label_mapping, index_value);
    if (!am_value_is_label(label)) return -1;

    am_label_t label_id = am_value_to_label(label);
    if (compiler_ensure_label_iaddr_capacity(ctx, (size_t)label_id + 1) != 0) return -1;

    // 记录该位置是跳转目标（peephole 不得删除跳转目标处的指令）
    // 注意：locate_label 的 iaddr 指向“即将发射的下一条指令”，即刚过去的 icount，
    //       因此这里要按 <= icount 处理（实际只需要预留标志位容量）。
    if (compiler_ensure_ilcode_capacity(ctx, iaddr + 1) != 0) return -1;
    ctx->ilcode_posflags[iaddr] |= AM_ILCODE_POSFLAG_TARGET;

    ctx->label_iaddr[label_id] = iaddr;
    return 0;
}


// 功能说明：标签解析——通过标签TPV，获取对应的iaddr。成功返回iaddr，失败返回SIZE_MAX。
static am_iaddr_t am_compiler_parse_label_to_iaddr(am_compiler_ctx_t *ctx, am_value_t label) {
    if (!ctx || !ctx->label_iaddr || !am_value_is_label(label)) return SIZE_MAX;

    size_t label_id = (size_t)am_value_to_label(label);
    if (label_id >= ctx->label_iaddr_capacity) return SIZE_MAX;
    return ctx->label_iaddr[label_id];
}


// 功能说明：构造一个临时变量，加入AST，返回其varid；或者查询符合给定条件的临时变量的varid。
// 设计说明：编译过程中，某些结构需要引入临时变量，本函数即用于这类过程。
// 实现说明：成功返回varid，失败返回SIZE_MAX
static am_varid_t am_compiler_make_temp_varid(am_compiler_ctx_t *ctx, wchar_t *name, am_value_t label, size_t id) {
    if (!ctx || !ctx->ast || !name) return SIZE_MAX;

    wchar_t buf[256];
    int n = swprintf(buf, 256, L"%ls_%zx_%zx", name, (size_t)label, id);
    if (n <= 0 || (size_t)n >= 256) return SIZE_MAX;

    size_t existing = am_vocab_find(ctx->ast->alloc, ctx->ast->var_vocab, buf);
    if (existing != SIZE_MAX) {
        return (am_varid_t)existing;
    }

    size_t old_len = ctx->ast->var_vocab->length;
    size_t new_varid;
    ctx->ast->var_vocab = am_vocab_insert(ctx->ast->alloc, ctx->ast->var_vocab, buf, &new_varid);
    if (!ctx->ast->var_vocab || new_varid == SIZE_MAX) return SIZE_MAX;

    if (new_varid >= old_len) {
        am_list_t *vt = am_list_push(ctx->ast->alloc, ctx->ast->var_type,
                                      am_make_value_of_uint(AM_VAR_TYPE_ILTEMP));
        if (!vt) return SIZE_MAX;
        ctx->ast->var_type = vt;
    }
    else {
        am_list_set(ctx->ast->alloc, ctx->ast->var_type, new_varid,
                    am_make_value_of_uint(AM_VAR_TYPE_ILTEMP));
    }

    return (am_varid_t)new_varid;
}


// ===============================================================================
// 前向声明
// ===============================================================================

static int32_t compile_value(am_compiler_ctx_t *ctx, am_value_t v);
static int32_t compile_effect(am_compiler_ctx_t *ctx, am_value_t v);
static int32_t compile_application(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_lambda(am_compiler_ctx_t *ctx, am_handle_t handle);
static int32_t compile_callcc(am_compiler_ctx_t *ctx, am_handle_t handle);
static int32_t compile_dynamicwind(am_compiler_ctx_t *ctx, am_handle_t handle);
static int32_t compile_begin(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_define(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_set(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_cond(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_if(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_while(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_and(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_or(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop);
static int32_t compile_quasiquote(am_compiler_ctx_t *ctx, am_handle_t handle);


// ===============================================================================
// λ 代码区间记录（P1：帧分析的输入）
// 说明：编译器的 λ 编译是“平铺”的（每个 λ 独立成块）。复杂调用已改用 call_dyn，
//       不再生成 η 变换临时 λ；这里只负责记录真实 λ 的指令区间，词法父子关系由
//       帧分析从 AST 的 parent 链接取得。
// ===============================================================================

static size_t compiler_region_begin(am_compiler_ctx_t *ctx, am_handle_t handle,
                                    uint32_t nparam, uint32_t flags) {
    if (ctx->lambda_region_count >= ctx->lambda_region_capacity) {
        size_t new_cap = ctx->lambda_region_capacity ? ctx->lambda_region_capacity * 2 : 32;
        am_lambda_region_t *p = (am_lambda_region_t *)am_realloc(
            ctx->ast->alloc, ctx->lambda_regions, new_cap * sizeof(am_lambda_region_t));
        if (!p) return SIZE_MAX;
        ctx->lambda_regions = p;
        ctx->lambda_region_capacity = new_cap;
    }
    size_t idx = ctx->lambda_region_count++;
    am_lambda_region_t *r = &ctx->lambda_regions[idx];
    r->entry = ctx->icount;
    r->end = ctx->icount;
    r->parent = ctx->current_lambda_region;
    r->handle = handle;
    r->nparam = nparam;
    r->flags = flags;
    return idx;
}

static void compiler_region_end(am_compiler_ctx_t *ctx, size_t idx) {
    if (idx < ctx->lambda_region_count) {
        ctx->lambda_regions[idx].end = ctx->icount;
    }
}


// ===============================================================================
// 值编译
// ===============================================================================

// 判断一个表达式是否是编译期可确定真假的条件。
// 返回：1 = 常量真；0 = 常量假；-1 = 不确定/不可作为条件。
// 说明：Animac 与 Scheme 一致，只有 #f 为假；字面量、quote/string/lambda 字面量为真。
//       变量可能未定义（需运行期报错），应用可能产生副作用，因此不折叠。
static int32_t compiler_const_truth(am_compiler_ctx_t *ctx, am_value_t v) {
    if (v == AM_VALUE_FALSE) return 0;

    int32_t vt = compiler_value_type(v);
    if (vt == AM_COMPILER_VALUE_TYPE_HANDLE) {
        int32_t kind = compiler_node_kind(ctx, am_value_to_handle(v));
        if (kind == AM_COMPILER_NODE_KIND_LAMBDA ||
            kind == AM_COMPILER_NODE_KIND_QUOTE ||
            kind == AM_COMPILER_NODE_KIND_STRING) {
            return 1;
        }
        return -1;
    }
    if (vt == AM_COMPILER_VALUE_TYPE_VARID) return -1;
    if (vt == AM_COMPILER_VALUE_TYPE_SYMBOL) {
        int is_break;
        if (compiler_is_break_continue(v, &is_break) == 0) return -1;
        return 1;
    }
    if (vt == AM_COMPILER_VALUE_TYPE_NUMBER ||
        vt == AM_COMPILER_VALUE_TYPE_BOOLEAN ||
        vt == AM_COMPILER_VALUE_TYPE_NULL ||
        vt == AM_COMPILER_VALUE_TYPE_UNDEFINED ||
        vt == AM_COMPILER_VALUE_TYPE_WCHAR) {
        return 1;
    }
    return -1;
}


// 编译条件表达式（predicate）：handle application需要求值，其余直接push或load
static int32_t compile_predicate(am_compiler_ctx_t *ctx, am_value_t v) {
    if (!ctx) return -1;

    int32_t vt = compiler_value_type(v);
    if (vt == AM_COMPILER_VALUE_TYPE_HANDLE) {
        int32_t kind = compiler_node_kind(ctx, am_value_to_handle(v));
        if (kind == AM_COMPILER_NODE_KIND_APPLICATION) {
            return compile_application(ctx, am_value_to_handle(v), 0);
        }
        return emit_instruction(ctx, AM_VM_OP_push, v);
    }

    if (vt == AM_COMPILER_VALUE_TYPE_VARID) {
        if (compiler_is_native_ref(ctx, v) == 0) {
            return emit_instruction(ctx, AM_VM_OP_push, v);
        }
        return emit_instruction(ctx, AM_VM_OP_load, v);
    }

    if (vt == AM_COMPILER_VALUE_TYPE_SYMBOL) {
        int is_break;
        if (compiler_is_break_continue(v, &is_break) == 0) return -1; // predicate中不允许break/continue
        return emit_instruction(ctx, AM_VM_OP_push, v);
    }

    if (vt == AM_COMPILER_VALUE_TYPE_NUMBER ||
        vt == AM_COMPILER_VALUE_TYPE_BOOLEAN ||
        vt == AM_COMPILER_VALUE_TYPE_NULL ||
        vt == AM_COMPILER_VALUE_TYPE_UNDEFINED ||
        vt == AM_COMPILER_VALUE_TYPE_WCHAR) {
        return emit_instruction(ctx, AM_VM_OP_push, v);
    }

    return -1;
}


// 编译一般的值：根据类型生成push/load/loadclosure等指令
static int32_t compile_value(am_compiler_ctx_t *ctx, am_value_t v) {
    if (!ctx) return -1;

    int32_t vt = compiler_value_type(v);
    if (vt == AM_COMPILER_VALUE_TYPE_HANDLE) {
        am_handle_t h = am_value_to_handle(v);
        int32_t kind = compiler_node_kind(ctx, h);
        switch (kind) {
            case AM_COMPILER_NODE_KIND_LAMBDA:
                return emit_instruction(ctx, AM_VM_OP_loadclosure, am_compiler_make_label(ctx, v));
            case AM_COMPILER_NODE_KIND_QUOTE:
            case AM_COMPILER_NODE_KIND_STRING:
                return emit_instruction(ctx, AM_VM_OP_push, v);
            case AM_COMPILER_NODE_KIND_QUASIQUOTE:
                return compile_quasiquote(ctx, h);
            case AM_COMPILER_NODE_KIND_APPLICATION:
            case AM_COMPILER_NODE_KIND_UNQUOTE:
                return compile_application(ctx, h, 0);
            case AM_COMPILER_NODE_KIND_UNQUOTE_SPLICING:
                // unquote-splicing 节点只能作为 quasiquote 的直接子节点被 compile_quasiquote 处理；
                // 出现在其他位置（如独立求值、函数参数等）属于编译错误
                fwprintf(stderr, L"[Compiler] 编译错误: unquote-splicing 仅允许出现在 quasiquote 内\n");
                return -1;
            default:
                return -1;
        }
    }

    if (vt == AM_COMPILER_VALUE_TYPE_SYMBOL) {
        int is_break;
        if (compiler_is_break_continue(v, &is_break) == 0) {
            am_value_t cond_tag, end_tag;
            if (while_tag_stack_top(ctx, &cond_tag, &end_tag) != 0) return -1;
            return emit_instruction(ctx, AM_VM_OP_goto, is_break ? end_tag : cond_tag);
        }
        return emit_instruction(ctx, AM_VM_OP_push, v);
    }

    if (vt == AM_COMPILER_VALUE_TYPE_VARID) {
        if (compiler_is_native_ref(ctx, v) == 0) {
            return emit_instruction(ctx, AM_VM_OP_push, v);
        }
        am_varid_t varid = am_value_to_varid(v);
        if (compiler_builtin_opcode_for_varid(ctx, varid) >= 0) {
            return emit_instruction(ctx, AM_VM_OP_push, v);
        }
        return emit_instruction(ctx, AM_VM_OP_load, v);
    }

    if (vt == AM_COMPILER_VALUE_TYPE_NUMBER ||
        vt == AM_COMPILER_VALUE_TYPE_BOOLEAN ||
        vt == AM_COMPILER_VALUE_TYPE_NULL ||
        vt == AM_COMPILER_VALUE_TYPE_UNDEFINED ||
        vt == AM_COMPILER_VALUE_TYPE_WCHAR) {
        return emit_instruction(ctx, AM_VM_OP_push, v);
    }

    return -1;
}


// 编译一个“结果被丢弃”的表达式：净栈效应 0。
// 设计：纯值（字面量/quote/字符串/lambda 字面量/native/builtin 引用）直接不发射；
//       变量 load 保留（未定义变量仍须报错），随后 pop；应用交给 compile_application(drop=1)。
static int32_t compile_effect(am_compiler_ctx_t *ctx, am_value_t v) {
    if (!ctx) return -1;

    int32_t vt = compiler_value_type(v);
    if (vt == AM_COMPILER_VALUE_TYPE_HANDLE) {
        am_handle_t h = am_value_to_handle(v);
        int32_t kind = compiler_node_kind(ctx, h);
        switch (kind) {
            case AM_COMPILER_NODE_KIND_LAMBDA:
            case AM_COMPILER_NODE_KIND_QUOTE:
            case AM_COMPILER_NODE_KIND_STRING:
                return 0; // 纯值，丢弃即可，无需建立闭包/压栈
            case AM_COMPILER_NODE_KIND_QUASIQUOTE:
                if (compile_quasiquote(ctx, h) != 0) return -1;
                return emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED);
            case AM_COMPILER_NODE_KIND_APPLICATION:
            case AM_COMPILER_NODE_KIND_UNQUOTE:
                return compile_application(ctx, h, 1);
            case AM_COMPILER_NODE_KIND_UNQUOTE_SPLICING:
                fwprintf(stderr, L"[Compiler] 编译错误: unquote-splicing 仅允许出现在 quasiquote 内\n");
                return -1;
            default:
                return -1;
        }
    }

    if (vt == AM_COMPILER_VALUE_TYPE_SYMBOL) {
        int is_break;
        if (compiler_is_break_continue(v, &is_break) == 0) {
            am_value_t cond_tag, end_tag;
            if (while_tag_stack_top(ctx, &cond_tag, &end_tag) != 0) return -1;
            return emit_instruction(ctx, AM_VM_OP_goto, is_break ? end_tag : cond_tag);
        }
        return 0; // 裸 symbol 值丢弃
    }

    if (vt == AM_COMPILER_VALUE_TYPE_VARID) {
        if (compiler_is_native_ref(ctx, v) == 0) return 0;
        am_varid_t varid = am_value_to_varid(v);
        if (compiler_builtin_opcode_for_varid(ctx, varid) >= 0) return 0;
        if (emit_instruction(ctx, AM_VM_OP_load, v) != 0) return -1;
        return emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED);
    }

    if (vt == AM_COMPILER_VALUE_TYPE_NUMBER ||
        vt == AM_COMPILER_VALUE_TYPE_BOOLEAN ||
        vt == AM_COMPILER_VALUE_TYPE_NULL ||
        vt == AM_COMPILER_VALUE_TYPE_UNDEFINED ||
        vt == AM_COMPILER_VALUE_TYPE_WCHAR) {
        return 0;
    }

    return -1;
}


// 编译一个必须留下恰好 1 个值的位置；零效应形式补 push #undefined。
static int32_t compile_value_complete(am_compiler_ctx_t *ctx, am_value_t v) {
    int32_t produces = compiler_check_produces_value(ctx, v);
    if (compile_value(ctx, v) != 0) return -1;
    if (produces != 0) {
        return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
    }
    return 0;
}


// ===============================================================================
// Application 编译
// ===============================================================================

static int32_t compile_application(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length == 0) return 0;

    am_value_t first = am_list_get(ctx->ast->alloc, node, 0);

    // 尾调用判断
    int32_t is_tail = compiler_is_tailcall(ctx, handle);

    // 特殊形式
    if (am_value_is_symbol(first)) {
        am_symbol_t sym = am_value_to_symbol(first);
        if (sym == am_value_to_symbol(AM_VALUE_KW_import))  return 0;
        if (sym == am_value_to_symbol(AM_VALUE_KW_native))  return 0;
        if (sym == am_value_to_symbol(AM_VALUE_KW_define_syntax))  return 0;
        if (sym == am_value_to_symbol(AM_VALUE_KW_let_syntax))     return 0;
        if (sym == am_value_to_symbol(AM_VALUE_KW_letrec_syntax))  return 0;
        if (sym == am_value_to_symbol(AM_VALUE_KW_syntax_rules))   return 0;
        if (sym == am_value_to_symbol(AM_VALUE_KW_begin))   return compile_begin(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_define))  return compile_define(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_set))     return compile_set(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_cond))    return compile_cond(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_if))      return compile_if(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_while))   return compile_while(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_and))     return compile_and(ctx, handle, drop);
        if (sym == am_value_to_symbol(AM_VALUE_KW_or))      return compile_or(ctx, handle, drop);
    }

    // 首项是待求值的 Application：先把运算符求值为栈上的值，再依次求值实参，
    // 最后用 call_dyn/tailcall_dyn 调用。VM 在 C 层把运算符从实参下方取出，
    // 不需要 η 变换的临时 λ / store / load / return；运算符与实参始终是不可变栈值，
    // call/cc 恢复时不会读到被覆盖的临时变量。
    if (am_value_is_handle(first) &&
        compiler_node_kind(ctx, am_value_to_handle(first)) == AM_COMPILER_NODE_KIND_APPLICATION) {
        if (compile_value(ctx, first) != 0) return -1;
        for (size_t i = 1; i < node->length; i++) {
            if (compile_value(ctx, am_list_get(ctx->ast->alloc, node, i)) != 0) return -1;
        }
        uint32_t dyn_opcode = (is_tail == 0) ? AM_VM_OP_tailcall_dyn : AM_VM_OP_call_dyn;
        if (emit_instruction(ctx, dyn_opcode,
                            am_make_value_of_uint((am_uint_t)(node->length - 1))) != 0) {
            return -1;
        }
        if (drop && dyn_opcode == AM_VM_OP_call_dyn) {
            return emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED);
        }
        return 0;
    }

    // 首项是合法的可调用项，包括变量、Native、Builtin、Lambda
    if (am_value_is_handle(first) || am_value_is_varid(first) || am_value_is_symbol(first)) {
        int32_t builtin_opcode = -1;

        // call/cc 与 dynamic-wind 是全局内置变量形式的特殊形式
        if (am_value_is_varid(first)) {
            am_varid_t first_varid = am_value_to_varid(first);

            // 编译期元数检查（工单 #35）：内建过程一律固定元数，参数个数不符是非法程序。
            // 必须在编译实参与生成代码之前拒绝——VM 指令不会自检元数，只会静默污染操作数栈。
            if (compiler_check_builtin_arity(ctx, first_varid, node->length - 1) != 0) return -1;

            // 特殊Builtin：call/cc（下标 34）与 dynamic-wind（下标 36）。
            // 使用编译期 varid 分类缓存，避免每次应用都做字符串比较。
            int32_t builtin_idx = compiler_builtin_index_for_varid(ctx, first_varid);
            if (builtin_idx == 34) {
                if (compile_callcc(ctx, handle) != 0) return -1;
                return drop ? emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED) : 0;
            }
            if (builtin_idx == 36) {
                if (compile_dynamicwind(ctx, handle) != 0) return -1;
                return drop ? emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED) : 0;
            }

            builtin_opcode = (builtin_idx >= 0) ? AM_BUILTIN_OPCODE_MAP[builtin_idx] : -1;
        }

        // 处理参数列表
        for (size_t i = 1; i < node->length; i++) {
            if (compile_value(ctx, am_list_get(ctx->ast->alloc, node, i)) != 0) return -1;
        }

        // 一般Builtin：对应特定VM指令
        if (builtin_opcode >= 0) {
            if (emit_instruction(ctx, (uint32_t)builtin_opcode, AM_VALUE_UNDEFINED) != 0) return -1;
            int32_t residue = compiler_statement_builtin_residue(builtin_opcode);
            if (drop) {
                // 语句位置：弹掉指令执行后仍残留在栈上的参数（如 write 的 2 个参数），
                // 但不补 push #undefined。
                for (int32_t k = 0; k < residue; k++) {
                    if (emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED) != 0) return -1;
                }
                if (residue < 0) {
                    // 表达式型内建：指令自身净 +1，丢弃结果
                    return emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED);
                }
                return 0;
            }
            // 值位置：语句型内建（display/newline/push/set_item!/read/write/fork）补偿弹残留并
            // push #undefined，使调用形式净 +1（单值纪律）
            return compiler_emit_statement_builtin_compensation(ctx, builtin_opcode);
        }

        uint32_t call_opcode = (is_tail == 0) ? AM_VM_OP_tailcall : AM_VM_OP_call;

        if (am_value_is_handle(first) &&
            compiler_node_kind(ctx, am_value_to_handle(first)) == AM_COMPILER_NODE_KIND_LAMBDA) {
            if (emit_instruction(ctx, call_opcode, am_compiler_make_label(ctx, first)) != 0) return -1;
        }
        else if (am_value_is_varid(first)) {
            if (emit_instruction(ctx, call_opcode, first) != 0) return -1;
        }
        else {
            return -1;
        }
        // 记录调用点实参数：静态栈深分析据此把后继深度算成 d - argc + 1（含变量/native 目标）。
        compiler_note_call_argc(ctx, node->length - 1);

        if (drop && call_opcode == AM_VM_OP_call) {
            return emit_instruction(ctx, AM_VM_OP_pop, AM_VALUE_UNDEFINED);
        }
        return 0;
    }

    return -1;
}


// ===============================================================================
// Lambda 编译
// ===============================================================================

static int32_t compile_lambda(am_compiler_ctx_t *ctx, am_handle_t handle) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);

    // 定位lambda开始标签
    if (am_compiler_locate_label(ctx, am_make_value_of_handle(handle), ctx->icount) != 0) return -1;

    // 登记 λ 代码区间（帧分析用）
    uint32_t region_flags = 0;
    // 顶层 λ 把柄已在 am_compile_all 入口解析并缓存，此处不再做全堆扫描。
    am_handle_t top_hd = ctx->top_lambda_handle;
    if (top_hd != AM_HANDLE_NULL && top_hd == handle) region_flags |= AM_FRAME_FLAG_TOP;
    size_t region = compiler_region_begin(ctx, handle, (uint32_t)compiler_lambda_param_count(node),
                                          region_flags);
    if (region == SIZE_MAX) return -1;
    size_t saved_region = ctx->current_lambda_region;
    ctx->current_lambda_region = region;

    // 按参数列表逆序，插入store指令
    am_uint_t n_param = compiler_lambda_param_count(node);
    for (am_int_t i = (am_int_t)n_param - 1; i >= 0; i--) {
        am_value_t param = am_list_get(ctx->ast->alloc, node, (size_t)(2 + i));
        if (emit_instruction(ctx, AM_VM_OP_store, param) != 0) return -1;
    }

    // 逐个编译函数体（单值纪律：非末尾表达式的结果立即pop；空函数体兑底产出 #undefined；
    // 由此任何函数返回恰好 1 个值）
    size_t body_begin = 2 + n_param;
    if (node->length <= body_begin) {
        if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED) != 0) return -1;
    }
    for (size_t i = body_begin; i < node->length; i++) {
        am_value_t child = node->children[i];
        if (i < node->length - 1) {
            // 非末尾表达式按“结果丢弃”编译：净栈效应 0，不再 push 后再 pop
            if (compile_effect(ctx, child) != 0) return -1;
        }
        else {
            // 末尾表达式必须留下 1 个值作为函数返回值
            if (compile_value_complete(ctx, child) != 0) return -1;
        }
    }

    ctx->current_lambda_region = saved_region;
    compiler_region_end(ctx, region);

    return emit_instruction(ctx, AM_VM_OP_return, AM_VALUE_UNDEFINED);
}


// ===============================================================================
// 特殊形式编译
// ===============================================================================

static int32_t compile_callcc(am_compiler_ctx_t *ctx, am_handle_t handle) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length < 2) return -1;

    am_value_t thunk = am_list_get(ctx->ast->alloc, node, 1);

    // 用于标识此call/cc的唯一标签
    am_value_t thunk_label = am_compiler_make_label(ctx, thunk);
    am_varid_t cont_varid = am_compiler_make_temp_varid(ctx, L"CC", thunk_label,
                                                         ctx->unique_id_counter++);
    if (cont_varid == SIZE_MAX) return -1;
    am_value_t cont_idx = am_make_value_of_varid(cont_varid);

    // capturecc cont_varid
    if (emit_instruction(ctx, AM_VM_OP_capturecc, cont_idx) != 0) return -1;
    // load cont_varid
    if (emit_instruction(ctx, AM_VM_OP_load, cont_idx) != 0) return -1;

    // 调用thunk（实参恰为 1 个：刚捕获的续体）
    if (am_value_is_handle(thunk) && compiler_node_kind(ctx, am_value_to_handle(thunk)) == AM_COMPILER_NODE_KIND_LAMBDA) {
        if (emit_instruction(ctx, AM_VM_OP_call, am_compiler_make_label(ctx, thunk)) != 0) return -1;
    }
    else if (am_value_is_varid(thunk)) {
        if (emit_instruction(ctx, AM_VM_OP_call, thunk) != 0) return -1;
    }
    else {
        return -1;
    }
    compiler_note_call_argc(ctx, 1);

    // 续体返回点标签
    am_value_t cont_label = am_compiler_make_label(ctx, cont_idx);
    (void)cont_label;
    return am_compiler_locate_label(ctx, cont_idx, ctx->icount);
}


static int32_t compile_dynamicwind(am_compiler_ctx_t *ctx, am_handle_t handle) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length != 4) return -1;

    am_value_t before = am_list_get(ctx->ast->alloc, node, 1);
    am_value_t thunk  = am_list_get(ctx->ast->alloc, node, 2);
    am_value_t after  = am_list_get(ctx->ast->alloc, node, 3);

    if (compile_value(ctx, before) != 0) return -1;
    if (compile_value(ctx, thunk) != 0) return -1;
    if (compile_value(ctx, after) != 0) return -1;

    if (emit_instruction(ctx, AM_VM_OP_dynamicwind, AM_VALUE_UNDEFINED) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_dynamicwind_after_before, AM_VALUE_UNDEFINED) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_dynamicwind_before_after, AM_VALUE_UNDEFINED) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_dynamicwind_done, AM_VALUE_UNDEFINED) != 0) return -1;
    return 0;
}


static int32_t compile_define(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length < 3) return -1;

    am_value_t left = am_list_get(ctx->ast->alloc, node, 1);
    am_value_t right = am_list_get(ctx->ast->alloc, node, 2);

    if (!am_value_is_varid(left)) return -1;

    // 编译右值：lambda节点直接push其标签，其他按普通值编译
    if (am_value_is_handle(right) && compiler_node_kind(ctx, am_value_to_handle(right)) == AM_COMPILER_NODE_KIND_LAMBDA) {
        if (emit_instruction(ctx, AM_VM_OP_push, am_compiler_make_label(ctx, right)) != 0) return -1;
    }
    else {
        if (compile_value(ctx, right) != 0) return -1;
    }

    if (emit_instruction(ctx, AM_VM_OP_store, left) != 0) return -1;
    if (drop) return 0;
    // 值位置：define 作为语句形式，其值统一为 #undefined（净 +1）
    return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
}


static int32_t compile_set(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length < 3) return -1;

    am_value_t left = am_list_get(ctx->ast->alloc, node, 1);
    am_value_t right = am_list_get(ctx->ast->alloc, node, 2);

    if (!am_value_is_varid(left)) return -1;

    // 编译右值：lambda节点生成闭包实例，其他按普通值编译
    if (am_value_is_handle(right) && compiler_node_kind(ctx, am_value_to_handle(right)) == AM_COMPILER_NODE_KIND_LAMBDA) {
        if (emit_instruction(ctx, AM_VM_OP_loadclosure, am_compiler_make_label(ctx, right)) != 0) return -1;
    }
    else {
        if (compile_value(ctx, right) != 0) return -1;
    }

    if (emit_instruction(ctx, AM_VM_OP_set, left) != 0) return -1;
    if (drop) return 0;
    // 值位置：set! 作为语句形式，其值统一为 #undefined（净 +1）
    return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
}


// 编译begin节点：依次求值并保留最后一个表达式的结果
// 单值纪律：非末尾子表达式的结果立即pop；空begin产出 #undefined（净 +1）
static int32_t compile_begin(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length <= 1) {
        if (drop) return 0;
        return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
    }

    for (size_t i = 1; i < node->length; i++) {
        am_value_t child = am_list_get(ctx->ast->alloc, node, i);
        if (i < node->length - 1) {
            if (compile_effect(ctx, child) != 0) return -1;
        }
        else if (drop) {
            if (compile_effect(ctx, child) != 0) return -1;
        }
        else {
            if (compile_value_complete(ctx, child) != 0) return -1;
        }
    }
    return 0;
}


static int32_t compile_cond(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    size_t n = node->length;
    if (n < 2) return -1;

    // COND_END 标签：使用临时变量作为索引，确保同一 cond 的结束标签唯一
    am_varid_t end_lbl_varid = am_compiler_make_temp_varid(
        ctx, L"COND_END", am_make_value_of_handle(handle), 0);
    if (end_lbl_varid == SIZE_MAX) return -1;
    am_value_t end_lbl_idx = am_make_value_of_varid(end_lbl_varid);
    am_value_t end_lbl = am_compiler_make_label(ctx, end_lbl_idx);

    // COND_MISS 标签：全部谓词落空（无 else）时的落入点。
    // 单值纪律：落空路径压入 #undefined 作为 cond 的值（原为“未规定”），使命中与落空路径净效应均为 +1。
    am_varid_t miss_lbl_varid = am_compiler_make_temp_varid(
        ctx, L"COND_MISS", am_make_value_of_handle(handle), 1);
    if (miss_lbl_varid == SIZE_MAX) return -1;
    am_value_t miss_lbl_idx = am_make_value_of_varid(miss_lbl_varid);
    am_value_t miss_lbl = am_compiler_make_label(ctx, miss_lbl_idx);

    for (size_t i = 1; i < n; i++) {
        // 插入分支开始标签（第一个分支的标签实际上不会被引用，但为统一逻辑仍定位）
        am_varid_t branch_lbl_varid = am_compiler_make_temp_varid(
            ctx, L"COND_BRANCH", am_make_value_of_handle(handle), i);
        if (branch_lbl_varid == SIZE_MAX) return -1;
        am_value_t branch_lbl_idx = am_make_value_of_varid(branch_lbl_varid);
        am_value_t branch_lbl = am_compiler_make_label(ctx, branch_lbl_idx);
        (void)branch_lbl;
        if (am_compiler_locate_label(ctx, branch_lbl_idx, ctx->icount) != 0) return -1;

        am_value_t clause_handle = am_list_get(ctx->ast->alloc, node, i);
        if (!am_value_is_handle(clause_handle)) return -1;
        am_value_t clause_val = am_ast_get_node(ctx->ast, am_value_to_handle(clause_handle));
        if (!am_value_is_ptr(clause_val)) return -1;
        am_list_t *clause = (am_list_t *)am_value_to_ptr(clause_val);
        if (clause->length < 2) return -1;

        am_value_t predicate = am_list_get(ctx->ast->alloc, clause, 0);
        am_value_t branch = am_list_get(ctx->ast->alloc, clause, 1);

        int32_t is_else = am_value_is_symbol(predicate) &&
                          am_value_to_symbol(predicate) == am_value_to_symbol(AM_VALUE_KW_else);

        if (!is_else) {
            if (compile_predicate(ctx, predicate) != 0) return -1;
            if (i == n - 1) {
                // 最后一个子句（无 else）：谓词为假则进入落空路径
                if (emit_instruction(ctx, AM_VM_OP_iffalse, miss_lbl) != 0) return -1;
            }
            else {
                am_varid_t next_branch_lbl_varid = am_compiler_make_temp_varid(
                    ctx, L"COND_BRANCH", am_make_value_of_handle(handle), i + 1);
                if (next_branch_lbl_varid == SIZE_MAX) return -1;
                am_value_t next_branch_lbl_idx = am_make_value_of_varid(next_branch_lbl_varid);
                am_value_t next_branch_lbl = am_compiler_make_label(ctx, next_branch_lbl_idx);
                if (emit_instruction(ctx, AM_VM_OP_iffalse, next_branch_lbl) != 0) return -1;
            }
        }

        if (drop) {
            if (compile_effect(ctx, branch) != 0) return -1;
        }
        else {
            if (compile_value_complete(ctx, branch) != 0) return -1;
        }

        if (is_else) {
            // else 子句恒命中：落空路径不可达，无需补值，直接定位 end
            return am_compiler_locate_label(ctx, end_lbl_idx, ctx->icount);
        }

        // 命中路径跳过“落空补值”代码，直接到达公共结束点
        if (emit_instruction(ctx, AM_VM_OP_goto, end_lbl) != 0) return -1;

        if (i == n - 1) {
            // 落空路径：全部谓词为假且无 else。
            // 值位置补 #undefined；语句位置无需任何值。
            if (am_compiler_locate_label(ctx, miss_lbl_idx, ctx->icount) != 0) return -1;
            if (!drop && emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED) != 0) return -1;
            return am_compiler_locate_label(ctx, end_lbl_idx, ctx->icount);
        }
    }

    return 0;
}


static int32_t compile_if(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length < 3) return -1; // 至少需要predicate和true分支

    am_value_t predicate = am_list_get(ctx->ast->alloc, node, 1);
    am_value_t true_branch = am_list_get(ctx->ast->alloc, node, 2);

    // 常量条件折叠：只编译被选中的分支，省去 predicate 求值与跳转。
    int32_t const_truth = compiler_const_truth(ctx, predicate);
    if (const_truth >= 0) {
        int32_t take_true = (const_truth != 0);
        if (!take_true && node->length <= 3) {
            // 单臂 if 且条件为假：没有 true 分支，也没有 false 分支
            if (drop) return 0;
            return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
        }
        am_value_t branch = take_true ? true_branch : am_list_get(ctx->ast->alloc, node, 3);
        if (drop) return compile_effect(ctx, branch);
        return compile_value_complete(ctx, branch);
    }

    size_t uid = ctx->unique_id_counter;
    ctx->unique_id_counter += 2;
    am_value_t true_label_idx = am_make_value_of_uint(uid);
    am_value_t true_label = am_compiler_make_label(ctx, true_label_idx);
    am_value_t end_label_idx = am_make_value_of_uint(uid + 1);
    am_value_t end_label = am_compiler_make_label(ctx, end_label_idx);

    if (compile_predicate(ctx, predicate) != 0) return -1;

    if (node->length > 3) {
        am_value_t false_branch = am_list_get(ctx->ast->alloc, node, 3);
        if (emit_instruction(ctx, AM_VM_OP_iftrue, true_label) != 0) return -1;
        if (drop) {
            if (compile_effect(ctx, false_branch) != 0) return -1;
        }
        else {
            if (compile_value_complete(ctx, false_branch) != 0) return -1;
        }
        if (emit_instruction(ctx, AM_VM_OP_goto, end_label) != 0) return -1;
        if (am_compiler_locate_label(ctx, true_label_idx, ctx->icount) != 0) return -1;
        if (drop) {
            if (compile_effect(ctx, true_branch) != 0) return -1;
        }
        else {
            if (compile_value_complete(ctx, true_branch) != 0) return -1;
        }
    }
    else if (drop) {
        // 语句位置的单臂 if：假分支直接跳到 end，不需要 #undefined 与额外 goto。
        if (emit_instruction(ctx, AM_VM_OP_iffalse, end_label) != 0) return -1;
        if (compile_effect(ctx, true_branch) != 0) return -1;
    }
    else {
        // 值位置单臂 if：假分支路径压入 #undefined，使两个分支净效应均为 +1。
        if (emit_instruction(ctx, AM_VM_OP_iffalse, true_label) != 0) return -1;
        if (compile_value_complete(ctx, true_branch) != 0) return -1;
        if (emit_instruction(ctx, AM_VM_OP_goto, end_label) != 0) return -1;
        if (am_compiler_locate_label(ctx, true_label_idx, ctx->icount) != 0) return -1;
        if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED) != 0) return -1;
    }

    return am_compiler_locate_label(ctx, end_label_idx, ctx->icount);
}


static int32_t compile_while(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    if (node->length < 3) return -1;

    // 条件恒假：循环体永不执行，值位置仍保证 +1。
    if (compiler_const_truth(ctx, am_list_get(ctx->ast->alloc, node, 1)) == 0) {
        if (drop) return 0;
        return emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED);
    }

    size_t uid = ctx->unique_id_counter;
    ctx->unique_id_counter += 2;
    am_value_t cond_label_idx = am_make_value_of_uint(uid);
    am_value_t cond_label = am_compiler_make_label(ctx, cond_label_idx);
    am_value_t end_label_idx = am_make_value_of_uint(uid + 1);
    am_value_t end_label = am_compiler_make_label(ctx, end_label_idx);

    if (while_tag_stack_push(ctx, cond_label, end_label) != 0) return -1;

    if (am_compiler_locate_label(ctx, cond_label_idx, ctx->icount) != 0) return -1;
    if (compile_predicate(ctx, am_list_get(ctx->ast->alloc, node, 1)) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_iffalse, end_label) != 0) return -1;
    // 循环体每个表达式按“结果丢弃”编译，消灭逐迭代的栈累积；
    // break/continue 编译为 goto，不产生值。
    for (size_t i = 2; i < node->length; i++) {
        am_value_t child = am_list_get(ctx->ast->alloc, node, i);
        if (compile_effect(ctx, child) != 0) return -1;
    }
    if (emit_instruction(ctx, AM_VM_OP_goto, cond_label) != 0) return -1;
    if (am_compiler_locate_label(ctx, end_label_idx, ctx->icount) != 0) return -1;
    if (!drop) {
        // 值位置：while 作为语句形式，其值统一为 #undefined，净 +1
        if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_UNDEFINED) != 0) return -1;
    }

    return while_tag_stack_pop(ctx);
}


static int32_t compile_and(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    size_t n = node->length;

    size_t uid = ctx->unique_id_counter;
    ctx->unique_id_counter += 2;
    am_value_t end_label_idx = am_make_value_of_uint(uid);
    am_value_t end_label = am_compiler_make_label(ctx, end_label_idx);
    am_value_t false_label_idx = am_make_value_of_uint(uid + 1);
    am_value_t false_label = am_compiler_make_label(ctx, false_label_idx);

    for (size_t i = 1; i < n; i++) {
        if (compile_value(ctx, am_list_get(ctx->ast->alloc, node, i)) != 0) return -1;
        if (emit_instruction(ctx, AM_VM_OP_iffalse, false_label) != 0) return -1;
    }

    if (drop) {
        // 语句位置：结果丢弃，短路为假时直接到达 false_label，无需 true/false 常量与 goto。
        return am_compiler_locate_label(ctx, false_label_idx, ctx->icount);
    }

    if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_TRUE) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_goto, end_label) != 0) return -1;
    if (am_compiler_locate_label(ctx, false_label_idx, ctx->icount) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_FALSE) != 0) return -1;
    return am_compiler_locate_label(ctx, end_label_idx, ctx->icount);
}


static int32_t compile_or(am_compiler_ctx_t *ctx, am_handle_t handle, int32_t drop) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);
    size_t n = node->length;

    size_t uid = ctx->unique_id_counter;
    ctx->unique_id_counter += 2;
    am_value_t end_label_idx = am_make_value_of_uint(uid);
    am_value_t end_label = am_compiler_make_label(ctx, end_label_idx);
    am_value_t true_label_idx = am_make_value_of_uint(uid + 1);
    am_value_t true_label = am_compiler_make_label(ctx, true_label_idx);

    for (size_t i = 1; i < n; i++) {
        if (compile_value(ctx, am_list_get(ctx->ast->alloc, node, i)) != 0) return -1;
        if (emit_instruction(ctx, AM_VM_OP_iftrue, true_label) != 0) return -1;
    }

    if (drop) {
        // 语句位置：结果丢弃，短路为真时直接到达 true_label，无需 true/false 常量与 goto。
        return am_compiler_locate_label(ctx, true_label_idx, ctx->icount);
    }

    if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_FALSE) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_goto, end_label) != 0) return -1;
    if (am_compiler_locate_label(ctx, true_label_idx, ctx->icount) != 0) return -1;
    if (emit_instruction(ctx, AM_VM_OP_push, AM_VALUE_TRUE) != 0) return -1;
    return am_compiler_locate_label(ctx, end_label_idx, ctx->icount);
}


static int32_t compile_quasiquote(am_compiler_ctx_t *ctx, am_handle_t handle) {
    am_value_t node_val = am_ast_get_node(ctx->ast, handle);
    if (!am_value_is_ptr(node_val)) return -1;
    am_list_t *node = (am_list_t *)am_value_to_ptr(node_val);

    for (size_t i = 0; i < node->length; i++) {
        am_value_t child = am_list_get(ctx->ast->alloc, node, i);
        int32_t vt = compiler_value_type(child);

        if (vt == AM_COMPILER_VALUE_TYPE_HANDLE) {
            int32_t kind = compiler_node_kind(ctx, am_value_to_handle(child));
            if (kind == AM_COMPILER_NODE_KIND_APPLICATION ||
                kind == AM_COMPILER_NODE_KIND_UNQUOTE) {
                if (compile_application(ctx, am_value_to_handle(child), 0) != 0) return -1;
            }
            else if (kind == AM_COMPILER_NODE_KIND_UNQUOTE_SPLICING) {
                // ,@X：取其唯一子节点，按 unquote 内容语义编译，再发射 splice 指令打包，
                // 由 op_concat 在拼表时将其元素展平并入结果列表
                am_value_t spl_node_val = am_ast_get_node(ctx->ast, am_value_to_handle(child));
                if (!am_value_is_ptr(spl_node_val)) return -1;
                am_list_t *spl_node = (am_list_t *)am_value_to_ptr(spl_node_val);
                if (spl_node->length != 1) return -1; // splicing 节点有且仅有一个子节点
                am_value_t inner = am_list_get(ctx->ast->alloc, spl_node, 0);
                int32_t ivt = compiler_value_type(inner);
                if (ivt == AM_COMPILER_VALUE_TYPE_HANDLE) {
                    int32_t ikind = compiler_node_kind(ctx, am_value_to_handle(inner));
                    if (ikind == AM_COMPILER_NODE_KIND_APPLICATION ||
                        ikind == AM_COMPILER_NODE_KIND_UNQUOTE) {
                        if (compile_application(ctx, am_value_to_handle(inner), 0) != 0) return -1;
                    }
                    else {
                        if (emit_instruction(ctx, AM_VM_OP_push, inner) != 0) return -1;
                    }
                }
                else if (ivt == AM_COMPILER_VALUE_TYPE_VARID) {
                    if (compiler_is_native_ref(ctx, inner) == 0) {
                        if (emit_instruction(ctx, AM_VM_OP_push, inner) != 0) return -1;
                    }
                    else {
                        if (emit_instruction(ctx, AM_VM_OP_load, inner) != 0) return -1;
                    }
                }
                else if (ivt == AM_COMPILER_VALUE_TYPE_NUMBER ||
                         ivt == AM_COMPILER_VALUE_TYPE_BOOLEAN ||
                         ivt == AM_COMPILER_VALUE_TYPE_NULL ||
                         ivt == AM_COMPILER_VALUE_TYPE_UNDEFINED ||
                         ivt == AM_COMPILER_VALUE_TYPE_WCHAR ||
                         ivt == AM_COMPILER_VALUE_TYPE_SYMBOL) {
                    if (emit_instruction(ctx, AM_VM_OP_push, inner) != 0) return -1;
                }
                else {
                    return -1;
                }
                if (emit_instruction(ctx, AM_VM_OP_splice, AM_VALUE_UNDEFINED) != 0) return -1;
            }
            else if (kind == AM_COMPILER_NODE_KIND_QUASIQUOTE) {
                if (compile_quasiquote(ctx, am_value_to_handle(child)) != 0) return -1;
            }
            else {
                if (emit_instruction(ctx, AM_VM_OP_push, child) != 0) return -1;
            }
        }
        else if (vt == AM_COMPILER_VALUE_TYPE_SYMBOL) {
            int is_break;
            if (compiler_is_break_continue(child, &is_break) == 0) return -1;
            if (emit_instruction(ctx, AM_VM_OP_push, child) != 0) return -1;
        }
        else if (vt == AM_COMPILER_VALUE_TYPE_VARID) {
            if (compiler_is_native_ref(ctx, child) == 0) {
                if (emit_instruction(ctx, AM_VM_OP_push, child) != 0) return -1;
            }
            else {
                if (emit_instruction(ctx, AM_VM_OP_load, child) != 0) return -1;
            }
        }
        else if (vt == AM_COMPILER_VALUE_TYPE_NUMBER ||
                 vt == AM_COMPILER_VALUE_TYPE_BOOLEAN ||
                 vt == AM_COMPILER_VALUE_TYPE_NULL ||
                 vt == AM_COMPILER_VALUE_TYPE_UNDEFINED ||
                 vt == AM_COMPILER_VALUE_TYPE_WCHAR) {
            if (emit_instruction(ctx, AM_VM_OP_push, child) != 0) return -1;
        }
        else {
            return -1;
        }
    }

    if (emit_instruction(ctx, AM_VM_OP_push, am_make_value_of_uint((am_uint_t)node->length)) != 0) return -1;
    return emit_instruction(ctx, AM_VM_OP_concat, AM_VALUE_UNDEFINED);
}


// ===============================================================================
// opstack 最大深度的静态分析
// ===============================================================================

// 分析上下文：记录一个函数入口点（iaddr）及其初始栈深度
typedef struct compiler_depth_entry_t {
    am_iaddr_t iaddr;
    size_t init_depth;
} compiler_depth_entry_t;


// 单条指令对操作数栈的净影响（保守估计）。
// 返回值：正数表示压栈，负数表示出栈，0 表示不变。
static int32_t compiler_stack_effect(am_compiler_ctx_t *ctx, am_iaddr_t iaddr) {
    if (!ctx || iaddr >= ctx->icount) return 0;

    uint32_t op = ctx->ilcode[iaddr].opcode;
    switch (op) {
        case AM_VM_OP_nop:         return 0;
        case AM_VM_OP_store:       return -1;
        case AM_VM_OP_load:        return 1;
        case AM_VM_OP_loadclosure: return 1;
        case AM_VM_OP_push:        return 1;
        case AM_VM_OP_pop:         return -1;
        case AM_VM_OP_swap:        return 0;
        case AM_VM_OP_set:         return -1;
        case AM_VM_OP_call:        return 0;
        // 槽位寻址指令只在帧分析（am_frame_analysis）之后出现，而栈深分析在其之前运行，
        // 正常情况下不会命中；这里显式登记实际效应，避免将来流水线调整后落入 default 被静默按 0 估计。
        case AM_VM_OP_load_slot:   return 1;
        case AM_VM_OP_store_slot:  return -1;
        case AM_VM_OP_set_slot:    return -1;
        case AM_VM_OP_call_slot:   return 0;
        case AM_VM_OP_tailcall_slot: return 0;
        case AM_VM_OP_callnative:  return 0;
        case AM_VM_OP_tailcall:    return 0;
        case AM_VM_OP_return:      return 0;
        case AM_VM_OP_capturecc:   return 0;
        case AM_VM_OP_iftrue:      return -1;
        case AM_VM_OP_iffalse:     return -1;
        case AM_VM_OP_goto:        return 0;
        case AM_VM_OP_read:        return 0;  // 已废弃：空操作
        case AM_VM_OP_write:       return 0;  // 已废弃：空操作
        case AM_VM_OP_pause:       return 0;
        case AM_VM_OP_halt:        return 0;
        case AM_VM_OP_fork:        return 0;  // 已废弃：执行即报错
        case AM_VM_OP_display:     return -1; // 弹 1 压 0
        case AM_VM_OP_newline:     return 0;
        case AM_VM_OP_add:
        case AM_VM_OP_sub:
        case AM_VM_OP_mul:
        case AM_VM_OP_div:
        case AM_VM_OP_mod:
        case AM_VM_OP_pow:
        case AM_VM_OP_eq:
        case AM_VM_OP_eqv:
        case AM_VM_OP_equal:
        case AM_VM_OP_ge:
        case AM_VM_OP_le:
        case AM_VM_OP_gt:
        case AM_VM_OP_lt:
        case AM_VM_OP_and:
        case AM_VM_OP_or:
        case AM_VM_OP_cons:
        case AM_VM_OP_get_item:
            return -1;
        case AM_VM_OP_list_push:
            return -2; // 弹 2 压 0
        case AM_VM_OP_not:
        case AM_VM_OP_isnull:
        case AM_VM_OP_isundef:
        case AM_VM_OP_isatom:
        case AM_VM_OP_islist:
        case AM_VM_OP_isnumber:
        case AM_VM_OP_isnan:
        case AM_VM_OP_typeof:
        case AM_VM_OP_car:
        case AM_VM_OP_cdr:
        case AM_VM_OP_list_pop:
        case AM_VM_OP_length:
        case AM_VM_OP_duplicate:
            return 0;
        case AM_VM_OP_set_item:
            return -3; // 弹 3 压 0
        case AM_VM_OP_concat: {
            // 弹栈顶 count 再弹 count 个元素、压 1 个列表 = 净 -count。
            // compile_quasiquote 恒在 concat 紧邻前一条指令发射 push <count>，可精确读出；
            // 若不满足该形态（防御），回退为保守估计 -1。
            if (iaddr >= 1 && ctx->ilcode[iaddr - 1].opcode == AM_VM_OP_push &&
                am_value_is_uint(ctx->ilcode[iaddr - 1].operand)) {
                return -(int32_t)am_value_to_uint(ctx->ilcode[iaddr - 1].operand);
            }
            return -1;
        }
        case AM_VM_OP_splice:
            return 0; // 弹 1 压 1，栈深不变
        case AM_VM_OP_dynamicwind:
            return -3; // 弹 3 闭包
        case AM_VM_OP_dynamicwind_after_before:
            return 0;  // 截回 base 后调用 thunk
        case AM_VM_OP_dynamicwind_before_after:
            return 0;  // 截回 base、保存 thunk 结果后调用 after
        case AM_VM_OP_dynamicwind_done:
            return 1;  // 截回 base 后压回保存的结果
        case AM_VM_OP_wind:
            return 0;
        case AM_VM_OP_call_dyn:
        case AM_VM_OP_tailcall_dyn:
            return 0; // 实参个数由分析器从 operand 精确读取
        default:
            return 0;
    }
}


static int32_t compiler_depth_add_entry(am_allocator_t *alloc, compiler_depth_entry_t **entries,
                                         size_t *count, size_t *capacity,
                                         uint8_t *seen, size_t icount,
                                         am_iaddr_t iaddr, size_t init_depth) {
    if (iaddr == SIZE_MAX || iaddr >= icount) return 0;

    // 用 iaddr 直接索引去重：每个入口只加入一次，避免 O(入口数²) 的线性去重。
    if (seen[iaddr]) return 0;
    seen[iaddr] = 1;

    if (*count >= *capacity) {
        size_t new_cap = *capacity ? *capacity * 2 : 16;
        compiler_depth_entry_t *new_entries = (compiler_depth_entry_t *)am_realloc(
            alloc, *entries, new_cap * sizeof(compiler_depth_entry_t));
        if (!new_entries) return -1;
        *entries = new_entries;
        *capacity = new_cap;
    }

    (*entries)[*count].iaddr = iaddr;
    (*entries)[*count].init_depth = init_depth;
    (*count)++;
    return 0;
}


typedef struct {
    am_iaddr_t iaddr;
    size_t depth;
} compiler_depth_frame_t;


// DFS 深度的硬上限：净压栈的回边（循环携栈增长，或多参 native 调用被保守估计时）
// 会让抽象深度无界增长，超过该上限即停止跟随该路径。
// 由于单条指令的净效应最大为 +1，任何超过上限的路径必然先经过"恰好等于上限"的状态，
// 因此"global_max 达到上限"等价于"本次分析的结果已经饱和"：之后不可能算出更大的值。
// 见 compiler_depth_search 中的饱和提前返回：它只砍掉不影响返回值的探索。
#define COMPILER_DEPTH_LIMIT(ctx) ((size_t)(ctx)->icount + 16)


// 显式 DFS 栈：按需增长。相比固定 icount*4，避免为小控制流预留几十 MB。
static int32_t compiler_depth_grow(am_compiler_ctx_t *ctx, compiler_depth_frame_t **stack,
                                   size_t *capacity) {
    size_t new_cap = *capacity ? *capacity * 2 : 64;
    if (new_cap <= *capacity) return -1;
    compiler_depth_frame_t *p = (compiler_depth_frame_t *)am_realloc(
        ctx->ast->alloc, *stack, new_cap * sizeof(compiler_depth_frame_t));
    if (!p) return -1;
    *stack = p;
    *capacity = new_cap;
    return 0;
}


static int32_t compiler_depth_search(am_compiler_ctx_t *ctx, am_iaddr_t entry, size_t init_depth,
                                      size_t *best_depth, size_t *global_max,
                                      compiler_depth_frame_t **pstack, size_t *pstack_capacity,
                                      uint32_t *stamp, uint32_t gen) {
    if (!ctx || entry >= ctx->icount) return 0;

    size_t stack_top = 0;
    if (*pstack_capacity == 0 && compiler_depth_grow(ctx, pstack, pstack_capacity) != 0) {
        return -1;
    }
    (*pstack)[stack_top].iaddr = entry;
    (*pstack)[stack_top].depth = init_depth;
    stack_top++;

    while (stack_top > 0) {
        compiler_depth_frame_t frame = (*pstack)[--stack_top];
        am_iaddr_t iaddr = frame.iaddr;
        size_t depth = frame.depth;

        if (iaddr >= ctx->icount) continue;
        if (stamp[iaddr] == gen && depth <= best_depth[iaddr]) continue;
        // 防止循环体净压栈导致无限展开：深度超过指令数时停止跟随该路径
        if (depth > COMPILER_DEPTH_LIMIT(ctx)) continue;

        stamp[iaddr] = gen;
        best_depth[iaddr] = depth;
        if (depth > *global_max) *global_max = depth;

        // 结果已饱和：立刻结束本次搜索。返回的 global_max 与"跑满全程"完全一致，
        // 但避免继续把工作栈撑到 O(icount × 上限) 帧（曾使 34k 指令的 markdown
        // 需求 8MB 连续块）。饱和判定必须是 >=（深度每步最多 +1，到达上限即封顶）。
        if (*global_max >= COMPILER_DEPTH_LIMIT(ctx)) return 0;

        uint32_t op = ctx->ilcode[iaddr].opcode;
        int32_t effect = compiler_stack_effect(ctx, iaddr);
        size_t next_depth;
        if (effect >= 0) {
            next_depth = depth + (size_t)effect;
        }
        else {
            size_t abs_effect = (size_t)(-effect);
            next_depth = (depth >= abs_effect) ? depth - abs_effect : 0;
        }

        // 辅助宏：将后继状态压栈；仅在栈满时扩容，失败则向上返回 -1。
        #define DEPTH_PUSH(addr, d) do { \
            if (stack_top >= *pstack_capacity) { \
                if (compiler_depth_grow(ctx, pstack, pstack_capacity) != 0) return -1; \
            } \
            (*pstack)[stack_top].iaddr = (addr); \
            (*pstack)[stack_top].depth = (d); \
            stack_top++; \
        } while (0)

        switch (op) {
            case AM_VM_OP_goto: {
                am_iaddr_t target = am_compiler_parse_label_to_iaddr(ctx, ctx->ilcode[iaddr].operand);
                if (target != SIZE_MAX) DEPTH_PUSH(target, next_depth);
                break;
            }
            case AM_VM_OP_iftrue:
            case AM_VM_OP_iffalse: {
                am_iaddr_t target = am_compiler_parse_label_to_iaddr(ctx, ctx->ilcode[iaddr].operand);
                if (target != SIZE_MAX) DEPTH_PUSH(target, next_depth);
                DEPTH_PUSH(iaddr + 1, next_depth);
                break;
            }
            case AM_VM_OP_call:
            case AM_VM_OP_call_slot: {
                // 不进入被调用函数。单值纪律下任何函数返回恰好 1 个值（net ≡ 1），
                // 故 call 的后继深度 = 调用点深度 - argc + 1。
                // argc 优先取自发射时登记的侧表（对所有目标形态都精确，含变量/native）；
                // 侧表未登记时，对 label/iaddr 可解析的直接调用，用被调方序言的 store 串长度估计；
                // 两者都不可得时退回效应 0（与历史行为等价，保守）。
                size_t cont_depth = next_depth;
                size_t argc = 0;
                int has_argc = 0;
                if (ctx->call_argc && iaddr < ctx->icount &&
                    ctx->call_argc[iaddr] != AM_COMPILER_CALL_ARGC_UNKNOWN) {
                    argc = (size_t)ctx->call_argc[iaddr];
                    has_argc = 1;
                }
                if (!has_argc) {
                    am_value_t target_op = ctx->ilcode[iaddr].operand;
                    am_iaddr_t target = SIZE_MAX;
                    if (am_value_is_label(target_op)) {
                        target = am_compiler_parse_label_to_iaddr(ctx, target_op);
                    }
                    else if (am_value_is_iaddr(target_op)) {
                        target = am_value_to_iaddr(target_op);
                    }
                    if (target != SIZE_MAX && target < ctx->icount) {
                        for (am_iaddr_t j = target; j < ctx->icount &&
                             ctx->ilcode[j].opcode == AM_VM_OP_store; j++) {
                            argc++;
                        }
                        has_argc = 1;
                    }
                }
                if (has_argc) {
                    cont_depth = (next_depth > argc) ? (next_depth - argc + 1) : 1;
                }
                DEPTH_PUSH(iaddr + 1, cont_depth);
                break;
            }
            case AM_VM_OP_call_dyn: {
                // 栈布局 [target, arg1..argN]；target 也被消费，故后继深度 = 深度 - argc。
                size_t argc = am_value_is_uint(ctx->ilcode[iaddr].operand)
                                  ? (size_t)am_value_to_uint(ctx->ilcode[iaddr].operand)
                                  : 0;
                size_t cont_depth = (next_depth > argc) ? (next_depth - argc) : 0;
                DEPTH_PUSH(iaddr + 1, cont_depth);
                break;
            }
            case AM_VM_OP_tailcall_dyn: {
                // 尾调用不返回，停止当前路径
                break;
            }
            case AM_VM_OP_tailcall:
            case AM_VM_OP_tailcall_slot: {
                // 尾调用不返回，停止当前路径
                break;
            }
            case AM_VM_OP_return:
            case AM_VM_OP_halt: {
                break;
            }
            default: {
                DEPTH_PUSH(iaddr + 1, next_depth);
                break;
            }
        }

        #undef DEPTH_PUSH
    }

    return 0;
}


// 【自检】call_argc 侧表一致性（仅 -DAM_COMPILER_VERIFY_ARGC 时编译）。
// 侧表是“发射指令时按 iaddr 打标、优化器压缩时同步搬运”的，一旦漏搬或错位，
// 栈深分析会用错 argc（精度下降；错得离谱也会让环携栈增长重新出现）。这里在分析入口做一次全量核对：
//   ① 未登记的 call/tailcall 点：合法（分析会退回保守估计），只统计输出；
//   ② 目标为 label/iaddr 的直接调用：登记值应等于被调方序言的 store 串长度。
//      不相等通常意味着调用点实参数 ≠ 形参数（本方言对用户 λ 不做 arity 检查，属合法程序），
//      所以只告警、不 abort；若在现有回归用例上出现任何输出，则说明侧表/优化器有问题。
#ifdef AM_COMPILER_VERIFY_ARGC
static void compiler_verify_call_argc(am_compiler_ctx_t *ctx) {
    size_t unknown = 0;
    size_t mismatch = 0;
    for (am_iaddr_t i = 0; i < ctx->icount; i++) {
        uint32_t op = ctx->ilcode[i].opcode;
        if (op != AM_VM_OP_call && op != AM_VM_OP_tailcall &&
            op != AM_VM_OP_call_slot && op != AM_VM_OP_tailcall_slot) continue;

        uint8_t recorded = ctx->call_argc ? ctx->call_argc[i] : AM_COMPILER_CALL_ARGC_UNKNOWN;
        if (recorded == AM_COMPILER_CALL_ARGC_UNKNOWN) {
            unknown++;
            continue;
        }

        am_value_t target_op = ctx->ilcode[i].operand;
        am_iaddr_t target = SIZE_MAX;
        if (am_value_is_label(target_op)) {
            target = am_compiler_parse_label_to_iaddr(ctx, target_op);
        }
        else if (am_value_is_iaddr(target_op)) {
            target = am_value_to_iaddr(target_op);
        }
        if (target == SIZE_MAX || target >= ctx->icount) continue;

        size_t prologue = 0;
        for (am_iaddr_t j = target; j < ctx->icount && ctx->ilcode[j].opcode == AM_VM_OP_store; j++) {
            prologue++;
        }
        if (prologue != (size_t)recorded) {
            mismatch++;
            fprintf(stderr, "[Compiler] call_argc: iaddr=%zu 登记=%u 序言store=%zu\n",
                    (size_t)i, (unsigned)recorded, prologue);
        }
    }
    if (unknown || mismatch) {
        fprintf(stderr, "[Compiler] call_argc 自检：未登记=%zu 与序言不等=%zu（icount=%zu）\n",
                unknown, mismatch, (size_t)ctx->icount);
    }
}
#endif


size_t am_compiler_opstack_depth_analysis(am_compiler_ctx_t *ctx) {
    if (!ctx || !ctx->ilcode || ctx->icount == 0) return SIZE_MAX;

#ifdef AM_COMPILER_VERIFY_ARGC
    compiler_verify_call_argc(ctx);
#endif

    size_t global_max = 0;
    compiler_depth_entry_t *entries = NULL;
    size_t entry_count = 0;
    size_t entry_capacity = 0;

    uint8_t *seen = (uint8_t *)am_calloc(ctx->ast->alloc, ctx->icount);
    if (!seen) return SIZE_MAX;

    // 程序入口
    if (compiler_depth_add_entry(ctx->ast->alloc, &entries, &entry_count, &entry_capacity,
                                  seen, ctx->icount, 0, 0) != 0) {
        am_free(ctx->ast->alloc, seen);
        am_free(ctx->ast->alloc, entries);
        return SIZE_MAX;
    }

    // 真实 lambda 入口
    if (ctx->ast && ctx->ast->lambda_handles) {
        for (size_t i = 0; i < ctx->ast->lambda_handles->length; i++) {
            am_value_t h = am_list_get(ctx->ast->alloc, ctx->ast->lambda_handles, i);
            if (!am_value_is_handle(h)) continue;

            am_value_t label = am_compiler_make_label(ctx, h);
            if (!am_value_is_label(label)) continue;

            am_iaddr_t iaddr = am_compiler_parse_label_to_iaddr(ctx, label);
            if (iaddr == SIZE_MAX) continue;

            am_value_t node_val = am_ast_get_node(ctx->ast, am_value_to_handle(h));
            am_uint_t n_param = 0;
            if (am_value_is_ptr(node_val)) {
                am_list_t *lambda = (am_list_t *)am_value_to_ptr(node_val);
                n_param = compiler_lambda_param_count(lambda);
            }

            if (compiler_depth_add_entry(ctx->ast->alloc, &entries, &entry_count, &entry_capacity,
                                          seen, ctx->icount, iaddr, (size_t)n_param) != 0) {
                am_free(ctx->ast->alloc, seen);
                am_free(ctx->ast->alloc, entries);
                return SIZE_MAX;
            }
        }
    }

    // 兼容入口：扫描 call/tailcall 指向 store 串的目标（旧版 η 临时 λ 形态）。
    // 当前编译器已用 call_dyn 取代 η 变换，通常不会命中；保留以兼容历史模块/扩展。
    for (am_iaddr_t i = 0; i < ctx->icount; i++) {
        uint32_t op = ctx->ilcode[i].opcode;
        if (op != AM_VM_OP_call && op != AM_VM_OP_tailcall) continue;

        am_value_t operand = ctx->ilcode[i].operand;
        if (!am_value_is_label(operand)) continue;

        am_iaddr_t target = am_compiler_parse_label_to_iaddr(ctx, operand);
        if (target == SIZE_MAX || target >= ctx->icount) continue;
        if (ctx->ilcode[target].opcode != AM_VM_OP_store) continue;

        size_t n_param = 0;
        for (am_iaddr_t j = target; j < ctx->icount && ctx->ilcode[j].opcode == AM_VM_OP_store; j++) {
            n_param++;
        }

        if (compiler_depth_add_entry(ctx->ast->alloc, &entries, &entry_count, &entry_capacity,
                                      seen, ctx->icount, target, n_param) != 0) {
            am_free(ctx->ast->alloc, seen);
            am_free(ctx->ast->alloc, entries);
            return SIZE_MAX;
        }
    }

    am_free(ctx->ast->alloc, seen);

    if (ctx->icount > SIZE_MAX / sizeof(size_t) ||
        ctx->icount > SIZE_MAX / sizeof(uint32_t)) {
        am_free(ctx->ast->alloc, entries);
        return SIZE_MAX;
    }

    size_t *best_depth = (size_t *)am_malloc(ctx->ast->alloc, ctx->icount * sizeof(size_t));
    uint32_t *stamp = (uint32_t *)am_calloc(ctx->ast->alloc, ctx->icount * sizeof(uint32_t));

    // 初始 DFS 栈：小程序仍按 icount*4 一次分配到位（与阶段 1 行为一致，避免 realloc 抖动）；
    // 大 IL 上限 4096 帧（64KB），之后按需增长，避免固定 icount*4 的几十 MB 峰值。
    size_t stack_capacity = (ctx->icount > 1024) ? 4096 : ctx->icount * 4;
    if (stack_capacity < 64) stack_capacity = 64;
    compiler_depth_frame_t *stack = (compiler_depth_frame_t *)am_malloc(
        ctx->ast->alloc, stack_capacity * sizeof(compiler_depth_frame_t));
    if (!stack) stack_capacity = 0; // 失败则退回按需增长

    if (!best_depth || !stamp) {
        am_free(ctx->ast->alloc, best_depth);
        am_free(ctx->ast->alloc, stamp);
        am_free(ctx->ast->alloc, stack);
        am_free(ctx->ast->alloc, entries);
        return SIZE_MAX;
    }

    for (size_t i = 0; i < entry_count; i++) {
        uint32_t gen = (uint32_t)(i + 1);
        if (gen == 0) {
            // generation 回绕（理论上的超大程序）：清空 stamp 后重新开始。
            memset(stamp, 0, ctx->icount * sizeof(uint32_t));
            gen = 1;
        }
        // 结果已饱和：其余入口不可能算出更大的值，无需再分析。
        if (global_max >= COMPILER_DEPTH_LIMIT(ctx)) break;
        if (compiler_depth_search(ctx, entries[i].iaddr, entries[i].init_depth,
                                  best_depth, &global_max,
                                  &stack, &stack_capacity, stamp, gen) != 0) {
            am_free(ctx->ast->alloc, stack);
            am_free(ctx->ast->alloc, stamp);
            am_free(ctx->ast->alloc, best_depth);
            am_free(ctx->ast->alloc, entries);
            return SIZE_MAX;
        }
    }

    am_free(ctx->ast->alloc, stack);
    am_free(ctx->ast->alloc, stamp);
    am_free(ctx->ast->alloc, best_depth);
    am_free(ctx->ast->alloc, entries);

    return global_max > 0 ? global_max : 1;
}


// 轻量 IL 后处理：
//   删除跳到“下一条实际保留指令”的冗余 goto（控制流等价，不依赖静态可达性）。
// 删除后同步重映射 label_iaddr 与 λ 代码区间，保证后续栈深分析和帧分析看到一致的 iaddr。
static int32_t compiler_optimize_ilcode(am_compiler_ctx_t *ctx) {
    if (!ctx || ctx->icount == 0) return 0;

    am_allocator_t *alloc = ctx->ast->alloc;
    size_t old_count = (size_t)ctx->icount;
    uint8_t *keep = (uint8_t *)am_calloc(alloc, old_count);
    size_t *new_pos = (size_t *)am_malloc(alloc, (old_count + 1) * sizeof(size_t));
    if (!keep || !new_pos) {
        am_free(alloc, keep);
        am_free(alloc, new_pos);
        return -1;
    }

    // 说明：不删除“无条件转移之后的不可达指令”——一等续体可以恢复到任意捕获点，
    //       静态不可达分析在 call/cc 下不成立。这里只做控制流等价的冗余 goto 删除。
    for (size_t i = 0; i < old_count; i++) keep[i] = 1;

    // 2. 冗余 goto：目标恰好是下一条仍保留的指令，且 goto 自身不是跳转目标。
    for (size_t i = 0; i < old_count; i++) {
        if (!keep[i] || ctx->ilcode[i].opcode != AM_VM_OP_goto) continue;
        if (ctx->ilcode_posflags[i] & AM_ILCODE_POSFLAG_TARGET) continue;

        am_iaddr_t target = am_compiler_parse_label_to_iaddr(ctx, ctx->ilcode[i].operand);
        if (target == SIZE_MAX) continue;

        size_t next = i + 1;
        while (next < old_count && !keep[next]) next++;
        if (target == next) keep[i] = 0;
    }

    // 前缀映射：new_pos[old] = old 之前（不含）保留下来的指令数。
    size_t new_count = 0;
    new_pos[0] = 0;
    for (size_t i = 0; i < old_count; i++) {
        if (keep[i]) new_count++;
        new_pos[i + 1] = new_count;
    }

    if (new_count == old_count) {
        am_free(alloc, keep);
        am_free(alloc, new_pos);
        return 0;
    }

    // 原地压缩 ilcode / posflags / call_argc。
    size_t w = 0;
    for (size_t i = 0; i < old_count; i++) {
        if (!keep[i]) continue;
        ctx->ilcode[w] = ctx->ilcode[i];
        ctx->ilcode_posflags[w] = ctx->ilcode_posflags[i];
        ctx->call_argc[w] = ctx->call_argc[i];
        w++;
    }
    ctx->icount = (am_iaddr_t)new_count;

    // 标签位置（包含指向 icount 末尾边界的标签）按边界前缀映射。
    for (size_t id = 0; id < ctx->label_iaddr_capacity; id++) {
        am_iaddr_t old = ctx->label_iaddr[id];
        if (old == SIZE_MAX) continue;
        if ((size_t)old > old_count) continue;
        ctx->label_iaddr[id] = (am_iaddr_t)new_pos[old];
    }

    // λ 区间入口/终点同步映射。
    for (size_t i = 0; i < ctx->lambda_region_count; i++) {
        am_lambda_region_t *r = &ctx->lambda_regions[i];
        if ((size_t)r->entry <= old_count) r->entry = (am_iaddr_t)new_pos[r->entry];
        size_t end = (size_t)r->end;
        if (end > old_count) end = old_count;
        r->end = (am_iaddr_t)new_pos[end];
    }

    am_free(alloc, keep);
    am_free(alloc, new_pos);
    return 0;
}


// ===============================================================================
// 编译器入口与标签解析
// ===============================================================================

int32_t am_compile_all(am_compiler_ctx_t *ctx) {
    if (!ctx || !ctx->ast) return -1;

    // 程序入口：调用顶级lambda
    am_handle_t top_lambda = ctx->ast->top_lambda_handle;
    if (top_lambda == AM_HANDLE_NULL) {
        top_lambda = am_ast_get_top_lambda_node_handle(ctx->ast);
    }
    if (top_lambda == AM_HANDLE_NULL) return -1;

    // 缓存顶层 λ 把柄，供 compile_lambda 判定 AM_FRAME_FLAG_TOP 使用。
    ctx->top_lambda_handle = top_lambda;

    // 建立每 varid 的 builtin/native 分类缓存（失败则全部走字符串回退路径）。
    compiler_build_var_cache(ctx);

    if (emit_instruction(ctx, AM_VM_OP_call,
                        am_compiler_make_label(ctx, am_make_value_of_handle(top_lambda))) != 0) {
        return -1;
    }
    // 顶层 thunk 不带参数（进入后由 halt/goto 结束）。
    compiler_note_call_argc(ctx, 0);
    // ret 为 0 时程序结束使用 halt；否则跳转到返回目标
    if (ctx->ret > 0) {
        if (emit_instruction(ctx, AM_VM_OP_goto, am_make_value_of_iaddr(ctx->ret)) != 0) return -1;
    }
    else {
        if (emit_instruction(ctx, AM_VM_OP_halt, AM_VALUE_UNDEFINED) != 0) return -1;
    }

    // 顺序编译所有lambda节点
    if (!ctx->ast->lambda_handles) return -1;

    // 预创建所有 lambda 标签，避免 lambda_handles 顺序导致内层 lambda 标签未创建
    for (size_t i = 0; i < ctx->ast->lambda_handles->length; i++) {
        am_value_t h = am_list_get(ctx->ast->alloc, ctx->ast->lambda_handles, i);
        if (!am_value_is_handle(h)) continue;
        if (am_value_is_null(am_compiler_make_label(ctx, h))) return -1;
    }

    for (size_t i = 0; i < ctx->ast->lambda_handles->length; i++) {
        am_value_t h = am_list_get(ctx->ast->alloc, ctx->ast->lambda_handles, i);
        if (!am_value_is_handle(h)) continue;
        if (compile_lambda(ctx, am_value_to_handle(h)) != 0) return -1;
    }

    if (compiler_optimize_ilcode(ctx) != 0) return -1;
    return 0;
}


int32_t am_compiler_label_resolution(am_compiler_ctx_t *ctx, am_iaddr_t offset) {
    if (!ctx || !ctx->ilcode) return -1;

    for (am_iaddr_t i = 0; i < ctx->icount; i++) {
        if (am_value_is_label(ctx->ilcode[i].operand)) {
            am_iaddr_t addr = am_compiler_parse_label_to_iaddr(ctx, ctx->ilcode[i].operand);
            if (addr == SIZE_MAX) return -1;
            ctx->ilcode[i].operand = am_make_value_of_iaddr(addr + offset);
        }
    }
    return 0;
}


am_module_t *am_compile(am_ast_t *ast, am_iaddr_t offset, am_iaddr_t ret) {
    if (!ast || !ast->alloc) return NULL;

    am_compiler_ctx_t *ctx = am_compiler_ctx_create(ast);
    if (!ctx) return NULL;

    ctx->offset = offset;
    ctx->ret = ret;

    if (am_compile_all(ctx) != 0) {
        am_compiler_ctx_destroy(ctx);
        return NULL;
    }

    size_t opstack_depth = am_compiler_opstack_depth_analysis(ctx);
    if (opstack_depth == SIZE_MAX) {
        am_compiler_ctx_destroy(ctx);
        return NULL;
    }

    if (am_compiler_label_resolution(ctx, offset) != 0) {
        am_compiler_ctx_destroy(ctx);
        return NULL;
    }

    // 【P1】闭包帧分析：产出按 entry iaddr 索引的帧描述符表
    // 失败不致命：无帧表时运行时全部退化为旧行为（复制全部绑定 + 线性查找）。
    am_frame_table_t *frames = am_frame_analysis(ctx);
    if (frames && offset > 0) {
        // 描述符的 entry/下标是"模块内相对 iaddr"，而 lambda 地址已按 offset 重定位，
        // 因此追加代码（System.eval）时必须同步右移。
        frames = am_frame_table_shift(ast->alloc, frames, (size_t)offset);
    }

    am_module_t *mod = (am_module_t *)am_calloc(ast->alloc, sizeof(am_module_t));
    if (!mod) {
        am_compiler_ctx_destroy(ctx);
        return NULL;
    }

    mod->base.type = AM_OBJECT_TYPE_MODULE;
    mod->opstack_depth = opstack_depth;
    mod->ast = ast;
    mod->ilcode = ctx->ilcode;
    mod->ilcode_length = ctx->icount;
    mod->frames = frames;

    // ilcode所有权转移给module，避免ctx销毁时释放ilcode
    ctx->ilcode = NULL;
    ctx->ilcode_capacity = 0;

    am_compiler_ctx_destroy(ctx);
    return mod;
}


// ===============================================================================
// 上下文创建与销毁
// ===============================================================================

am_compiler_ctx_t *am_compiler_ctx_create(am_ast_t *ast) {
    if (!ast || !ast->alloc) return NULL;

    am_compiler_ctx_t *ctx = (am_compiler_ctx_t *)am_calloc(ast->alloc, sizeof(am_compiler_ctx_t));
    if (!ctx) return NULL;

    ctx->ast = ast;
    ctx->icount = 0;
    ctx->ilcode_capacity = 0;
    ctx->ilcode = NULL;
    ctx->label_counter = 0;
    ctx->unique_id_counter = 0;
    ctx->lambda_regions = NULL;
    ctx->lambda_region_count = 0;
    ctx->lambda_region_capacity = 0;
    ctx->current_lambda_region = SIZE_MAX;
    ctx->top_lambda_handle = AM_HANDLE_NULL;
    ctx->tailcall_set = NULL;
    ctx->var_builtin_idx = NULL;
    ctx->var_is_native = NULL;
    ctx->var_cache_len = 0;
    ctx->label_iaddr = NULL;
    ctx->label_iaddr_capacity = 0;

    ctx->value_label_mapping = am_map_create(ast->alloc, 64);
    ctx->while_tag_stack = am_list_create(ast->alloc, 16, AM_LIST_TYPE_DEFAULT, AM_HANDLE_NULL);
    ctx->offset = 0;
    ctx->ret = 0;

    if (!ctx->value_label_mapping || !ctx->while_tag_stack) {
        am_compiler_ctx_destroy(ctx);
        return NULL;
    }

    return ctx;
}


void am_compiler_ctx_destroy(am_compiler_ctx_t *ctx) {
    if (!ctx) return;

    am_allocator_t *alloc = ctx->ast ? ctx->ast->alloc : NULL;
    if (!alloc) return;

    if (ctx->ilcode) am_free(alloc, ctx->ilcode);
    if (ctx->ilcode_posflags) am_free(alloc, ctx->ilcode_posflags);
    if (ctx->call_argc) am_free(alloc, ctx->call_argc);
    if (ctx->lambda_regions) am_free(alloc, ctx->lambda_regions);
    if (ctx->value_label_mapping) am_map_destroy(alloc, ctx->value_label_mapping);
    if (ctx->label_iaddr) am_free(alloc, ctx->label_iaddr);
    if (ctx->while_tag_stack) am_list_destroy(alloc, ctx->while_tag_stack);
    if (ctx->tailcall_set) am_map_destroy(alloc, ctx->tailcall_set);
    if (ctx->var_builtin_idx) am_free(alloc, ctx->var_builtin_idx);
    if (ctx->var_is_native) am_free(alloc, ctx->var_is_native);
    am_free(alloc, ctx);
}
