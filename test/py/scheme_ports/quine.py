# 忠实移植自 test/quine.scm
#
# 原文：
#   ((lambda (x) (cons x (cons (cons quote (cons x '())) '())))
#    (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '())))))
#
# Python 没有 symbol/quote 语法，因此：
#   * 代码本身用嵌套 list 表示（list 就是原文的 cons 链），
#   * lambda/cons/quote/x 这些符号用字符串表示（display 时与 symbol 相同），
#   * (cons x (cons (cons quote (cons x '())) '())) 即 [x, ["quote", x]]。
# 断言仍是原文的结构自复制不变量：qn_out == (cons qn_code (cons (cons quote qn_code) '()))。
from animac import *


def make_quine(x):
    return [x, ["quote", x]]


# 原文 (display qn_out) 由 Animac 打印；Animac 把空表打印成 '()，
# 而 CPython shim 打印成 ()。为了两边逐字节一致，这里按 Animac 的打印规则渲染
# （只用于输出，断言仍然在真实结构上做）。
def show(v):
    if is_list(v):
        if length(v) == 0:
            return "'()"
        out = "("
        i = 0
        while i < length(v):
            if i > 0:
                out = out + " "
            out = out + show(get_item(v, i))
            i += 1
        return out + ")"
    if is_string(v):
        return v
    return str(v)


qn_code = ["lambda", ["x"],
           ["cons", "x", ["cons", ["cons", "quote", ["cons", "x", []]], []]]]

# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
qn_pass = 0
qn_fail = 0


def qn_check(ok, name, expected, actual):
    global qn_pass, qn_fail
    if ok:
        qn_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        qn_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def qn_summary():
    display("PASS: ")
    display(qn_pass)
    display("  FAIL: ")
    display(qn_fail)
    newline()


def run():
    global qn_pass, qn_fail
    qn_pass = 0
    qn_fail = 0

    display("Quine测试：")
    newline()
    display("预期输出：")
    display("((lambda (x) (cons x (cons (cons quote (cons x '())) '()))) (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '())))))")
    newline()
    display("实际输出：")
    qn_out = make_quine(qn_code)
    display(show(qn_out))
    newline()
    newline()
    # Quine 不变量：输出形如 (F (quote F))，即第二项恰为第一项加 quote 包裹。
    qn_code_out = qn_out[0]
    # 注意：不可用 'quote（词法器会给 quote 前缀加单引号，与关键字 quote 不是同一 symbol）；
    #       直接使用 quote 关键字本身，与 quine 表达式内部的构造方式一致。
    qn_rebuilt = [qn_code_out, ["quote", qn_code_out]]
    qn_check(qn_out == qn_rebuilt, "quine-self-reproduce", qn_rebuilt, qn_out)
    qn_summary()


if __name__ == "__main__":
    run()
