# 忠实移植自 test/minisql.scm —— 内存表查询引擎
#
# 与原文一致：使用 (native String)/(native Table)/(native Math)；
#   数据库 = Table（表名 → 表），表 = Table（"schema" → 列名列表，"rows" → 行列表），
#   行 = Table（列名 → 值）；insert/select/where/order-by/limit/count/sum/avg 的算法
#   （含头插累积 + sq-reverse 还原、选择排序、近似断言）逐步对应。
#
# 必要适配：
#   1. 原文用 define-syntax/syntax-rules 定义 query-where 宏 DSL，但正文从未使用该宏；
#      Py-A 不支持宏，故省略这段定义（不影响任何断言与输出）。此为本文件唯一删减。
#   2. 原文断言/建表语句在顶层执行；模块机制要求 import 时无输出，故移入 run()，
#      run() 开头重置 PASS/FAIL 并重建 sq_db（可重复调用）。
#   3. 浮点只用于 check-near 的阈值比较（Math.abs 差 < 1e-9），从不直接输出。
#   4. kebab-case → snake_case；'() → []、(cons a b) → [a] + b、#t/#f → True/False。
#   5. 原文 Table 深比较不受支持，断言一律逐键取值核对（与原文一致）。
from animac import *

native(String)
native(Table)
native(Math)

# ----------------------------------------------------------------------------
# 断言框架
# ----------------------------------------------------------------------------

sq_pass = 0
sq_fail = 0


def check(name, actual, expected):
    global sq_pass, sq_fail
    if actual == expected:
        sq_pass += 1
        display("✅ PASS ")
    else:
        sq_fail += 1
        display("❌ FAIL ")
    display(name)
    if actual == expected:
        newline()
    else:
        display("  （期望 ")
        display(expected)
        display(" / 实际 ")
        display(actual)
        display("）")
        newline()


# ----------------------------------------------------------------------------
# 基础工具
# ----------------------------------------------------------------------------

def sq_reverse(lst, acc):
    if len(lst) == 0:
        return acc
    return sq_reverse(lst[1:], [lst[0]] + acc)


# 行构造辅助：(let-row id name dept salary) → 行 Table
def let_row(id_, name, dept, salary):
    row = Table.make()
    Table.set(row, "id", id_)
    Table.set(row, "name", name)
    Table.set(row, "dept", dept)
    Table.set(row, "salary", salary)
    return row


# ----------------------------------------------------------------------------
# 引擎核心
# ----------------------------------------------------------------------------

sq_db = Table.make()


# 建表：sq-create "name" (列名列表)
def sq_create(name, cols):
    t = Table.make()
    Table.set(t, "schema", cols)
    Table.set(t, "rows", [])
    Table.set(sq_db, name, t)


# 插行
def sq_insert(name, row):
    t = Table.get(sq_db, name)
    Table.set(t, "rows", [row] + Table.get(t, "rows"))


def sq_get_table(name):
    return Table.get(sq_db, name)


def sq_rows(t):
    return Table.get(t, "rows")


def sq_row_get(row, col):
    return Table.get(row, col)


# 过滤
def sq_filter(rows, pred):
    out = []
    i = 0
    n = length(rows)
    row = None
    while i < n:
        row = get_item(rows, i)
        if pred(row):
            out = [row] + out
        i = i + 1
    return sq_reverse(out, [])


# 投影：新行只含指定列
def sq_select(rows, cols):
    out = []
    i = 0
    n = length(rows)
    while i < n:
        src = get_item(rows, i)
        newrow = Table.make()
        j = 0
        nc = length(cols)
        while j < nc:
            col = get_item(cols, j)
            Table.set(newrow, col, Table.get(src, col))
            j = j + 1
        out = [newrow] + out
        i = i + 1
    return sq_reverse(out, [])


# 排序：按列值升序的选择排序（返回新行列表）
def sq_order(rows, col):
    src = []
    i = 0
    n = length(rows)
    while i < n:
        src = [get_item(rows, i)] + src
        i = i + 1
    src = sq_reverse(src, [])
    out = []
    while length(src) > 0:
        # 找最小
        mi = 0
        mv = sq_row_get(get_item(src, 0), col)
        j = 1
        while j < length(src):
            if sq_row_get(get_item(src, j), col) < mv:
                mi = j
                mv = sq_row_get(get_item(src, j), col)
            j = j + 1
        out = [get_item(src, mi)] + out
        # 删除第 mi 个
        rest = []
        k = 0
        kn = length(src)
        while k < kn:
            if not (k == mi):
                rest = [get_item(src, k)] + rest
            k = k + 1
        src = sq_reverse(rest, [])
    return sq_reverse(out, [])


# 截取前 n 行
def sq_limit(rows, n):
    out = []
    i = 0
    m = length(rows)
    while i < m:
        if i < n:
            out = [get_item(rows, i)] + out
        i = i + 1
    return sq_reverse(out, [])


# 近似断言
sq_eps = pow(10, -9)


def check_near(name, actual, expected):
    global sq_pass, sq_fail
    diff = Math.abs(actual - expected)
    if diff < sq_eps:
        sq_pass += 1
        display("✅ PASS ")
    else:
        sq_fail += 1
        display("❌ FAIL ")
    display(name)
    if diff < sq_eps:
        newline()
    else:
        display("  （期望 ")
        display(expected)
        display(" / 实际 ")
        display(actual)
        display("）")
        newline()


# 聚合
def sq_count(rows):
    return length(rows)


def sq_sum(rows, col):
    s = 0
    i = 0
    n = length(rows)
    while i < n:
        s = s + sq_row_get(get_item(rows, i), col)
        i = i + 1
    return s


def sq_avg(rows, col):
    return sq_sum(rows, col) / sq_count(rows)


# ----------------------------------------------------------------------------
# 卫生宏 DSL：原文用 define-syntax 定义 (query 表 (where 谓词)) → sq-filter。
# Py-A 不支持宏（syntax-rules），且正文从未使用该宏，故此处省略（见文件头适配 1）。
# ----------------------------------------------------------------------------

def run():
    global sq_pass, sq_fail, sq_db
    sq_pass = 0
    sq_fail = 0
    sq_db = Table.make()

    # ------------------------------------------------------------------------
    # A. 建表与插行
    # ------------------------------------------------------------------------

    display("====== A. 建表与插行 ======")
    newline()

    sq_create("employees", ["id", "name", "dept", "salary"])
    sq_insert("employees", let_row(1, "Alice", "eng", 9000))
    sq_insert("employees", let_row(2, "Bob", "eng", 7500))
    sq_insert("employees", let_row(3, "Cindy", "sales", 6200))
    sq_insert("employees", let_row(4, "Dave", "sales", 5800))
    sq_insert("employees", let_row(5, "Eve", "hr", 7000))
    sq_insert("employees", let_row(6, "Frank", "eng", 8800))

    sq_emp = sq_get_table("employees")
    check("A1 行数", sq_count(sq_rows(sq_emp)), 6)
    check("A2 列数", length(Table.get(sq_emp, "schema")), 4)

    # ------------------------------------------------------------------------
    # B. 过滤与投影
    # ------------------------------------------------------------------------

    display("====== B. 过滤与投影 ======")
    newline()

    display("[cp-b1]")
    newline()
    sq_eng = sq_filter(sq_rows(sq_emp), lambda r: String.equals(sq_row_get(r, "dept"), "eng"))
    check("B1 部门过滤行数", sq_count(sq_eng), 3)
    display("[cp-b2]\n")
    display("[cp-b2a]")
    newline()

    def sq_high_pred(r):
        s = sq_row_get(r, "salary")
        display("[sal]")
        display(s)
        newline()
        return s > 7000

    sq_high = sq_filter(sq_rows(sq_emp), sq_high_pred)
    display("[cp-b2b]\n")
    check("B2 高薪过滤行数", sq_count(sq_high), 3)
    sq_proj = sq_select(sq_rows(sq_emp), ["name"])
    check("B3 投影行数", sq_count(sq_proj), 6)
    display("[cp-p2]")
    display(sq_row_get(get_item(sq_proj, 2), "name"))
    newline()
    display("[cp-p2-name]")
    display(sq_row_get(get_item(sq_proj, 2), "name"))
    newline()
    check("B4 投影取值（头插序第3行为Dave）", sq_row_get(get_item(sq_proj, 2), "name"), "Dave")

    # ------------------------------------------------------------------------
    # C. 排序与截取
    # ------------------------------------------------------------------------

    display("====== C. 排序与截取 ======")
    newline()

    sq_sorted = sq_order(sq_rows(sq_emp), "salary")
    check("C1 排序首行", sq_row_get(get_item(sq_sorted, 0), "name"), "Dave")
    check("C2 排序末行", sq_row_get(get_item(sq_sorted, 5), "name"), "Alice")
    sq_top2 = sq_limit(sq_sorted, 2)
    check("C3 limit行数", sq_count(sq_top2), 2)
    check("C4 limit第2行", sq_row_get(get_item(sq_top2, 1), "name"), "Cindy")

    # ------------------------------------------------------------------------
    # D. 聚合
    # ------------------------------------------------------------------------

    display("====== D. 聚合 ======")
    newline()

    check("D1 count", sq_count(sq_rows(sq_emp)), 6)
    check("D2 sum", sq_sum(sq_rows(sq_emp), "salary"), 44300)
    check_near("D3 avg", sq_avg(sq_rows(sq_emp), "salary"), 7383.333333333333)
    sq_engsum = sq_sum(sq_filter(sq_rows(sq_emp),
                                 lambda r: String.equals(sq_row_get(r, "dept"), "eng")),
                       "salary")
    check("D4 eng 薪资总和", sq_engsum, 25300)

    # ------------------------------------------------------------------------
    # 汇总
    # ------------------------------------------------------------------------

    display("====== 汇总 ======")
    newline()
    display("PASS: ")
    display(sq_pass)
    display("  FAIL: ")
    display(sq_fail)
    newline()


if __name__ == "__main__":
    run()
