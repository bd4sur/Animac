/* Python 子集（Py-A） -> Animac Scheme 文本 的机械翻译器。
 *
 * 设计文档：doc/py2scm_design.md
 * 与 src/am_js2scm.c 同构：词法 -> 语法 -> 作用域/类型分析 -> 文本发射。
 * 约束：
 *   - 不依赖解释器内核，只依赖 C 标准库（宽字符）；
 *   - 所有 static 符号以 py_ 前缀命名，避免 amalgamation 合并时与
 *     am_js2scm.c / am_parser.c 的 static 符号冲突；
 *   - 输出为"模块体"，不含外层 ((lambda () ...))；模块的顶层 define
 *     才能被 import 导出。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <wchar.h>
#include <wctype.h>
#include <setjmp.h>
#include <errno.h>

#include "am_py2scm.h"

/* ============================================================================
 * 0. 错误状态
 * ==========================================================================*/

static jmp_buf py_err_jmp;
static wchar_t py_last_error[512];

const wchar_t *am_py_last_error(void) { return py_last_error; }

/* 把宽字符串按 UTF-8 流式写入文件。newlib 下不能直接用 fwprintf，
 * 因此手工编码；错误消息、--py-dump-prelude、.scm 输出共用。 */
static int py_write_utf8_stream(FILE *f, const wchar_t *text) {
    char buf[1024];
    size_t used = 0;
    for (const wchar_t *p = text; *p; p++) {
        uint32_t cp = (uint32_t)*p;
        char tmp[4];
        size_t k = 0;
        if (cp <= 0x7F) {
            tmp[k++] = (char)cp;
        } else if (cp <= 0x7FF) {
            tmp[k++] = (char)(0xC0 | (cp >> 6));
            tmp[k++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp <= 0xFFFF) {
            tmp[k++] = (char)(0xE0 | (cp >> 12));
            tmp[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[k++] = (char)(0x80 | (cp & 0x3F));
        } else {
            tmp[k++] = (char)(0xF0 | (cp >> 18));
            tmp[k++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            tmp[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[k++] = (char)(0x80 | (cp & 0x3F));
        }
        if (used + k > sizeof(buf)) {
            if (fwrite(buf, 1, used, f) != used) return -1;
            used = 0;
        }
        memcpy(buf + used, tmp, k);
        used += k;
    }
    if (used > 0 && fwrite(buf, 1, used, f) != used) return -1;
    return 0;
}

static void py_emit_utf8(const wchar_t *ws, FILE *fp) {
    (void)py_write_utf8_stream(fp, ws);
}

static void py_fail(int line, int col, const wchar_t *fmt, ...) {
    va_list ap;
    wchar_t msg[400];
    va_start(ap, fmt);
    vswprintf(msg, sizeof(msg) / sizeof(msg[0]), fmt, ap);
    va_end(ap);
    swprintf(py_last_error, sizeof(py_last_error) / sizeof(py_last_error[0]),
             L"[Py] 翻译错误 @ %d:%d: ", line, col);
    wcsncat(py_last_error, msg,
            sizeof(py_last_error) / sizeof(py_last_error[0]) - wcslen(py_last_error) - 1);
    fprintf(stderr, "[Py] ");
    fprintf(stderr, "%d:%d: ", line, col);
    py_emit_utf8(msg, stderr);
    fprintf(stderr, "\n");
    longjmp(py_err_jmp, 1);
}

/* ============================================================================
 * 1. 基础设施：arena / 字符串缓冲 / 向量
 * ==========================================================================*/

typedef struct py_arena_block {
    struct py_arena_block *next;
    size_t used, cap;
    char data[];
} py_arena_block_t;

typedef struct {
    py_arena_block_t *head;
} py_arena_t;

static void py_arena_init(py_arena_t *a) { a->head = NULL; }

static void *py_arena_alloc(py_arena_t *a, size_t sz) {
    sz = (sz + 15u) & ~(size_t)15u;
    if (!a->head || a->head->used + sz > a->head->cap) {
        size_t cap = sz > 65536u ? sz : 65536u;
        py_arena_block_t *b = (py_arena_block_t *)malloc(sizeof(*b) + cap);
        if (!b) py_fail(0, 0, L"内存不足");
        b->next = a->head;
        b->used = 0;
        b->cap = cap;
        a->head = b;
    }
    void *p = a->head->data + a->head->used;
    a->head->used += sz;
    return p;
}

static wchar_t *py_wdup(py_arena_t *a, const wchar_t *s) {
    size_t n = wcslen(s) + 1;
    wchar_t *p = (wchar_t *)py_arena_alloc(a, n * sizeof(wchar_t));
    memcpy(p, s, n * sizeof(wchar_t));
    return p;
}

static wchar_t *py_wndup(py_arena_t *a, const wchar_t *s, size_t n) {
    wchar_t *p = (wchar_t *)py_arena_alloc(a, (n + 1) * sizeof(wchar_t));
    if (n) memcpy(p, s, n * sizeof(wchar_t));
    p[n] = L'\0';
    return p;
}

static void py_arena_destroy(py_arena_t *a) {
    py_arena_block_t *b = a->head;
    while (b) {
        py_arena_block_t *n = b->next;
        free(b);
        b = n;
    }
    a->head = NULL;
}

/* 可增长宽字符串缓冲。缓冲区用 malloc，由调用者 free。 */
typedef struct {
    wchar_t *buf;
    size_t len, cap;
} py_sb_t;

static void py_sb_init(py_sb_t *sb) { sb->buf = NULL; sb->len = 0; sb->cap = 0; }

static void py_sb_free(py_sb_t *sb) {
    free(sb->buf);
    sb->buf = NULL;
    sb->len = sb->cap = 0;
}

static void py_sb_grow(py_sb_t *sb, size_t need) {
    if (sb->len + need + 1 <= sb->cap) return;
    size_t nc = sb->cap ? sb->cap * 2 : 256;
    while (nc < sb->len + need + 1) nc *= 2;
    wchar_t *p = (wchar_t *)realloc(sb->buf, nc * sizeof(wchar_t));
    if (!p) py_fail(0, 0, L"内存不足");
    sb->buf = p;
    sb->cap = nc;
}

static void py_sb_appends(py_sb_t *sb, const wchar_t *s) {
    if (!s) return;
    size_t n = wcslen(s);
    py_sb_grow(sb, n);
    memcpy(sb->buf + sb->len, s, n * sizeof(wchar_t));
    sb->len += n;
    sb->buf[sb->len] = L'\0';
}

static void py_sb_appendc(py_sb_t *sb, wchar_t c) {
    py_sb_grow(sb, 1);
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = L'\0';
}

static void py_sb_appendf(py_sb_t *sb, const wchar_t *fmt, ...) {
    va_list ap;
    wchar_t tmp[1024];
    va_start(ap, fmt);
    int n = vswprintf(tmp, sizeof(tmp) / sizeof(tmp[0]), fmt, ap);
    va_end(ap);
    if (n >= 0 && n < (int)(sizeof(tmp) / sizeof(tmp[0]))) {
        py_sb_appends(sb, tmp);
        return;
    }
    /* 超长格式化结果（例如上千字符的字符串字面量）：动态扩容重试 */
    size_t cap = 4096;
    while (cap <= (size_t)1 << 22) {
        wchar_t *buf = (wchar_t *)malloc(cap * sizeof(wchar_t));
        if (!buf) py_fail(0, 0, L"内存不足");
        va_start(ap, fmt);
        n = vswprintf(buf, cap, fmt, ap);
        va_end(ap);
        if (n >= 0 && (size_t)n < cap) {
            py_sb_appends(sb, buf);
            free(buf);
            return;
        }
        free(buf);
        cap *= 2;
    }
    py_fail(0, 0, L"格式化结果过长");
}

/* 魔法包装：把脚本注入 other（用于拼装） */
static void py_sb_append_sb(py_sb_t *sb, const py_sb_t *other) {
    if (!other || other->len == 0) return;
    py_sb_grow(sb, other->len);
    memcpy(sb->buf + sb->len, other->buf, other->len * sizeof(wchar_t));
    sb->len += other->len;
    sb->buf[sb->len] = L'\0';
}

typedef struct {
    const wchar_t **v;
    size_t n, cap;
} py_strlist_t;

static void py_strlist_add(py_arena_t *a, py_strlist_t *l, const wchar_t *s) {
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 8;
        const wchar_t **nv = (const wchar_t **)py_arena_alloc(a, nc * sizeof(*nv));
        if (l->n) memcpy(nv, l->v, l->n * sizeof(*nv));
        l->v = nv;
        l->cap = nc;
    }
    l->v[l->n++] = s;
}

static int py_strlist_has(const py_strlist_t *l, const wchar_t *s) {
    for (size_t i = 0; i < l->n; i++)
        if (wcscmp(l->v[i], s) == 0) return 1;
    return 0;
}

/* ============================================================================
 * 2. 词法
 * ==========================================================================*/

typedef enum {
    PY_T_EOF,
    PY_T_NEWLINE,
    PY_T_INDENT,
    PY_T_DEDENT,
    PY_T_NAME,
    PY_T_KEYWORD,
    PY_T_NUM,
    PY_T_STR,
    PY_T_FSTR,
    PY_T_OP
} py_tok_type_t;

typedef struct {
    py_tok_type_t type;
    const wchar_t *text; /* 关键字/名字/运算符原文；数字规范化文本；字符串解码后内容 */
    int line, col;
} py_tok_t;

typedef struct {
    py_tok_t *v;
    size_t n, cap;
} py_tokvec_t;

static const wchar_t *PY_KEYWORDS[] = {
    L"False", L"None", L"True", L"and", L"as", L"assert", L"async", L"await",
    L"break", L"class", L"continue", L"def", L"del", L"elif", L"else", L"except",
    L"finally", L"for", L"from", L"global", L"if", L"import", L"in", L"is",
    L"lambda", L"nonlocal", L"not", L"or", L"pass", L"raise",
    L"return", L"try", L"while", L"with", L"yield", NULL
};

/* 合法的字符串前缀（组合由字母集合 + 长度约束近似判定） */
static int py_is_str_prefix(const wchar_t *s) {
    size_t n = wcslen(s);
    if (n < 1 || n > 2) return 0;
    for (size_t i = 0; i < n; i++) {
        wchar_t c = s[i];
        if (!(c == L'r' || c == L'R' || c == L'b' || c == L'B' ||
              c == L'f' || c == L'F' || c == L'u' || c == L'U'))
            return 0;
    }
    if (n == 2 && (s[0] == s[1] || (s[0] | 0x20) == (s[1] | 0x20))) return 0;
    return 1;
}

static int py_is_keyword(const wchar_t *s) {
    for (int i = 0; PY_KEYWORDS[i]; i++)
        if (wcscmp(PY_KEYWORDS[i], s) == 0) return 1;
    return 0;
}

static const wchar_t *PY_OPS[] = {
    L"**=", L"//=", L"<<=", L">>=",
    L"**", L"//", L"<<", L">>", L"<=", L">=", L"==", L"!=",
    L"+=", L"-=", L"*=", L"/=", L"%=", L"&=", L"|=", L"^=", L"->", L":=",
    L"+", L"-", L"*", L"/", L"%", L"&", L"|", L"^", L"~", L"<", L">", L"=",
    L"(", L")", L"[", L"]", L"{", L"}", L",", L":", L".", L";", L"@",
    NULL
};

static void py_tok_add(py_arena_t *a, py_tokvec_t *tv, py_tok_type_t type,
                       const wchar_t *text, size_t len, int line, int col) {
    if (tv->n == tv->cap) {
        size_t nc = tv->cap ? tv->cap * 2 : 256;
        py_tok_t *nv = (py_tok_t *)py_arena_alloc(a, nc * sizeof(*nv));
        if (tv->n) memcpy(nv, tv->v, tv->n * sizeof(*nv));
        tv->v = nv;
        tv->cap = nc;
    }
    py_tok_t *t = &tv->v[tv->n++];
    t->type = type;
    t->text = text ? py_wndup(a, text, len) : NULL;
    t->line = line;
    t->col = col;
}

static int py_is_id_start(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c >= 0x80;
}
static int py_is_id_char(wchar_t c) {
    return py_is_id_start(c) || (c >= L'0' && c <= L'9');
}
static int py_is_digit(wchar_t c) { return c >= L'0' && c <= L'9'; }
static int py_is_hex(wchar_t c) {
    return py_is_digit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

static int py_hexval(wchar_t c) {
    if (c >= L'0' && c <= L'9') return (int)(c - L'0');
    if (c >= L'a' && c <= L'f') return (int)(c - L'a' + 10);
    if (c >= L'A' && c <= L'F') return (int)(c - L'A' + 10);
    return -1;
}

/* 解码一个反斜杠转义（s[*i] == '\\'）。raw 模式原样保留。 */
static void py_decode_escape(const wchar_t *s, int *i, int line,
                             py_sb_t *out, int raw) {
    int k = *i;
    wchar_t c = s[k + 1];
    if (c == L'\0')
        py_fail(line, 0, L"字符串结尾处的孤立反斜杠");
    if (raw) {
        py_sb_appendc(out, s[k]);
        py_sb_appendc(out, c);
        *i = k + 2;
        return;
    }
    switch (c) {
        case L'\\': py_sb_appendc(out, L'\\'); *i = k + 2; return;
        case L'\'': py_sb_appendc(out, L'\''); *i = k + 2; return;
        case L'"':  py_sb_appendc(out, L'"');  *i = k + 2; return;
        case L'n':  py_sb_appendc(out, L'\n'); *i = k + 2; return;
        case L't':  py_sb_appendc(out, L'\t'); *i = k + 2; return;
        case L'r':  py_sb_appendc(out, L'\r'); *i = k + 2; return;
        case L'0':  py_sb_appendc(out, L'\0'); *i = k + 2; return;
        case L'a':  py_sb_appendc(out, L'\a'); *i = k + 2; return;
        case L'b':  py_sb_appendc(out, L'\b'); *i = k + 2; return;
        case L'f':  py_sb_appendc(out, L'\f'); *i = k + 2; return;
        case L'v':  py_sb_appendc(out, L'\v'); *i = k + 2; return;
        case L'\n': *i = k + 2; return; /* 续行 */
        case L'x':
        case L'u':
        case L'U': {
            int nd = (c == L'x') ? 2 : (c == L'u') ? 4 : 8;
            int v = 0;
            for (int j = 0; j < nd; j++) {
                int hv = py_hexval(s[k + 2 + j]);
                if (hv < 0) py_fail(line, 0, L"非法的 \\%lc 转义", c);
                v = v * 16 + hv;
            }
            py_sb_appendc(out, (wchar_t)v);
            *i = k + 2 + nd;
            return;
        }
        default:
            /* 未知转义：Python 保留反斜杠 + 字符 */
            py_sb_appendc(out, L'\\');
            py_sb_appendc(out, c);
            *i = k + 2;
            return;
    }
}

/* 读取字符串字面量（i 指向引号或前缀起始处）。返回解码后的内容。 */
static const wchar_t *py_lex_string(py_arena_t *a, const wchar_t *s, int *i,
                                    int *line, int col_start, int line_start) {
    int k = *i;
    int raw = 0, bytes = 0, isfs = 0;
    int p = k;
    while ((s[p] == L'r' || s[p] == L'R' || s[p] == L'b' || s[p] == L'B' ||
            s[p] == L'f' || s[p] == L'F' || s[p] == L'u' || s[p] == L'U') &&
           p - k < 2) {
        if (s[p] == L'r' || s[p] == L'R') raw = 1;
        else if (s[p] == L'b' || s[p] == L'B') bytes = 1;
        else if (s[p] == L'f' || s[p] == L'F') isfs = 1;
        p++;
    }
    wchar_t quote = s[p];
    if (quote != L'\'' && quote != L'"') {
        *i = k;
        return NULL; /* 不是字符串（此前是普通标识符） */
    }
    int triple = (s[p + 1] == quote && s[p + 2] == quote);
    int q = p + (triple ? 3 : 1);
    if (bytes) py_fail(line_start, col_start, L"不支持 bytes 字面量");
    if (isfs) py_fail(line_start, col_start, L"暂不支持 f-string（后续版本）");

    py_sb_t out;
    py_sb_init(&out);
    for (;;) {
        wchar_t c = s[q];
        if (c == L'\0') {
            py_sb_free(&out);
            py_fail(line_start, col_start, L"未终止的字符串字面量");
        }
        if (!triple && c == L'\n') {
            py_sb_free(&out);
            py_fail(*line, 0, L"单行字符串中不能出现换行");
        }
        if (c == quote) {
            if (!triple) {
                q++;
                break;
            }
            if (s[q + 1] == quote && s[q + 2] == quote) {
                q += 3;
                break;
            }
        }
        if (c == L'\\') {
            py_decode_escape(s, &q, *line, &out, raw);
            continue;
        }
        if (c == L'\n') (*line)++;
        py_sb_appendc(&out, c);
        q++;
    }
    *i = q;
    const wchar_t *res = py_wndup(a, out.buf ? out.buf : L"", out.len);
    py_sb_free(&out);
    return res;
}

/* 数字字面量：规范化成 Animac 可接受的十进制整数/浮点文本。 */
static const wchar_t *py_lex_number(py_arena_t *a, const wchar_t *s, int *i,
                                    int line, int col) {
    int k = *i;
    wchar_t tmp[512];
    size_t tn = 0;
    int is_float = 0;
    int is_hex = 0, is_oct = 0, is_bin = 0;

    if (s[k] == L'0' && (s[k + 1] == L'x' || s[k + 1] == L'X')) {
        is_hex = 1; k += 2;
        while (py_is_hex(s[k]) || s[k] == L'_') {
            if (s[k] != L'_' && tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
            k++;
        }
    } else if (s[k] == L'0' && (s[k + 1] == L'o' || s[k + 1] == L'O')) {
        is_oct = 1; k += 2;
        while ((s[k] >= L'0' && s[k] <= L'7') || s[k] == L'_') {
            if (s[k] != L'_' && tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
            k++;
        }
    } else if (s[k] == L'0' && (s[k + 1] == L'b' || s[k + 1] == L'B')) {
        is_bin = 1; k += 2;
        while (s[k] == L'0' || s[k] == L'1' || s[k] == L'_') {
            if (s[k] != L'_' && tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
            k++;
        }
    } else {
        while (py_is_digit(s[k]) || s[k] == L'_') {
            if (s[k] != L'_' && tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
            k++;
        }
        if (s[k] == L'.') {
            is_float = 1;
            if (tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
            k++;
            while (py_is_digit(s[k]) || s[k] == L'_') {
                if (s[k] != L'_' && tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
                k++;
            }
        }
        if (s[k] == L'e' || s[k] == L'E') {
            int save = k;
            int kk = k + 1;
            if (s[kk] == L'+' || s[kk] == L'-') kk++;
            if (py_is_digit(s[kk])) {
                is_float = 1;
                if (tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
                k++;
                if (s[k] == L'+' || s[k] == L'-') {
                    if (tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
                    k++;
                }
                while (py_is_digit(s[k]) || s[k] == L'_') {
                    if (s[k] != L'_' && tn + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[tn++] = s[k];
                    k++;
                }
            } else {
                k = save;
            }
        }
    }
    tmp[tn] = L'\0';

    if (is_float) {
        if (tn == 0) py_fail(line, col, L"非法浮点字面量");
        /* 补前导 0：".5" -> "0.5" */
        *i = k;
        if (tmp[0] == L'.') {
            wchar_t buf2[520];
            buf2[0] = L'0';
            wmemcpy(buf2 + 1, tmp, tn + 1);
            return py_wdup(a, buf2);
        }
        return py_wdup(a, tmp);
    }

    if (is_hex || is_oct || is_bin) {
        int base = is_hex ? 16 : (is_oct ? 8 : 2);
        errno = 0;
        long long v = wcstoll(tmp, NULL, base);
        if (errno == ERANGE)
            py_fail(line, col, L"整数常量超出范围（Animac 整数载荷 ~59 位）");
        wchar_t buf2[64];
        swprintf(buf2, 64, L"%lld", v);
        *i = k;
        return py_wdup(a, buf2);
    }
    /* 十进制：去掉多余前导零（保留单个 0） */
    *i = k;
    {
        size_t z = 0;
        while (tmp[z] == L'0' && tmp[z + 1] != L'\0') z++;
        if (z > 0) return py_wdup(a, tmp + z);
        return py_wdup(a, tmp);
    }
}

/* 主词法入口。 */
static void py_lex(py_arena_t *a, const wchar_t *s, py_tokvec_t *out) {
    int i = 0, line = 1, col = 1;
    int len = (int)wcslen(s);
    int depth = 0; /* 括号深度：>0 时忽略换行 */
    int at_line_start = 1;
    int indents[256];
    int nindent = 1;
    indents[0] = 0;

    memset(out, 0, sizeof(*out));

#define PY_PK(o) ((i + (o) < len) ? s[i + (o)] : L'\0')

    while (i < len) {
        if (at_line_start) {
            at_line_start = 0;
            if (depth != 0) continue;
            int col0 = 0;
            int j = i;
            for (;;) {
                while (j < len && (s[j] == L' ' || s[j] == L'\t' || s[j] == L'\r')) {
                    if (s[j] == L'\t') col0 = (((col0 / 8) + 1) * 8);
                    else if (s[j] == L' ') col0++;
                    j++;
                }
                if (j < len && (s[j] == L'#' || s[j] == L'\n')) {
                    while (j < len && s[j] != L'\n') j++;
                    if (j < len) { j++; line++; }
                    col0 = 0;
                    continue;
                }
                break;
            }
            if (j >= len) { i = j; break; }
            if (col0 > indents[nindent - 1]) {
                if (nindent >= (int)(sizeof(indents) / sizeof(indents[0])))
                    py_fail(line, 1, L"缩进层级过深");
                indents[nindent++] = col0;
                py_tok_add(a, out, PY_T_INDENT, NULL, 0, line, 1);
            } else if (col0 < indents[nindent - 1]) {
                while (nindent > 1 && col0 < indents[nindent - 1]) {
                    nindent--;
                    py_tok_add(a, out, PY_T_DEDENT, NULL, 0, line, 1);
                }
                if (col0 != indents[nindent - 1])
                    py_fail(line, 1, L"缩进不匹配（缩进 %d 无法对应到任何外层层级）", col0);
            }
            i = j;
            col = col0 + 1;
            continue;
        }

        wchar_t c = s[i];

        if (c == L'\n') {
            if (depth == 0) py_tok_add(a, out, PY_T_NEWLINE, NULL, 0, line, col);
            i++;
            line++;
            col = 1;
            at_line_start = 1;
            continue;
        }
        if (c == L' ' || c == L'\t' || c == L'\r') { i++; col++; continue; }
        if (c == L'#') {
            while (i < len && s[i] != L'\n') i++;
            continue;
        }
        if (c == L'\\' && PY_PK(1) == L'\n') { i += 2; line++; col = 1; continue; }

        int start = i, start_col = col;

        /* 标识符 / 关键字 / 字符串前缀 */
        if (py_is_id_start(c)) {
            while (i < len && py_is_id_char(s[i])) { i++; col++; }
            const wchar_t *word = py_wndup(a, s + start, (size_t)(i - start));
            if (word[0] == L'\0') py_fail(line, start_col, L"非法标识符");
            /* 可能是带前缀的字符串：r"..." / f'...' 等 */
            if (i < len && (s[i] == L'\'' || s[i] == L'"') && py_is_str_prefix(word)) {
                int back = start;
                int l0 = line;
                const wchar_t *sv = py_lex_string(a, s, &back, &line, start_col, l0);
                if (sv) {
                    i = back;
                    py_tok_add(a, out, PY_T_STR, sv, wcslen(sv), l0, start_col);
                    continue;
                }
                i = start;
                py_fail(line, start_col, L"非法字符串前缀");
            }
            py_tok_add(a, out, py_is_keyword(word) ? PY_T_KEYWORD : PY_T_NAME,
                       word, wcslen(word), line, start_col);
            continue;
        }

        /* 数字 */
        if (py_is_digit(c) || (c == L'.' && py_is_digit(PY_PK(1)))) {
            int back = i;
            const wchar_t *num = py_lex_number(a, s, &back, line, start_col);
            i = back;
            col += (int)wcslen(num);
            py_tok_add(a, out, PY_T_NUM, num, wcslen(num), line, start_col);
            continue;
        }

        /* 字符串 */
        if (c == L'\'' || c == L'"') {
            int back = i;
            int l0 = line;
            const wchar_t *sv = py_lex_string(a, s, &back, &line, start_col, l0);
            if (!sv) py_fail(line, start_col, L"非法字符串");
            i = back;
            py_tok_add(a, out, PY_T_STR, sv, wcslen(sv), l0, start_col);
            continue;
        }

        /* 运算符（最长匹配） */
        {
            int matched = 0;
            for (int oi = 0; PY_OPS[oi]; oi++) {
                size_t ol = wcslen(PY_OPS[oi]);
                if (i + (int)ol <= len && wcsncmp(s + i, PY_OPS[oi], ol) == 0) {
                    if (PY_OPS[oi][0] == L'(' || PY_OPS[oi][0] == L'[' ||
                        PY_OPS[oi][0] == L'{')
                        depth++;
                    else if (PY_OPS[oi][0] == L')' || PY_OPS[oi][0] == L']' ||
                             PY_OPS[oi][0] == L'}') {
                        if (depth > 0) depth--;
                    }
                    py_tok_add(a, out, PY_T_OP, PY_OPS[oi], ol, line, start_col);
                    i += (int)ol;
                    col += (int)ol;
                    matched = 1;
                    break;
                }
            }
            if (matched) continue;
        }

        py_fail(line, start_col, L"非法字符 '%lc'", c);
    }

    if (out->n == 0 || out->v[out->n - 1].type != PY_T_NEWLINE)
        py_tok_add(a, out, PY_T_NEWLINE, NULL, 0, line, col);
    while (nindent > 1) {
        nindent--;
        py_tok_add(a, out, PY_T_DEDENT, NULL, 0, line, col);
    }
    py_tok_add(a, out, PY_T_EOF, NULL, 0, line, col);
#undef PY_PK
}

/* ============================================================================
 * 3. AST
 * ==========================================================================*/

typedef enum {
    PY_N_MODULE = 0,
    /* 表达式 */
    PY_N_NUM, PY_N_STR, PY_N_NAME, PY_N_TRUE, PY_N_FALSE, PY_N_NONE,
    PY_N_LIST, PY_N_TUPLE, PY_N_DICT, PY_N_LAMBDA,
    PY_N_BINOP, PY_N_UNARY, PY_N_CMP, PY_N_AND, PY_N_OR, PY_N_NOT,
    PY_N_IFEXP, PY_N_CALL, PY_N_ATTR, PY_N_SUBSCR, PY_N_SLICE, PY_N_COMP,
    PY_N_COMP_CLAUSE,
    /* 语句 */
    PY_N_EXPR, PY_N_ASSIGN, PY_N_AUGASSIGN, PY_N_IF, PY_N_WHILE, PY_N_FOR,
    PY_N_BREAK, PY_N_CONTINUE, PY_N_PASS, PY_N_RETURN, PY_N_DEF,
    PY_N_IMPORT, PY_N_FROMIMPORT, PY_N_GLOBAL, PY_N_NONLOCAL, PY_N_ASSERT, PY_N_DEL
} py_ntype_t;

typedef struct py_node py_node_t;
typedef struct py_scope py_scope_t;

typedef struct {
    py_node_t **v;
    size_t n, cap;
} py_nodelist_t;

struct py_node {
    py_ntype_t type;
    int line, col;
    const wchar_t *s; /* 名字 / 运算符 / 字面量文本 */
    py_node_t *a, *b, *c, *d;
    py_nodelist_t vec;  /* 主列表：元素/实参/形参/语句体 */
    py_nodelist_t vec2; /* 次列表：键值/else 体/赋值目标 */
    py_strlist_t strs;  /* 比较运算符序列 / from-import 成员名 */
    py_scope_t *scope;  /* def/lambda/module 的作用域 */
    int ret_ty;         /* def：推断出的返回类型 */
    int arity;          /* def：形参个数 */
};

static py_node_t *py_new_node(py_arena_t *a, py_ntype_t type, int line, int col) {
    py_node_t *n = (py_node_t *)py_arena_alloc(a, sizeof(py_node_t));
    memset(n, 0, sizeof(*n));
    n->type = type;
    n->line = line;
    n->col = col;
    return n;
}

static void py_nodelist_add(py_arena_t *a, py_nodelist_t *l, py_node_t *n) {
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 8;
        py_node_t **nv = (py_node_t **)py_arena_alloc(a, nc * sizeof(*nv));
        if (l->n) memcpy(nv, l->v, l->n * sizeof(*nv));
        l->v = nv;
        l->cap = nc;
    }
    l->v[l->n++] = n;
}

/* ============================================================================
 * 4. 语法分析
 * ==========================================================================*/

typedef struct {
    py_arena_t *a;
    py_tok_t *toks;
    size_t n, pos;
} py_parser_t;

static py_tok_t *py_pk(py_parser_t *p) { return &p->toks[p->pos]; }
static py_tok_t *py_pk2(py_parser_t *p) {
    return (p->pos + 1 < p->n) ? &p->toks[p->pos + 1] : &p->toks[p->n - 1];
}
static int py_at(py_parser_t *p, py_tok_type_t t) { return py_pk(p)->type == t; }
static int py_at_kw(py_parser_t *p, const wchar_t *kw) {
    return py_pk(p)->type == PY_T_KEYWORD && wcscmp(py_pk(p)->text, kw) == 0;
}
static int py_at_op(py_parser_t *p, const wchar_t *op) {
    return py_pk(p)->type == PY_T_OP && wcscmp(py_pk(p)->text, op) == 0;
}
static int py_accept_op(py_parser_t *p, const wchar_t *op) {
    if (py_at_op(p, op)) { p->pos++; return 1; }
    return 0;
}
static int py_accept_kw(py_parser_t *p, const wchar_t *kw) {
    if (py_at_kw(p, kw)) { p->pos++; return 1; }
    return 0;
}
static void py_expect_op(py_parser_t *p, const wchar_t *op) {
    if (!py_accept_op(p, op)) {
        py_tok_t *t = py_pk(p);
        py_fail(t->line, t->col, L"期望 '%ls'，得到 '%ls'", op,
                t->text ? t->text : L"换行/文件尾");
    }
}
static void py_expect_kw(py_parser_t *p, const wchar_t *kw) {
    if (!py_accept_kw(p, kw)) {
        py_tok_t *t = py_pk(p);
        py_fail(t->line, t->col, L"期望关键字 '%ls'，得到 '%ls'", kw,
                t->text ? t->text : L"换行/文件尾");
    }
}
static const wchar_t *py_expect_name(py_parser_t *p) {
    py_tok_t *t = py_pk(p);
    if (t->type != PY_T_NAME)
        py_fail(t->line, t->col, L"期望标识符，得到 '%ls'",
                t->text ? t->text : L"换行/文件尾");
    p->pos++;
    return t->text;
}
static void py_skip_newlines(py_parser_t *p) {
    while (py_at(p, PY_T_NEWLINE)) p->pos++;
}

static void py_parse_suite(py_parser_t *p, py_nodelist_t *body);
static py_node_t *py_parse_test(py_parser_t *p);
static py_node_t *py_parse_testlist(py_parser_t *p);
static py_node_t *py_parse_or(py_parser_t *p);
static py_node_t *py_parse_and(py_parser_t *p);
static py_node_t *py_parse_not(py_parser_t *p);
static py_node_t *py_parse_comparison(py_parser_t *p);
static py_node_t *py_parse_bitor(py_parser_t *p);
static py_node_t *py_parse_bitxor(py_parser_t *p);
static py_node_t *py_parse_bitand(py_parser_t *p);
static py_node_t *py_parse_shift(py_parser_t *p);
static py_node_t *py_parse_arith(py_parser_t *p);
static py_node_t *py_parse_term(py_parser_t *p);
static py_node_t *py_parse_factor(py_parser_t *p);
static py_node_t *py_parse_power(py_parser_t *p);
static py_node_t *py_parse_atom_raw(py_parser_t *p);
static py_node_t *py_parse_trailers(py_parser_t *p);
static py_node_t *py_parse_expr_atom(py_parser_t *p);
static void py_parse_stmt(py_parser_t *p, py_nodelist_t *body);

static py_node_t *py_parse_for_target(py_parser_t *p) {
    py_node_t *tgt = py_new_node(p->a, PY_N_NAME, py_pk(p)->line, py_pk(p)->col);
    tgt->s = py_expect_name(p);
    if (!py_at_op(p, L",")) return tgt;
    py_node_t *tup = py_new_node(p->a, PY_N_TUPLE, tgt->line, tgt->col);
    py_nodelist_add(p->a, &tup->vec, tgt);
    while (py_accept_op(p, L",")) {
        py_node_t *m = py_new_node(p->a, PY_N_NAME, py_pk(p)->line, py_pk(p)->col);
        m->s = py_expect_name(p);
        py_nodelist_add(p->a, &tup->vec, m);
    }
    return tup;
}

/* ---------- 表达式 ---------- */

static py_node_t *py_bin(py_parser_t *p, const wchar_t *op, py_node_t *l, py_node_t *r) {
    py_node_t *n = py_new_node(p->a, PY_N_BINOP, l->line, l->col);
    n->s = op;
    n->a = l;
    n->b = r;
    return n;
}

static py_node_t *py_parse_or(py_parser_t *p) {
    py_node_t *first = py_parse_and(p);
    if (!py_at_kw(p, L"or")) return first;
    py_node_t *n = py_new_node(p->a, PY_N_OR, first->line, first->col);
    py_nodelist_add(p->a, &n->vec, first);
    while (py_accept_kw(p, L"or")) py_nodelist_add(p->a, &n->vec, py_parse_and(p));
    return n;
}
static py_node_t *py_parse_and(py_parser_t *p) {
    py_node_t *first = py_parse_not(p);
    if (!py_at_kw(p, L"and")) return first;
    py_node_t *n = py_new_node(p->a, PY_N_AND, first->line, first->col);
    py_nodelist_add(p->a, &n->vec, first);
    while (py_accept_kw(p, L"and")) {
        py_nodelist_add(p->a, &n->vec, py_parse_not(p));
    }
    return n;
}
static py_node_t *py_parse_not(py_parser_t *p) {
    if (py_accept_kw(p, L"not")) {
        py_node_t *n = py_new_node(p->a, PY_N_NOT, py_pk(p)->line, py_pk(p)->col);
        n->a = py_parse_not(p);
        return n;
    }
    return py_parse_comparison(p);
}
static py_node_t *py_parse_bitor(py_parser_t *p);
static py_node_t *py_parse_comparison(py_parser_t *p) {
    py_node_t *first = py_parse_bitor(p);
    py_node_t *n = NULL;
    for (;;) {
        const wchar_t *op = NULL;
        if (py_pk(p)->type == PY_T_OP) {
            const wchar_t *t = py_pk(p)->text;
            if (!wcscmp(t, L"<") || !wcscmp(t, L">") || !wcscmp(t, L"==") ||
                !wcscmp(t, L"<=") || !wcscmp(t, L">=") || !wcscmp(t, L"!=")) {
                op = t;
                p->pos++;
            }
        } else if (py_at_kw(p, L"in")) {
            op = L"in";
            p->pos++;
        } else if (py_at_kw(p, L"is")) {
            p->pos++;
            op = py_accept_kw(p, L"not") ? L"is not" : L"is";
        } else if (py_at_kw(p, L"not") && py_pk2(p)->type == PY_T_KEYWORD &&
                   !wcscmp(py_pk2(p)->text, L"in")) {
            p->pos += 2;
            op = L"not in";
        }
        if (!op) break;
        if (!n) {
            n = py_new_node(p->a, PY_N_CMP, first->line, first->col);
            py_nodelist_add(p->a, &n->vec, first);
        }
        py_strlist_add(p->a, &n->strs, op);
        py_nodelist_add(p->a, &n->vec, py_parse_bitor(p));
    }
    return n ? n : first;
}

static py_node_t *py_parse_bitor(py_parser_t *p) {
    py_node_t *l = py_parse_bitxor(p);
    while (py_accept_op(p, L"|")) l = py_bin(p, L"|", l, py_parse_bitxor(p));
    return l;
}
static py_node_t *py_parse_bitxor(py_parser_t *p) {
    py_node_t *l = py_parse_bitand(p);
    while (py_accept_op(p, L"^")) l = py_bin(p, L"^", l, py_parse_bitand(p));
    return l;
}
static py_node_t *py_parse_bitand(py_parser_t *p) {
    py_node_t *l = py_parse_shift(p);
    while (py_accept_op(p, L"&")) l = py_bin(p, L"&", l, py_parse_shift(p));
    return l;
}
static py_node_t *py_parse_shift(py_parser_t *p) {
    py_node_t *l = py_parse_arith(p);
    for (;;) {
        if (py_accept_op(p, L"<<")) l = py_bin(p, L"<<", l, py_parse_arith(p));
        else if (py_accept_op(p, L">>")) l = py_bin(p, L">>", l, py_parse_arith(p));
        else break;
    }
    return l;
}
static py_node_t *py_parse_arith(py_parser_t *p) {
    py_node_t *l = py_parse_term(p);
    for (;;) {
        if (py_accept_op(p, L"+")) l = py_bin(p, L"+", l, py_parse_term(p));
        else if (py_accept_op(p, L"-")) l = py_bin(p, L"-", l, py_parse_term(p));
        else break;
    }
    return l;
}
static py_node_t *py_parse_term(py_parser_t *p) {
    py_node_t *l = py_parse_factor(p);
    for (;;) {
        if (py_accept_op(p, L"*")) l = py_bin(p, L"*", l, py_parse_factor(p));
        else if (py_accept_op(p, L"/")) l = py_bin(p, L"/", l, py_parse_factor(p));
        else if (py_accept_op(p, L"//")) l = py_bin(p, L"//", l, py_parse_factor(p));
        else if (py_accept_op(p, L"%")) l = py_bin(p, L"%", l, py_parse_factor(p));
        else break;
    }
    return l;
}
static py_node_t *py_parse_factor(py_parser_t *p) {
    if (py_at_op(p, L"+") || py_at_op(p, L"-") || py_at_op(p, L"~")) {
        const wchar_t *op = py_pk(p)->text;
        int line = py_pk(p)->line, col = py_pk(p)->col;
        p->pos++;
        py_node_t *n = py_new_node(p->a, PY_N_UNARY, line, col);
        n->s = op;
        n->a = py_parse_factor(p);
        return n;
    }
    return py_parse_power(p);
}
static py_node_t *py_parse_power(py_parser_t *p) {
    py_node_t *l = py_parse_expr_atom(p);
    if (py_accept_op(p, L"**")) return py_bin(p, L"**", l, py_parse_factor(p));
    return l;
}

static py_node_t *py_parse_subscript(py_parser_t *p, py_node_t *obj) {
    int line = py_pk(p)->line, col = py_pk(p)->col;
    py_expect_op(p, L"[");
    py_node_t *lo = NULL, *hi = NULL, *st = NULL;
    if (!py_at_op(p, L":")) lo = py_parse_test(p);
    if (py_accept_op(p, L":")) {
        if (!py_at_op(p, L":") && !py_at_op(p, L"]")) hi = py_parse_test(p);
        if (py_accept_op(p, L":")) {
            if (!py_at_op(p, L"]")) st = py_parse_test(p);
        }
        py_expect_op(p, L"]");
        py_node_t *n = py_new_node(p->a, PY_N_SLICE, line, col);
        n->a = obj; n->b = lo; n->c = hi; n->d = st;
        return n;
    }
    py_expect_op(p, L"]");
    py_node_t *n = py_new_node(p->a, PY_N_SUBSCR, line, col);
    n->a = obj; n->b = lo;
    return n;
}

static py_node_t *py_parse_call(py_parser_t *p, py_node_t *fn) {
    int line = py_pk(p)->line, col = py_pk(p)->col;
    py_expect_op(p, L"(");
    py_node_t *n = py_new_node(p->a, PY_N_CALL, line, col);
    n->a = fn;
    if (!py_at_op(p, L")")) {
        for (;;) {
            if (py_at_op(p, L"*") || py_at_op(p, L"**"))
                py_fail(py_pk(p)->line, py_pk(p)->col, L"不支持 *args / **kwargs 实参");
            /* 关键字实参：NAME '=' expr（仅 print 的 sep/end 支持） */
            if (py_pk(p)->type == PY_T_NAME && py_pk2(p)->type == PY_T_OP &&
                !wcscmp(py_pk2(p)->text, L"=")) {
                py_node_t *kw = py_new_node(p->a, PY_N_ASSIGN,
                                            py_pk(p)->line, py_pk(p)->col);
                kw->s = py_pk(p)->text;
                p->pos += 2;
                kw->a = py_parse_test(p);
                py_nodelist_add(p->a, &n->vec2, kw);
            } else {
                py_nodelist_add(p->a, &n->vec, py_parse_test(p));
            }
            if (py_accept_op(p, L",")) {
                if (py_at_op(p, L")")) break;
                continue;
            }
            break;
        }
    }
    py_expect_op(p, L")");
    return n;
}

static py_node_t *py_parse_trailers(py_parser_t *p) {
    py_node_t *x = py_parse_atom_raw(p);
    for (;;) {
        if (py_at_op(p, L"(")) {
            x = py_parse_call(p, x);
        } else if (py_at_op(p, L"[")) {
            x = py_parse_subscript(p, x);
        } else if (py_accept_op(p, L".")) {
            int line = py_pk(p)->line, col = py_pk(p)->col;
            const wchar_t *name = py_expect_name(p);
            py_node_t *n = py_new_node(p->a, PY_N_ATTR, line, col);
            n->a = x;
            n->s = name;
            x = n;
        } else {
            break;
        }
    }
    return x;
}

static py_node_t *py_parse_atom_raw(py_parser_t *p) {
    py_tok_t *t = py_pk(p);
    switch (t->type) {
        case PY_T_NUM: {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_NUM, t->line, t->col);
            n->s = t->text;
            return n;
        }
        case PY_T_STR: {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_STR, t->line, t->col);
            n->s = t->text;
            return n;
        }
        case PY_T_NAME: {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_NAME, t->line, t->col);
            n->s = t->text;
            return n;
        }
        case PY_T_KEYWORD: {
            if (!wcscmp(t->text, L"True")) { p->pos++; return py_new_node(p->a, PY_N_TRUE, t->line, t->col); }
            if (!wcscmp(t->text, L"False")) { p->pos++; return py_new_node(p->a, PY_N_FALSE, t->line, t->col); }
            if (!wcscmp(t->text, L"None")) { p->pos++; return py_new_node(p->a, PY_N_NONE, t->line, t->col); }
            if (!wcscmp(t->text, L"lambda")) {
                p->pos++;
                py_node_t *n = py_new_node(p->a, PY_N_LAMBDA, t->line, t->col);
                if (!py_at_op(p, L":")) {
                    for (;;) {
                        if (py_at_op(p, L"*") || py_at_op(p, L"**"))
                            py_fail(py_pk(p)->line, py_pk(p)->col, L"不支持 *args / **kwargs 形参");
                        const wchar_t *pn = py_expect_name(p);
                        if (py_accept_op(p, L"="))
                            py_fail(t->line, t->col, L"lambda 不支持默认参数");
                        py_node_t *arg = py_new_node(p->a, PY_N_NAME, t->line, t->col);
                        arg->s = pn;
                        py_nodelist_add(p->a, &n->vec, arg);
                        if (!py_accept_op(p, L",")) break;
                        if (py_at_op(p, L":")) break;
                    }
                }
                py_expect_op(p, L":");
                n->a = py_parse_test(p);
                return n;
            }
            py_fail(t->line, t->col, L"表达式位置出现关键字 '%ls'", t->text);
            return NULL;
        }
        case PY_T_OP: {
            if (!wcscmp(t->text, L"(")) {
                p->pos++;
                if (py_accept_op(p, L")")) {
                    py_node_t *n = py_new_node(p->a, PY_N_TUPLE, t->line, t->col);
                    return n;
                }
                py_node_t *first = py_parse_test(p);
                if (py_at_op(p, L",")) {
                    py_node_t *n = py_new_node(p->a, PY_N_TUPLE, t->line, t->col);
                    py_nodelist_add(p->a, &n->vec, first);
                    while (py_accept_op(p, L",")) {
                        if (py_at_op(p, L")")) break;
                        py_nodelist_add(p->a, &n->vec, py_parse_test(p));
                    }
                    py_expect_op(p, L")");
                    return n;
                }
                py_expect_op(p, L")");
                return first;
            }
            if (!wcscmp(t->text, L"[")) {
                p->pos++;
                if (py_accept_op(p, L"]")) {
                    return py_new_node(p->a, PY_N_LIST, t->line, t->col);
                }
                py_node_t *first = py_parse_test(p);
                if (py_at_kw(p, L"for")) {
                    /* 列表推导式：[elem for x in it if cond ...] */
                    py_node_t *n = py_new_node(p->a, PY_N_COMP, t->line, t->col);
                    n->a = first;
                    for (;;) {
                        if (py_accept_kw(p, L"for")) {
                            py_node_t *cl = py_new_node(p->a, PY_N_COMP_CLAUSE,
                                                        py_pk(p)->line, py_pk(p)->col);
                            cl->s = L"for";
                            cl->a = py_parse_for_target(p);
                            py_expect_kw(p, L"in");
                            cl->b = py_parse_or(p);
                            py_nodelist_add(p->a, &n->vec, cl);
                        } else if (py_accept_kw(p, L"if")) {
                            py_node_t *cl = py_new_node(p->a, PY_N_COMP_CLAUSE,
                                                        py_pk(p)->line, py_pk(p)->col);
                            cl->s = L"if";
                            cl->a = py_parse_or(p);
                            py_nodelist_add(p->a, &n->vec, cl);
                        } else {
                            break;
                        }
                    }
                    py_expect_op(p, L"]");
                    return n;
                }
                py_node_t *n = py_new_node(p->a, PY_N_LIST, t->line, t->col);
                py_nodelist_add(p->a, &n->vec, first);
                for (;;) {
                    if (!py_accept_op(p, L",")) break;
                    if (py_at_op(p, L"]")) break;
                    py_nodelist_add(p->a, &n->vec, py_parse_test(p));
                }
                py_expect_op(p, L"]");
                return n;
            }
            if (!wcscmp(t->text, L"{")) {
                p->pos++;
                py_node_t *n = py_new_node(p->a, PY_N_DICT, t->line, t->col);
                if (!py_at_op(p, L"}")) {
                    for (;;) {
                        py_node_t *k = py_parse_test(p);
                        if (!py_accept_op(p, L":"))
                            py_fail(t->line, t->col, L"只支持字典字面量（不支持集合字面量）");
                        py_nodelist_add(p->a, &n->vec, k);
                        py_nodelist_add(p->a, &n->vec2, py_parse_test(p));
                        if (py_accept_op(p, L",")) {
                            if (py_at_op(p, L"}")) break;
                            continue;
                        }
                        break;
                    }
                }
                py_expect_op(p, L"}");
                return n;
            }
            py_fail(t->line, t->col, L"表达式位置出现非法记号 '%ls'", t->text);
            return NULL;
        }
        default:
            py_fail(t->line, t->col, L"表达式不完整");
            return NULL;
    }
}

static py_node_t *py_parse_expr_atom(py_parser_t *p) { return py_parse_trailers(p); }

static py_node_t *py_parse_test(py_parser_t *p) {
    py_node_t *x = py_parse_or(p);
    if (py_accept_kw(p, L"if")) {
        py_node_t *n = py_new_node(p->a, PY_N_IFEXP, x->line, x->col);
        n->a = py_parse_or(p);
        py_expect_kw(p, L"else");
        n->b = x;
        n->c = py_parse_test(p);
        return n;
    }
    return x;
}

static py_node_t *py_parse_testlist(py_parser_t *p) {
    py_node_t *first = py_parse_test(p);
    if (!py_at_op(p, L",")) return first;
    py_node_t *n = py_new_node(p->a, PY_N_TUPLE, first->line, first->col);
    py_nodelist_add(p->a, &n->vec, first);
    while (py_accept_op(p, L",")) {
        if (py_at(p, PY_T_NEWLINE) || py_at(p, PY_T_EOF) || py_at(p, PY_T_DEDENT))
            break;
        py_nodelist_add(p->a, &n->vec, py_parse_test(p));
    }
    return n;
}

/* ---------- 语句 ---------- */

static py_node_t *py_parse_simple_stmt(py_parser_t *p) {
    py_tok_t *t = py_pk(p);
    if (t->type == PY_T_KEYWORD) {
        if (!wcscmp(t->text, L"pass")) {
            p->pos++;
            return py_new_node(p->a, PY_N_PASS, t->line, t->col);
        }
        if (!wcscmp(t->text, L"break")) {
            p->pos++;
            return py_new_node(p->a, PY_N_BREAK, t->line, t->col);
        }
        if (!wcscmp(t->text, L"continue")) {
            p->pos++;
            return py_new_node(p->a, PY_N_CONTINUE, t->line, t->col);
        }
        if (!wcscmp(t->text, L"return")) {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_RETURN, t->line, t->col);
            if (!py_at(p, PY_T_NEWLINE) && !py_at(p, PY_T_EOF) &&
                !py_at(p, PY_T_DEDENT) && !py_at_op(p, L";"))
                n->a = py_parse_testlist(p);
            return n;
        }
        if (!wcscmp(t->text, L"global") || !wcscmp(t->text, L"nonlocal")) {
            int is_global = !wcscmp(t->text, L"global");
            p->pos++;
            py_node_t *n = py_new_node(p->a, is_global ? PY_N_GLOBAL : PY_N_NONLOCAL,
                                       t->line, t->col);
            for (;;) {
                py_node_t *nm = py_new_node(p->a, PY_N_NAME, py_pk(p)->line, py_pk(p)->col);
                nm->s = py_expect_name(p);
                py_nodelist_add(p->a, &n->vec, nm);
                if (!py_accept_op(p, L",")) break;
            }
            return n;
        }
        if (!wcscmp(t->text, L"assert")) {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_ASSERT, t->line, t->col);
            n->a = py_parse_test(p);
            if (py_accept_op(p, L",")) n->b = py_parse_test(p);
            return n;
        }
        if (!wcscmp(t->text, L"import")) {
            p->pos++;
            if (py_pk(p)->type == PY_T_NAME && !wcscmp(py_pk(p)->text, L"animac")) {
                p->pos++;
                if (py_accept_kw(p, L"as")) (void)py_expect_name(p);
                /* animac 是 CPython 侧的原生库 shim，翻译时忽略 */
                return py_new_node(p->a, PY_N_PASS, t->line, t->col);
            }
            py_node_t *n = py_new_node(p->a, PY_N_IMPORT, t->line, t->col);
            for (;;) {
                const wchar_t *mod = py_expect_name(p);
                while (py_accept_op(p, L"."))
                    py_fail(t->line, t->col, L"不支持点号模块路径");
                const wchar_t *alias = mod;
                if (py_accept_kw(p, L"as")) alias = py_expect_name(p);
                py_node_t *mn = py_new_node(p->a, PY_N_NAME, t->line, t->col);
                mn->s = mod;
                py_node_t *an = py_new_node(p->a, PY_N_NAME, t->line, t->col);
                an->s = alias;
                py_nodelist_add(p->a, &n->vec, mn);
                py_nodelist_add(p->a, &n->vec2, an);
                if (!py_accept_op(p, L",")) break;
            }
            return n;
        }
        if (!wcscmp(t->text, L"from")) {
            p->pos++;
            const wchar_t *mod = py_expect_name(p);
            if (!wcscmp(mod, L"animac") && py_at_kw(p, L"import") &&
                py_pk2(p)->type == PY_T_OP && !wcscmp(py_pk2(p)->text, L"*")) {
                p->pos += 2; /* import * */
                return py_new_node(p->a, PY_N_PASS, t->line, t->col);
            }
            while (py_accept_op(p, L"."))
                py_fail(t->line, t->col, L"不支持点号模块路径");
            py_expect_kw(p, L"import");
            if (py_accept_op(p, L"*"))
                py_fail(t->line, t->col, L"不支持 from ... import *");
            py_node_t *n = py_new_node(p->a, PY_N_FROMIMPORT, t->line, t->col);
            n->s = mod;
            for (;;) {
                if (py_accept_op(p, L"(")) {
                    if (!py_at_op(p, L")")) {
                        for (;;) {
                            const wchar_t *m = py_expect_name(p);
                            py_strlist_add(p->a, &n->strs, m);
                            if (py_accept_op(p, L",")) {
                                if (py_at_op(p, L")")) break;
                                continue;
                            }
                            break;
                        }
                    }
                    py_expect_op(p, L")");
                    break;
                }
                py_strlist_add(p->a, &n->strs, py_expect_name(p));
                if (!py_accept_op(p, L",")) break;
            }
            return n;
        }
        if (!wcscmp(t->text, L"del")) {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_DEL, t->line, t->col);
            n->a = py_parse_testlist(p);
            return n;
        }
        if (!wcscmp(t->text, L"raise")) py_fail(t->line, t->col, L"不支持 raise 语句");
        if (!wcscmp(t->text, L"yield")) py_fail(t->line, t->col, L"不支持 yield（生成器）");
        if (!wcscmp(t->text, L"class")) py_fail(t->line, t->col, L"不支持 class 定义");
        if (!wcscmp(t->text, L"try")) py_fail(t->line, t->col, L"不支持 try/except");
        if (!wcscmp(t->text, L"with")) py_fail(t->line, t->col, L"不支持 with 语句");
        if (!wcscmp(t->text, L"async") || !wcscmp(t->text, L"await"))
            py_fail(t->line, t->col, L"不支持 async/await");
        if (!wcscmp(t->text, L"match")) py_fail(t->line, t->col, L"不支持 match 语句");
    }

    /* 表达式语句 / 赋值 / 增强赋值 */
    py_node_t *first = py_parse_testlist(p);

    if (py_accept_op(p, L"=")) {
        py_node_t *n = py_new_node(p->a, PY_N_ASSIGN, t->line, t->col);
        py_nodelist_add(p->a, &n->vec, first);
        for (;;) {
            py_node_t *v = py_parse_testlist(p);
            if (py_accept_op(p, L"=")) {
                py_nodelist_add(p->a, &n->vec, v);
                continue;
            }
            n->a = v;
            break;
        }
        return n;
    }

    static const wchar_t *augops[] = {
        L"+=", L"-=", L"*=", L"/=", L"//=", L"%=", L"**=", L"&=", L"|=", L"^=", L"<<=", L">>=", NULL
    };
    for (int i = 0; augops[i]; i++) {
        if (py_at_op(p, augops[i])) {
            const wchar_t *op = augops[i];
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_AUGASSIGN, t->line, t->col);
            n->a = first;
            n->s = op;
            n->b = py_parse_testlist(p);
            return n;
        }
    }

    /* 变量注解：x: T [= v] */
    if (py_at_op(p, L":") && first->type == PY_N_NAME) {
        p->pos++;
        (void)py_parse_test(p);
        if (py_accept_op(p, L"=")) {
            py_node_t *n = py_new_node(p->a, PY_N_ASSIGN, t->line, t->col);
            py_nodelist_add(p->a, &n->vec, first);
            n->a = py_parse_testlist(p);
            return n;
        }
        return py_new_node(p->a, PY_N_PASS, t->line, t->col);
    }

    py_node_t *n = py_new_node(p->a, PY_N_EXPR, t->line, t->col);
    n->a = first;
    return n;
}

static void py_parse_simple_line(py_parser_t *p, py_nodelist_t *body) {
    for (;;) {
        py_nodelist_add(p->a, body, py_parse_simple_stmt(p));
        if (py_accept_op(p, L";")) {
            if (py_at(p, PY_T_NEWLINE) || py_at(p, PY_T_EOF) || py_at(p, PY_T_DEDENT))
                break;
            continue;
        }
        break;
    }
    if (py_at(p, PY_T_NEWLINE)) p->pos++;
    else if (!py_at(p, PY_T_EOF) && !py_at(p, PY_T_DEDENT))
        py_fail(py_pk(p)->line, py_pk(p)->col, L"语句后缺少换行");
}

static void py_parse_suite(py_parser_t *p, py_nodelist_t *body) {
    py_expect_op(p, L":");
    if (py_at(p, PY_T_NEWLINE)) {
        p->pos++;
        py_skip_newlines(p);
        if (!py_at(p, PY_T_INDENT))
            py_fail(py_pk(p)->line, py_pk(p)->col, L"期望缩进块");
        p->pos++;
        py_skip_newlines(p);
        while (!py_at(p, PY_T_DEDENT) && !py_at(p, PY_T_EOF)) {
            if (py_at(p, PY_T_NEWLINE)) { p->pos++; continue; }
            py_parse_stmt(p, body);
        }
        if (py_at(p, PY_T_DEDENT)) p->pos++;
        return;
    }
    py_parse_simple_line(p, body);
}

static void py_parse_stmt(py_parser_t *p, py_nodelist_t *body) {
    py_tok_t *t = py_pk(p);
    if (t->type == PY_T_KEYWORD) {
        if (!wcscmp(t->text, L"if")) {
            p->pos++;
            py_node_t *head = py_new_node(p->a, PY_N_IF, t->line, t->col);
            head->a = py_parse_test(p);
            py_parse_suite(p, &head->vec);
            py_node_t *cur = head;
            while (py_at_kw(p, L"elif")) {
                py_tok_t *e = py_pk(p);
                p->pos++;
                py_node_t *nn = py_new_node(p->a, PY_N_IF, e->line, e->col);
                nn->a = py_parse_test(p);
                py_parse_suite(p, &nn->vec);
                py_nodelist_add(p->a, &cur->vec2, nn);
                cur = nn;
            }
            if (py_accept_kw(p, L"else")) py_parse_suite(p, &cur->vec2);
            py_nodelist_add(p->a, body, head);
            return;
        }
        if (!wcscmp(t->text, L"while")) {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_WHILE, t->line, t->col);
            n->a = py_parse_test(p);
            py_parse_suite(p, &n->vec);
            if (py_at_kw(p, L"else"))
                py_fail(py_pk(p)->line, py_pk(p)->col, L"暂不支持 while ... else");
            py_nodelist_add(p->a, body, n);
            return;
        }
        if (!wcscmp(t->text, L"for")) {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_FOR, t->line, t->col);
            n->a = py_parse_for_target(p);
            py_expect_kw(p, L"in");
            n->b = py_parse_testlist(p);
            py_parse_suite(p, &n->vec);
            if (py_at_kw(p, L"else"))
                py_fail(py_pk(p)->line, py_pk(p)->col, L"暂不支持 for ... else");
            py_nodelist_add(p->a, body, n);
            return;
        }
        if (!wcscmp(t->text, L"def")) {
            p->pos++;
            py_node_t *n = py_new_node(p->a, PY_N_DEF, t->line, t->col);
            n->s = py_expect_name(p);
            py_expect_op(p, L"(");
            if (!py_at_op(p, L")")) {
                for (;;) {
                    if (py_at_op(p, L"*") || py_at_op(p, L"**"))
                        py_fail(py_pk(p)->line, py_pk(p)->col, L"不支持 *args / **kwargs 形参");
                    if (py_at_op(p, L"/"))
                        py_fail(py_pk(p)->line, py_pk(p)->col, L"不支持仅位置参数 /");
                    const wchar_t *pn = py_expect_name(p);
                    if (py_accept_op(p, L":")) (void)py_parse_test(p); /* 注解忽略 */
                    if (py_at_op(p, L"="))
                        py_fail(py_pk(p)->line, py_pk(p)->col,
                                L"不支持默认参数（改为 b=None 并在函数体内判断）");
                    py_node_t *arg = py_new_node(p->a, PY_N_NAME, t->line, t->col);
                    arg->s = pn;
                    py_nodelist_add(p->a, &n->vec, arg);
                    if (!py_accept_op(p, L",")) break;
                    if (py_at_op(p, L")")) break;
                }
            }
            py_expect_op(p, L")");
            if (py_accept_op(p, L"->")) (void)py_parse_test(p); /* 返回注解忽略 */
            n->arity = (int)n->vec.n;
            py_parse_suite(p, &n->vec2);
            py_nodelist_add(p->a, body, n);
            return;
        }
    }
    py_parse_simple_line(p, body);
}

static py_node_t *py_parse_module(py_parser_t *p) {
    py_node_t *m = py_new_node(p->a, PY_N_MODULE, 1, 1);
    while (!py_at(p, PY_T_EOF)) {
        if (py_at(p, PY_T_NEWLINE)) { p->pos++; continue; }
        if (py_at(p, PY_T_INDENT))
            py_fail(py_pk(p)->line, py_pk(p)->col, L"意外的缩进");
        py_parse_stmt(p, &m->vec);
    }
    return m;
}

/* ============================================================================
 * 5. 名字、内建、作用域、类型
 * ==========================================================================*/

/* Animac 的 28 个句法关键字：Python 标识符与之同名时必须改名。 */
static const wchar_t *PY_AM_KEYWORDS[] = {
    L"lambda", L"define", L"set!", L"let", L"begin", L"return", L"...", L"_",
    L"if", L"and", L"or", L"cond", L"else", L"for", L"while", L"break",
    L"continue", L"case", L"do", L"quote", L"quasiquote", L"unquote", L"import",
    L"native", L"define-syntax", L"let-syntax", L"letrec-syntax", L"syntax-rules",
    NULL
};

/* Animac 的 37 个内建变量：用户 define 同名会遮蔽它，因此也要改名。 */
static const wchar_t *PY_AM_BUILTINS[] = {
    L"+", L"-", L"*", L"/", L"mod", L"pow", L"not", L">", L"<", L">=", L"<=",
    L"==", L"eq?", L"eqv?", L"equal?", L"null?", L"undefined?", L"atom?",
    L"list?", L"number?", L"nan?", L"typeof", L"car", L"cdr", L"cons",
    L"get_item", L"set_item!", L"push", L"pop", L"length", L"display",
    L"newline", L"write", L"read", L"call/cc", L"fork", L"dynamic-wind", NULL
};

static int py_needs_mangle(const wchar_t *name) {
    for (int i = 0; PY_AM_KEYWORDS[i]; i++)
        if (!wcscmp(PY_AM_KEYWORDS[i], name)) return 1;
    for (int i = 0; PY_AM_BUILTINS[i]; i++)
        if (!wcscmp(PY_AM_BUILTINS[i], name)) return 1;
    return 0;
}

/* 返回 mangle 后的名字（arena 所有）。 */
static const wchar_t *py_mangle(py_arena_t *a, const wchar_t *name) {
    if (!py_needs_mangle(name)) return name;
    size_t n = wcslen(name);
    wchar_t *buf = (wchar_t *)py_arena_alloc(a, (n + 8) * sizeof(wchar_t));
    wcscpy(buf, L"%p_v_");
    wcscat(buf, name);
    return buf;
}

/* Python 内建函数（子集）。 */
typedef enum {
    PY_B_PRINT, PY_B_LEN, PY_B_STR, PY_B_REPR, PY_B_INT, PY_B_FLOAT, PY_B_BOOL,
    PY_B_ABS, PY_B_MIN, PY_B_MAX, PY_B_SUM, PY_B_ANY, PY_B_ALL, PY_B_RANGE,
    PY_B_LIST, PY_B_INPUT
} py_builtin_id_t;

static const struct {
    const wchar_t *name;
    py_builtin_id_t id;
} PY_BUILTINS[] = {
    {L"print", PY_B_PRINT}, {L"len", PY_B_LEN}, {L"str", PY_B_STR},
    {L"repr", PY_B_REPR}, {L"int", PY_B_INT}, {L"float", PY_B_FLOAT},
    {L"bool", PY_B_BOOL}, {L"abs", PY_B_ABS}, {L"min", PY_B_MIN},
    {L"max", PY_B_MAX}, {L"sum", PY_B_SUM}, {L"any", PY_B_ANY},
    {L"all", PY_B_ALL}, {L"range", PY_B_RANGE}, {L"list", PY_B_LIST},
    {L"input", PY_B_INPUT},
    {NULL, 0}
};

enum { PY_TY_UNKNOWN = 0, PY_TY_NONE, PY_TY_BOOL, PY_TY_INT, PY_TY_FLOAT,
       PY_TY_NUM, PY_TY_STR, PY_TY_LIST, PY_TY_DICT, PY_TY_FUNC };

static int py_native_return_type(const wchar_t *lib, const wchar_t *fn);
static int py_pseudo_index(const wchar_t *name);

/* Animac 本地库（native）：以伪函数调用 native(X) 声明，以 X.fn(...) 调用。 */
static const wchar_t *PY_NATIVE_LIBS[] = {
    L"Math", L"String", L"Table", L"System", L"LLM", L"File", NULL
};

static int py_is_native_lib(const wchar_t *name) {
    for (int i = 0; PY_NATIVE_LIBS[i]; i++)
        if (!wcscmp(PY_NATIVE_LIBS[i], name)) return 1;
    return 0;
}

/* 伪内建：Python 里写 length(x)/push(l,v)/display(x) 等，翻译成 Animac 内建调用。
 * 仅在名字未被用户绑定时生效。 */
static const struct {
    const wchar_t *name;
    const wchar_t *scheme;
    int arity;
    int ret_ty;
    int wrap_out; /* display 需要 %p_out */
} PY_PSEUDO_BUILTINS[] = {
    {L"mod", L"mod", 2, PY_TY_NUM, 0},
    {L"pow", L"pow", 2, PY_TY_FLOAT, 0},
    {L"display", L"display", 1, PY_TY_NONE, 1},
    {L"newline", L"newline", 0, PY_TY_NONE, 0},
    {L"length", L"length", 1, PY_TY_NUM, 0},
    {L"push", L"push", 2, PY_TY_NONE, 0},
    {L"pop", L"pop", 1, PY_TY_UNKNOWN, 0},
    {L"get_item", L"get_item", 2, PY_TY_UNKNOWN, 0},
    {L"set_item", L"set_item!", 3, PY_TY_NONE, 0},
    {L"is_list", L"list?", 1, PY_TY_BOOL, 0},
    {L"is_atom", L"atom?", 1, PY_TY_BOOL, 0},
    {L"is_number", L"number?", 1, PY_TY_BOOL, 0},
    {L"is_null", L"null?", 1, PY_TY_BOOL, 0},
    {L"is_string", L"%p_string?", 1, PY_TY_BOOL, 0},
    {L"is_undefined", L"undefined?", 1, PY_TY_BOOL, 0},
    {NULL, NULL, 0, 0, 0}
};

static int py_builtin_id(const wchar_t *name) {
    for (int i = 0; PY_BUILTINS[i].name; i++)
        if (!wcscmp(PY_BUILTINS[i].name, name)) return (int)PY_BUILTINS[i].id;
    return -1;
}

/* 方法表（接收者类型 + 方法名 -> 前奏助手）。 */

typedef struct {
    const wchar_t *name;
    int recv_ty;
    int min_args, max_args;
    const wchar_t *helper;
    int pad; /* 追加的缺省实参个数（补 #null） */
} py_method_t;

static const py_method_t PY_METHODS[] = {
    {L"append", PY_TY_LIST, 1, 1, L"%p_m_append", 0},
    {L"extend", PY_TY_LIST, 1, 1, L"%p_m_extend", 0},
    {L"pop", PY_TY_LIST, 0, 0, L"%p_m_pop", 0},
    {L"reverse", PY_TY_LIST, 0, 0, L"%p_m_reverse", 0},
    {L"sort", PY_TY_LIST, 0, 0, L"%p_m_sort", 0},
    {L"insert", PY_TY_LIST, 2, 2, L"%p_m_insert", 0},
    {L"index", PY_TY_LIST, 1, 1, L"%p_m_index", 0},
    {L"count", PY_TY_LIST, 1, 1, L"%p_m_count", 0},
    {L"split", PY_TY_STR, 0, 1, L"%p_m_split", 0},
    {L"join", PY_TY_STR, 1, 1, L"%p_m_join", 0},
    {L"upper", PY_TY_STR, 0, 0, L"%p_m_upper", 0},
    {L"lower", PY_TY_STR, 0, 0, L"%p_m_lower", 0},
    {L"strip", PY_TY_STR, 0, 0, L"%p_m_strip", 0},
    {L"lstrip", PY_TY_STR, 0, 0, L"%p_m_lstrip", 0},
    {L"rstrip", PY_TY_STR, 0, 0, L"%p_m_rstrip", 0},
    {L"startswith", PY_TY_STR, 1, 1, L"%p_m_startswith", 0},
    {L"endswith", PY_TY_STR, 1, 1, L"%p_m_endswith", 0},
    {L"find", PY_TY_STR, 1, 1, L"%p_m_find", 0},
    {L"count", PY_TY_STR, 1, 1, L"%p_m_str_count", 0},
    {L"isdigit", PY_TY_STR, 0, 0, L"%p_m_isdigit", 0},
    {L"isalpha", PY_TY_STR, 0, 0, L"%p_m_isalpha", 0},
    {L"isspace", PY_TY_STR, 0, 0, L"%p_m_isspace", 0},
    {L"replace", PY_TY_STR, 2, 2, L"%p_m_replace", 0},
    {L"get", PY_TY_DICT, 1, 2, L"%p_m_get", 1},
    {L"keys", PY_TY_DICT, 0, 0, L"%p_m_keys", 0},
    {L"values", PY_TY_DICT, 0, 0, L"%p_m_values", 0},
    {L"items", PY_TY_DICT, 0, 0, L"%p_m_items", 0},
    {L"pop", PY_TY_DICT, 1, 2, L"%p_m_dpop", 0},
    {NULL, 0, 0, 0, NULL, 0}
};

static int py_ty_join(py_arena_t *a, int x, int y) {
    (void)a;
    if (x == y) return x;
    if ((x == PY_TY_INT && y == PY_TY_FLOAT) || (x == PY_TY_FLOAT && y == PY_TY_INT))
        return PY_TY_NUM;
    return PY_TY_UNKNOWN;
}
static int py_ty_is_num(int t) {
    return t == PY_TY_INT || t == PY_TY_FLOAT || t == PY_TY_NUM;
}

typedef struct {
    const wchar_t **names;
    int *tys;
    size_t n, cap;
} py_tyenv_t;

static void py_tyenv_set(py_arena_t *a, py_tyenv_t *e, const wchar_t *name, int ty) {
    for (size_t i = 0; i < e->n; i++) {
        if (!wcscmp(e->names[i], name)) {
            e->tys[i] = py_ty_join(a, e->tys[i], ty);
            return;
        }
    }
    if (e->n == e->cap) {
        size_t nc = e->cap ? e->cap * 2 : 8;
        const wchar_t **nn = (const wchar_t **)py_arena_alloc(a, nc * sizeof(*nn));
        int *nt = (int *)py_arena_alloc(a, nc * sizeof(*nt));
        if (e->n) {
            memcpy(nn, e->names, e->n * sizeof(*nn));
            memcpy(nt, e->tys, e->n * sizeof(*nt));
        }
        e->names = nn;
        e->tys = nt;
        e->cap = nc;
    }
    e->names[e->n] = name;
    e->tys[e->n] = ty;
    e->n++;
}

static int py_tyenv_get(const py_tyenv_t *e, const wchar_t *name) {
    for (size_t i = 0; i < e->n; i++)
        if (!wcscmp(e->names[i], name)) return e->tys[i];
    return PY_TY_UNKNOWN;
}

struct py_scope {
    py_scope_t *parent;
    int is_module;
    py_strlist_t params;
    py_strlist_t assigned;
    py_strlist_t globals_decl;
    py_strlist_t nonlocals_decl;
    py_strlist_t locals;
    py_strlist_t hoist;
    py_strlist_t binding_seen;   /* 首次出现绑定的名字 */
    py_strlist_t first_def;      /* 首次绑定即 def 的名字（不提升） */
    py_strlist_t emitted_defs;   /* 发射期：已用 define 发射过的 def 名 */
    int temp_counter;
    py_tyenv_t env;
};

typedef struct {
    const wchar_t *alias; /* Python 别名 */
    const wchar_t *path;  /* "x.scm" */
} py_import_t;

typedef struct {
    py_import_t *v;
    size_t n, cap;
} py_imports_t;

typedef struct {
    py_arena_t *a;
    py_node_t *module;
    py_scope_t *module_scope;
    py_nodelist_t defs;      /* 所有 def 节点（含嵌套） */
    py_nodelist_t funcs;     /* 所有 def + lambda 节点（作用域收尾/类型推断） */
    py_imports_t imports;
    py_strlist_t natives;   /* 用到的 native 库（去重，模块头部声明） */
    const wchar_t *module_name;
    int check_keys;
    py_strlist_t prior_toplevel;
    py_strlist_t toplevel_out; /* 本次定义的顶层名字（Python 名） */
} py_ctx_t;


static int py_name_bound(py_scope_t *scope, const wchar_t *name) {
    for (py_scope_t *s = scope; s; s = s->parent) {
        if (py_strlist_has(&s->params, name) || py_strlist_has(&s->locals, name) ||
            py_strlist_has(&s->assigned, name) || py_strlist_has(&s->globals_decl, name) ||
            py_strlist_has(&s->nonlocals_decl, name))
            return 1;
    }
    return 0;
}

/* 名字是否被“模块层以下”的某个作用域遮蔽（形参/局部/嵌套 def 等）。 */
static int py_shadowed_below_module(py_scope_t *scope, const wchar_t *name) {
    for (py_scope_t *s = scope; s && !s->is_module; s = s->parent) {
        if (py_strlist_has(&s->params, name) || py_strlist_has(&s->locals, name) ||
            py_strlist_has(&s->assigned, name) ||
            py_strlist_has(&s->nonlocals_decl, name))
            return 1;
    }
    return 0;
}

static py_node_t *py_find_def(py_ctx_t *ctx, const wchar_t *name) {
    py_node_t *found = NULL;
    for (size_t i = 0; i < ctx->defs.n; i++)
        if (!wcscmp(ctx->defs.v[i]->s, name)) found = ctx->defs.v[i];
    return found;
}

static void py_scope_note_binding(py_ctx_t *ctx, py_scope_t *scope,
                                  const wchar_t *name, int is_def) {
    if (py_strlist_has(&scope->binding_seen, name)) return;
    py_strlist_add(ctx->a, &scope->binding_seen, name);
    if (is_def) py_strlist_add(ctx->a, &scope->first_def, name);
}

/* 目标拆解：把赋值目标里的名字登记到 scope->assigned。 */
static void py_target_names(py_ctx_t *ctx, py_scope_t *scope, py_node_t *t,
                            int is_def) {
    if (!t) return;
    if (t->type == PY_N_NAME) {
        if (!py_strlist_has(&scope->assigned, t->s))
            py_strlist_add(ctx->a, &scope->assigned, t->s);
        py_scope_note_binding(ctx, scope, t->s, is_def);
        return;
    }
    if (t->type == PY_N_TUPLE || t->type == PY_N_LIST) {
        for (size_t i = 0; i < t->vec.n; i++)
            py_target_names(ctx, scope, t->vec.v[i], is_def);
        return;
    }
    /* SUBSCR / ATTR：不是名字绑定 */
}

static void py_scope_collect(py_ctx_t *ctx, py_scope_t *scope, py_nodelist_t *body);
static void py_scope_collect_expr(py_ctx_t *ctx, py_scope_t *scope, py_node_t *e);

static void py_scope_collect_stmt(py_ctx_t *ctx, py_scope_t *scope, py_node_t *st) {
    if (!st) return;
    switch (st->type) {
        case PY_N_ASSIGN: {
            int deflike = st->vec.n == 1 && st->vec.v[0]->type == PY_N_NAME &&
                          st->a && st->a->type == PY_N_LAMBDA &&
                          !py_strlist_has(&scope->binding_seen, st->vec.v[0]->s);
            for (size_t i = 0; i < st->vec.n; i++)
                py_target_names(ctx, scope, st->vec.v[i], deflike ? 1 : 0);
            py_scope_collect_expr(ctx, scope, st->a);
            break;
        }
        case PY_N_AUGASSIGN:
            py_target_names(ctx, scope, st->a, 0);
            py_scope_collect_expr(ctx, scope, st->b);
            break;
        case PY_N_EXPR:
            py_scope_collect_expr(ctx, scope, st->a);
            break;
        case PY_N_RETURN:
        case PY_N_ASSERT:
        case PY_N_DEL:
            py_scope_collect_expr(ctx, scope, st->a);
            py_scope_collect_expr(ctx, scope, st->b);
            break;
        case PY_N_IF:
            py_scope_collect_expr(ctx, scope, st->a);
            py_scope_collect(ctx, scope, &st->vec);
            py_scope_collect(ctx, scope, &st->vec2);
            break;
        case PY_N_WHILE:
            py_scope_collect_expr(ctx, scope, st->a);
            py_scope_collect(ctx, scope, &st->vec);
            break;
        case PY_N_FOR:
            py_target_names(ctx, scope, st->a, 0);
            py_scope_collect_expr(ctx, scope, st->b);
            py_scope_collect(ctx, scope, &st->vec);
            break;
        case PY_N_DEF: {
            if (!py_strlist_has(&scope->assigned, st->s))
                py_strlist_add(ctx->a, &scope->assigned, st->s);
            py_scope_note_binding(ctx, scope, st->s, 1);
            py_node_t *fn = st;
            py_nodelist_add(ctx->a, &ctx->defs, fn);
            py_nodelist_add(ctx->a, &ctx->funcs, fn);
            fn->scope = (py_scope_t *)py_arena_alloc(ctx->a, sizeof(py_scope_t));
            memset(fn->scope, 0, sizeof(py_scope_t));
            fn->scope->parent = scope;
            for (size_t i = 0; i < fn->vec.n; i++) {
                py_strlist_add(ctx->a, &fn->scope->params, fn->vec.v[i]->s);
                py_strlist_add(ctx->a, &fn->scope->assigned, fn->vec.v[i]->s);
            }
            py_scope_collect(ctx, fn->scope, &fn->vec2);
            for (size_t i = 0; i < fn->scope->globals_decl.n; i++) {
                const wchar_t *g = fn->scope->globals_decl.v[i];
                if (!py_strlist_has(&ctx->module_scope->assigned, g))
                    py_strlist_add(ctx->a, &ctx->module_scope->assigned, g);
            }
            break;
        }
        case PY_N_GLOBAL:
        case PY_N_NONLOCAL: {
            py_strlist_t *dst = (st->type == PY_N_GLOBAL) ? &scope->globals_decl
                                                          : &scope->nonlocals_decl;
            for (size_t i = 0; i < st->vec.n; i++)
                if (!py_strlist_has(dst, st->vec.v[i]->s))
                    py_strlist_add(ctx->a, dst, st->vec.v[i]->s);
            break;
        }
        case PY_N_IMPORT: {
            for (size_t i = 0; i < st->vec.n; i++) {
                const wchar_t *mod = st->vec.v[i]->s;
                const wchar_t *alias = st->vec2.v[i]->s;
                int dup = 0;
                for (size_t j = 0; j < ctx->imports.n; j++)
                    if (!wcscmp(ctx->imports.v[j].alias, alias)) dup = 1;
                if (!dup) {
                    if (ctx->imports.n == ctx->imports.cap) {
                        size_t nc = ctx->imports.cap ? ctx->imports.cap * 2 : 8;
                        py_import_t *nv = (py_import_t *)py_arena_alloc(ctx->a, nc * sizeof(*nv));
                        if (ctx->imports.n) memcpy(nv, ctx->imports.v, ctx->imports.n * sizeof(*nv));
                        ctx->imports.v = nv;
                        ctx->imports.cap = nc;
                    }
                    ctx->imports.v[ctx->imports.n].alias = alias;
                    ctx->imports.v[ctx->imports.n].path = mod;
                    ctx->imports.n++;
                }
            }
            break;
        }
        case PY_N_FROMIMPORT: {
            /* from mod import f：等价于在每个成员处 f = mod.f（mod 作为模块别名登记） */
            const wchar_t *mod = st->s;
            int dup = 0;
            for (size_t j = 0; j < ctx->imports.n; j++)
                if (!wcscmp(ctx->imports.v[j].alias, mod)) dup = 1;
            if (!dup) {
                if (ctx->imports.n == ctx->imports.cap) {
                    size_t nc = ctx->imports.cap ? ctx->imports.cap * 2 : 8;
                    py_import_t *nv = (py_import_t *)py_arena_alloc(ctx->a, nc * sizeof(*nv));
                    if (ctx->imports.n) memcpy(nv, ctx->imports.v, ctx->imports.n * sizeof(*nv));
                    ctx->imports.v = nv;
                    ctx->imports.cap = nc;
                }
                ctx->imports.v[ctx->imports.n].alias = mod;
                ctx->imports.v[ctx->imports.n].path = mod;
                ctx->imports.n++;
            }
            for (size_t i = 0; i < st->strs.n; i++) {
                if (!py_strlist_has(&scope->assigned, st->strs.v[i]))
                    py_strlist_add(ctx->a, &scope->assigned, st->strs.v[i]);
                py_scope_note_binding(ctx, scope, st->strs.v[i], 0);
            }
            break;
        }
        default:
            break;
    }
}

static void py_scope_collect(py_ctx_t *ctx, py_scope_t *scope, py_nodelist_t *body) {
    for (size_t i = 0; i < body->n; i++) py_scope_collect_stmt(ctx, scope, body->v[i]);
}

static void py_scope_collect_expr(py_ctx_t *ctx, py_scope_t *scope, py_node_t *e) {
    if (!e) return;
    switch (e->type) {
        case PY_N_LAMBDA: {
            py_nodelist_add(ctx->a, &ctx->funcs, e);
            e->scope = (py_scope_t *)py_arena_alloc(ctx->a, sizeof(py_scope_t));
            memset(e->scope, 0, sizeof(py_scope_t));
            e->scope->parent = scope;
            for (size_t i = 0; i < e->vec.n; i++) {
                py_strlist_add(ctx->a, &e->scope->params, e->vec.v[i]->s);
                py_strlist_add(ctx->a, &e->scope->assigned, e->vec.v[i]->s);
            }
            py_scope_collect_expr(ctx, e->scope, e->a);
            break;
        }
        case PY_N_COMP: {
            py_nodelist_add(ctx->a, &ctx->funcs, e);
            e->scope = (py_scope_t *)py_arena_alloc(ctx->a, sizeof(py_scope_t));
            memset(e->scope, 0, sizeof(py_scope_t));
            e->scope->parent = scope;
            for (size_t i = 0; i < e->vec.n; i++) {
                py_node_t *cl = e->vec.v[i];
                if (!wcscmp(cl->s, L"for")) {
                    py_target_names(ctx, e->scope, cl->a, 0);
                    py_scope_collect_expr(ctx, e->scope, cl->b);
                } else {
                    py_scope_collect_expr(ctx, e->scope, cl->a);
                }
            }
            py_scope_collect_expr(ctx, e->scope, e->a);
            break;
        }
        case PY_N_LIST: case PY_N_TUPLE: case PY_N_AND: case PY_N_OR: case PY_N_CMP:
            for (size_t i = 0; i < e->vec.n; i++) py_scope_collect_expr(ctx, scope, e->vec.v[i]);
            break;
        case PY_N_DICT:
            for (size_t i = 0; i < e->vec.n; i++) py_scope_collect_expr(ctx, scope, e->vec.v[i]);
            for (size_t i = 0; i < e->vec2.n; i++) py_scope_collect_expr(ctx, scope, e->vec2.v[i]);
            break;
        case PY_N_CALL:
            py_scope_collect_expr(ctx, scope, e->a);
            for (size_t i = 0; i < e->vec.n; i++) py_scope_collect_expr(ctx, scope, e->vec.v[i]);
            break;
        case PY_N_BINOP: case PY_N_IFEXP:
            py_scope_collect_expr(ctx, scope, e->a);
            py_scope_collect_expr(ctx, scope, e->b);
            if (e->type == PY_N_IFEXP) py_scope_collect_expr(ctx, scope, e->c);
            break;
        case PY_N_UNARY: case PY_N_NOT: case PY_N_ATTR: case PY_N_SUBSCR:
            py_scope_collect_expr(ctx, scope, e->a);
            if (e->type == PY_N_SUBSCR) py_scope_collect_expr(ctx, scope, e->b);
            break;
        case PY_N_SLICE:
            py_scope_collect_expr(ctx, scope, e->a);
            py_scope_collect_expr(ctx, scope, e->b);
            py_scope_collect_expr(ctx, scope, e->c);
            py_scope_collect_expr(ctx, scope, e->d);
            break;
        default:
            break;
    }
}

/* 作用域收尾：计算 locals / hoist。 */
static void py_scope_finish(py_ctx_t *ctx, py_scope_t *scope) {
    scope->locals.n = 0;
    for (size_t i = 0; i < scope->assigned.n; i++) {
        const wchar_t *n = scope->assigned.v[i];
        if (py_strlist_has(&scope->params, n)) continue;
        if (py_strlist_has(&scope->globals_decl, n)) continue;
        if (py_strlist_has(&scope->nonlocals_decl, n)) continue;
        py_strlist_add(ctx->a, &scope->locals, n);
    }
    for (size_t i = 0; i < scope->locals.n; i++) {
        const wchar_t *n = scope->locals.v[i];
        /* 首次绑定即 def 的名字不进提升表：def 处直接 (define f (lambda ...))。
         * 原因：Animac 里 “define 成 #undefined 再 set! 成 lambda” 会破坏自递归
         * 调用（实测 fib(2)=0），而直接 define lambda 正常。 */
        if (py_strlist_has(&scope->first_def, n)) continue;
        py_strlist_add(ctx->a, &scope->hoist, py_mangle(ctx->a, n));
    }
}


/* ---------- 类型推断 ---------- */

static int py_type_lookup(py_ctx_t *ctx, py_scope_t *scope, const wchar_t *name) {
    (void)ctx;
    for (py_scope_t *s = scope; s; s = s->parent) {
        for (size_t i = 0; i < s->env.n; i++)
            if (!wcscmp(s->env.names[i], name)) return s->env.tys[i];
    }
    return PY_TY_UNKNOWN;
}

static int py_type_expr(py_ctx_t *ctx, py_scope_t *scope, py_node_t *e) {
    if (!e) return PY_TY_NONE;
    switch (e->type) {
        case PY_N_NUM:
            return (wcschr(e->s, L'.') || wcschr(e->s, L'e') || wcschr(e->s, L'E'))
                       ? PY_TY_FLOAT : PY_TY_INT;
        case PY_N_STR: return PY_TY_STR;
        case PY_N_TRUE: case PY_N_FALSE: return PY_TY_BOOL;
        case PY_N_NONE: return PY_TY_NONE;
        case PY_N_LIST: case PY_N_TUPLE: case PY_N_COMP: return PY_TY_LIST;
        case PY_N_DICT: return PY_TY_DICT;
        case PY_N_LAMBDA: return PY_TY_FUNC;
        case PY_N_NAME: return py_type_lookup(ctx, scope, e->s);
        case PY_N_BINOP: {
            int ta = py_type_expr(ctx, scope, e->a);
            int tb = py_type_expr(ctx, scope, e->b);
            const wchar_t *op = e->s;
            if (!wcscmp(op, L"+")) {
                if (ta == PY_TY_STR && tb == PY_TY_STR) return PY_TY_STR;
                if (ta == PY_TY_LIST && tb == PY_TY_LIST) return PY_TY_LIST;
                if (py_ty_is_num(ta) && py_ty_is_num(tb))
                    return (ta == PY_TY_FLOAT || tb == PY_TY_FLOAT) ? PY_TY_FLOAT : PY_TY_NUM;
                return PY_TY_UNKNOWN;
            }
            if (!wcscmp(op, L"-") || !wcscmp(op, L"*")) {
                if (py_ty_is_num(ta) && py_ty_is_num(tb))
                    return (ta == PY_TY_FLOAT || tb == PY_TY_FLOAT) ? PY_TY_FLOAT : PY_TY_NUM;
                return PY_TY_UNKNOWN;
            }
            if (!wcscmp(op, L"/")) return PY_TY_FLOAT;
            if (!wcscmp(op, L"**"))
                return (ta == PY_TY_INT && tb == PY_TY_INT) ? PY_TY_INT : PY_TY_FLOAT;
            if (!wcscmp(op, L"//") || !wcscmp(op, L"%")) return PY_TY_NUM;
            if (!wcscmp(op, L"&") || !wcscmp(op, L"|") || !wcscmp(op, L"^") ||
                !wcscmp(op, L"<<") || !wcscmp(op, L">>")) return PY_TY_INT;
            return PY_TY_UNKNOWN;
        }
        case PY_N_UNARY:
            if (!wcscmp(e->s, L"not")) return PY_TY_BOOL;
            if (!wcscmp(e->s, L"~")) return PY_TY_INT;
            return py_type_expr(ctx, scope, e->a);
        case PY_N_NOT: case PY_N_CMP: return PY_TY_BOOL;
        case PY_N_AND: case PY_N_OR: {
            int t = PY_TY_UNKNOWN;
            int first = 1;
            for (size_t i = 0; i < e->vec.n; i++) {
                int u = py_type_expr(ctx, scope, e->vec.v[i]);
                t = first ? u : py_ty_join(ctx->a, t, u);
                first = 0;
            }
            return t;
        }
        case PY_N_IFEXP: {
            int t = py_type_expr(ctx, scope, e->b);
            return py_ty_join(ctx->a, t, py_type_expr(ctx, scope, e->c));
        }
        case PY_N_CALL: {
            if (e->a->type == PY_N_ATTR && e->a->a->type == PY_N_NAME &&
                !py_name_bound(scope, e->a->a->s) &&
                py_is_native_lib(e->a->a->s))
                return py_native_return_type(e->a->a->s, e->a->s);
            if (e->a->type == PY_N_NAME) {
                const wchar_t *fn = e->a->s;
                int pi = py_pseudo_index(fn);
                if (pi >= 0 && !py_name_bound(scope, fn))
                    return PY_PSEUDO_BUILTINS[pi].ret_ty;
                int bid = py_builtin_id(fn);
                if (bid >= 0 && !py_name_bound(scope, fn)) {
                    switch (bid) {
                        case PY_B_PRINT: return PY_TY_NONE;
                        case PY_B_LEN: case PY_B_ABS: case PY_B_MIN: case PY_B_MAX:
                        case PY_B_SUM: case PY_B_INT: case PY_B_FLOAT: return PY_TY_NUM;
                        case PY_B_STR: case PY_B_REPR: return PY_TY_STR;
                        case PY_B_BOOL: case PY_B_ANY: case PY_B_ALL: return PY_TY_BOOL;
                        case PY_B_RANGE: case PY_B_LIST: return PY_TY_LIST;
                        default: return PY_TY_UNKNOWN;
                    }
                }
                if (!py_name_bound(scope, fn)) {
                    py_node_t *d = py_find_def(ctx, fn);
                    if (d) return d->ret_ty;
                }
            }
            return PY_TY_UNKNOWN;
        }
        case PY_N_SUBSCR: {
            int t = py_type_expr(ctx, scope, e->a);
            if (t == PY_TY_STR) return PY_TY_STR;
            return PY_TY_UNKNOWN;
        }
        case PY_N_SLICE: {
            int t = py_type_expr(ctx, scope, e->a);
            if (t == PY_TY_STR) return PY_TY_STR;
            return PY_TY_LIST;
        }
        default: return PY_TY_UNKNOWN;
    }
}

static void py_assign_target_ty(py_ctx_t *ctx, py_scope_t *scope, py_node_t *t, int ty) {
    if (!t) return;
    if (t->type == PY_N_NAME) {
        py_tyenv_set(ctx->a, &scope->env, t->s, ty);
    } else if (t->type == PY_N_TUPLE || t->type == PY_N_LIST) {
        for (size_t i = 0; i < t->vec.n; i++)
            py_assign_target_ty(ctx, scope, t->vec.v[i], PY_TY_UNKNOWN);
    }
}

static void py_infer_stmts(py_ctx_t *ctx, py_scope_t *scope, py_nodelist_t *body) {
    for (size_t i = 0; i < body->n; i++) {
        py_node_t *st = body->v[i];
        switch (st->type) {
            case PY_N_ASSIGN: {
                int ty = py_type_expr(ctx, scope, st->a);
                for (size_t j = 0; j < st->vec.n; j++)
                    py_assign_target_ty(ctx, scope, st->vec.v[j], ty);
                break;
            }
            case PY_N_AUGASSIGN: {
                int ta = py_type_expr(ctx, scope, st->a);
                int tb = py_type_expr(ctx, scope, st->b);
                int ty = PY_TY_UNKNOWN;
                if (st->s[0] == L'+') {
                    if (ta == PY_TY_STR) ty = PY_TY_STR;
                    else if (ta == PY_TY_LIST) ty = PY_TY_LIST;
                    else if (py_ty_is_num(ta)) ty = PY_TY_NUM;
                } else if (py_ty_is_num(ta)) ty = PY_TY_NUM;
                (void)tb;
                py_assign_target_ty(ctx, scope, st->a, ty);
                break;
            }
            case PY_N_FOR: {
                int t = py_type_expr(ctx, scope, st->b);
                int elem = (t == PY_TY_STR) ? PY_TY_STR : PY_TY_UNKNOWN;
                py_assign_target_ty(ctx, scope, st->a, elem);
                py_infer_stmts(ctx, scope, &st->vec);
                break;
            }
            case PY_N_IF:
                py_infer_stmts(ctx, scope, &st->vec);
                py_infer_stmts(ctx, scope, &st->vec2);
                break;
            case PY_N_WHILE:
                py_infer_stmts(ctx, scope, &st->vec);
                break;
            case PY_N_DEF:
                py_tyenv_set(ctx->a, &scope->env, st->s, PY_TY_FUNC);
                break;
            default:
                break;
        }
    }
}

static int py_infer_returns(py_ctx_t *ctx, py_scope_t *scope, py_nodelist_t *body) {
    int ty = -1;
    for (size_t i = 0; i < body->n; i++) {
        py_node_t *st = body->v[i];
        if (st->type == PY_N_RETURN) {
            int t = py_type_expr(ctx, scope, st->a);
            ty = (ty < 0) ? t : py_ty_join(ctx->a, ty, t);
        } else if (st->type == PY_N_IF) {
            int t1 = py_infer_returns(ctx, scope, &st->vec);
            int t2 = py_infer_returns(ctx, scope, &st->vec2);
            if (t1 >= 0) ty = (ty < 0) ? t1 : py_ty_join(ctx->a, ty, t1);
            if (t2 >= 0) ty = (ty < 0) ? t2 : py_ty_join(ctx->a, ty, t2);
        } else if (st->type == PY_N_WHILE || st->type == PY_N_FOR) {
            int t = py_infer_returns(ctx, scope, &st->vec);
            if (t >= 0) ty = (ty < 0) ? t : py_ty_join(ctx->a, ty, t);
        }
    }
    return ty < 0 ? PY_TY_NONE : ty;
}

static void py_infer_all(py_ctx_t *ctx) {
    for (size_t i = 0; i < ctx->funcs.n; i++) {
        py_node_t *fn = ctx->funcs.v[i];
        py_scope_t *sc = fn->scope;
        if (!sc) continue;
        for (size_t j = 0; j < sc->params.n; j++)
            py_tyenv_set(ctx->a, &sc->env, sc->params.v[j], PY_TY_UNKNOWN);
    }
    for (int iter = 0; iter < 3; iter++) {
        for (size_t i = 0; i < ctx->funcs.n; i++) {
            py_node_t *fn = ctx->funcs.v[i];
            if (!fn->scope) continue;
            if (fn->type == PY_N_DEF) fn->ret_ty = py_infer_returns(ctx, fn->scope, &fn->vec2);
        }
        for (size_t i = 0; i < ctx->funcs.n; i++) {
            py_node_t *fn = ctx->funcs.v[i];
            if (!fn->scope) continue;
            if (fn->type == PY_N_DEF) py_infer_stmts(ctx, fn->scope, &fn->vec2);
        }
        py_infer_stmts(ctx, ctx->module_scope, &ctx->module->vec);
    }
}

/* ============================================================================
 * 6. 代码发射
 * ==========================================================================*/

typedef struct {
    py_ctx_t *ctx;
    py_scope_t *scope;
    int mode; /* 0 = 尾返回直出(A)，1 = 返回标志(B) */
    const wchar_t *ret_var;
    const wchar_t *retp_var;
    int in_function;
    int loop_depth;
} py_em_t;

static const wchar_t *py_em_new_name(py_em_t *em, const wchar_t *prefix) {
    em->scope->temp_counter++;
    wchar_t buf[80];
    swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%%p_%ls%d", prefix,
             em->scope->temp_counter);
    return py_wdup(em->ctx->a, buf);
}

static const wchar_t *py_em_temp(py_em_t *em, const wchar_t *prefix) {
    const wchar_t *n = py_em_new_name(em, prefix);
    py_strlist_add(em->ctx->a, &em->scope->hoist, n);
    return n;
}

static int py_is_trivial_expr(py_node_t *e) {
    if (!e) return 1;
    switch (e->type) {
        case PY_N_NAME: case PY_N_NUM: case PY_N_STR:
        case PY_N_TRUE: case PY_N_FALSE: case PY_N_NONE:
            return 1;
        default:
            return 0;
    }
}

static void py_emit_value(py_em_t *em, py_node_t *e, py_sb_t *out);
static void py_emit_cond(py_em_t *em, py_node_t *e, py_sb_t *out);
static void py_emit_lambda(py_em_t *em, py_node_t *fn, py_sb_t *out);
static void py_emit_comp(py_em_t *em, py_node_t *e, py_sb_t *out);
static void py_emit_prelude(py_sb_t *sb);
static void py_check_dict_key(py_em_t *em, py_node_t *k);

/* ---------- 名字 / 属性 ---------- */

static int py_find_import(py_ctx_t *ctx, const wchar_t *alias, const wchar_t **path) {
    for (size_t i = 0; i < ctx->imports.n; i++) {
        if (!wcscmp(ctx->imports.v[i].alias, alias)) {
            if (path) *path = ctx->imports.v[i].path;
            return 1;
        }
    }
    return 0;
}

static void py_emit_name(py_em_t *em, py_node_t *n, py_sb_t *out) {
    if (py_name_bound(em->scope, n->s)) {
        py_sb_appends(out, py_mangle(em->ctx->a, n->s));
        return;
    }
    if (py_builtin_id(n->s) >= 0 || py_pseudo_index(n->s) >= 0)
        py_fail(n->line, n->col, L"内置函数 '%ls' 只能直接调用，不能作为值使用", n->s);
    if (py_find_import(em->ctx, n->s, NULL))
        py_fail(n->line, n->col, L"模块别名 '%ls' 不能作为值使用", n->s);
    py_fail(n->line, n->col, L"未定义的名字 '%ls'（不是局部/模块/内建/导入名）", n->s);
}

static int py_pseudo_index(const wchar_t *name) {
    for (int i = 0; PY_PSEUDO_BUILTINS[i].name; i++)
        if (!wcscmp(PY_PSEUDO_BUILTINS[i].name, name)) return i;
    return -1;
}

static int py_native_return_type(const wchar_t *lib, const wchar_t *fn) {
    if (!wcscmp(lib, L"String")) {
        if (!wcscmp(fn, L"concat") || !wcscmp(fn, L"slice") ||
            !wcscmp(fn, L"charAt") || !wcscmp(fn, L"atom_to_string") ||
            !wcscmp(fn, L"fromCharCode"))
            return PY_TY_STR;
        if (!wcscmp(fn, L"length") || !wcscmp(fn, L"charCodeAt"))
            return PY_TY_NUM;
        return PY_TY_UNKNOWN;
    }
    if (!wcscmp(lib, L"Math")) {
        if (!wcscmp(fn, L"bit_and") || !wcscmp(fn, L"bit_or") ||
            !wcscmp(fn, L"bit_xor") || !wcscmp(fn, L"bit_not") ||
            !wcscmp(fn, L"bit_shl") || !wcscmp(fn, L"bit_ashr") ||
            !wcscmp(fn, L"bit_lshr"))
            return PY_TY_INT;
        return PY_TY_NUM;
    }
    if (!wcscmp(lib, L"Table")) {
        if (!wcscmp(fn, L"length")) return PY_TY_NUM;
        if (!wcscmp(fn, L"keys")) return PY_TY_LIST;
        if (!wcscmp(fn, L"contains")) return PY_TY_BOOL;
        return PY_TY_UNKNOWN;
    }
    if (!wcscmp(lib, L"System")) {
        if (!wcscmp(fn, L"timestamp")) return PY_TY_NUM;
        if (!wcscmp(fn, L"memstat")) return PY_TY_LIST;
        return PY_TY_UNKNOWN;
    }
    return PY_TY_UNKNOWN;
}

static void py_register_native(py_ctx_t *ctx, const wchar_t *lib) {
    if (!py_strlist_has(&ctx->natives, lib))
        py_strlist_add(ctx->a, &ctx->natives, lib);
}

static void py_emit_attr(py_em_t *em, py_node_t *n, py_sb_t *out) {
    if (n->a->type == PY_N_NAME && !py_name_bound(em->scope, n->a->s) &&
        py_is_native_lib(n->a->s))
        py_fail(n->line, n->col, L"native 库成员 '%ls.%ls' 必须直接调用（如 %ls.%ls(...)）",
                n->a->s, n->s, n->a->s, n->s);
    if (n->a->type == PY_N_NAME && !py_name_bound(em->scope, n->a->s) &&
        py_find_import(em->ctx, n->a->s, NULL)) {
        py_sb_appendf(out, L"%%p_m_%ls.%ls", n->a->s,
                      py_mangle(em->ctx->a, n->s));
        return;
    }
    py_fail(n->line, n->col,
            L"不支持对象属性访问 '%ls'（Py-A 只支持模块成员 %ls.xxx）",
            n->s, n->a->type == PY_N_NAME ? n->a->s : L"<expr>");
}

/* ---------- 比较 ---------- */

static void py_emit_cmp_op(py_em_t *em, const wchar_t *op, py_node_t *an,
                           const wchar_t *at, py_node_t *bn, const wchar_t *bt,
                           py_sb_t *out) {
    /* Python 的 None 对应 #null 或 #undefined（Table.get 缺键/越界 get_item），
     * 因此与 None 的 ==/!=/is/is not 用 %p_is_none 判定。 */
    if ((!wcscmp(op, L"==") || !wcscmp(op, L"is")) &&
        (an->type == PY_N_NONE || bn->type == PY_N_NONE)) {
        py_sb_appendf(out, L"(%%p_is_none %ls)", an->type == PY_N_NONE ? bt : at);
        return;
    }
    if ((!wcscmp(op, L"!=") || !wcscmp(op, L"is not")) &&
        (an->type == PY_N_NONE || bn->type == PY_N_NONE)) {
        py_sb_appendf(out, L"(not (%%p_is_none %ls))",
                      an->type == PY_N_NONE ? bt : at);
        return;
    }
    if (!wcscmp(op, L"==")) {
        int ta = py_type_expr(em->ctx, em->scope, an);
        int tb = py_type_expr(em->ctx, em->scope, bn);
        if (ta == PY_TY_UNKNOWN || tb == PY_TY_UNKNOWN ||
            ta == PY_TY_NONE || tb == PY_TY_NONE)
            py_sb_appendf(out, L"(%%p_equal %ls %ls)", at, bt);
        else
            py_sb_appendf(out, L"(equal? %ls %ls)", at, bt);
        return;
    }
    if (!wcscmp(op, L"!=")) {
        int ta = py_type_expr(em->ctx, em->scope, an);
        int tb = py_type_expr(em->ctx, em->scope, bn);
        if (ta == PY_TY_UNKNOWN || tb == PY_TY_UNKNOWN ||
            ta == PY_TY_NONE || tb == PY_TY_NONE)
            py_sb_appendf(out, L"(not (%%p_equal %ls %ls))", at, bt);
        else
            py_sb_appendf(out, L"(not (equal? %ls %ls))", at, bt);
        return;
    }
    if (!wcscmp(op, L"is")) {
        py_sb_appendf(out, L"(eq? %ls %ls)", at, bt);
        return;
    }
    if (!wcscmp(op, L"is not")) {
        py_sb_appendf(out, L"(not (eq? %ls %ls))", at, bt);
        return;
    }
    if (!wcscmp(op, L"in") || !wcscmp(op, L"not in")) {
        int tb = py_type_expr(em->ctx, em->scope, bn);
        if (!wcscmp(op, L"not in")) py_sb_appends(out, L"(not ");
        if (tb == PY_TY_LIST) py_sb_appendf(out, L"(%%p_list-contains %ls %ls)", bt, at);
        else if (tb == PY_TY_STR) py_sb_appendf(out, L"(%%p_str-contains %ls %ls)", bt, at);
        else if (tb == PY_TY_DICT)
            py_sb_appendf(out, L"(Table.contains (get_item %ls 1) %ls)", bt, at);
        else py_sb_appendf(out, L"(%%p_in %ls %ls)", at, bt);
        if (!wcscmp(op, L"not in")) py_sb_appends(out, L")");
        return;
    }
    int ta = py_type_expr(em->ctx, em->scope, an);
    int tb = py_type_expr(em->ctx, em->scope, bn);
    if (py_ty_is_num(ta) && py_ty_is_num(tb)) {
        py_sb_appendf(out, L"(%ls %ls %ls)", op, at, bt);
        return;
    }
    if (ta == PY_TY_STR && tb == PY_TY_STR) {
        py_sb_appendf(out, L"(%ls (%%p_strcmp %ls %ls) 0)", op, at, bt);
        return;
    }
    const wchar_t *helper = L"%p_lt";
    if (!wcscmp(op, L"<=")) helper = L"%p_le";
    else if (!wcscmp(op, L">")) helper = L"%p_gt";
    else if (!wcscmp(op, L">=")) helper = L"%p_ge";
    py_sb_appendf(out, L"(%ls %ls %ls)", helper, at, bt);
}

static void py_emit_cmp_chain_rec(py_em_t *em, py_node_t *n, const wchar_t **t,
                                  size_t i, py_sb_t *out) {
    size_t k = n->vec.n;
    if (i + 1 >= k) {
        py_sb_appends(out, L"#t");
        return;
    }
    py_sb_appendf(out, L"{ (set! %ls ", t[i + 1]);
    py_emit_value(em, n->vec.v[i + 1], out);
    py_sb_appends(out, L") (if ");
    py_emit_cmp_op(em, n->strs.v[i], n->vec.v[i], t[i], n->vec.v[i + 1], t[i + 1], out);
    py_sb_appends(out, L" ");
    py_emit_cmp_chain_rec(em, n, t, i + 1, out);
    py_sb_appends(out, L" #f) }");
}

static void py_emit_cmp(py_em_t *em, py_node_t *n, py_sb_t *out) {
    size_t k = n->vec.n;
    if (k == 2) {
        py_sb_t a, b;
        py_sb_init(&a);
        py_sb_init(&b);
        py_emit_value(em, n->vec.v[0], &a);
        py_emit_value(em, n->vec.v[1], &b);
        py_emit_cmp_op(em, n->strs.v[0], n->vec.v[0], a.buf, n->vec.v[1], b.buf, out);
        py_sb_free(&a);
        py_sb_free(&b);
        return;
    }
    const wchar_t **t = (const wchar_t **)py_arena_alloc(em->ctx->a, k * sizeof(*t));
    for (size_t i = 0; i < k; i++) t[i] = py_em_temp(em, L"c");
    py_sb_appendf(out, L"{ (set! %ls ", t[0]);
    py_emit_value(em, n->vec.v[0], out);
    py_sb_appends(out, L") ");
    py_emit_cmp_chain_rec(em, n, t, 0, out);
    py_sb_appends(out, L" }");
}

/* ---------- 逻辑 / 条件上下文 ---------- */

static void py_emit_and_value(py_em_t *em, py_node_t *n, size_t i, py_sb_t *out) {
    if (i + 1 == n->vec.n) {
        py_emit_value(em, n->vec.v[i], out);
        return;
    }
    const wchar_t *t = py_em_temp(em, L"t");
    py_sb_appendf(out, L"{ (set! %ls ", t);
    py_emit_value(em, n->vec.v[i], out);
    py_sb_appendf(out, L") (if (%%p_truthy %ls) ", t);
    py_emit_and_value(em, n, i + 1, out);
    py_sb_appendf(out, L" %ls) }", t);
}

static void py_emit_or_value(py_em_t *em, py_node_t *n, size_t i, py_sb_t *out) {
    if (i + 1 == n->vec.n) {
        py_emit_value(em, n->vec.v[i], out);
        return;
    }
    const wchar_t *t = py_em_temp(em, L"t");
    py_sb_appendf(out, L"{ (set! %ls ", t);
    py_emit_value(em, n->vec.v[i], out);
    py_sb_appendf(out, L") (if (%%p_truthy %ls) %ls ", t, t);
    py_emit_or_value(em, n, i + 1, out);
    py_sb_appends(out, L") }");
}

static void py_emit_cond(py_em_t *em, py_node_t *e, py_sb_t *out) {
    if (!e) {
        py_sb_appends(out, L"#f");
        return;
    }
    switch (e->type) {
        case PY_N_AND: case PY_N_OR: {
            const wchar_t *kw = (e->type == PY_N_AND) ? L"and" : L"or";
            if (e->vec.n == 1) {
                py_emit_cond(em, e->vec.v[0], out);
                return;
            }
            py_sb_appendf(out, L"(%ls", kw);
            for (size_t i = 0; i < e->vec.n; i++) {
                py_sb_appends(out, L" ");
                py_emit_cond(em, e->vec.v[i], out);
            }
            py_sb_appends(out, L")");
            return;
        }
        case PY_N_NOT:
            py_sb_appends(out, L"(not ");
            py_emit_cond(em, e->a, out);
            py_sb_appends(out, L")");
            return;
        case PY_N_CMP:
            py_emit_cmp(em, e, out);
            return;
        case PY_N_TRUE: py_sb_appends(out, L"#t"); return;
        case PY_N_FALSE: case PY_N_NONE: py_sb_appends(out, L"#f"); return;
        case PY_N_NUM:
            if (!wcscmp(e->s, L"0") || !wcscmp(e->s, L"0.0")) py_sb_appends(out, L"#f");
            else py_sb_appends(out, L"#t");
            return;
        case PY_N_STR:
            if (e->s[0] == L'\0') py_sb_appends(out, L"#f");
            else py_sb_appends(out, L"#t");
            return;
        default:
            break;
    }
    int t = py_type_expr(em->ctx, em->scope, e);
    if (t == PY_TY_BOOL) {
        py_emit_value(em, e, out);
        return;
    }
    py_sb_appends(out, L"(%p_truthy ");
    py_emit_value(em, e, out);
    py_sb_appends(out, L")");
}

/* ---------- 下标 / 切片 ---------- */

static void py_emit_index_get_text(py_em_t *em, int ty, const wchar_t *o,
                                   const wchar_t *k, py_sb_t *out) {
    (void)em;
    if (ty == PY_TY_LIST)
        py_sb_appendf(out, L"(get_item %ls (if (< %ls 0) (+ (length %ls) %ls) %ls))",
                      o, k, o, k, k);
    else if (ty == PY_TY_STR)
        py_sb_appendf(out, L"(%%p_str-index %ls %ls)", o, k);
    else if (ty == PY_TY_DICT)
        py_sb_appendf(out, L"(Table.get (get_item %ls 1) %ls)", o, k);
    else
        py_sb_appendf(out, L"(%%p_getitem %ls %ls)", o, k);
}

static void py_emit_index_get(py_em_t *em, py_node_t *e, py_sb_t *out) {
    int t = py_type_expr(em->ctx, em->scope, e->a);
    if (t == PY_TY_DICT) py_check_dict_key(em, e->b);
    py_sb_t o, k;
    py_sb_init(&o);
    py_sb_init(&k);
    py_emit_value(em, e->a, &o);
    py_emit_value(em, e->b, &k);
    if (!py_is_trivial_expr(e->a) || !py_is_trivial_expr(e->b)) {
        const wchar_t *po = py_em_new_name(em, L"o");
        const wchar_t *pk = py_em_new_name(em, L"k");
        py_sb_appendf(out, L"((lambda (%ls %ls) ", po, pk);
        py_emit_index_get_text(em, t, po, pk, out);
        py_sb_appendf(out, L") %ls %ls)", o.buf, k.buf);
    } else {
        py_emit_index_get_text(em, t, o.buf, k.buf, out);
    }
    py_sb_free(&o);
    py_sb_free(&k);
}

static void py_emit_slice(py_em_t *em, py_node_t *e, py_sb_t *out) {
    int t = py_type_expr(em->ctx, em->scope, e->a);
    if (t != PY_TY_STR && t != PY_TY_LIST && t != PY_TY_UNKNOWN)
        py_fail(e->line, e->col, L"切片只支持字符串与列表");
    /* 只支持 [::-1]（整段反转）：step 解析为一元负号 + 数字 1 */
    if (e->d) {
        py_node_t *st = e->d;
        int is_rev = st->type == PY_N_UNARY && !wcscmp(st->s, L"-") &&
                     st->a->type == PY_N_NUM && !wcscmp(st->a->s, L"1");
        if (!is_rev || e->b || e->c)
            py_fail(e->line, e->col, L"暂不支持带步长的切片（仅支持 [::-1]）");
        py_sb_t o;
        py_sb_init(&o);
        py_emit_value(em, e->a, &o);
        if (t == PY_TY_STR) py_sb_appendf(out, L"(%%p_str_rev %ls)", o.buf);
        else if (t == PY_TY_LIST) py_sb_appendf(out, L"(%%p_rev_copy %ls)", o.buf);
        else py_sb_appendf(out, L"(%%p_rev_any %ls)", o.buf);
        py_sb_free(&o);
        return;
    }
    if (t == PY_TY_UNKNOWN) {
        /* 运行期分派：列表 / 字符串（参数、未知返回值常见） */
        py_sb_t o, lo, hi;
        py_sb_init(&o);
        py_sb_init(&lo);
        py_sb_init(&hi);
        py_emit_value(em, e->a, &o);
        if (e->b) py_emit_value(em, e->b, &lo); else py_sb_appends(&lo, L"#undefined");
        if (e->c) py_emit_value(em, e->c, &hi); else py_sb_appends(&hi, L"#undefined");
        py_sb_appendf(out, L"(%%p_slice_any %ls %ls %ls)", o.buf, lo.buf, hi.buf);
        py_sb_free(&o);
        py_sb_free(&lo);
        py_sb_free(&hi);
        return;
    }
    py_sb_t o, lo, hi;
    py_sb_init(&o);
    py_sb_init(&lo);
    py_sb_init(&hi);
    py_emit_value(em, e->a, &o);
    if (e->b) py_emit_value(em, e->b, &lo); else py_sb_appends(&lo, L"#undefined");
    if (e->c) py_emit_value(em, e->c, &hi); else py_sb_appends(&hi, L"#undefined");
    if (t == PY_TY_STR) {
        if (e->b == NULL && e->c == NULL) {
            py_sb_appendf(out, L"(String.slice %ls 0 (String.length %ls))", o.buf, o.buf);
        } else if (e->b == NULL) {
            py_sb_appendf(out, L"(String.slice %ls 0 %ls)", o.buf, hi.buf);
        } else if (e->c == NULL) {
            py_sb_appendf(out, L"(String.slice %ls %ls (String.length %ls))",
                          o.buf, lo.buf, o.buf);
        } else {
            py_sb_appendf(out, L"(String.slice %ls %ls %ls)", o.buf, lo.buf, hi.buf);
        }
    } else {
        py_sb_appendf(out, L"(%%p_slice %ls %ls %ls)", o.buf, lo.buf, hi.buf);
    }
    py_sb_free(&o);
    py_sb_free(&lo);
    py_sb_free(&hi);
}

/* ---------- 二元/一元 ---------- */

static void py_emit_binop_texts(py_em_t *em, const wchar_t *op, int ta, int tb,
                                const wchar_t *a, const wchar_t *b, py_sb_t *out) {
    (void)em;
    if (!wcscmp(op, L"+")) {
        if (ta == PY_TY_STR && tb == PY_TY_STR)
            py_sb_appendf(out, L"(String.concat %ls %ls)", a, b);
        else if (ta == PY_TY_LIST && tb == PY_TY_LIST)
            py_sb_appendf(out, L"(%%p_list-concat %ls %ls)", a, b);
        else if (py_ty_is_num(ta) && py_ty_is_num(tb))
            py_sb_appendf(out, L"(+ %ls %ls)", a, b);
        else
            py_sb_appendf(out, L"(%%p_add %ls %ls)", a, b);
    } else if (!wcscmp(op, L"*")) {
        if (ta == PY_TY_STR && py_ty_is_num(tb))
            py_sb_appendf(out, L"(%%p_str_repeat %ls %ls)", a, b);
        else if (tb == PY_TY_STR && py_ty_is_num(ta))
            py_sb_appendf(out, L"(%%p_str_repeat %ls %ls)", b, a);
        else if (ta == PY_TY_LIST && py_ty_is_num(tb))
            py_sb_appendf(out, L"(%%p_list_repeat %ls %ls)", a, b);
        else if (tb == PY_TY_LIST && py_ty_is_num(ta))
            py_sb_appendf(out, L"(%%p_list_repeat %ls %ls)", b, a);
        else if (!py_ty_is_num(ta) && !py_ty_is_num(tb))
            py_sb_appendf(out, L"(%%p_mul %ls %ls)", a, b);
        else
            py_sb_appendf(out, L"(* %ls %ls)", a, b);
    } else if (!wcscmp(op, L"-") || !wcscmp(op, L"/")) {
        py_sb_appendf(out, L"(%ls %ls %ls)", op, a, b);
    } else if (!wcscmp(op, L"//")) {
        py_sb_appendf(out, L"(%%p_floordiv %ls %ls)", a, b);
    } else if (!wcscmp(op, L"%")) {
        py_sb_appendf(out, L"(%%p_mod %ls %ls)", a, b);
    } else if (!wcscmp(op, L"**")) {
        if (ta == PY_TY_INT && tb == PY_TY_INT)
            py_sb_appendf(out, L"(%%p_ipow %ls %ls)", a, b);
        else if (py_ty_is_num(ta) && py_ty_is_num(tb))
            py_sb_appendf(out, L"(pow %ls %ls)", a, b);
        else
            py_sb_appendf(out, L"(%%p_pow_any %ls %ls)", a, b);
    } else if (!wcscmp(op, L"<<")) {
        py_sb_appendf(out, L"(Math.bit_shl %ls %ls)", a, b);
    } else if (!wcscmp(op, L">>")) {
        py_sb_appendf(out, L"(Math.bit_ashr %ls %ls)", a, b);
    } else if (!wcscmp(op, L"&")) {
        py_sb_appendf(out, L"(Math.bit_and %ls %ls)", a, b);
    } else if (!wcscmp(op, L"|")) {
        py_sb_appendf(out, L"(Math.bit_or %ls %ls)", a, b);
    } else if (!wcscmp(op, L"^")) {
        py_sb_appendf(out, L"(Math.bit_xor %ls %ls)", a, b);
    } else {
        py_sb_appendf(out, L"#undefined /* 未实现运算符 %ls */", op);
    }
}

static void py_emit_binop(py_em_t *em, py_node_t *e, py_sb_t *out) {
    py_sb_t a, b;
    py_sb_init(&a);
    py_sb_init(&b);
    py_emit_value(em, e->a, &a);
    py_emit_value(em, e->b, &b);
    int ta = py_type_expr(em->ctx, em->scope, e->a);
    int tb = py_type_expr(em->ctx, em->scope, e->b);
    py_emit_binop_texts(em, e->s, ta, tb, a.buf, b.buf, out);
    py_sb_free(&a);
    py_sb_free(&b);
}

/* ---------- 字面量与值 ---------- */

static void py_emit_string_literal(const wchar_t *s, py_sb_t *out) {
    py_sb_appendc(out, L'"');
    for (const wchar_t *p = s; *p; p++) {
        switch (*p) {
            case L'"': py_sb_appends(out, L"\\\""); break;
            case L'\\': py_sb_appends(out, L"\\\\"); break;
            case L'\n': py_sb_appends(out, L"\\n"); break;
            case L'\t': py_sb_appends(out, L"\\t"); break;
            case L'\r': py_sb_appends(out, L"\\r"); break;
            default: py_sb_appendc(out, *p); break;
        }
    }
    py_sb_appendc(out, L'"');
}

/* 用递归方式生成 (cons e1 (cons e2 ... `()))，避免括号错配。 */
static void py_emit_list_rec(py_em_t *em, py_node_t *e, size_t i, py_sb_t *out) {
    if (i >= e->vec.n) {
        py_sb_appends(out, L"`()");
        return;
    }
    py_sb_appends(out, L"(cons ");
    py_emit_value(em, e->vec.v[i], out);
    py_sb_appends(out, L" ");
    py_emit_list_rec(em, e, i + 1, out);
    py_sb_appends(out, L")");
}

static void py_check_dict_key(py_em_t *em, py_node_t *k) {
    (void)em;
    if (k && k->type == PY_N_STR && wcslen(k->s) > 32)
        py_fail(k->line, k->col,
                L"字典字符串键长度 %zu > 32（Animac Table 限制）", wcslen(k->s));
}

static void py_emit_dict(py_em_t *em, py_node_t *e, py_sb_t *out) {
    const wchar_t *d = py_em_new_name(em, L"d");
    py_sb_appendf(out, L"((lambda (%ls) ", d);
    if (e->vec.n == 0) {
        py_sb_appendc(out, L' ');
    }
    for (size_t i = 0; i < e->vec.n; i++) {
        py_check_dict_key(em, e->vec.v[i]);
        py_sb_appendf(out, L"(Table.set (get_item %ls 1) ", d);
        py_emit_value(em, e->vec.v[i], out);
        py_sb_appends(out, L" ");
        py_emit_value(em, e->vec2.v[i], out);
        py_sb_appends(out, L")");
    }
    py_sb_appendf(out, L" %ls) (%%p_dict-new))", d);
}

/* ---------- 调用 ---------- */

static void py_emit_args(py_em_t *em, py_node_t *call, py_sb_t *out) {
    for (size_t i = 0; i < call->vec.n; i++) {
        py_sb_appends(out, L" ");
        py_emit_value(em, call->vec.v[i], out);
    }
}

static void py_emit_builtin_call(py_em_t *em, int bid, py_node_t *call, py_sb_t *out) {
    py_node_t *fn = call->a;
    size_t n = call->vec.n;
#define PY_ARG(i) call->vec.v[(i)]
#define PY_REQ_LO(cnt) do { if (n < (size_t)(cnt)) py_fail(fn->line, fn->col, L"内建 '%ls' 参数过少", fn->s); } while (0)
#define PY_REQ_HI(cnt) do { if (n > (size_t)(cnt)) py_fail(fn->line, fn->col, L"内建 '%ls' 参数过多", fn->s); } while (0)
    switch (bid) {
        case PY_B_PRINT: {
            py_node_t *sep = NULL, *end = NULL;
            for (size_t i = 0; i < call->vec2.n; i++) {
                py_node_t *kw = call->vec2.v[i];
                if (!wcscmp(kw->s, L"sep")) sep = kw->a;
                else if (!wcscmp(kw->s, L"end")) end = kw->a;
                else py_fail(kw->line, kw->col, L"print 不支持参数 '%ls'", kw->s);
            }
            /* Python 先从左到右求值全部实参（以及 sep/end），再统一输出；
             * 我们的 display 序列是边求值边输出，故有副作用且多于一项时用
             * IIFE 先把实参落到参数上。 */
            size_t total = n + (sep ? 1 : 0) + (end ? 1 : 0);
            int eff = 0;
            for (size_t i = 0; i < n; i++)
                if (!py_is_trivial_expr(PY_ARG(i))) eff = 1;
            if (sep && !py_is_trivial_expr(sep)) eff = 1;
            if (end && !py_is_trivial_expr(end)) eff = 1;
            int wrap = eff && total > 1;
            const wchar_t **names = NULL;
            const wchar_t *sepn = NULL, *endn = NULL;
            if (wrap) {
                names = (const wchar_t **)py_arena_alloc(em->ctx->a,
                                                         (n ? n : 1) * sizeof(*names));
                for (size_t i = 0; i < n; i++) names[i] = py_em_new_name(em, L"p");
                if (sep) sepn = py_em_new_name(em, L"s");
                if (end) endn = py_em_new_name(em, L"e");
                py_sb_appends(out, L"((lambda (");
                for (size_t i = 0; i < n; i++) {
                    if (i) py_sb_appendc(out, L' ');
                    py_sb_appends(out, names[i]);
                }
                if (sep) py_sb_appendf(out, L" %ls", sepn);
                if (end) py_sb_appendf(out, L" %ls", endn);
                py_sb_appends(out, L") ");
            }
            py_sb_appends(out, L"{ ");
            for (size_t i = 0; i < n; i++) {
                if (i > 0) {
                    if (sep) {
                        py_sb_appends(out, L"(display (%p_out ");
                        if (wrap) py_sb_appends(out, sepn);
                        else py_emit_value(em, sep, out);
                        py_sb_appends(out, L")) ");
                    } else {
                        py_sb_appends(out, L"(display \" \") ");
                    }
                }
                int t = py_type_expr(em->ctx, em->scope, PY_ARG(i));
                py_sb_appends(out, L"(display (%p_out ");
                if (t == PY_TY_STR) {
                    if (wrap) py_sb_appends(out, names[i]);
                    else py_emit_value(em, PY_ARG(i), out);
                } else {
                    py_sb_appends(out, L"(%p_str ");
                    if (wrap) py_sb_appends(out, names[i]);
                    else py_emit_value(em, PY_ARG(i), out);
                    py_sb_appends(out, L")");
                }
                py_sb_appends(out, L")) ");
            }
            if (end) {
                py_sb_appends(out, L"(display (%p_out ");
                if (wrap) py_sb_appends(out, endn);
                else py_emit_value(em, end, out);
                py_sb_appends(out, L")) ");
            } else {
                py_sb_appends(out, L"(newline) ");
            }
            py_sb_appends(out, L"#null }");
            if (wrap) {
                py_sb_appends(out, L")");
                for (size_t i = 0; i < n; i++) {
                    py_sb_appends(out, L" ");
                    py_emit_value(em, PY_ARG(i), out);
                }
                if (sep) {
                    py_sb_appends(out, L" ");
                    py_emit_value(em, sep, out);
                }
                if (end) {
                    py_sb_appends(out, L" ");
                    py_emit_value(em, end, out);
                }
                py_sb_appends(out, L")");
            }
            break;
        }
        case PY_B_LEN: {
            PY_REQ_LO(1); PY_REQ_HI(1);
            int t = py_type_expr(em->ctx, em->scope, PY_ARG(0));
            if (t == PY_TY_STR) {
                py_sb_appends(out, L"(String.length ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L")");
            } else if (t == PY_TY_LIST) {
                py_sb_appends(out, L"(length ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L")");
            } else if (t == PY_TY_DICT) {
                py_sb_appends(out, L"(Table.length (get_item ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" 1))");
            } else {
                py_sb_appends(out, L"(%p_len ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L")");
            }
            break;
        }
        case PY_B_STR: case PY_B_REPR: {
            PY_REQ_LO(1); PY_REQ_HI(1);
            int t = py_type_expr(em->ctx, em->scope, PY_ARG(0));
            if (bid == PY_B_STR && t == PY_TY_STR) {
                py_emit_value(em, PY_ARG(0), out);
            } else {
                py_sb_appends(out, bid == PY_B_STR ? L"(%p_str " : L"(%p_repr ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L")");
            }
            break;
        }
        case PY_B_INT: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(%p_int ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_FLOAT: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(%p_float ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_BOOL: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(%p_truthy ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_ABS: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(Math.abs ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_MIN: case PY_B_MAX: {
            PY_REQ_LO(1); PY_REQ_HI(2);
            if (n == 1) {
                py_sb_appendf(out, L"(%ls ", bid == PY_B_MIN ? L"%p_min_list" : L"%p_max_list");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L")");
                break;
            }
            int ta = py_type_expr(em->ctx, em->scope, PY_ARG(0));
            int tb = py_type_expr(em->ctx, em->scope, PY_ARG(1));
            if (ta == PY_TY_STR && tb == PY_TY_STR) {
                py_sb_appendf(out, L"(if (%ls (%%p_strcmp ",
                              bid == PY_B_MIN ? L"<" : L">");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" ");
                py_emit_value(em, PY_ARG(1), out);
                py_sb_appends(out, L") 0) ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" ");
                py_emit_value(em, PY_ARG(1), out);
                py_sb_appends(out, L")");
            } else {
                py_sb_appendf(out, L"(%ls ", bid == PY_B_MIN ? L"%p_min" : L"%p_max");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" ");
                py_emit_value(em, PY_ARG(1), out);
                py_sb_appends(out, L")");
            }
            break;
        }
        case PY_B_SUM: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(%p_sum ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_ANY: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(%p_any ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_ALL: PY_REQ_LO(1); PY_REQ_HI(1);
            py_sb_appends(out, L"(%p_all ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        case PY_B_RANGE: {
            PY_REQ_LO(1);
            if (n > 3) py_fail(fn->line, fn->col, L"range() 最多 3 个参数");
            py_sb_appends(out, L"(%p_range ");
            if (n == 1) {
                py_sb_appends(out, L"0 ");
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" 1");
            } else if (n == 2) {
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" ");
                py_emit_value(em, PY_ARG(1), out);
                py_sb_appends(out, L" 1");
            } else {
                py_emit_value(em, PY_ARG(0), out);
                py_sb_appends(out, L" ");
                py_emit_value(em, PY_ARG(1), out);
                py_sb_appends(out, L" ");
                py_emit_value(em, PY_ARG(2), out);
            }
            py_sb_appends(out, L")");
            break;
        }
        case PY_B_LIST: {
            if (n == 0) {
                py_sb_appends(out, L"`()");
                break;
            }
            if (n > 1) py_fail(fn->line, fn->col, L"list() 最多 1 个参数");
            py_sb_appends(out, L"(%p_to_list ");
            py_emit_value(em, PY_ARG(0), out);
            py_sb_appends(out, L")");
            break;
        }
        case PY_B_INPUT:
            py_fail(fn->line, fn->col, L"不支持 input()（无标准输入 API）");
            break;
    }
#undef PY_ARG
#undef PY_REQ_LO
#undef PY_REQ_HI
}

static void py_emit_method_call(py_em_t *em, py_node_t *attr, py_node_t *call,
                                py_sb_t *out) {
    int rty = py_type_expr(em->ctx, em->scope, attr->a);
    const py_method_t *exact = NULL;
    const py_method_t *cands[4];
    int ncand = 0;
    for (int i = 0; PY_METHODS[i].name; i++) {
        if (wcscmp(PY_METHODS[i].name, attr->s)) continue;
        if (rty != PY_TY_UNKNOWN && PY_METHODS[i].recv_ty == rty) exact = &PY_METHODS[i];
        if (ncand < 4) cands[ncand++] = &PY_METHODS[i];
    }
    const py_method_t *m = exact;
    if (!m && rty == PY_TY_UNKNOWN) {
        if (ncand == 1) m = cands[0];
        else if (ncand == 0)
            py_fail(attr->line, attr->col, L"不支持方法 '%ls'", attr->s);
        else
            py_fail(attr->line, attr->col,
                    L"无法确定方法 '%ls' 的接收者类型（请改写为函数式写法）", attr->s);
    }
    if (!m)
        py_fail(attr->line, attr->col, L"类型不支持方法 '%ls'", attr->s);
    int argc = (int)call->vec.n;
    if (argc < m->min_args || argc > m->max_args)
        py_fail(call->line, call->col, L"方法 '%ls' 的参数个数不合法", attr->s);

    const wchar_t *helper = m->helper;
    int pad_max = m->max_args;
    if (!wcscmp(m->helper, L"%p_m_split") && argc == 0) {
        helper = L"%p_m_split_ws";
        pad_max = 0;
    }
    if (exact) {
        py_sb_appendf(out, L"(%ls ", helper);
        py_emit_value(em, attr->a, out);
        py_emit_args(em, call, out);
        for (int i = argc; i < pad_max; i++) py_sb_appends(out, L" #null");
        py_sb_appends(out, L")");
        return;
    }
    /* 接收者类型未知：运行期类型检查 + 明确错误 */
    const wchar_t *r = py_em_new_name(em, L"r");
    const wchar_t *test = L"(list? %ls)";
    if (m->recv_ty == PY_TY_STR) test = L"(%%p_string? %ls)";
    else if (m->recv_ty == PY_TY_DICT) test = L"(%%p_dict? %ls)";
    py_sb_appendf(out, L"((lambda (%ls) (if ", r);
    py_sb_appendf(out, test, r);
    py_sb_appendf(out, L" (%ls %ls", helper, r);
    py_emit_args(em, call, out);
    for (int i = argc; i < pad_max; i++) py_sb_appends(out, L" #null");
    py_sb_appendf(out, L") (%%p_abort \"TypeError: method %ls\"))) ", attr->s);
    py_emit_value(em, attr->a, out);
    py_sb_appends(out, L")");
}

static void py_emit_call(py_em_t *em, py_node_t *call, py_sb_t *out) {
    py_node_t *fn = call->a;
    if (call->vec2.n > 0) {
        int is_print = fn->type == PY_N_NAME && !wcscmp(fn->s, L"print") &&
                       !py_name_bound(em->scope, L"print");
        if (!is_print)
            py_fail(call->line, call->col,
                    L"v1 只支持 print 的关键字实参（sep/end）");
    }
    if (fn->type == PY_N_NAME) {
        if (py_name_bound(em->scope, fn->s)) {
            py_node_t *d = py_find_def(em->ctx, fn->s);
            int shadow = py_shadowed_below_module(em->scope, fn->s);
            if (d && !shadow && (int)call->vec.n != d->arity)
                py_fail(call->line, call->col,
                        L"函数 '%ls' 需要 %d 个实参，实际传入 %d 个",
                        fn->s, d->arity, (int)call->vec.n);
            py_sb_appendc(out, L'(');
            py_sb_appends(out, py_mangle(em->ctx->a, fn->s));
            py_emit_args(em, call, out);
            py_sb_appends(out, L")");
            return;
        }
        if (!wcscmp(fn->s, L"native")) {
            if (call->vec.n != 1 || call->vec.v[0]->type != PY_N_NAME)
                py_fail(call->line, call->col,
                        L"native(...) 需要且仅需要一个库名（Math/String/Table/System/LLM/File）");
            py_register_native(em->ctx, call->vec.v[0]->s);
            py_sb_appends(out, L"#undefined");
            return;
        }
        int pi = py_pseudo_index(fn->s);
        if (pi >= 0) {
            if ((int)call->vec.n != PY_PSEUDO_BUILTINS[pi].arity)
                py_fail(call->line, call->col, L"内建 '%ls' 需要 %d 个参数",
                        fn->s, PY_PSEUDO_BUILTINS[pi].arity);
            py_sb_appendf(out, L"(%ls", PY_PSEUDO_BUILTINS[pi].scheme);
            if (PY_PSEUDO_BUILTINS[pi].wrap_out) {
                py_sb_appends(out, L" (%p_out ");
                py_emit_value(em, call->vec.v[0], out);
                py_sb_appends(out, L")");
            } else {
                py_emit_args(em, call, out);
            }
            py_sb_appends(out, L")");
            return;
        }
        int bid = py_builtin_id(fn->s);
        if (bid >= 0) {
            py_emit_builtin_call(em, bid, call, out);
            return;
        }
        if (py_find_import(em->ctx, fn->s, NULL))
            py_fail(fn->line, fn->col, L"模块 '%ls' 不是可调用对象", fn->s);
        py_fail(fn->line, fn->col, L"未定义的名字 '%ls'", fn->s);
    }
    if (fn->type == PY_N_ATTR) {
        if (fn->a->type == PY_N_NAME && !py_name_bound(em->scope, fn->a->s) &&
            py_is_native_lib(fn->a->s)) {
            py_register_native(em->ctx, fn->a->s);
            py_sb_appendf(out, L"(%ls.%ls", fn->a->s, fn->s);
            py_emit_args(em, call, out);
            py_sb_appends(out, L")");
            return;
        }
        if (fn->a->type == PY_N_NAME && !py_name_bound(em->scope, fn->a->s) &&
            py_find_import(em->ctx, fn->a->s, NULL)) {
            py_sb_appendf(out, L"(%%p_m_%ls.%ls", fn->a->s,
                          py_mangle(em->ctx->a, fn->s));
            py_emit_args(em, call, out);
            py_sb_appends(out, L")");
            return;
        }
        py_emit_method_call(em, fn, call, out);
        return;
    }
    py_sb_appendc(out, L'(');
    py_emit_value(em, fn, out);
    py_emit_args(em, call, out);
    py_sb_appends(out, L")");
}

/* ---------- 值分发 ---------- */

static void py_emit_value(py_em_t *em, py_node_t *e, py_sb_t *out) {
    if (!e) {
        py_sb_appends(out, L"#null");
        return;
    }
    switch (e->type) {
        case PY_N_NUM: py_sb_appends(out, e->s); break;
        case PY_N_STR: py_emit_string_literal(e->s, out); break;
        case PY_N_NAME: py_emit_name(em, e, out); break;
        case PY_N_TRUE: py_sb_appends(out, L"#t"); break;
        case PY_N_FALSE: py_sb_appends(out, L"#f"); break;
        case PY_N_NONE: py_sb_appends(out, L"#null"); break;
        case PY_N_LIST: case PY_N_TUPLE:
            py_emit_list_rec(em, e, 0, out);
            break;
        case PY_N_DICT: py_emit_dict(em, e, out); break;
        case PY_N_COMP: py_emit_comp(em, e, out); break;
        case PY_N_BINOP: py_emit_binop(em, e, out); break;
        case PY_N_UNARY:
            if (!wcscmp(e->s, L"-")) {
                py_sb_appends(out, L"(- 0 ");
                py_emit_value(em, e->a, out);
                py_sb_appends(out, L")");
            } else if (!wcscmp(e->s, L"+")) {
                py_emit_value(em, e->a, out);
            } else if (!wcscmp(e->s, L"~")) {
                /* Python: ~x == -x-1（避免 Animac 的机器字宽差异） */
                py_sb_appends(out, L"(- (- 0 ");
                py_emit_value(em, e->a, out);
                py_sb_appends(out, L") 1)");
            } else {
                py_fail(e->line, e->col, L"未知一元运算符 '%ls'", e->s);
            }
            break;
        case PY_N_CMP: py_emit_cmp(em, e, out); break;
        case PY_N_AND: py_emit_and_value(em, e, 0, out); break;
        case PY_N_OR: py_emit_or_value(em, e, 0, out); break;
        case PY_N_NOT:
            py_sb_appends(out, L"(not ");
            py_emit_cond(em, e->a, out);
            py_sb_appends(out, L")");
            break;
        case PY_N_IFEXP:
            py_sb_appends(out, L"(if ");
            py_emit_cond(em, e->a, out);
            py_sb_appends(out, L" ");
            py_emit_value(em, e->b, out);
            py_sb_appends(out, L" ");
            py_emit_value(em, e->c, out);
            py_sb_appends(out, L")");
            break;
        case PY_N_CALL: py_emit_call(em, e, out); break;
        case PY_N_ATTR: py_emit_attr(em, e, out); break;
        case PY_N_SUBSCR: py_emit_index_get(em, e, out); break;
        case PY_N_SLICE: py_emit_slice(em, e, out); break;
        case PY_N_LAMBDA: py_emit_lambda(em, e, out); break;
        default:
            py_fail(e->line, e->col, L"该表达式不能出现在值位置");
    }
}

/* ---------- 语句分析 ---------- */

static int py_stmt_has_return(py_node_t *st);
static int py_seq_has_return(py_nodelist_t *l) {
    for (size_t i = 0; i < l->n; i++)
        if (py_stmt_has_return(l->v[i])) return 1;
    return 0;
}
static int py_stmt_has_return(py_node_t *st) {
    if (!st) return 0;
    switch (st->type) {
        case PY_N_RETURN: return 1;
        case PY_N_IF: return py_seq_has_return(&st->vec) || py_seq_has_return(&st->vec2);
        case PY_N_WHILE: case PY_N_FOR: return py_seq_has_return(&st->vec);
        default: return 0;
    }
}
static int py_stmt_always_returns(py_node_t *st);
static int py_seq_always_returns(py_nodelist_t *l) {
    for (size_t i = 0; i < l->n; i++)
        if (py_stmt_always_returns(l->v[i])) return 1;
    return 0;
}
static int py_stmt_always_returns(py_node_t *st) {
    if (!st) return 0;
    if (st->type == PY_N_RETURN) return 1;
    if (st->type == PY_N_IF)
        return st->vec2.n > 0 && py_seq_always_returns(&st->vec) &&
               py_seq_always_returns(&st->vec2);
    return 0;
}
static int py_tail_ok(py_nodelist_t *l) {
    /* 策略 A（尾返回直出）要求：函数体里所有 return 都处在尾位置。
     * 规则：非末尾语句一旦含 return → 非尾；末尾语句是 return，或是一个
     * if（其各分支继续按同一规则检查），才算合法。 */
    size_t n = l->n;
    for (size_t i = 0; i < n; i++) {
        py_node_t *st = l->v[i];
        int is_last = (i + 1 == n);
        if (!py_stmt_has_return(st)) continue;
        if (!is_last) return 0;
        if (st->type == PY_N_RETURN) continue;
        if (st->type == PY_N_IF)
            return py_tail_ok(&st->vec) && py_tail_ok(&st->vec2);
        return 0;
    }
    return 1;
}

/* ---------- 赋值 ---------- */

static void py_emit_store_text(py_em_t *em, py_node_t *t, const wchar_t *v,
                               py_sb_t *out) {
    if (!t) return;
    if (t->type == PY_N_NAME) {
        py_sb_appendf(out, L"(set! %ls %ls)", py_mangle(em->ctx->a, t->s), v);
        return;
    }
    if (t->type == PY_N_TUPLE || t->type == PY_N_LIST) {
        for (size_t i = 0; i < t->vec.n; i++) {
            py_node_t *el = t->vec.v[i];
            if (el->type != PY_N_NAME)
                py_fail(el->line, el->col, L"解包目标只支持名字");
            py_sb_appendf(out, L"(set! %ls (get_item %ls %zu))",
                          py_mangle(em->ctx->a, el->s), v, i);
        }
        return;
    }
    if (t->type == PY_N_ATTR) {
        if (t->a->type == PY_N_NAME && !py_name_bound(em->scope, t->a->s) &&
            py_find_import(em->ctx, t->a->s, NULL)) {
            py_sb_appendf(out, L"(set! %%p_m_%ls.%ls %ls)", t->a->s,
                          py_mangle(em->ctx->a, t->s), v);
            return;
        }
        py_fail(t->line, t->col, L"不支持对象属性赋值（仅支持模块成员）");
    }
    if (t->type == PY_N_SUBSCR) {
        int ty = py_type_expr(em->ctx, em->scope, t->a);
        if (ty == PY_TY_DICT) py_check_dict_key(em, t->b);
        py_sb_t o, k;
        py_sb_init(&o);
        py_sb_init(&k);
        py_emit_value(em, t->a, &o);
        py_emit_value(em, t->b, &k);
        if (ty == PY_TY_DICT) {
            py_sb_appendf(out, L"(Table.set (get_item %ls 1) %ls %ls)", o.buf, k.buf, v);
        } else if (ty == PY_TY_LIST && py_is_trivial_expr(t->a)) {
            py_sb_appendf(out, L"(set_item! %ls (if (< %ls 0) (+ (length %ls) %ls) %ls) %ls)",
                          o.buf, k.buf, o.buf, k.buf, k.buf, v);
        } else if (ty == PY_TY_LIST) {
            const wchar_t *po = py_em_new_name(em, L"o");
            const wchar_t *pk = py_em_new_name(em, L"k");
            py_sb_appendf(out, L"((lambda (%ls %ls) (set_item! %ls (if (< %ls 0) "
                               L"(+ (length %ls) %ls) %ls) %ls)) %ls %ls)",
                          po, pk, po, pk, po, pk, pk, v, o.buf, k.buf);
        } else {
            py_sb_appendf(out, L"(%%p_setitem! %ls %ls %ls)", o.buf, k.buf, v);
        }
        py_sb_free(&o);
        py_sb_free(&k);
        return;
    }
    py_fail(t->line, t->col, L"不支持的赋值目标");
}

static void py_emit_assign(py_em_t *em, py_node_t *st, py_sb_t *out) {
    py_node_t *t0 = st->vec.v[0];
    if (st->vec.n == 1 && t0->type == PY_N_NAME) {
        const wchar_t *mn = py_mangle(em->ctx->a, t0->s);
        int hoisted = py_strlist_has(&em->scope->hoist, mn);
        int already = py_strlist_has(&em->scope->emitted_defs, mn);
        if (!hoisted && !already && py_strlist_has(&em->scope->first_def, t0->s)) {
            py_sb_appendf(out, L"(define %ls ", mn);
            py_emit_value(em, st->a, out);
            py_sb_appends(out, L")");
            py_strlist_add(em->ctx->a, &em->scope->emitted_defs, mn);
            return;
        }
    }
    py_sb_t vs;
    py_sb_init(&vs);
    py_emit_value(em, st->a, &vs);
    if (st->vec.n == 1 && t0->type == PY_N_NAME) {
        py_emit_store_text(em, t0, vs.buf, out);
    } else if (st->vec.n == 1 && t0->type == PY_N_TUPLE &&
               py_is_trivial_expr(st->a)) {
        py_emit_store_text(em, t0, vs.buf, out);
    } else {
        const wchar_t *t = py_em_temp(em, L"v");
        py_sb_appendf(out, L"{ (set! %ls %ls)", t, vs.buf);
        for (size_t i = 0; i < st->vec.n; i++) {
            py_sb_appends(out, L" ");
            py_emit_store_text(em, st->vec.v[i], t, out);
        }
        py_sb_appends(out, L" }");
    }
    py_sb_free(&vs);
}

static const wchar_t *py_aug_op(py_em_t *em, const wchar_t *s) {
    size_t n = wcslen(s);
    wchar_t *buf = (wchar_t *)py_arena_alloc(em->ctx->a, (n + 1) * sizeof(wchar_t));
    wmemcpy(buf, s, n);
    buf[n] = L'\0';
    if (n > 0 && buf[n - 1] == L'=') buf[n - 1] = L'\0';
    return buf;
}

static void py_emit_augassign(py_em_t *em, py_node_t *st, py_sb_t *out) {
    const wchar_t *op = py_aug_op(em, st->s);
    py_node_t *tgt = st->a;
    py_sb_t vs;
    py_sb_init(&vs);
    py_emit_value(em, st->b, &vs);
    int tb = py_type_expr(em->ctx, em->scope, st->b);
    if (tgt->type == PY_N_NAME) {
        int ta = py_type_expr(em->ctx, em->scope, tgt);
        const wchar_t *mn = py_mangle(em->ctx->a, tgt->s);
        if (ta == PY_TY_LIST && !wcscmp(op, L"+")) {
            /* 列表 += 走原地 extend，保持对象身份 */
            py_sb_appendf(out, L"(%%p_m_extend %ls %ls)", mn, vs.buf);
        } else {
            py_sb_appendf(out, L"(set! %ls ", mn);
            py_emit_binop_texts(em, op, ta, tb, mn, vs.buf, out);
            py_sb_appends(out, L")");
        }
    } else if (tgt->type == PY_N_SUBSCR) {
        const wchar_t *to = py_em_temp(em, L"o");
        const wchar_t *tk = py_em_temp(em, L"k");
        const wchar_t *tv = py_em_temp(em, L"v");
        const wchar_t *te = py_em_temp(em, L"e");
        int ty = py_type_expr(em->ctx, em->scope, tgt->a);
        py_sb_appendf(out, L"{ (set! %ls ", to);
        py_emit_value(em, tgt->a, out);
        py_sb_appendf(out, L") (set! %ls ", tk);
        py_emit_value(em, tgt->b, out);
        py_sb_appendf(out, L") (set! %ls %ls) (set! %ls ", tv, vs.buf, te);
        py_emit_index_get_text(em, ty, to, tk, out);
        py_sb_appends(out, L") ");
        py_sb_t val;
        py_sb_init(&val);
        py_emit_binop_texts(em, op, PY_TY_UNKNOWN, tb, te, tv, &val);
        if (ty == PY_TY_DICT)
            py_sb_appendf(out, L"(Table.set (get_item %ls 1) %ls %ls)", to, tk, val.buf);
        else if (ty == PY_TY_LIST)
            py_sb_appendf(out, L"(set_item! %ls (if (< %ls 0) (+ (length %ls) %ls) %ls) %ls)",
                          to, tk, to, tk, tk, val.buf);
        else
            py_sb_appendf(out, L"(%%p_setitem! %ls %ls %ls)", to, tk, val.buf);
        py_sb_free(&val);
        py_sb_appends(out, L" }");
    } else if (tgt->type == PY_N_ATTR) {
        py_sb_t ref;
        py_sb_init(&ref);
        py_emit_attr(em, tgt, &ref);
        py_sb_appendf(out, L"(set! %ls ", ref.buf);
        py_emit_binop_texts(em, op, PY_TY_UNKNOWN, tb, ref.buf, vs.buf, out);
        py_sb_appends(out, L")");
        py_sb_free(&ref);
    } else {
        py_fail(st->line, st->col, L"不支持的增强赋值目标");
    }
    py_sb_free(&vs);
}

/* ---------- for 脱糖 ---------- */

static void py_emit_loop_target(py_em_t *em, py_node_t *tgt, const wchar_t *src,
                                py_sb_t *out) {
    if (tgt->type == PY_N_NAME) {
        py_sb_appendf(out, L"(set! %ls %ls)", py_mangle(em->ctx->a, tgt->s), src);
        return;
    }
    if (tgt->type == PY_N_TUPLE) {
        const wchar_t *t = py_em_temp(em, L"e");
        py_sb_appendf(out, L"(set! %ls %ls)", t, src);
        for (size_t i = 0; i < tgt->vec.n; i++) {
            py_node_t *el = tgt->vec.v[i];
            if (el->type != PY_N_NAME)
                py_fail(el->line, el->col, L"解包目标只支持名字");
            py_sb_appendf(out, L"(set! %ls (get_item %ls %zu))",
                          py_mangle(em->ctx->a, el->s), t, i);
        }
        return;
    }
    py_fail(tgt->line, tgt->col, L"不支持的 for 目标");
}

static void py_emit_stmts_effect(py_em_t *em, py_nodelist_t *body, py_sb_t *out);

static int py_is_range_call(py_em_t *em, py_node_t *e) {
    if (e->type != PY_N_CALL || e->a->type != PY_N_NAME) return 0;
    if (wcscmp(e->a->s, L"range")) return 0;
    if (py_name_bound(em->scope, L"range")) return 0;
    return e->vec.n >= 1 && e->vec.n <= 3;
}

static void py_emit_comp_clauses(py_em_t *em, py_node_t *comp, size_t i,
                                 const wchar_t *acc, py_sb_t *out) {
    if (i >= comp->vec.n) {
        py_sb_appendf(out, L"(push %ls ", acc);
        py_emit_value(em, comp->a, out);
        py_sb_appends(out, L")");
        return;
    }
    py_node_t *cl = comp->vec.v[i];
    if (!wcscmp(cl->s, L"if")) {
        py_sb_appends(out, L"(if ");
        py_emit_cond(em, cl->a, out);
        py_sb_appends(out, L" { ");
        py_emit_comp_clauses(em, comp, i + 1, acc, out);
        py_sb_appends(out, L" })");
        return;
    }
    /* for 子句 */
    if (py_is_range_call(em, cl->b)) {
        py_node_t *call = cl->b;
        const wchar_t *cur = py_em_temp(em, L"cur");
        const wchar_t *end = py_em_temp(em, L"end");
        const wchar_t *step = py_em_temp(em, L"step");
        py_sb_appendf(out, L"(set! %ls ", cur);
        if (call->vec.n == 1) py_sb_appends(out, L"0");
        else py_emit_value(em, call->vec.v[0], out);
        py_sb_appends(out, L") ");
        py_sb_appendf(out, L"(set! %ls ", end);
        py_emit_value(em, call->vec.v[call->vec.n == 1 ? 0 : 1], out);
        py_sb_appends(out, L") ");
        py_sb_appendf(out, L"(set! %ls ", step);
        if (call->vec.n == 3) py_emit_value(em, call->vec.v[2], out);
        else py_sb_appends(out, L"1");
        py_sb_appends(out, L") ");
        py_sb_appendf(out, L"(while (if (> %ls 0) (< %ls %ls) (> %ls %ls)) { ",
                      step, cur, end, cur, end);
        py_emit_loop_target(em, cl->a, cur, out);
        py_sb_appendf(out, L" (set! %ls (+ %ls %ls)) ", cur, cur, step);
        py_emit_comp_clauses(em, comp, i + 1, acc, out);
        py_sb_appends(out, L" })");
        return;
    }
    int ty = py_type_expr(em->ctx, em->scope, cl->b);
    const wchar_t *idx = py_em_temp(em, L"i");
    const wchar_t *it = py_em_temp(em, L"it");
    py_sb_appendf(out, L"(set! %ls 0) (set! %ls ", idx, it);
    if (ty == PY_TY_DICT) {
        py_sb_appends(out, L"(Table.keys (get_item ");
        py_emit_value(em, cl->b, out);
        py_sb_appends(out, L" 1))");
    } else if (ty == PY_TY_LIST) {
        py_emit_value(em, cl->b, out);
    } else {
        py_sb_appends(out, L"(%p_to_list ");
        py_emit_value(em, cl->b, out);
        py_sb_appends(out, L")");
    }
    py_sb_appends(out, L") ");
    py_sb_appendf(out, L"(while (< %ls (length %ls)) { ", idx, it);
    py_sb_t src;
    py_sb_init(&src);
    py_sb_appendf(&src, L"(get_item %ls %ls)", it, idx);
    py_emit_loop_target(em, cl->a, src.buf, out);
    py_sb_free(&src);
    py_sb_appendf(out, L" (set! %ls (+ %ls 1)) ", idx, idx);
    py_emit_comp_clauses(em, comp, i + 1, acc, out);
    py_sb_appends(out, L" })");
}

static void py_emit_comp(py_em_t *em, py_node_t *e, py_sb_t *out) {
    py_scope_t *sc = e->scope;
    if (!sc) py_fail(e->line, e->col, L"内部错误：推导式缺少作用域");
    py_em_t sub = *em;
    sub.scope = sc;
    sub.mode = 0;
    sub.ret_var = NULL;
    sub.retp_var = NULL;
    const wchar_t *acc = py_em_new_name(&sub, L"acc");
    py_sb_t body;
    py_sb_init(&body);
    py_emit_comp_clauses(&sub, e, 0, acc, &body);
    py_sb_appendf(out, L"((lambda (%ls)\n", acc);
    for (size_t i = 0; i < sc->hoist.n; i++)
        py_sb_appendf(out, L"(define %ls #undefined)\n", sc->hoist.v[i]);
    py_sb_append_sb(out, &body);
    py_sb_appendf(out, L"\n%ls) `())", acc);
    py_sb_free(&body);
}

static void py_emit_for(py_em_t *em, py_node_t *st, py_sb_t *out) {
    em->loop_depth++;
    if (py_is_range_call(em, st->b)) {
        py_node_t *call = st->b;
        const wchar_t *cur = py_em_temp(em, L"cur");
        const wchar_t *end = py_em_temp(em, L"end");
        const wchar_t *step = py_em_temp(em, L"step");
        py_sb_appendf(out, L"(set! %ls ", cur);
        if (call->vec.n == 1) py_sb_appends(out, L"0");
        else py_emit_value(em, call->vec.v[0], out);
        py_sb_appends(out, L") ");
        py_sb_appendf(out, L"(set! %ls ", end);
        py_emit_value(em, call->vec.v[call->vec.n == 1 ? 0 : 1], out);
        py_sb_appends(out, L") ");
        py_sb_appendf(out, L"(set! %ls ", step);
        if (call->vec.n == 3) py_emit_value(em, call->vec.v[2], out);
        else py_sb_appends(out, L"1");
        py_sb_appends(out, L") ");
        py_sb_appendf(out, L"(while (if (> %ls 0) (< %ls %ls) (> %ls %ls)) { ",
                      step, cur, end, cur, end);
        py_emit_loop_target(em, st->a, cur, out);
        py_sb_appendf(out, L" (set! %ls (+ %ls %ls)) ", cur, cur, step);
        py_emit_stmts_effect(em, &st->vec, out);
        py_sb_appends(out, L" })");
    } else {
        int ty = py_type_expr(em->ctx, em->scope, st->b);
        const wchar_t *idx = py_em_temp(em, L"i");
        const wchar_t *it = py_em_temp(em, L"it");
        py_sb_appendf(out, L"(set! %ls 0) (set! %ls ", idx, it);
        if (ty == PY_TY_DICT) {
            py_sb_appends(out, L"(Table.keys (get_item ");
            py_emit_value(em, st->b, out);
            py_sb_appends(out, L" 1))");
        } else if (ty == PY_TY_LIST || ty == PY_TY_STR) {
            py_emit_value(em, st->b, out);
        } else {
            py_sb_appends(out, L"(%p_to_list ");
            py_emit_value(em, st->b, out);
            py_sb_appends(out, L")");
        }
        py_sb_appends(out, L") ");
        if (ty == PY_TY_STR) {
            py_sb_appendf(out, L"(while (< %ls (String.length %ls)) { ", idx, it);
            py_sb_t src;
            py_sb_init(&src);
            py_sb_appendf(&src, L"(String.charAt %ls %ls)", it, idx);
            py_emit_loop_target(em, st->a, src.buf, out);
            py_sb_free(&src);
            py_sb_appendf(out, L" (set! %ls (+ %ls 1)) ", idx, idx);
            py_emit_stmts_effect(em, &st->vec, out);
            py_sb_appends(out, L" })");
        } else {
            py_sb_appendf(out, L"(while (< %ls (length %ls)) { ", idx, it);
            py_sb_t src;
            py_sb_init(&src);
            py_sb_appendf(&src, L"(get_item %ls %ls)", it, idx);
            py_emit_loop_target(em, st->a, src.buf, out);
            py_sb_free(&src);
            py_sb_appendf(out, L" (set! %ls (+ %ls 1)) ", idx, idx);
            py_emit_stmts_effect(em, &st->vec, out);
            py_sb_appends(out, L" })");
        }
    }
    em->loop_depth--;
}

/* ---------- 语句 ---------- */

static void py_emit_stmts_effect(py_em_t *em, py_nodelist_t *body, py_sb_t *out);
static void py_emit_body_A(py_em_t *em, py_nodelist_t *body, py_sb_t *out);

static void py_emit_stmt_effect(py_em_t *em, py_node_t *st, py_sb_t *out) {
    switch (st->type) {
        case PY_N_EXPR:
            py_emit_value(em, st->a, out);
            break;
        case PY_N_ASSIGN:
            py_emit_assign(em, st, out);
            break;
        case PY_N_AUGASSIGN:
            py_emit_augassign(em, st, out);
            break;
        case PY_N_IF:
            py_sb_appends(out, L"(if ");
            py_emit_cond(em, st->a, out);
            py_sb_appends(out, L" { ");
            py_emit_stmts_effect(em, &st->vec, out);
            py_sb_appends(out, L" }");
            if (st->vec2.n > 0) {
                py_sb_appends(out, L" { ");
                py_emit_stmts_effect(em, &st->vec2, out);
                py_sb_appends(out, L" }");
            }
            py_sb_appends(out, L")");
            break;
        case PY_N_WHILE:
            em->loop_depth++;
            py_sb_appends(out, L"(while ");
            py_emit_cond(em, st->a, out);
            py_sb_appends(out, L" { ");
            py_emit_stmts_effect(em, &st->vec, out);
            py_sb_appends(out, L" })");
            em->loop_depth--;
            break;
        case PY_N_FOR:
            py_emit_for(em, st, out);
            break;
        case PY_N_BREAK:
            if (em->loop_depth == 0)
                py_fail(st->line, st->col, L"break 不在循环内");
            py_sb_appends(out, L"break");
            break;
        case PY_N_CONTINUE:
            if (em->loop_depth == 0)
                py_fail(st->line, st->col, L"continue 不在循环内");
            py_sb_appends(out, L"continue");
            break;
        case PY_N_PASS:
            py_sb_appends(out, L"#undefined");
            break;
        case PY_N_RETURN:
            if (!em->in_function)
                py_fail(st->line, st->col, L"模块顶层不能出现 return");
            if (em->mode == 0)
                py_fail(st->line, st->col, L"内部错误：直出模式下的非尾 return");
            py_sb_appendf(out, L"{ (set! %ls ", em->ret_var);
            if (st->a) py_emit_value(em, st->a, out);
            else py_sb_appends(out, L"#null");
            py_sb_appendf(out, L") (set! %ls #t) break }", em->retp_var);
            break;
        case PY_N_DEF: {
            const wchar_t *mn = py_mangle(em->ctx->a, st->s);
            int hoisted = py_strlist_has(&em->scope->hoist, mn);
            int already = py_strlist_has(&em->scope->emitted_defs, mn);
            if (!hoisted && !already)
                py_sb_appendf(out, L"(define %ls ", mn);
            else
                py_sb_appendf(out, L"(set! %ls ", mn);
            py_emit_lambda(em, st, out);
            py_sb_appends(out, L")");
            if (!already && !hoisted)
                py_strlist_add(em->ctx->a, &em->scope->emitted_defs, mn);
            break;
        }
        case PY_N_IMPORT:
            /* 编译期声明，已在模块头部发射 */
            break;
        case PY_N_FROMIMPORT: {
            for (size_t i = 0; i < st->strs.n; i++) {
                const wchar_t *member = st->strs.v[i];
                py_sb_appendf(out, L"(set! %ls %%p_m_%ls.%ls) ",
                              py_mangle(em->ctx->a, member), st->s,
                              py_mangle(em->ctx->a, member));
            }
            break;
        }
        case PY_N_GLOBAL:
        case PY_N_NONLOCAL:
            break;
        case PY_N_DEL: {
            py_node_t *tgt = st->a;
            if (!tgt || tgt->type != PY_N_SUBSCR)
                py_fail(st->line, st->col, L"只支持 del d[key]（字典键删除）");
            int ty = py_type_expr(em->ctx, em->scope, tgt->a);
            if (ty != PY_TY_DICT)
                py_fail(st->line, st->col, L"del 只支持字典（列表元素删除未实现）");
            py_sb_appends(out, L"(Table.set (get_item ");
            py_emit_value(em, tgt->a, out);
            py_sb_appends(out, L" 1) ");
            py_emit_value(em, tgt->b, out);
            py_sb_appends(out, L" #undefined)");
            break;
        }
        case PY_N_ASSERT:
            py_sb_appends(out, L"(if ");
            py_emit_cond(em, st->a, out);
            py_sb_appends(out, L" #undefined (");
            py_sb_appends(out, L"%p_assert_fail ");
            if (st->b) py_emit_value(em, st->b, out);
            else py_sb_appends(out, L"#null");
            py_sb_appends(out, L"))");
            break;
        default:
            py_fail(st->line, st->col, L"不支持的语句");
    }
}

static void py_emit_stmts_effect(py_em_t *em, py_nodelist_t *body, py_sb_t *out) {
    size_t start = out->len;
    for (size_t i = 0; i < body->n; i++) {
        py_node_t *st = body->v[i];
        py_emit_stmt_effect(em, st, out);
        int guard = em->mode == 1 && py_stmt_has_return(st) &&
                     (st->type == PY_N_IF || st->type == PY_N_WHILE || st->type == PY_N_FOR);
        if (guard) py_sb_appendf(out, L" (if %ls break)", em->retp_var);
        py_sb_appends(out, L"\n");
    }
    if (out->len == start) py_sb_appends(out, L"#undefined");
}

static void py_emit_body_A(py_em_t *em, py_nodelist_t *body, py_sb_t *out) {
    if (body->n == 0) {
        py_sb_appends(out, L"#null");
        return;
    }
    for (size_t i = 0; i + 1 < body->n; i++) {
        py_emit_stmt_effect(em, body->v[i], out);
        py_sb_appends(out, L"\n");
    }
    py_node_t *last = body->v[body->n - 1];
    if (last->type == PY_N_RETURN) {
        if (last->a) py_emit_value(em, last->a, out);
        else py_sb_appends(out, L"#null");
    } else if (last->type == PY_N_IF) {
        py_sb_appends(out, L"(if ");
        py_emit_cond(em, last->a, out);
        py_sb_appends(out, L" { ");
        py_emit_body_A(em, &last->vec, out);
        py_sb_appends(out, L" } { ");
        if (last->vec2.n > 0) py_emit_body_A(em, &last->vec2, out);
        else py_sb_appends(out, L"#null");
        py_sb_appends(out, L" })");
    } else {
        py_emit_stmt_effect(em, last, out);
        py_sb_appends(out, L"\n#null");
    }
}

/* ---------- lambda / def ---------- */

static void py_emit_lambda(py_em_t *em, py_node_t *fn, py_sb_t *out) {
    py_scope_t *sc = fn->scope;
    if (!sc) py_fail(fn->line, fn->col, L"内部错误：lambda 缺少作用域");
    int mode = py_tail_ok(fn->type == PY_N_DEF ? &fn->vec2 : (py_nodelist_t *)&fn->vec2)
                   ? 0 : 1;
    if (fn->type == PY_N_LAMBDA) mode = 0;

    py_em_t sub = *em;
    sub.scope = sc;
    sub.mode = mode;
    sub.in_function = 1;
    sub.loop_depth = 0;
    sub.ret_var = NULL;
    sub.retp_var = NULL;
    if (mode == 1) {
        sub.ret_var = py_em_new_name(&sub, L"ret");
        sub.retp_var = py_em_new_name(&sub, L"retp");
    }

    py_sb_t body;
    py_sb_init(&body);
    if (mode == 0) {
        if (fn->type == PY_N_LAMBDA) py_emit_value(&sub, fn->a, &body);
        else py_emit_body_A(&sub, &fn->vec2, &body);
    } else {
        py_sb_t seq;
        py_sb_init(&seq);
        py_emit_stmts_effect(&sub, &fn->vec2, &seq);
        py_sb_appends(&body, L"(while #t {\n");
        py_sb_append_sb(&body, &seq);
        py_sb_appends(&body, L"\nbreak })\n");
        py_sb_appends(&body, sub.ret_var);
        py_sb_free(&seq);
    }

    py_sb_appends(out, L"(lambda (");
    for (size_t i = 0; i < fn->vec.n; i++) {
        if (i) py_sb_appendc(out, L' ');
        py_sb_appends(out, py_mangle(em->ctx->a, fn->vec.v[i]->s));
    }
    py_sb_appends(out, L")\n");
    for (size_t i = 0; i < sc->hoist.n; i++)
        py_sb_appendf(out, L"(define %ls #undefined)\n", sc->hoist.v[i]);
    if (mode == 1)
        py_sb_appendf(out, L"(define %ls #null) (define %ls #f)\n",
                      sub.ret_var, sub.retp_var);
    py_sb_append_sb(out, &body);
    py_sb_appends(out, L")");
    py_sb_free(&body);
}

/* ---------- 模块 ---------- */

#define PY_MAX_TOPLEVEL 256
static wchar_t py_toplevel_storage[PY_MAX_TOPLEVEL][128];
static const wchar_t *py_toplevel_ptrs[PY_MAX_TOPLEVEL];
static size_t py_toplevel_count = 0;

#define PY_MAX_IMPORTS 64
static wchar_t py_import_storage[PY_MAX_IMPORTS][128];
static const wchar_t *py_import_ptrs[PY_MAX_IMPORTS];
static size_t py_import_count = 0;

static int py_in_prior(py_ctx_t *ctx, const wchar_t *mangled) {
    for (size_t i = 0; i < ctx->prior_toplevel.n; i++) {
        if (!wcscmp(py_mangle(ctx->a, ctx->prior_toplevel.v[i]), mangled)) return 1;
    }
    return 0;
}

static void py_emit_module(py_ctx_t *ctx, py_sb_t *out) {
    py_em_t em;
    memset(&em, 0, sizeof(em));
    em.ctx = ctx;
    em.scope = ctx->module_scope;
    em.mode = 0;
    em.in_function = 0;

    py_sb_t body;
    py_sb_init(&body);
    py_emit_stmts_effect(&em, &ctx->module->vec, &body);

    for (size_t i = 0; i < ctx->imports.n; i++) {
        py_sb_appendf(out, L"(import %%p_m_%ls ", ctx->imports.v[i].alias);
        py_sb_t path;
        py_sb_init(&path);
        py_sb_appends(&path, ctx->imports.v[i].path);
        py_sb_appends(&path, L".scm");
        py_emit_string_literal(path.buf, out);
        py_sb_free(&path);
        py_sb_appends(out, L")\n");
    }
    for (size_t i = 0; i < ctx->natives.n; i++)
        py_sb_appendf(out, L"(native %ls)\n", ctx->natives.v[i]);
    py_sb_append_sb(out, &body);
    py_sb_free(&body);

    /* 把前奏与 define 头部插到最前 */
    py_sb_t head;
    py_sb_init(&head);
    py_emit_prelude(&head);
    for (size_t i = 0; i < ctx->module_scope->hoist.n; i++) {
        const wchar_t *h = ctx->module_scope->hoist.v[i];
        if (py_in_prior(ctx, h)) continue;
        py_sb_appendf(&head, L"(define %ls #undefined)\n", h);
    }
    py_sb_appends(&head, L"(set! __name__ ");
    py_emit_string_literal(ctx->module_name, &head);
    py_sb_appends(&head, L")\n");
    py_sb_t tmp;
    py_sb_init(&tmp);
    py_sb_append_sb(&tmp, &head);
    py_sb_append_sb(&tmp, out);
    py_sb_free(&head);
    py_sb_free(out);
    *out = tmp;

    /* 记录本次顶层定义名（供 REPL 累积） */
    py_toplevel_count = 0;
    for (size_t i = 0; i < ctx->module_scope->locals.n && py_toplevel_count < PY_MAX_TOPLEVEL; i++) {
        const wchar_t *n = ctx->module_scope->locals.v[i];
        if (!wcscmp(n, L"__name__")) continue;
        wcsncpy(py_toplevel_storage[py_toplevel_count], n, 127);
        py_toplevel_storage[py_toplevel_count][127] = L'\0';
        py_toplevel_ptrs[py_toplevel_count] = py_toplevel_storage[py_toplevel_count];
        py_toplevel_count++;
    }
}

size_t am_py_last_toplevel(const wchar_t *const **names) {
    if (names) *names = py_toplevel_ptrs;
    return py_toplevel_count;
}

size_t am_py_last_imports(const wchar_t *const **modules) {
    if (modules) *modules = py_import_ptrs;
    return py_import_count;
}


/* ============================================================================
 * 附录：Python 子集运行时前奏（内联，唯一事实来源）
 *
 * 这些是普通 Animac Scheme 定义，由 py_emit_prelude() 逐行发射到每个翻译后
 * 模块的最前面。它们补上 Animac 原生没有、而 Python 子集需要的动态语义：
 *   - 类型判定（无 string?/table?，用 atom_to_string 技巧 / 字典包装）
 *   - Python 真值、None 与 #null/#undefined 的桥接
 *   - 动态 len / 下标 / 切片 / 反转、算术（// % ** * 重复）、字符串比较
 *   - str/repr/输出转义、成员测试、range、整数快速幂
 *   - list/str/dict 方法（与 PY_METHODS 表一一对应）
 *
 * 约束（改动时务必保持）：
 *   1) 只用普通 define，不用 syntax-rules（宏不能跨模块，且需可内联）；
 *   2) 累加器一律以 `() 起步（'() 是共享常量，push 会污染它）；
 *   3) 所有名字以 %p_ 前缀（Python 标识符不含 %，不会与用户代码冲突）；
 *   4) 数组里每条 = 一行 Scheme 源码，NULL 结尾。
 * ==========================================================================*/
static const wchar_t *const PY_PRELUDE[] = {
    L"; ===== py2scm runtime prelude（内联在 src/am_py2scm.c，唯一事实来源） =====",
    L"; 约束：只用普通 define（宏不能跨模块且需可内联）；累加器以 `() 起步；名字一律 %p_ 前缀。",
    L"",
    L"(native Math)",
    L"(native String)",
    L"(native Table)",
    L"(native System)",
    L"",
    L";; ===== 1. 类型判定（语言无 string?/table?，用全类型安全的技巧） =====",
    L"(define %p_string? (lambda (v) (equal? v (String.atom_to_string v))))",
    L"(define %p_float?  (lambda (v) (eq? v (/ v 1))))",
    L"",
    L";; 字典 = ('%p_dict <Table>)；包一层以便安全判定/取空表长度",
    L"(define %p_dict? (lambda (v)",
    L"  (if (list? v)",
    L"      (if (== (length v) 2) (eq? (get_item v 0) '%p_dict) #f)",
    L"      #f)))",
    L"(define %p_dict-new (lambda () (cons '%p_dict (cons (Table.make) '()))))",
    L"(define %p_dict-tbl (lambda (d) (get_item d 1)))",
    L"",
    L";; ===== 2. 真值 / 布尔 =====",
    L"(define %p_falsy (lambda (v)",
    L"  (cond ((eq? v #f) #t)",
    L"        ((eq? v #null) #t)",
    L"        ((eq? v #undefined) #t)",
    L"        ((number? v) (== v 0))",
    L"        ((list? v) (if (%p_dict? v) (== (Table.length (%p_dict-tbl v)) 0) (== (length v) 0)))",
    L"        ((%p_string? v) (== (String.length v) 0))",
    L"        (else #f))))",
    L"(define %p_truthy (lambda (v) (not (%p_falsy v))))",
    L"; Python 的 None 同时代表 #null 与 #undefined；变量之间的 == 无法靠字面量判定，",
    L"; 因此对未知类型/None 参与的比较使用 %p_equal（把两者视为相等）。",
    L"(define %p_equal (lambda (a b)",
    L"  (if (equal? a b) #t",
    L"      (if (and (%p_is_none a) (%p_is_none b)) #t #f))))",
    L"; #null 与 #undefined 在 Python 侧都映射为 None（例如 Table.get 缺键）",
    L"(define %p_is_none (lambda (v) (or (eq? v #null) (undefined? v))))",
    L"",
    L"",
    L";; ===== 3. len / 下标 / 切片 =====",
    L"(define %p_len (lambda (v)",
    L"  (cond ((list? v) (if (%p_dict? v) (Table.length (%p_dict-tbl v)) (length v)))",
    L"        ((%p_string? v) (String.length v))",
    L"        (else 0))))",
    L"(define %p_str-index (lambda (s i)",
    L"  (if (< i 0)",
    L"      (if (< (+ (String.length s) i) 0) \"\" (String.charAt s (+ (String.length s) i)))",
    L"      (String.charAt s i))))",
    L"(define %p_getitem (lambda (o k)",
    L"  (cond ((list? o) (if (%p_dict? o)",
    L"                        (Table.get (%p_dict-tbl o) k)",
    L"                        (if (< k 0) (get_item o (+ (length o) k)) (get_item o k))))",
    L"        ((%p_string? o) (%p_str-index o k))",
    L"        (else #undefined))))",
    L"(define %p_setitem! (lambda (o k v)",
    L"  (if (list? o)",
    L"      (if (%p_dict? o)",
    L"          (Table.set (%p_dict-tbl o) k v)",
    L"          (set_item! o (if (< k 0) (+ (length o) k) k) v))",
    L"      #undefined)))",
    L"(define %p_rev_copy (lambda (l)",
    L"  (define out `()) (define i (- (length l) 1))",
    L"  (while (>= i 0) (push out (get_item l i)) (set! i (- i 1)))",
    L"  out))",
    L"(define %p_str_rev (lambda (s)",
    L"  (define out \"\") (define i (- (String.length s) 1))",
    L"  (while (>= i 0)",
    L"    (set! out (String.concat out (String.charAt s i)))",
    L"    (set! i (- i 1)))",
    L"  out))",
    L"(define %p_rev_any (lambda (o)",
    L"  (cond ((list? o) (%p_rev_copy o))",
    L"        ((%p_string? o) (%p_str_rev o))",
    L"        (else (%p_abort \"TypeError: reverse slice\")))))",
    L"(define %p_slice_any (lambda (o a b)",
    L"  (cond ((list? o) (%p_slice o a b))",
    L"        ((%p_string? o)",
    L"         { (define n (String.length o))",
    L"           (if (undefined? a) (set! a 0))",
    L"           (if (undefined? b) (set! b n))",
    L"           (String.slice o a b) })",
    L"        (else (%p_abort \"TypeError: slice on non-sequence\")))))",
    L"(define %p_slice (lambda (l a b)",
    L"  (define n (length l)) (define out `())",
    L"  (if (undefined? a) (set! a 0))",
    L"  (if (undefined? b) (set! b n))",
    L"  (if (< a 0) (set! a (+ n a)))",
    L"  (if (< b 0) (set! b (+ n b)))",
    L"  (if (< a 0) (set! a 0)) (if (> a n) (set! a n))",
    L"  (if (< b 0) (set! b 0)) (if (> b n) (set! b n))",
    L"  (if (< b a) (set! b a))",
    L"  (while (< a b) (push out (get_item l a)) (set! a (+ a 1)))",
    L"  out))",
    L"",
    L";; ===== 4. 算术（Python 语义） =====",
    L"(define %p_floordiv (lambda (a b) (Math.floor (/ a b))))",
    L"(define %p_mod (lambda (a b) (- a (* b (Math.floor (/ a b))))))",
    L"(define %p_add (lambda (a b)",
    L"  (cond ((number? a) (+ a b))",
    L"        ((list? a) (if (%p_dict? a) #undefined (%p_list-concat a b)))",
    L"        ((%p_string? a) (String.concat a b))",
    L"        (else #undefined))))",
    L"(define %p_int (lambda (x)",
    L"  (if (number? x)",
    L"      (if (< x 0) (Math.ceil x) (Math.floor x))",
    L"      (String.parseNumber x))))",
    L"(define %p_float (lambda (x) (if (number? x) (/ x 1) (String.parseNumber x))))",
    L"",
    L";; ===== 5. 字符串比较 / 关系运算 =====",
    L"(define %p_strcmp (lambda (a b)",
    L"  (define ca 0) (define cb 0) (define na (String.length a)) (define nb (String.length b))",
    L"  (define n (if (< na nb) na nb)) (define i 0) (define r 0) (define done #f)",
    L"  (while (and (< i n) (not done))",
    L"    (set! ca (String.charCodeAt i a)) (set! cb (String.charCodeAt i b))",
    L"    (if (< ca cb) { (set! r (- 0 1)) (set! done #t) })",
    L"    (if (> ca cb) { (set! r 1) (set! done #t) })",
    L"    (set! i (+ i 1)))",
    L"  (if done r (if (< na nb) (- 0 1) (if (> na nb) 1 0)))))",
    L"(define %p_lt (lambda (a b) (if (number? a) (< a b) (< (%p_strcmp a b) 0))))",
    L"(define %p_le (lambda (a b) (if (number? a) (<= a b) (<= (%p_strcmp a b) 0))))",
    L"(define %p_gt (lambda (a b) (if (number? a) (> a b) (> (%p_strcmp a b) 0))))",
    L"(define %p_ge (lambda (a b) (if (number? a) (>= a b) (>= (%p_strcmp a b) 0))))",
    L"",
    L";; ===== 6. 输出 / 字符串化 =====",
    L"(define %p_num->str (lambda (n) (String.atom_to_string n)))",
    L"(define %p_repr_str (lambda (s)",
    L"  (define i 0) (define c 0) (define out \"\")",
    L"  (define has_single #f) (define has_double #f) (define q \"'\")",
    L"  (while (< i (String.length s))",
    L"    (set! c (String.charCodeAt i s))",
    L"    (if (== c 39) (set! has_single #t))",
    L"    (if (== c 34) (set! has_double #t))",
    L"    (set! i (+ i 1)))",
    L"  (if (and has_single (not has_double)) (set! q \"\\\"\"))",
    L"  (set! out q)",
    L"  (set! i 0)",
    L"  (while (< i (String.length s))",
    L"    (set! c (String.charCodeAt i s))",
    L"    (cond ((== c 92) (set! out (String.concat out \"\\\\\\\\\")))",
    L"          ((== c 10) (set! out (String.concat out \"\\\\n\")))",
    L"          ((== c 9)  (set! out (String.concat out \"\\\\t\")))",
    L"          ((== c 13) (set! out (String.concat out \"\\\\r\")))",
    L"          ((and (== c 39) (== (String.charCodeAt 0 q) 39))",
    L"           (set! out (String.concat out \"\\\\'\")))",
    L"          ((and (== c 34) (== (String.charCodeAt 0 q) 34))",
    L"           (set! out (String.concat out \"\\\\\\\"\")))",
    L"          (else (set! out (String.concat out (String.charAt s i)))))",
    L"    (set! i (+ i 1)))",
    L"  (String.concat out q)))",
    L"",
    L"(define %p_repr (lambda (v)",
    L"  (cond ((eq? v #t) \"True\")",
    L"        ((eq? v #f) \"False\")",
    L"        ((eq? v #null) \"None\")",
    L"        ((eq? v #undefined) \"None\")",
    L"        ((number? v) (%p_num->str v))",
    L"        ((list? v) (if (%p_dict? v) (%p_dict->str v) (%p_list->str v)))",
    L"        ((%p_string? v) (%p_repr_str v))",
    L"        (else \"#<function>\"))))",
    L"(define %p_str (lambda (v)",
    L"  (cond ((eq? v #t) \"True\")",
    L"        ((eq? v #f) \"False\")",
    L"        ((eq? v #null) \"None\")",
    L"        ((eq? v #undefined) \"None\")",
    L"        ((number? v) (%p_num->str v))",
    L"        ((list? v) (if (%p_dict? v) (%p_dict->str v) (%p_list->str v)))",
    L"        ((%p_string? v) v)",
    L"        (else \"#<function>\"))))",
    L"(define %p_list->str (lambda (l)",
    L"  (define i 0) (define out \"[\") (define n (length l))",
    L"  (while (< i n)",
    L"    (if (> i 0) (set! out (String.concat out \", \")))",
    L"    (set! out (String.concat out (%p_repr (get_item l i))))",
    L"    (set! i (+ i 1)))",
    L"  (String.concat out \"]\")))",
    L"(define %p_dict->str (lambda (d)",
    L"  (define ks (Table.keys (%p_dict-tbl d))) (define i 0) (define out \"{\") (define n (length ks))",
    L"  (while (< i n)",
    L"    (if (> i 0) (set! out (String.concat out \", \")))",
    L"    (set! out (String.concat out (%p_repr (get_item ks i))))",
    L"    (set! out (String.concat out \": \"))",
    L"    (set! out (String.concat out (%p_repr (Table.get (%p_dict-tbl d) (get_item ks i)))))",
    L"    (set! i (+ i 1)))",
    L"  (String.concat out \"}\")))",
    L"(define %p_out (lambda (s)",
    L"  (if (%p_string? s)",
    L"      { (define out \"\") (define i 0) (define c 0)",
    L"        (while (< i (String.length s))",
    L"          (set! c (String.charCodeAt i s))",
    L"          (if (== c 92)",
    L"              (set! out (String.concat out \"\\\\\\\\\"))",
    L"              (set! out (String.concat out (String.charAt s i))))",
    L"          (set! i (+ i 1)))",
    L"        out }",
    L"      s)))",
    L"(define %p_abort (lambda (msg) (display msg) (newline) (System.exit)))",
    L"",
    L";; ===== 7. 成员测试 / 列表运算 =====",
    L"(define %p_list-contains (lambda (l x)",
    L"  (define i 0) (define found #f) (define n (length l))",
    L"  (while (and (< i n) (not found))",
    L"    (if (equal? (get_item l i) x) (set! found #t))",
    L"    (set! i (+ i 1)))",
    L"  found))",
    L"(define %p_str-contains (lambda (hay needle)",
    L"  (define n (String.length needle)) (define h (String.length hay))",
    L"  (define i 0) (define found #f)",
    L"  (while (and (<= (+ i n) h) (not found))",
    L"    (if (String.equals (String.slice hay i (+ i n)) needle) (set! found #t))",
    L"    (set! i (+ i 1)))",
    L"  found))",
    L"(define %p_in (lambda (x c)",
    L"  (cond ((list? c) (if (%p_dict? c) (Table.contains (%p_dict-tbl c) x) (%p_list-contains c x)))",
    L"        ((%p_string? c) (%p_str-contains c x))",
    L"        (else #f))))",
    L"(define %p_list-concat (lambda (a b)",
    L"  (define i 0) (define out `()) (define n (length a)) (define m (length b))",
    L"  (while (< i n) (push out (get_item a i)) (set! i (+ i 1)))",
    L"  (set! i 0)",
    L"  (while (< i m) (push out (get_item b i)) (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_range (lambda (a b s)",
    L"  (define out `()) (define i a)",
    L"  (if (> s 0)",
    L"      (while (< i b) (push out i) (set! i (+ i s)))",
    L"      (while (> i b) (push out i) (set! i (+ i s))))",
    L"  out))",
    L"(define %p_to_list (lambda (v)",
    L"  (define out `()) (define i 0)",
    L"  (cond ((%p_dict? v) (Table.keys (%p_dict-tbl v)))",
    L"        ((list? v) v)",
    L"        ((%p_string? v) { (while (< i (String.length v)) (push out (String.charAt v i)) (set! i (+ i 1)))",
    L"                          out })",
    L"        (else out))))",
    L"",
    L";; ===== 8. 常用内建函数 =====",
    L"(define %p_ipow (lambda (a b)",
    L"  (define r 1) (define base a) (define e b)",
    L"  (while (> e 0)",
    L"    (if (== (%p_mod e 2) 1) (set! r (* r base)))",
    L"    (set! base (* base base))",
    L"    (set! e (%p_floordiv e 2)))",
    L"  r))",
    L"(define %p_pow_any (lambda (a b)",
    L"  (if (and (number? a) (number? b) (>= b 0)",
    L"           (not (%p_float? a)) (not (%p_float? b)))",
    L"      (%p_ipow a b)",
    L"      (pow a b))))",
    L"(define %p_mul (lambda (a b)",
    L"  (cond ((number? a) (* a b))",
    L"        ((%p_string? a) (%p_str_repeat a b))",
    L"        ((list? a) (%p_list_repeat a b))",
    L"        ((number? b) (%p_mul b a))",
    L"        (else (%p_abort \"TypeError: unsupported *\")))))",
    L"(define %p_str_repeat (lambda (s n)",
    L"  (define out \"\") (define i 0)",
    L"  (while (< i n) (set! out (String.concat out s)) (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_list_repeat (lambda (l n)",
    L"  (define out `()) (define i 0) (define j 0) (define m (length l))",
    L"  (while (< i n)",
    L"    (set! j 0)",
    L"    (while (< j m) (push out (get_item l j)) (set! j (+ j 1)))",
    L"    (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_min_list (lambda (l)",
    L"  (define i 1) (define m (get_item l 0)) (define v #undefined) (define n (length l))",
    L"  (while (< i n)",
    L"    (set! v (get_item l i))",
    L"    (if (< v m) (set! m v))",
    L"    (set! i (+ i 1)))",
    L"  m))",
    L"(define %p_max_list (lambda (l)",
    L"  (define i 1) (define m (get_item l 0)) (define v #undefined) (define n (length l))",
    L"  (while (< i n)",
    L"    (set! v (get_item l i))",
    L"    (if (> v m) (set! m v))",
    L"    (set! i (+ i 1)))",
    L"  m))",
    L"(define %p_min (lambda (a b) (if (< a b) a b)))",
    L"(define %p_max (lambda (a b) (if (> a b) a b)))",
    L"(define %p_sum (lambda (l)",
    L"  (define i 0) (define s 0) (define n (length l))",
    L"  (while (< i n) (set! s (+ s (get_item l i))) (set! i (+ i 1)))",
    L"  s))",
    L"(define %p_any (lambda (l)",
    L"  (define i 0) (define r #f) (define n (length l))",
    L"  (while (and (< i n) (not r)) (if (%p_truthy (get_item l i)) (set! r #t)) (set! i (+ i 1)))",
    L"  r))",
    L"(define %p_all (lambda (l)",
    L"  (define i 0) (define r #t) (define n (length l))",
    L"  (while (and (< i n) r) (if (%p_falsy (get_item l i)) (set! r #f)) (set! i (+ i 1)))",
    L"  r))",
    L"",
    L";; ===== 9. 方法（示例集） =====",
    L"(define %p_m_str_count (lambda (s sub)",
    L"  (define n (String.length sub)) (define h (String.length s))",
    L"  (define i 0) (define c 0)",
    L"  (if (== n 0) (set! c (+ h 1))",
    L"      (while (<= (+ i n) h)",
    L"        (if (String.equals (String.slice s i (+ i n)) sub)",
    L"            { (set! c (+ c 1)) (set! i (+ i n)) }",
    L"            (set! i (+ i 1)))))",
    L"  c))",
    L"(define %p_m_isdigit (lambda (s)",
    L"  (define i 0) (define ok (> (String.length s) 0)) (define c 0)",
    L"  (while (< i (String.length s))",
    L"    (set! c (String.charCodeAt i s))",
    L"    (if (or (< c 48) (> c 57)) (set! ok #f))",
    L"    (set! i (+ i 1)))",
    L"  ok))",
    L"(define %p_m_isalpha (lambda (s)",
    L"  (define i 0) (define ok (> (String.length s) 0)) (define c 0)",
    L"  (while (< i (String.length s))",
    L"    (set! c (String.charCodeAt i s))",
    L"    (if (and (or (< c 65) (> c 122)) (or (< c 97) (> c 90))) (set! ok #f))",
    L"    (set! i (+ i 1)))",
    L"  ok))",
    L"(define %p_m_isspace (lambda (s)",
    L"  (define i 0) (define ok (> (String.length s) 0))",
    L"  (while (< i (String.length s))",
    L"    (if (%p_ws? (String.charCodeAt i s)) #undefined (set! ok #f))",
    L"    (set! i (+ i 1)))",
    L"  ok))",
    L"(define %p_m_reverse (lambda (l)",
    L"  (define i 0) (define j (- (length l) 1)) (define t #undefined)",
    L"  (while (< i j)",
    L"    (set! t (get_item l i))",
    L"    (set_item! l i (get_item l j))",
    L"    (set_item! l j t)",
    L"    (set! i (+ i 1)) (set! j (- j 1)))",
    L"  #null))",
    L"(define %p_m_sort (lambda (l)",
    L"  (define n (length l)) (define i 1) (define j 0) (define key #undefined)",
    L"  (while (< i n)",
    L"    (set! key (get_item l i))",
    L"    (set! j (- i 1))",
    L"    (while (and (>= j 0) (%p_lt key (get_item l j)))",
    L"      (set_item! l (+ j 1) (get_item l j))",
    L"      (set! j (- j 1)))",
    L"    (set_item! l (+ j 1) key)",
    L"    (set! i (+ i 1)))",
    L"  #null))",
    L"(define %p_m_insert (lambda (l i v)",
    L"  (define n (length l)) (define j 0)",
    L"  (if (< i 0) (set! i (+ n i)))",
    L"  (if (< i 0) (set! i 0))",
    L"  (if (> i n) (set! i n))",
    L"  (push l #undefined)",
    L"  (set! j (- (length l) 1))",
    L"  (while (> j i)",
    L"    (set_item! l j (get_item l (- j 1)))",
    L"    (set! j (- j 1)))",
    L"  (set_item! l i v)",
    L"  #null))",
    L"(define %p_m_index (lambda (l x)",
    L"  (define i 0) (define n (length l)) (define r (- 0 1)) (define done #f)",
    L"  (while (and (< i n) (not done))",
    L"    (if (equal? (get_item l i) x) { (set! r i) (set! done #t) })",
    L"    (set! i (+ i 1)))",
    L"  r))",
    L"(define %p_m_count (lambda (l x)",
    L"  (define i 0) (define n (length l)) (define c 0)",
    L"  (while (< i n)",
    L"    (if (equal? (get_item l i) x) (set! c (+ c 1)))",
    L"    (set! i (+ i 1)))",
    L"  c))",
    L"(define %p_m_split_ws (lambda (s)",
    L"  (define out `()) (define n (String.length s))",
    L"  (define i 0) (define start 0) (define inw #f)",
    L"  (while (< i n)",
    L"    (if (%p_ws? (String.charCodeAt i s))",
    L"        { (if inw (push out (String.slice s start i))) (set! inw #f) (set! i (+ i 1)) }",
    L"        { (if inw #undefined (set! start i)) (set! inw #t) (set! i (+ i 1)) }))",
    L"  (if inw (push out (String.slice s start n)))",
    L"  out))",
    L"(define %p_m_append (lambda (l v) (push l v)))",
    L"(define %p_m_extend (lambda (l m)",
    L"  (define i 0) (define n (length m))",
    L"  (while (< i n) (push l (get_item m i)) (set! i (+ i 1)))",
    L"  #null))",
    L"(define %p_m_pop (lambda (l) (pop l)))",
    L"(define %p_m_join (lambda (sep l)",
    L"  (define i 0) (define out \"\") (define n (length l))",
    L"  (while (< i n)",
    L"    (if (> i 0) (set! out (String.concat out sep)))",
    L"    (set! out (String.concat out (get_item l i)))",
    L"    (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_m_split (lambda (s sep)",
    L"  (define out `()) (define n 0) (define m 0) (define i 0) (define start 0)",
    L"  (set! n (String.length s)) (set! m (String.length sep))",
    L"  (if (== m 0) (%p_abort \"ValueError: empty separator\"))",
    L"  (while (<= (+ i m) n)",
    L"    (if (String.equals (String.slice s i (+ i m)) sep)",
    L"        { (push out (String.slice s start i)) (set! start (+ i m)) (set! i (+ i m)) }",
    L"        (set! i (+ i 1))))",
    L"  (push out (String.slice s start n))",
    L"  out))",
    L"(define %p_m_keys (lambda (d) (Table.keys (%p_dict-tbl d))))",
    L"(define %p_m_get (lambda (d k defv) (if (Table.contains (%p_dict-tbl d) k) (Table.get (%p_dict-tbl d) k) defv)))",
    L"",
    L";; ===== 10. 方法扩展 =====",
    L"(define %p_ws? (lambda (c) (or (== c 32) (== c 9) (== c 10) (== c 13))))",
    L"(define %p_m_lstrip (lambda (s)",
    L"  (define i 0) (define n (String.length s))",
    L"  (while (and (< i n) (%p_ws? (String.charCodeAt i s))) (set! i (+ i 1)))",
    L"  (String.slice s i n)))",
    L"(define %p_m_rstrip (lambda (s)",
    L"  (define n (String.length s))",
    L"  (while (and (> n 0) (%p_ws? (String.charCodeAt (- n 1) s))) (set! n (- n 1)))",
    L"  (String.slice s 0 n)))",
    L"(define %p_m_strip (lambda (s) (%p_m_rstrip (%p_m_lstrip s))))",
    L"(define %p_m_upper (lambda (s)",
    L"  (define i 0) (define out \"\") (define c 0)",
    L"  (while (< i (String.length s))",
    L"    (set! c (String.charCodeAt i s))",
    L"    (if (and (>= c 97) (<= c 122)) (set! c (- c 32)))",
    L"    (set! out (String.concat out (String.fromCharCode c)))",
    L"    (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_m_lower (lambda (s)",
    L"  (define i 0) (define out \"\") (define c 0)",
    L"  (while (< i (String.length s))",
    L"    (set! c (String.charCodeAt i s))",
    L"    (if (and (>= c 65) (<= c 90)) (set! c (+ c 32)))",
    L"    (set! out (String.concat out (String.fromCharCode c)))",
    L"    (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_m_startswith (lambda (s p)",
    L"  (if (> (String.length p) (String.length s)) #f",
    L"      (String.equals (String.slice s 0 (String.length p)) p))))",
    L"(define %p_m_endswith (lambda (s p)",
    L"  (if (> (String.length p) (String.length s)) #f",
    L"      (String.equals (String.slice s (- (String.length s) (String.length p)) (String.length s)) p))))",
    L"(define %p_m_find (lambda (s p)",
    L"  (define n (String.length p)) (define h (String.length s))",
    L"  (define i 0) (define r (- 0 1)) (define done #f)",
    L"  (while (and (<= (+ i n) h) (not done))",
    L"    (if (String.equals (String.slice s i (+ i n)) p) { (set! r i) (set! done #t) })",
    L"    (set! i (+ i 1)))",
    L"  r))",
    L"(define %p_m_replace (lambda (s a b)",
    L"  (define n (String.length a))",
    L"  (define i 0) (define out \"\")",
    L"  (if (== n 0) (%p_abort \"ValueError: empty pattern in replace\"))",
    L"  (while (< i (String.length s))",
    L"    (if (and (<= (+ i n) (String.length s)) (String.equals (String.slice s i (+ i n)) a))",
    L"        { (set! out (String.concat out b)) (set! i (+ i n)) }",
    L"        { (set! out (String.concat out (String.charAt s i))) (set! i (+ i 1)) }))",
    L"  out))",
    L"(define %p_m_values (lambda (d)",
    L"  (define ks (Table.keys (%p_dict-tbl d))) (define out `()) (define i 0)",
    L"  (while (< i (length ks))",
    L"    (push out (Table.get (%p_dict-tbl d) (get_item ks i)))",
    L"    (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_m_items (lambda (d)",
    L"  (define ks (Table.keys (%p_dict-tbl d))) (define out `()) (define i 0) (define k #undefined)",
    L"  (while (< i (length ks))",
    L"    (set! k (get_item ks i))",
    L"    (push out (cons k (cons (Table.get (%p_dict-tbl d) k) `())))",
    L"    (set! i (+ i 1)))",
    L"  out))",
    L"(define %p_m_dpop (lambda (d k defv)",
    L"  (define v (if (Table.contains (%p_dict-tbl d) k)",
    L"                (Table.get (%p_dict-tbl d) k)",
    L"                defv))",
    L"  (Table.set (%p_dict-tbl d) k #undefined)",
    L"  v))",
    L"(define %p_assert_fail (lambda (msg)",
    L"  (display \"AssertionError\")",
    L"  (if (null? msg) #undefined { (display \": \") (display (%p_str msg)) })",
    L"  (newline)",
    L"  (System.exit)))",
    NULL
};

/* 把内联前奏逐行写入 sb（每行补 \n）。 */
static void py_emit_prelude(py_sb_t *sb) {
    for (size_t i = 0; PY_PRELUDE[i]; i++) {
        py_sb_appends(sb, PY_PRELUDE[i]);
        py_sb_appendc(sb, L'\n');
    }
}

/* 公开：把内联前奏按 UTF-8 打印到 stdout（宿主自检 / 调试用）。 */
void am_py_print_prelude(void) {
    for (size_t i = 0; PY_PRELUDE[i]; i++) {
        (void)py_write_utf8_stream(stdout, PY_PRELUDE[i]);
        fputc('\n', stdout);
    }
    fflush(stdout);
}

/* ============================================================================
 * 7. 公开入口
 * ==========================================================================*/

wchar_t *am_py_to_scheme_ex(const wchar_t *py_source, const am_py_options_t *opt) {
    if (!py_source) return NULL;
    py_last_error[0] = L'\0';
    py_toplevel_count = 0;
    py_import_count = 0;

    py_arena_t arena;
    py_arena_init(&arena);
    py_sb_t out;
    py_sb_init(&out);
    py_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.a = &arena;
    ctx.module_name = (opt && opt->module_name) ? opt->module_name : L"__main__";
    ctx.check_keys = opt ? opt->check_keys : 0;
    if (opt && opt->prior_toplevel) {
        for (size_t i = 0; i < opt->prior_toplevel_count; i++)
            py_strlist_add(&arena, &ctx.prior_toplevel, opt->prior_toplevel[i]);
    }

    if (setjmp(py_err_jmp)) {
        py_sb_free(&out);
        py_arena_destroy(&arena);
        return NULL;
    }

    py_tokvec_t toks;
    py_lex(&arena, py_source, &toks);
    py_parser_t p;
    memset(&p, 0, sizeof(p));
    p.a = &arena;
    p.toks = toks.v;
    p.n = toks.n;
    p.pos = 0;
    ctx.module = py_parse_module(&p);

    ctx.module_scope = (py_scope_t *)py_arena_alloc(&arena, sizeof(py_scope_t));
    memset(ctx.module_scope, 0, sizeof(py_scope_t));
    ctx.module_scope->is_module = 1;
    /* __name__ 是翻译器注入的模块级绑定，先登记以便名字解析与提升 */
    py_strlist_add(&arena, &ctx.module_scope->assigned, L"__name__");
    py_scope_note_binding(&ctx, ctx.module_scope, L"__name__", 0);

    py_scope_collect(&ctx, ctx.module_scope, &ctx.module->vec);
    py_scope_finish(&ctx, ctx.module_scope);
    for (size_t i = 0; i < ctx.funcs.n; i++) {
        if (ctx.funcs.v[i]->scope) py_scope_finish(&ctx, ctx.funcs.v[i]->scope);
    }
    py_infer_all(&ctx);
    py_emit_module(&ctx, &out);

    /* 记录本次翻译用到的模块名（宿主据此自动翻译同级 .py 依赖） */
    py_import_count = 0;
    for (size_t i = 0; i < ctx.imports.n && py_import_count < PY_MAX_IMPORTS; i++) {
        const wchar_t *m = ctx.imports.v[i].path;
        wcsncpy(py_import_storage[py_import_count], m, 127);
        py_import_storage[py_import_count][127] = L'\0';
        py_import_ptrs[py_import_count] = py_import_storage[py_import_count];
        py_import_count++;
    }

    py_arena_destroy(&arena);
    return out.buf;
}

int am_py_write_utf8_file(const wchar_t *path, const wchar_t *text) {
    if (!path || !text) return -1;
    size_t plen = wcslen(path);
    char *upath = (char *)malloc((plen * 4 + 1) * sizeof(char));
    if (!upath) return -1;
    size_t n = 0;
    for (const wchar_t *p = path; *p; p++) {
        uint32_t cp = (uint32_t)*p;
        if (cp <= 0x7F) upath[n++] = (char)cp;
        else if (cp <= 0x7FF) {
            upath[n++] = (char)(0xC0 | (cp >> 6));
            upath[n++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp <= 0xFFFF) {
            upath[n++] = (char)(0xE0 | (cp >> 12));
            upath[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            upath[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            upath[n++] = (char)(0xF0 | (cp >> 18));
            upath[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            upath[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            upath[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    upath[n] = '\0';
    FILE *f = fopen(upath, "wb");
    free(upath);
    if (!f) return -1;
    int rc = py_write_utf8_stream(f, text);
    fclose(f);
    return rc;
}

wchar_t *am_py_to_scheme(const wchar_t *py_source) {
    return am_py_to_scheme_ex(py_source, NULL);
}
