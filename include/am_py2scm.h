#ifndef __AM_PY2SCM_H__
#define __AM_PY2SCM_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <wchar.h>

/* Python 子集（Py-A） -> Animac Scheme 文本 的机械翻译器。
 *
 * 输入：宽字符 Python 源码；输出：宽字符 Scheme 源码（模块体，**不含**外层
 * ((lambda () ...)) 包装——宿主需自行包一层，否则模块的顶层 define 无法被
 * import 导出）。失败返回 NULL，错误消息见 am_py_last_error()。
 * 返回的字符串由调用者 free() 释放。
 */
typedef struct {
    const wchar_t *module_name;            /* 写入 __name__；NULL -> "__main__" */
    const wchar_t *const *prior_toplevel;  /* REPL：历史已定义的顶层名字 */
    size_t prior_toplevel_count;
    int check_keys;                        /* 1: 字典键长度运行期守卫（调试用） */
} am_py_options_t;

wchar_t *am_py_to_scheme(const wchar_t *py_source);
wchar_t *am_py_to_scheme_ex(const wchar_t *py_source, const am_py_options_t *opt);

/* 最近一次翻译错误（UTF-32）；无错误时为空字符串。每次翻译入口清空。 */
const wchar_t *am_py_last_error(void);

/* 本次翻译在模块顶层定义的名字（供 REPL 累积 prior_toplevel）。 */
size_t am_py_last_toplevel(const wchar_t *const **names);

/* 本次翻译用到的模块名（无 .scm 后缀；宿主可据此自动翻译同级 .py 依赖）。 */
size_t am_py_last_imports(const wchar_t *const **modules);

/* 把宽字符串按 UTF-8 写入文件（供 --py-translate 等宿主工具使用）。
 * 成功返回 0，失败返回 -1。 */
int am_py_write_utf8_file(const wchar_t *path, const wchar_t *text);

/* 把内联在翻译器内部的运行时前奏按 UTF-8 打印到 stdout
 * （宿主自检/调试用：./main --py-dump-prelude）。 */
void am_py_print_prelude(void);

#ifdef __cplusplus
}
#endif

#endif
