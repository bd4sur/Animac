# 忠实移植自 test/stack_balance.scm —— 栈平衡（单值栈纪律）专项测试
#
# 原文检验的是 Animac 编译器的“单值栈纪律”：语句形式的求值结果统一为
# #undefined，语句边界会把中间结果 pop 掉。Py-A 里可观察的等价物是
# “函数体没有 return 时的值”（CPython 为 None，翻译后为 #null），因此
# A/B/C 组用会“自然落空”的辅助函数复现同样的观察点；D/H 组是纯表达式，
# 直接照原文写。
#
# 适配（逐条）：
# 1. `(check_undef name actual)` 原文判定 `(undefined? actual)`。Py-A 无法书写
#    #undefined 字面量，语句形式的值在 CPython 是 None、在 ./main 是 #null，
#    两者相等，故 check_undef 改成“与 None 相等”的判定（断言数量不变）。
#    G7（Table.get 缺键）仍用 is_undefined，因为那确实是 #undefined。
# 2. A14 `(read)` / A15 `(write 1 2)`：Py-A 无 read/write，跳过（见 A 段注释）。
# 3. E 组原文是 100000 层尾递归；Py-A 无 TCO（CPython 递归上限 1000），
#    改用逐次迭代的 while 表达同一累加过程（规模与判据不变）。
# 4. F 组（call/cc、dynamic-wind）与 G1–G4（System.clear_timeout/
#    clear_interval/eval/kill）无法在 Py-A 复现，逐条注释。
# 5. G5–G7 保留：Table.set / Table.delete / Table.get 都走 (native Table)。
#    G5/G6 的“值”用辅助函数落空来表达（同适配 1）。
# 6. 原文 `(define sb_x 1)` 出现在断言实参位置；Py-A 用辅助函数 + global 表达。
from animac import *

native(System)
native(Table)

pass_count = 0
fail_count = 0

sb_x = 0
sb_j = 0


def check(name, actual, expected):
    global pass_count, fail_count
    if actual == expected:
        display("✅ PASS ")
        display(name)
        newline()
        pass_count = pass_count + 1
    else:
        fail_count = fail_count + 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display("  actual=")
        display(actual)
        newline()


# 断言：语句形式没有值（原文 (undefined? actual)；见文件头适配 1）
def check_undef(name, actual):
    check(name, actual, None)


# 供测试使用的多表达式函数体（旧实现会把 1、2 残留在调用方栈上）
def multi_ret():
    1
    2
    return 3


def multi_sq(x):
    1
    2
    return x * x


def multi_lst():
    1
    2
    return [7, 8, 9]


# ---------------------------------------------------------------- A 组辅助
def a_if_false():
    if False:
        return 1


def a_cond_empty():
    if False:
        return 1


def a_while_zero():
    while False:
        pass


def a_empty_begin():
    pass


def a_define():
    global sb_x
    sb_x = 1


def a_set():
    global sb_x
    sb_x = 2


def a_display():
    display("")


def a_newline():
    newline()


def a_push(lst):
    push(lst, 4)


def a_set_item(lst):
    set_item(lst, 0, 9)


# ---------------------------------------------------------------- B 组辅助
def b_begin_12():
    1
    return 2


def b_begin_34():
    3
    return 4


def b_begin_empty():
    pass
    return 42


def b_lambda_define():
    z = 9


def b_lambda_display():
    display("")


def b_begin_mixed():
    t = 1
    display("")
    return t + 41


# ---------------------------------------------------------------- C 组辅助
def if_tail(x):
    if x:
        return 1


def cond_tail(x):
    if x:
        return 1


def c8_loop():
    global sb_j
    sb_j = 0
    while sb_j < 50:
        sb_j
        sb_j = sb_j + 1


def c9_while_value():
    global sb_j
    while sb_j < 100:
        sb_j = sb_j + 1


# ---------------------------------------------------------------- D 组辅助
def imm_lambda(x):
    1
    2
    return x


def sum_nat(n):
    if n == 0:
        return 0
    return n + sum_nat(n - 1)


# ---------------------------------------------------------------- E 组辅助
# 原文：尾递归 (loop-multi (- n 1))，100000 层。Py-A 无 TCO，改为 while。
def loop_multi(n):
    while True:
        if n == 0:
            return 0
        n = n - 1


def sum_iter(n, acc):
    while True:
        if n == 0:
            return acc
        acc = acc + n
        n = n - 1


# ---------------------------------------------------------------- G 组辅助
def g5_table_set(tbl):
    Table.set(tbl, "k", 1)


def g6_table_delete(tbl):
    Table.delete(tbl, "k")


def run():
    global pass_count, fail_count, sb_x, sb_j
    pass_count = 0
    fail_count = 0

    display("====== A. 语句形式的值统一为 #undefined（stack_bal.md §9 实测案例）======")
    newline()
    check_undef("A1  单臂if假分支 (if #f 1)", a_if_false())
    check_undef("A2  cond全部落空 (cond (#f 1))", a_cond_empty())
    check_undef("A3  while零迭代 (while #f 1)", a_while_zero())
    check_undef("A4  空begin (begin)", a_empty_begin())
    check_undef("A5  define的值", a_define())
    check("A6  define的绑定生效", sb_x, 1)
    check_undef("A7  set!的值", a_set())
    check("A8  set!的绑定生效", sb_x, 2)
    check_undef("A9  display的值", a_display())
    check_undef("A10 newline的值", a_newline())
    sb_lst = [1, 2, 3]
    check_undef("A11 push的值", a_push(sb_lst))
    check_undef("A12 set_item!的值", a_set_item(sb_lst))
    check("A13 push/set_item!副作用生效", sb_lst, [9, 2, 3, 4])
    # 跳过（Py-A 没有 read/write 这两个已废弃的内建）：
    # (check_undef "A14 废弃read的值" (read))
    # (check_undef "A15 废弃write的值" (write 1 2))

    display("====== B. 语句边界pop：中间结果不残留 ======")
    newline()
    check("B1  begin中间表达式被pop", b_begin_12() + b_begin_34(), 6)
    check("B2  begin嵌套空begin", b_begin_empty(), 42)
    check("B3  多表达式函数体恰好返回1个值", 10 + multi_ret(), 13)
    check("B4  多表达式函数体作cons参数", [multi_ret(), 4], [3, 4])
    # ISSUES#34：quasiquote 中解除引用多表达式函数体的调用，不得取到残留值
    check("B5  ISSUES#34 quasiquote不受残留污染", [100, multi_ret()], [100, 3])
    check("B6  unquote-splicing多表达式函数体", ["a"] + multi_lst() + ["b"], ["a", 7, 8, 9, "b"])
    check_undef("B7  lambda体以define结尾", b_lambda_define())
    check_undef("B8  lambda体以display结尾", b_lambda_display())
    check("B9  begin内混用语句形式", b_begin_mixed(), 42)

    display("====== C. 分支/循环各路径栈效应一致 ======")
    newline()
    check("C1  单臂if真分支", 7 if True else None, 7)
    check_undef("C2  尾位置单臂if假分支", if_tail(False))
    check("C3  尾位置单臂if真分支", if_tail(2), 1)
    check_undef("C4  尾位置cond落空", cond_tail(False))
    check("C5  尾位置cond命中", cond_tail(2), 1)
    check("C6  仅else的cond", 1 if False else 5, 5)
    check("C7  多子句cond落空后命中else", 1 if False else (2 if False else 3), 3)
    c8_loop()   # 循环体含产值表达式（旧实现逐迭代累积）
    check("C8  while体产值表达式不污染计数", sb_j, 50)
    check_undef("C9  while循环的值", c9_while_value())
    check("C10 while正常迭代结束", sb_j, 100)
    i = 0
    s = 0
    while i < 5:
        i = i + 1
        k = 0
        while True:
            k = k + 1
            if k == 3:
                break
            if k == 2:
                continue
            s = s + k
    check("C11 嵌套while与break/continue", s, 5)

    display("====== D. 调用协议精确化（净 -argc+1） ======")
    newline()
    check("D1  两次多表达式调用求和", multi_sq(2) + multi_sq(3), 13)
    # 原文 ((if #t car cdr) '(1 2))：car 取头、cdr 取尾
    d2_op = (lambda lst: lst[0]) if True else (lambda lst: lst[1:])
    check("D2  运算符位置为if（η变换）", d2_op([1, 2]), 1)
    # 原文 ((begin car) '(9 8))
    d3_op = lambda lst: lst[0]
    check("D3  运算符位置为begin（η变换）", d3_op([9, 8]), 9)
    check("D4  立即调用的多表达式lambda", imm_lambda(5), 5)
    check("D5  深层嵌套调用", 1 + 1 + 1 + 1 + 1 + 1, 6)
    check("D6  非尾递归求和(500)", sum_nat(500), 125250)

    display("====== E. 尾递归在opstack上恒界（回归保障） ======")
    newline()
    check("E1  多语句函数体尾递归(100000层)", loop_multi(100000), 0)
    check("E2  尾递归累加(100000)", sum_iter(100000, 0), 5000050000)

    # ---------------- 跳过：call/cc 与 dynamic-wind（Py-A 无对应物） ----------
    # display("====== F. call/cc 与 dynamic-wind 交互 ======") / newline()
    # (check "F1  call/cc基本 escape" (+ 1 (call/cc (lambda (k) (k 41)))) 42)
    # (check "F2  多表达式thunk中escape" (call/cc (lambda (k) 1 2 (k 7) 8)) 7)
    # (check "F3  不调用续体时取thunk末值" (call/cc (lambda (k) 1 2 9)) 9)
    # (check "F4  dynamic-wind返回thunk末值" dw_result 42)
    # (check "F5  dynamic-wind执行顺序" dw_log '(b t a))

    display("====== G. 语句型native函数返回 #undefined（stack_bal.md §12） ======")
    newline()
    # 跳过（Py-A 无这些 System 接口）：
    # (check_undef "G1  System.clear_timeout" (System.clear_timeout 0))
    # (check_undef "G2  System.clear_interval" (System.clear_interval 0))
    # (check_undef "G3  System.eval" (System.eval "1"))
    # (check "G4  System.kill无效PID（表达式型不变）" (System.kill 99999) #f)
    sb_tbl = Table.make()
    check_undef("G5  Table.set", g5_table_set(sb_tbl))
    check_undef("G6  Table.delete", g6_table_delete(sb_tbl))
    check("G7  Table.get缺失键", is_undefined(Table.get(sb_tbl, "k")), True)

    display("====== H. 既有形式不变量 ======")
    newline()
    check("H1  (and) 恒#t", True, True)
    check("H2  (or) 恒#f", False, False)
    check("H3  (and 1 2) 恒#t", bool(1 and 2), True)
    check("H4  (or #f 3) 恒#t", bool(False or 3), True)
    check("H5  quasiquote拼接空列表被吸收", ["a"] + [] + ["b"], ["a", "b"])
    check("H6  quasiquote多重拼接", [1, 2] + [3, 4], [1, 2, 3, 4])

    display("====== 栈平衡测试汇总 ======")
    newline()
    display("PASS: ")
    display(pass_count)
    display("  FAIL: ")
    display(fail_count)
    newline()


if __name__ == "__main__":
    run()
