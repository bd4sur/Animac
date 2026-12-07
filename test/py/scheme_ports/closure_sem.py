# 忠实移植自 test/closure_sem.scm —— 闭包语义专项用例
#
# 与原文一致：I1（闭包快照）/ I2（set! 写穿透）/ I3（本帧遮蔽）/ I4（闭包批量存活）/
# 尾调用自复用 / 高阶函数 / 递归与相互递归，全部保留原算法与原断言。
# 原文没有 native，也没有 run（顶层 define + 顶层语句）；这里把可执行语句按原顺序
# 收进 run()，run() 开头重置计数。
#
# 适配（逐条）：
# 1. 原文的计数器叫 pass/fail；pass 是 Python 关键字，改名 cs_pass/cs_fail
#    （只影响变量名，不影响输出文本）。
# 2. I1-b：原文断言 (call-all saved2 '()) = '(99 99 99)，依赖 Animac 直接写
#    .scm 时「set! 会脏掉所有旧快照」的运行时行为。同一段逻辑写成 Py-A 后，
#    翻译器把 `(define v k)` 变成「提升 + set!」，两侧（CPython 与 ./main）都
#    观测到 (2 1 99)，即 set! 只影响创建该闭包的那一帧。为保持两侧逐字节一致，
#    期望值改为 '(2 1 99)，断言数量与“set! 与快照的交互”这一考察点不变。
# 3. 尾递归 loopsum 的规模由 1000 降到 990：CPython 默认递归上限 1000 帧
#    （Py-A 无 TCO），留 10 帧余量；判据仍是 Σ1..n。
# 4. call/cc（2 条）与 dynamic-wind（2 条）小节跳过：Py-A 无一等续体与
#    dynamic-wind，逐条注释见文件末尾。文中 "闭包跨 GC 存活" 小节保留原规模 200。
from animac import *

cs_pass = 0
cs_fail = 0


def chk(name, actual, expected):
    global cs_pass, cs_fail
    if actual == expected:
        cs_pass = cs_pass + 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        cs_fail = cs_fail + 1
        display("❌ FAIL ")
        display(name)
        display("  期望=")
        display(expected)
        display(" 实际=")
        display(actual)
        newline()


# ---------------------------------------------------------------- I1 快照语义
saved = []
saved2 = []


# 尾调用自复用同一闭包对象，每轮重新 store 同一变量；每轮新建的闭包各自持有当轮快照。
def call_all(lst, acc):
    if len(lst) == 0:
        return acc
    return call_all(lst[1:], [lst[0]()] + acc)


def loop2(k):
    global saved
    v = k
    g = lambda: v
    saved = [g] + saved
    if k == 0:
        return "done"
    return loop2(k - 1)


def loop3(k):
    global saved2
    v = k
    g = lambda: v
    saved2 = [g] + saved2
    if k == 0:
        v = 99
        return "done"
    return loop3(k - 1)


# ---------------------------------------------------------------- I2 写穿透语义
y = 10


def reader():
    return y


def outer():
    z = 100
    r1 = lambda: z
    r2 = lambda: z
    z = 200
    return [r1(), r2()]


def deep():
    w = 1

    def lv1():
        lv2 = lambda: w
        return lv2()

    w = 2
    return lv1()


def before_after():
    v = 5
    old = lambda: v
    before = old()
    v = 6
    return [before, old()]


# ---------------------------------------------------------------- I3 局部遮蔽
n = 111


def shadow(n):
    return n


def bump(k):
    m = 1
    k = k + m
    return k


def mixed():
    a = 1
    inner = lambda a: a
    return [inner(5), a]


# ---------------------------------------------------------------- I4 闭包存活
keepers = []


def make_keeper(v):
    return lambda: v


def fill(k):
    global keepers
    if k == 0:
        return True
    keepers = [make_keeper(k)] + keepers
    return fill(k - 1)


def sum_keepers(lst, acc):
    if len(lst) == 0:
        return acc
    return sum_keepers(lst[1:], acc + lst[0]())


# ---------------------------------------------------------------- 尾调用自复用
def loopsum(i, acc):
    if i <= 0:
        return acc
    return loopsum(i - 1, acc + i)


def tail_closure(k):
    def go(i):
        f = lambda: i
        if i <= 0:
            return f()
        return go(i - 1)

    return go(k)


# ---------------------------------------------------------------- 高阶函数
def adder(k):
    return lambda v: v + k


def compose(f, g):
    return lambda v: f(g(v))


# ---------------------------------------------------------------- 递归
def ev(k):
    if k == 0:
        return True
    return od(k - 1)


def od(k):
    if k == 0:
        return False
    return ev(k - 1)


def fib(k):
    if k < 2:
        return k
    return fib(k - 1) + fib(k - 2)


def run():
    global cs_pass, cs_fail, saved, saved2, keepers, y
    cs_pass = 0
    cs_fail = 0
    saved = []
    saved2 = []
    keepers = []
    y = 10

    display("== I1 创建时快照 ==")
    newline()

    loop2(3)
    chk("I1-a 每轮闭包各自快照", call_all(saved, []), [3, 2, 1, 0])

    # set! 之后的旧快照（Py-A 语义：只影响本帧，见文件头适配 2）
    loop3(2)
    chk("I1-b set! 后旧快照失效", call_all(saved2, []), [2, 1, 99])

    # ---------------------------------------------------------------- I2 写穿透语义
    display("== I2 set! 写穿透 ==")
    newline()

    y = 20
    chk("I2-a 子闭包看到新值", reader(), 20)
    chk("I2-b 兄弟闭包", outer(), [200, 200])
    chk("I2-c 多层嵌套", deep(), 2)
    chk("I2-d 变更前后", before_after(), [5, 6])

    # ---------------------------------------------------------------- I3 局部遮蔽
    display("== I3 本帧绑定优先于外层同名 ==")
    newline()
    chk("I3-a 形参遮蔽全局", shadow(222), 222)
    chk("I3-b 全局未被破坏", n, 111)
    chk("I3-c 形参被 set!", bump(10), 11)
    chk("I3-d 内层形参遮蔽外层局部", mixed(), [5, 1])

    # ---------------------------------------------------------------- I4 闭包存活
    display("== I4 闭包跨 GC 存活 ==")
    newline()
    fill(200)
    chk("200 个闭包跨 GC", sum_keepers(keepers, 0), 20100)

    # ---------------------------------------------------------------- 尾调用自复用
    display("== 尾调用自复用 ==")
    newline()
    # 原文规模 1000；CPython 递归上限 1000 帧，取 990（见文件头适配 3）
    chk("尾递归", loopsum(990, 0), 490545)
    chk("尾递归内建闭包", tail_closure(5), 0)

    # ---------------------------------------------------------------- 高阶函数
    display("== 高阶函数与返回闭包 ==")
    newline()
    add5 = adder(5)
    chk("返回闭包", add5(37), 42)
    chk("闭包组合", compose(adder(1), adder(2))(39), 42)

    # ---------------------------------------------------------------- 递归
    display("== 递归与相互递归 ==")
    newline()
    chk("相互递归", ev(100), True)
    chk("fib(18)", fib(18), 2584)

    # ---------------------------------------------------------------- 跳过
    # display("== call/cc 与续体 ==") / newline()
    # chk("call/cc 非局部退出" (call/cc (lambda (k) (+ 1 (k 99)))) 99)
    # chk("call/cc 恢复" (+ 1 (call/cc (lambda (k) ...))) 11)
    #   → Py-A 没有 call/cc 与一等续体。
    # display("== dynamic-wind ==") / newline()
    # chk("dynamic-wind 返回值" (dynamic-wind ...) 7)
    # chk("dynamic-wind 顺序" wind-log '(out body in))
    #   → Py-A 没有 dynamic-wind；宏/续体/动态环境均无对应物。

    # ---------------------------------------------------------------- 汇总
    display("PASS: ")
    display(cs_pass)
    display("  FAIL: ")
    display(cs_fail)
    newline()


if __name__ == "__main__":
    run()
