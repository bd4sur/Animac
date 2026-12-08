#ifndef __AM_COMPILER_H__
#define __AM_COMPILER_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdlib.h>

#include "am_ast.h"
#include "am_object.h"
#include "am_frame.h"


// 单条IL指令
typedef struct am_instruction_t {
    uint32_t opcode;    // 指令代码：在 @include/ast.h 中定义的AM_VM_OP_*
    am_value_t operand;  // 操作数：统一为TPV，不同的指令有不同的具体类型要求。无参数则设为AM_VALUE_UNDEFINED。
} am_instruction_t;


// 编译器工作语境
typedef struct am_compiler_ctx_t {
    am_ast_t *ast; // 编译输入的AST，编译过程中会被修改，作为编译结果的一部分（概念上相当于“静态数据段”）
    am_iaddr_t icount; // 中间语言指令计数器
    am_iaddr_t ilcode_capacity; // ilcode 当前分配的容量（以指令数计）
    am_instruction_t *ilcode; // 编译得到的中间语言指令序列
    uint8_t *ilcode_posflags; // 【P0】与 ilcode 平行的位置标志数组（长度 = ilcode_capacity）
                              // bit0 = 该位置是跳转目标（由 am_compiler_locate_label 置位）；
                              // 用途：peephole 删除指令时不得删除跳转目标，否则跳转会落空
    size_t label_counter; // 用于生成标签枚举值的计数器
    am_map_t *value_label_mapping; // Map<am_value_t(any), am_value_t(label)> 从任何类型的索引TPV到标签TPV的映射
    // label -> iaddr 直接数组索引：label id 由 label_counter 连续生成，比通用 map 更快
    am_iaddr_t *label_iaddr;
    size_t label_iaddr_capacity;
    // 【P0】与 ilcode 平行的“调用点实参数”侧表（长度 = ilcode_capacity）：
    // 0..254 = 该 call/tailcall 的实参数；0xFF = 未知。
    // 用途：静态栈深分析必须按“后继深度 = 调用点深度 - argc + 1”推进；
    // 而 argc 在 ilcode 层（尤其是变量/native 目标）无法反推，故在发射时记录。
    // 见 src/am_compiler.c 的 compiler_note_call_argc / AM_COMPILER_CALL_ARGC_UNKNOWN。
    uint8_t *call_argc;
    am_list_t *while_tag_stack; // while块的标签跟踪栈：用于处理break/continue
    size_t unique_id_counter; // 用于生成唯一枚举值的计数器
    // 【P1】λ 代码区间记录：掌握编译期就知道的每一个 λ 的指令区间（帧分析的输入）
    am_lambda_region_t *lambda_regions;
    size_t lambda_region_count;
    size_t lambda_region_capacity;
    size_t current_lambda_region; // 当前正在编译的区间下标；SIZE_MAX = 无
    am_iaddr_t offset; // 生成的IL代码在目标进程ilcode中的起始偏移量
    am_iaddr_t ret;    // 程序执行完毕后跳转返回的目标iaddr；为0时则使用halt结束
    am_handle_t top_lambda_handle; // 顶层lambda节点把柄缓存：编译期只解析一次，避免每个lambda都做全堆扫描
    am_map_t *tailcall_set;        // 尾调用节点把柄集合（惰性构建）：把am_list_find线性查找改为O(1)哈希查找
    // 每 varid 的编译期分类缓存：builtin 下标（-1 表示非内建）与 native 标记。
    // 长度在 am_compile_all 入口一次性建立；编译期新增的临时 varid 走字符串回退路径。
    int16_t *var_builtin_idx;
    uint8_t *var_is_native;
    size_t var_cache_len;
} am_compiler_ctx_t;


// 功能说明：闭包帧分析（P1）。对编译上下文做帧分析，产出按 entry iaddr 索引的帧描述符表。
// 实现说明：分析输入 = ilcode（绑定/引用事实）+ ctx 记录的 λ 代码区间 + AST 的词法父子关系；
//           返回的表长度 = ctx->icount，frames[i] != NULL 表示指令 i 是某个 λ 的入口。
//           调用时机：am_compile_all 之后、am_compiler_label_resolution 之后。
//           失败返回 NULL（此时运行期全部退化为旧行为）。
am_frame_table_t *am_frame_analysis(am_compiler_ctx_t *ctx);


// 功能描述：创建编译器上下文。
// 实现说明：成功返回上下文指针，失败返回NULL。
am_compiler_ctx_t *am_compiler_ctx_create(am_ast_t *ast);


// 功能描述：销毁编译器上下文。
// 实现说明：释放上下文自身及其内部资源（包括ilcode）。
void am_compiler_ctx_destroy(am_compiler_ctx_t *ctx);


// 功能描述：AST编译的起点，将AST编译为中间语言指令序列。
// 实现说明：成功返回0，失败返回-1。编译结果写入ctx->ilcode和ctx->icount。
//         注意：本函数不执行标签解析，调用者应在am_compile_all结束后调用am_compiler_label_resolution。
int32_t am_compile_all(am_compiler_ctx_t *ctx);


// 功能描述：编译后处理——全局标签解析，该函数在am_compile_all结束后调用，用于将所有的label替换为绝对iaddr。
// 实现描述：遍历所有ilcode，检查am_instruction.operand的am_value_t的TPV类型是否是AM_VALUE_TYPE_LABEL。如果是，则调用am_compiler_parse_label_to_iaddr将其转换为iaddr，加上offset后替换掉原来的label。成功返回0，失败返回-1。
int32_t am_compiler_label_resolution(am_compiler_ctx_t *ctx, am_iaddr_t offset);

typedef struct am_module_t am_module_t;

// opstack最大深度的静态分析。成功返回最大深度，失败返回SIZE_MAX。
// 说明：本分析基于编译器生成的中间语言指令序列（ilcode），估算运行时操作数栈可能达到的最大深度。
//       分析覆盖所有lambda函数体、临时lambda（η变换生成）以及顶层thunk，取其中的最大值。
size_t am_compiler_opstack_depth_analysis(am_compiler_ctx_t *ctx);


// 功能描述：编译器入口。将AST编译为am_module_t。
// 实现说明：offset 为生成的IL代码在目标进程中的起始偏移量；ret 为程序执行完毕后跳转返回的目标iaddr，为0时使用halt结束。
//         成功返回指针，失败返回NULL。
am_module_t *am_compile(am_ast_t *ast, am_iaddr_t offset, am_iaddr_t ret);


#ifdef __cplusplus
}
#endif

#endif
