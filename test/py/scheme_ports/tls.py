# 忠实移植自 test/tls.scm（The Little Schemer 第四章）
# 原文没有 (native ...) 也没有 (import ...)：全部是一阶递归 + cons/car/cdr，
# 这里逐函数保留（add1/sub1 等辅助函数、lt/le/gt/ge 的递归定义都不改写）。
from animac import *


def add1(n):
    return n + 1


def sub1(n):
    return n - 1


def is_zero(x):
    return 0 == x


def add(a, b):
    if is_zero(b):
        return a
    return add(add1(a), sub1(b))


def add_r(a, b):
    if is_zero(b):
        return a
    return add1(add(a, sub1(b)))


# 元组累积
def addtup(lst):
    if length(lst) == 0:
        return 0
    return add(lst[0], addtup(lst[1:]))


# 乘法
def multiply(a, b):
    if is_zero(b):
        return 0
    return add(a, multiply(a, sub1(b)))


# 向量加法
def vector_pointwise_add(list1, list2):
    if length(list1) == 0 or length(list2) == 0:
        return []
    return [add(list1[0], list2[0])] + vector_pointwise_add(list1[1:], list2[1:])


def lt(a, b):
    if is_zero(b):
        return False
    if is_zero(a):
        return True
    return lt(sub1(a), sub1(b))


def le(a, b):
    if is_zero(a):
        return True
    if is_zero(b):
        return False
    return le(sub1(a), sub1(b))


def gt(a, b):
    if is_zero(a):
        return False
    if is_zero(b):
        return True
    return gt(sub1(a), sub1(b))


def ge(a, b):
    if is_zero(b):
        return True
    if is_zero(a):
        return False
    return ge(sub1(a), sub1(b))


def eqn(a, b):
    if lt(a, b):
        return False
    if gt(a, b):
        return False
    return True


def mypow(a, b):
    if is_zero(b):
        return 1
    return multiply(a, mypow(a, sub1(b)))


def div(a, b):
    if a < b:
        return 0
    return add1(div(a - b, b))


def len(lat):
    if length(lat) == 0:
        return 0
    return add1(len(lat[1:]))


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
tls_pass = 0
tls_fail = 0


def tls_check(ok, name, expected, actual):
    global tls_pass, tls_fail
    if ok:
        tls_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        tls_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def tls_summary():
    display("PASS: ")
    display(tls_pass)
    display("  FAIL: ")
    display(tls_fail)
    newline()


def run():
    global tls_pass, tls_fail
    tls_pass = 0
    tls_fail = 0
    display("简单递归函数测试：来自 The Little Schemer 第四章")
    newline()

    display("期望结果：30 30 550 600 (6 6 6 6 6) 27 5 3 0\n实际结果：")
    t_add = add(10, 20)
    t_add_r = add_r(10, 20)
    t_addtup = addtup([10, 20, 30, 40, 50, 60, 70, 80, 90, 100])
    t_mul = multiply(20, 30)
    t_vpa = vector_pointwise_add([1, 2, 3, 4, 5], [5, 4, 3, 2, 1])
    t_pow = mypow(3, 3)
    t_div = div(21, 4)
    t_len1 = len([1, "a", 3])
    t_len0 = len([])
    display(t_add)
    display(" ")
    display(t_add_r)
    display(" ")
    display(t_addtup)
    display(" ")
    display(t_mul)
    display(" ")
    display(t_vpa)
    display(" ")
    display(t_pow)
    display(" ")
    display(t_div)
    display(" ")
    display(t_len1)
    display(" ")
    display(t_len0)

    newline()
    newline()
    tls_check(t_add == 30, "add", 30, t_add)
    tls_check(t_add_r == 30, "add_r", 30, t_add_r)
    tls_check(t_addtup == 550, "addtup", 550, t_addtup)
    tls_check(t_mul == 600, "multiply", 600, t_mul)
    tls_check(t_vpa == [6, 6, 6, 6, 6], "vector_pointwise_add", [6, 6, 6, 6, 6], t_vpa)
    tls_check(t_pow == 27, "mypow", 27, t_pow)
    tls_check(t_div == 5, "div", 5, t_div)
    tls_check(t_len1 == 3, "len-nonempty", 3, t_len1)
    tls_check(t_len0 == 0, "len-empty", 0, t_len0)
    tls_summary()


if __name__ == "__main__":
    run()
