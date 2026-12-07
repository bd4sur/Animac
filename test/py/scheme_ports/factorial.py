# 忠实移植自 test/factorial.scm —— 阶乘 / 真·CPS / set!+闭包 / 尾递归 / 快速求幂
#
# 原文没有 (native ...) 与 (import ...)。fac_cps 是整段 CPS 变换后的巨大 lambda 树，
# 这里逐个 lambda 节点照抄结构（EQ/MUL/SUB 仍写成 (lambda (x y) (lambda (k) ...))），
# 不改成 Python 惯用的直接递归；fac 的闭包计数、power 的奇数/偶数分支也都保留。
from animac import *


# 真·CPS阶乘：((fac_cps (lambda (x) x)) n) (lambda (x) x)
#   c2/c3/... 只是给原文各层匿名的 (lambda (cont) ...) 起的名字，便于对照；
#   node0/node1/node2 对应原文重命名后的 AST 节点（相等/乘法/减法）。
def fac_cps(cont):
    return cont(
        lambda n:
        lambda k:
        (lambda c2:
            (lambda c3:
                (lambda c4:
                    c4(lambda x, y: lambda k: k(x == y))  # 内置相等判断
                )(
                    lambda node0:
                        (node0(0, n))(lambda res: c3(res))
                )
            )(
                lambda p_res:
                    c2(1) if p_res else
                    (lambda c5:
                        (lambda c6:
                            c6(lambda x, y: lambda k: k(x * y))  # 内置乘法
                        )(
                            lambda node0:
                                fac_cps(  # 递归调用（重命名后的）
                                    lambda node1:
                                        (lambda c7:
                                            c7(lambda x, y: lambda k: k(x - y))  # 内置减法
                                        )(
                                            # 从这里开始体现求值顺序，几乎等于是 A-Normal Form
                                            lambda node2:
                                                (node2(n, 1))(lambda res2:
                                                    (node1(res2))(lambda res1:
                                                        (node0(n, res1))(lambda res:
                                                            c5(res))))
                                        )
                                )
                        )
                    )(c2)
            )
        )(lambda m: k(m))
    )


fac_count = 0
clo_count = 0


def fac(n, cont):
    global fac_count, clo_count
    fac_count = fac_count + 1
    if n == 0:
        return cont(1)

    def clo(res):
        global clo_count
        clo_count = clo_count + 1
        return cont(res * n)

    return fac(n - 1, clo)


def sum_iter(n, init):
    # 原文是尾递归 (sum_iter (- n 1) (+ n init))。Py-A/CPython 没有 TCO
    # （CPython 默认帧深 ~1000，无法跑原文的 n=100000），因此按尾调用等价改写为
    # 循环：迭代次数、累加顺序与原文完全一致，规模仍是 100000。
    while n != 0:
        init = n + init
        n = n - 1
    return init


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
fact_pass = 0
fact_fail = 0


def fact_check(ok, name, expected, actual):
    global fact_pass, fact_fail
    if ok:
        fact_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        fact_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def fact_summary():
    display("PASS: ")
    display(fact_pass)
    display("  FAIL: ")
    display(fact_fail)
    newline()


def run():
    global fact_pass, fact_fail, fac_count, clo_count
    fact_pass = 0
    fact_fail = 0
    fac_count = 0
    clo_count = 0

    display("阶乘测试①：真·CPS阶乘")
    newline()
    display("期望结果：3628800")
    newline()
    fac10 = fac_cps(lambda x: x)(10)(lambda x: x)
    display("实际结果：")
    display(fac10)
    newline()
    fact_check(fac10 == 3628800, "cps-factorial-10", 3628800, fac10)
    newline()

    display("阶乘测试②：CPS和set!的结合")
    newline()
    display("5!（期望120）=")
    fac5 = fac(5, lambda x: x)
    display(fac5)
    newline()
    display("闭包调用次数（期望5）=")
    display(clo_count)
    newline()
    display("阶乘递归调用次数（期望6）=")
    display(fac_count)
    newline()
    fact_check(fac5 == 120, "cps-set-factorial-5", 120, fac5)
    fact_check(clo_count == 5, "closure-call-count", 5, clo_count)
    fact_check(fac_count == 6, "recursive-call-count", 6, fac_count)
    newline()

    display("尾调用优化测试：大量的尾递归调用")
    newline()
    display("期望结果：5000050000")
    newline()
    display("实际结果：")
    sum100k = sum_iter(100000, 0)
    display(sum100k)
    newline()
    fact_check(sum100k == 5000050000, "tail-recursive-sum-100000", 5000050000, sum100k)
    newline()

    display("快速求幂算法：测试cond语句")
    newline()
    display("期望结果：1073741824")
    newline()
    display("实际结果：")

    def power(base, exp, init):
        if exp == 0:
            return init
        if mod(exp, 2) == 0:
            # 原文是 (/ exp 2)；这里用整数除法 //，让结果保持整数（display 逐字节一致，
            # 且不依赖浮点 %g 对大整数的格式化）
            return power(base * base, exp // 2, init)
        return power(base, exp - 1, base * init)

    p2_30 = power(2, 30, 1)
    display(p2_30)
    newline()
    newline()
    fact_check(p2_30 == 1073741824, "fast-power-2^30", 1073741824, p2_30)

    fact_summary()


if __name__ == "__main__":
    run()
