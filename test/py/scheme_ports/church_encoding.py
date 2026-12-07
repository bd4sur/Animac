# 忠实移植自 test/church_encoding.scm —— 丘奇编码
# https://en.wikipedia.org/wiki/Church_encoding
#
# 与原文一致：原文没有 native 库，纯 lambda 演算。布尔值、自然数、有序对与减法、
# Z/Y 组合子、整数编码、二叉树列表、COUNT/SHOWLIST/RANGE/FOLD/MAP/PROJ 的
# 原算法与参数卷曲形式（Currying）逐函数照搬；`(lambda (f a) ...)` → `def f(f, a)`，
# 立即调用的 thunk（如 (NULL_LIST)）保留括号调用。
#
# 适配（逐条）：
# 1. 原文只 define run 而不调用；按仓库约定在 __main__ 守卫下调用 run()。
# 2. 递归深度：Church 数 SHOWNUM 的求值深度与数值成正比（如 6! = 720 层）。
#    CPython 默认递归上限 1000 帧，本文件最大深度来自 6!（720 层）与
#    PROJ/MAP(1..9)，均在限内，故未降低规模；再大（如 2^8 = 256 的 POW、
#    NUM_TO_LAMBDA 大数）需要更高上限，原文没用到，这里也不引入。
# 3. 断言数量与原文一致（run 内 3 条 ch_check）；其余性质靠 SHOWLIST/SHOWNUM
#    的确定性打印覆盖（输出与原文完全同构）。
from animac import *


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 布尔值
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

def SHOWBOOL(b):
    return b(True, False)


def TRUE(x, y):
    return x


def FALSE(x, y):
    return y


def NOT(bool):
    return bool(FALSE, TRUE)


def AND(boolx, booly):
    return boolx(booly, boolx)


def OR(boolx, booly):
    return boolx(boolx, booly)


def IS_ZERO(n):
    return n(lambda x: FALSE, TRUE)


def IF(p, x, y):
    return p(x, y)


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 自然数
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

def SHOWNUM(n):
    return n(lambda x: x + 1, 0)


def NUM_TO_LAMBDA(number):
    if number == 0:
        return NUM_0
    return INC(NUM_TO_LAMBDA(number - 1))


def NUM_0(f, a):
    return a


def NUM_1(f, a):
    return f(a)


def INC(n):
    return lambda f, a: f(n(f, a))


def ADD(m, n):
    return m(INC, n)


# Curried-ADD - for function MUL
def ADD_c(m):
    return lambda n: m(INC, n)


def MUL(m, n):
    return n(ADD_c(m), NUM_0)


# Curried-MUL - for function POW
def MUL_c(m):
    return lambda n: n(ADD_c(m), NUM_0)


def POW(m, n):
    return n(MUL_c(m), NUM_1)


def NUM_2(f, a):
    return f(f(a))


def NUM_3(f, a):
    return f(f(f(a)))


def NUM_4(f, a):
    return f(f(f(f(a))))


def NUM_5(f, a):
    return f(f(f(f(f(a)))))


def NUM_6(f, a):
    return f(f(f(f(f(f(a))))))


def NUM_7(f, a):
    return f(f(f(f(f(f(f(a)))))))


def NUM_8(f, a):
    return f(f(f(f(f(f(f(f(a))))))))


def NUM_9(f, a):
    return f(f(f(f(f(f(f(f(f(a)))))))))


def NUM_10(f, a):
    return f(f(f(f(f(f(f(f(f(f(a))))))))))


def NUM_11(f, a):
    return f(f(f(f(f(f(f(f(f(f(f(a)))))))))))


def NUM_12(f, a):
    return f(f(f(f(f(f(f(f(f(f(f(f(a))))))))))))


def NUM_13(f, a):
    return f(f(f(f(f(f(f(f(f(f(f(f(f(a)))))))))))))


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 有序对和减法
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

def PAIR(x, y):
    return lambda f: f(x, y)


def LEFT(pair):
    return pair(TRUE)


def RIGHT(pair):
    return pair(FALSE)


# substraction
def SLIDE(pair):
    return PAIR(RIGHT(pair), INC(RIGHT(pair)))


def DEC(n):
    return LEFT(n(SLIDE, PAIR(NUM_0, NUM_0)))


def SUB(m, n):
    return n(DEC, m)


# comparation
def IS_LE(num1, num2):
    return IS_ZERO(SUB(num1, num2))


def IS_EQUAL(num1, num2):
    return AND(IS_LE(num1, num2), IS_LE(num2, num1))


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# Z组合子（Y组合子的应用序求值版本）
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

# Y-Combinator
# 注意：目标函数应使用单参形式
def Y(S):
    return (lambda x: S(lambda y: x(x)(y)))(lambda x: S(lambda y: x(x)(y)))


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 整数（原文：暂时没有用）
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

def INT(neg, pos):
    return PAIR(neg, pos)


INT_ZREO = PAIR(NUM_0, NUM_0)


def INT_IS_ZERO(int):
    return AND(IS_ZERO(LEFT(int)), IS_ZERO(RIGHT(int)))


# 整数标准化，也就是简化成至少一边为0的形式
def INT_NORMALIZE(int):
    return IF(IS_LE(LEFT(int), RIGHT(int)),
              INT(NUM_0, SUB(RIGHT(int), LEFT(int))),
              INT(SUB(LEFT(int), RIGHT(int)), NUM_0))


def INT_ABS(int):
    return IF(IS_ZERO(LEFT(INT_NORMALIZE(int))),
              RIGHT(INT_NORMALIZE(int)),
              LEFT(INT_NORMALIZE(int)))


# TRUE +; FALSE -
def INT_SGN(int):
    return IS_ZERO(LEFT(INT_NORMALIZE(int)))


def SHOWINT(int):
    if SHOWBOOL(INT_SGN(int)):
        display("+")
        SHOWNUM(INT_ABS(int))
    else:
        display("-")
        SHOWNUM(INT_ABS(int))


def INT_ADD(i, j):
    return INT(ADD(LEFT(i), LEFT(j)),
               ADD(RIGHT(i), RIGHT(j)))


def INT_MUL(i, j):
    return INT(ADD(MUL(LEFT(i), LEFT(j)), MUL(RIGHT(i), RIGHT(j))),
               ADD(MUL(LEFT(i), RIGHT(j)), MUL(RIGHT(i), LEFT(j))))


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 列表（二叉树）
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

# TODO NOTE 【注意】这里体现了Animac的define与标准define的不同之处。Aurora 的
# 被 define 的项是不求值的，因此如果想使用它的值，就需要把它封装成一个 thunk，
# 使用的时候调用之（所以这里是 def NULL_LIST() 而不是常量）。
def NULL_LIST():
    return PAIR(TRUE, TRUE)


def IS_NULLLIST(list):
    return LEFT(list)


def CONS(e, l):
    return PAIR(FALSE, PAIR(e, l))


def CAR(list):
    return LEFT(RIGHT(list))


def CDR(list):
    return RIGHT(RIGHT(list))


def COUNT(l):
    return Y(lambda f: lambda li:
             IF(NOT(IS_NULLLIST(li)),
                lambda x, y: INC(f(CDR(li)))(x, y),
                NUM_0))(l)


def SHOWLIST(list):
    if SHOWBOOL(IS_NULLLIST(list)):
        display("N)")
    else:
        display(SHOWNUM(CAR(list)))
        # (display ",")
        SHOWLIST(CDR(list))


# 闭区间
# 注意Currying
def RANGE(m, n):
    return Y(lambda f: lambda a: lambda b:
             IF(IS_LE(a, b),
                lambda z: CONS(a, f(INC(a))(b))(z),
                NULL_LIST()))(m)(n)


# 高阶函数Fold和Map
def FOLD(list, init, func):
    return Y(lambda f: lambda l: lambda i: lambda g:
             IF(IS_NULLLIST(l),
                i,
                lambda x, y: g(CAR(l), f(CDR(l))(i)(g))(x, y)))(list)(init)(func)


def MAP(list, func):
    return Y(lambda f: lambda l: lambda g:
             IF(IS_NULLLIST(l),
                NULL_LIST(),
                lambda x: CONS(g(CAR(l)), f(CDR(l))(g))(x)))(list)(func)


# 投影函数（常用）
def PROJ(list, index):
    return Y(lambda f: lambda l: lambda i: lambda j:
             IF(IS_EQUAL(i, j),
                CAR(l),
                lambda x, y: f(CDR(l))(i)(INC(j))(x, y)))(list)(index)(NUM_0)


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
ch_pass = 0
ch_fail = 0


def ch_check(ok, name, expected, actual):
    global ch_pass, ch_fail
    if ok:
        ch_pass = ch_pass + 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        ch_fail = ch_fail + 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def ch_summary():
    display("PASS: ")
    display(ch_pass)
    display("  FAIL: ")
    display(ch_fail)
    newline()


def run():
    global ch_pass, ch_fail
    ch_pass = 0
    ch_fail = 0

    display("Church编码：测试Scheme语言核心")
    newline()

    display("6!=")
    ch_fact6 = SHOWNUM(
        Y(lambda f: lambda n:
          IF(IS_EQUAL(n, NUM_0),
             NUM_1,
             lambda x, y: MUL(n, f(DEC(n)))(x, y)))(NUM_6))
    display(ch_fact6)
    newline()

    display("Count(1,2,3,3,3)=")
    ch_count = SHOWNUM(COUNT(CONS(NUM_1, CONS(NUM_2, CONS(NUM_3, CONS(NUM_3, CONS(NUM_3, NULL_LIST())))))))
    display(ch_count)
    newline()

    display("List=(")
    SHOWLIST(CONS(NUM_1, CONS(NUM_2, CONS(NUM_3, CONS(NUM_4, CONS(NUM_5, NULL_LIST()))))))
    newline()

    display("Range(2,7)=(")
    SHOWLIST(RANGE(NUM_2, NUM_7))
    newline()

    display("Fold(1:10,0,ADD)=")
    ch_fold = SHOWNUM(FOLD(RANGE(NUM_1, NUM_10), NUM_0, ADD))
    display(ch_fold)
    newline()

    display("MAP(1:9,0,INC)=(")
    SHOWLIST(MAP(RANGE(NUM_1, NUM_9), INC))
    newline()

    display("Proj(2:10,5)=")
    display(SHOWNUM(PROJ(MAP(RANGE(NUM_1, NUM_9), INC), NUM_5)))
    newline()

    newline()

    ch_check(ch_fact6 == 720, "factorial-6", 720, ch_fact6)
    ch_check(ch_count == 5, "count-1-2-3-3-3", 5, ch_count)
    ch_check(ch_fold == 55, "fold-1to10-sum", 55, ch_fold)
    ch_summary()


if __name__ == "__main__":
    run()
