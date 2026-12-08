#ifndef __AM_LINKER_H__
#define __AM_LINKER_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#include "am_ast.h"
#include "am_allocator.h"
#include "am_parser.h"


// 模块源码读取回调类型。由调用方（宿主）注入，使链接器与具体的源码获取方式（文件系统、
// Flash、网络、内存表等）解耦，实现依赖倒置。
// 参数说明：alloc 为链接器使用的分配器，回调必须用它分配返回的缓冲区（链接器将用 am_free 释放）；
//          abs_path 为链接器已解析出的模块绝对路径（宽字符）；
//          user_data 为调用方透传的上下文指针。
// 返回值：  成功返回以 L'\0' 结尾的模块源码字符串；失败（读取不到、分配失败等）返回 NULL。
typedef wchar_t *(*am_linker_read_source_fn)(am_allocator_t *alloc, const wchar_t *abs_path, void *user_data);


// 功能描述：链接器入口。从 main_ast 出发，递归解析所有依赖模块，按拓扑顺序合并成一个大 AST。
// 参数说明：main_ast 为引用根模块的 AST；base_dir 为基准工作目录（用于解析相对路径 import）；
//          read_source 为模块源码读取回调（不可为 NULL）；user_data 透传给 read_source。
// 返回值：  成功返回链接后的 AST（即基于 main_ast 修改后的 AST）；失败返回 NULL。
// 说明：    等价于 am_link_ex(..., AM_PARSE_DEFAULT)，即被 import 的模块保留 tokens 与源码缓冲区
//          （供 REPL/高亮/调试使用，无信息损失）；批处理宿主应改用 am_link_ex 传 AM_PARSE_COMPACT。
am_ast_t *am_link(am_ast_t *main_ast, wchar_t *base_dir,
                  am_linker_read_source_fn read_source, void *user_data);


// 功能描述：带解析选项的链接器入口。
// 参数说明：前四个参数同 am_link；parse_flags 为被 import 模块的解析选项（见 am_parser.h 的
//          AM_PARSE_*，与入口文件的解析选项保持同一口径即可）。
// 返回值：  成功返回链接后的 AST；失败返回 NULL。
// 说明：    parse_flags 不包含 AM_PARSE_KEEP_TOKENS 时（AM_PARSE_COMPACT），被 import 模块的
//          tokens 在解析后即被丢弃，链接器同时立即释放该模块的源码缓冲区并把 ast->code 置 NULL
//          （AST 内的字符串均为独立副本）——这会在“被 import 文件的源码/词法信息”上造成信息损失，
//          因此必须由调用方显式选择，默认行为（am_link）不变。
am_ast_t *am_link_ex(am_ast_t *main_ast, wchar_t *base_dir,
                     am_linker_read_source_fn read_source, void *user_data,
                     uint32_t parse_flags);


// 前向声明：链接器上下文（opaque pointer）
struct am_linker_ctx_t;
typedef struct am_linker_ctx_t am_linker_ctx_t;


// 功能描述：对合并后的 AST 执行外部引用解析。
// 参数说明：merged_ast 为已完成模块合并的 AST。base_dir为搜索基准目录。
// 返回值：  成功返回 0；失败返回 -1。
int32_t am_linker_import_ref_resolution(am_ast_t *merged_ast, wchar_t *base_dir);


#ifdef __cplusplus
}
#endif

#endif
