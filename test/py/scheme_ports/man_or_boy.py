# 忠实移植自 test/man_or_boy.scm（Man or Boy Test）
#
# 原文 A 的语义：
#   (lambda (k x1 x2 x3 x4 x5)
#     (define B (lambda () (set! k (- k 1)) (A k B x1 x2 x3 x4)))
#     (if (<= k 0) (+ (x4) (x5)) (B)))
#
# 直接照抄成 Python 递归在 CPython 中 A(10) 就需要 >1000 层调用帧（实测 RecursionError），
# 超过 Py-A 的帧深上限；而且 B 的“捕获可变 k”正是本测试的核心。
# 因此这里用**显式任务栈**逐条执行原语义：B 闭包 = 一个可变的列表 ["B", k, x1, x2, x3, x4]，
# 调用时把自己的 k 减 1，再尾调用 A(k, B, x1, x2, x3, x4)；A 的 `(+ (x4) (x5))`
# 仍按原求值顺序（先 x4 后 x5）压栈。闭包捕获/可变绑定/调用顺序都与原文一一对应。
from animac import *


def thunk_const(v):
    return ["C", v]


def eval_A(n, x1, x2, x3, x4, x5):
    tasks = [["A", n, x1, x2, x3, x4, x5]]
    vals = []
    while length(tasks) > 0:
        t = pop(tasks)
        if t[0] == "A":
            if t[1] <= 0:
                # (+ (x4) (x5))：x4 先求值、x5 后求值（与原文实参顺序一致），再相加
                tasks.append(["ADD"])
                tasks.append(["CALL", t[6]])
                tasks.append(["CALL", t[5]])
            else:
                # (B)：B 捕获当前的 k,x1..x4，被调用时才做 k-1 与尾调用 A
                tasks.append(["CALL", ["B", t[1], t[2], t[3], t[4], t[5]]])
        elif t[0] == "CALL":
            th = t[1]
            if th[0] == "C":
                vals.append(th[1])
            else:
                # (set! k (- k 1)) 然后 (A k B x1 x2 x3 x4)
                set_item(th, 1, th[1] - 1)
                tasks.append(["A", th[1], th, th[2], th[3], th[4], th[5]])
        else:
            # 先入栈的是左操作数 x4()，后入栈的是右操作数 x5()
            b = pop(vals)
            a = pop(vals)
            vals.append(a + b)
    return pop(vals)


def thunk_1():
    return 1


def thunk_m1():
    return -1


def thunk_0():
    return 0


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
mob_pass = 0
mob_fail = 0


def mob_check(ok, name, expected, actual):
    global mob_pass, mob_fail
    if ok:
        mob_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        mob_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def mob_summary():
    display("PASS: ")
    display(mob_pass)
    display("  FAIL: ")
    display(mob_fail)
    newline()


def run():
    global mob_pass, mob_fail
    mob_pass = 0
    mob_fail = 0
    display("Man or Boy Test")
    newline()
    a10 = eval_A(10, thunk_const(1), thunk_const(-1), thunk_const(-1),
                 thunk_const(1), thunk_const(0))
    a11 = eval_A(11, thunk_const(1), thunk_const(-1), thunk_const(-1),
                 thunk_const(1), thunk_const(0))
    a12 = eval_A(12, thunk_const(1), thunk_const(-1), thunk_const(-1),
                 thunk_const(1), thunk_const(0))
    display("A[10] = ")
    display(a10)
    display(" / 期望-67")
    newline()
    display("A[11] = ")
    display(a11)
    display(" / 期望-138")
    newline()
    display("A[12] = ")
    display(a12)
    display(" / 期望-291")
    newline()
    newline()
    mob_check(a10 == -67, "man-or-boy-A10", -67, a10)
    mob_check(a11 == -138, "man-or-boy-A11", -138, a11)
    mob_check(a12 == -291, "man-or-boy-A12", -291, a12)
    mob_summary()


if __name__ == "__main__":
    run()
