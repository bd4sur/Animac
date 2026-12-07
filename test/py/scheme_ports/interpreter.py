# 忠实移植自 test/interpreter.scm —— 《The Little Schemer》书中的 Scheme 解释器
#
# 原文无 (native ...)、无 import；本文件保持全部数据抽象（build/first/second/third、
# new-entry、lookup-in-entry(-help)、lookup-in-table、expression/atom/list-to-action、
# *const/*quote/*lambda/*identifier/*cond/*application、evcon/evlis、primitive?/
# non-primitive?、apply/apply-primitive/apply-closure）与调用关系。
#
# 必要适配：
#   1. Python 标识符不能以 * 开头，也不能含 ?：*const → const_action、
#      *quote → quote_action、*lambda → lambda_action、*identifier → identifier_action、
#      *cond → cond_action、*application → application_action；else? → else_p、
#      primitive? → primitive_p、non-primitive? → non_primitive_p。
#   2. S 表达式数据用 Python 值表示：symbol → str，表 → list，数字 → int，
#      #t/#f → True/False。因此 `eq?` 一律写成 ==（值相等；Python 的 is 对字符串
#      不可靠），`atom?` 写作“不是 list”（Animac 的 atom? 即非堆对象）。
#   3. (define extend-table cons) 仍保留 cons 并别名；new-entry = build。
#   4. initial-table 原文是 (car '())（Animac 返回 #undefined），Python 取空表下标
#      会抛异常，故显式返回 None（语义上的“未定义”）。测试中所有标识符都有绑定，
#      该分支不会被触发。
#   5. 断言计数与 PASS/FAIL 汇总在 run() 中，run() 开头重置计数。
from animac import *


def build(s1, s2):
    return [s1, s2]


def first(list_pair):
    return list_pair[0]


def second(list_pair):
    return list_pair[1]


def third(list_pair):
    return list_pair[2]


def new_entry(s1, s2):
    return build(s1, s2)


def lookup_in_entry_help(name, names, values, entry_f):
    if is_null(names):
        return entry_f(name)
    elif names[0] == name:
        return values[0]
    else:
        return lookup_in_entry_help(name, names[1:], values[1:], entry_f)


def lookup_in_entry(name, entry, entry_f):
    return lookup_in_entry_help(name, first(entry), second(entry), entry_f)


def cons(a, b):
    return [a] + b


extend_table = cons


def lookup_in_table(name, table, table_f):
    if is_null(table):
        return table_f(name)
    else:
        return lookup_in_entry(name, table[0],
                               lambda n: lookup_in_table(n, table[1:], table_f))


def expression_to_action(e):
    if atom_p(e):
        return atom_to_action(e)
    else:
        return list_to_action(e)


def atom_to_action(e):
    if is_number(e):
        return const_action
    elif e is True:
        return const_action
    elif e is False:
        return const_action
    elif e == "cons":
        return const_action
    elif e == "car":
        return const_action
    elif e == "cdr":
        return const_action
    elif e == "null?":
        return const_action
    elif e == "eq?":
        return const_action
    elif e == "atom?":
        return const_action
    elif e == "zero?":
        return const_action
    elif e == "add1":
        return const_action
    elif e == "sub1":
        return const_action
    elif e == "+":
        return const_action
    elif e == "-":
        return const_action
    elif e == "*":
        return const_action
    elif e == "/":
        return const_action
    elif e == "=":
        return const_action
    elif e == "begin":
        return const_action
    elif e == "display":
        return const_action
    elif e == "number?":
        return const_action
    else:
        return identifier_action


def list_to_action(e):
    if atom_p(e[0]):
        if e[0] == "quote":
            return quote_action
        elif e[0] == "lambda":
            return lambda_action
        elif e[0] == "cond":
            return cond_action
        else:
            return application_action
    else:
        return application_action


def meaning(e, table):
    return expression_to_action(e)(e, table)


def value(e):
    return meaning(e, [])


def const_action(e, table):
    if is_number(e):
        return e
    elif e is True:
        return True
    elif e is False:
        return False
    else:
        return build("primitive", e)


def text_of(e):
    return second(e)


def quote_action(e, table):
    return text_of(e)


def initial_table(name):
    return None


def identifier_action(e, table):
    return lookup_in_table(e, table, initial_table)


def lambda_action(e, table):
    return build("non-primitive", [table] + e[1:])


def table_of(x):
    return first(x)


def formals_of(x):
    return second(x)


def body_of(x):
    return third(x)


def else_p(x):
    if atom_p(x):
        return x == "else"
    else:
        return False


def question_of(x):
    return first(x)


def answer_of(x):
    return second(x)


def evcon(lines, table):
    if else_p(question_of(lines[0])):
        return meaning(answer_of(lines[0]), table)
    elif meaning(question_of(lines[0]), table):
        return meaning(answer_of(lines[0]), table)
    else:
        return evcon(lines[1:], table)


def cond_lines_of(e):
    return e[1:]


def cond_action(e, table):
    return evcon(cond_lines_of(e), table)


def evlis(args, table):
    if is_null(args):
        return []
    else:
        return [meaning(args[0], table)] + evlis(args[1:], table)


def function_of(e):
    return e[0]


def arguments_of(e):
    return e[1:]


def application_action(e, table):
    return apply(meaning(function_of(e), table),
                 evlis(arguments_of(e), table))


def primitive_p(l):
    return first(l) == "primitive"


def non_primitive_p(l):
    return first(l) == "non-primitive"


def apply(fun, vals):
    if primitive_p(fun):
        return apply_primitive(second(fun), vals)
    elif non_primitive_p(fun):
        return apply_closure(second(fun), vals)
    else:
        return display("Error occured in 'apply'!")


def isAtom(x):
    if atom_p(x):
        return True
    elif is_null(x):
        return False
    elif x[0] == "primitive":
        return True
    elif x[0] == "non-primitive":
        return True
    else:
        return False


def apply_primitive(name, vals):
    if name == "cons":
        return cons(first(vals), second(vals))
    elif name == "car":
        return first(vals)[0]
    elif name == "cdr":
        return first(vals)[1:]
    elif name == "null?":
        return is_null(first(vals))
    elif name == "eq?":
        return first(vals) == second(vals)
    elif name == "atom?":
        return isAtom(first(vals))
    elif name == "zero?":
        return first(vals) == 0
    elif name == "add1":
        return 1 + first(vals)
    elif name == "sub1":
        return first(vals) - 1
    elif name == "+":
        return first(vals) + second(vals)
    elif name == "-":
        return first(vals) - second(vals)
    elif name == "*":
        return first(vals) * second(vals)
    elif name == "/":
        return first(vals) / second(vals)
    elif name == "=":
        return first(vals) == second(vals)
    elif name == "begin":
        return second(vals)
    elif name == "display":
        return display(first(vals))
    elif name == "number?":
        return is_number(first(vals))
    else:
        return display("Unknown primitive function.")


def apply_closure(closure, vals):
    return meaning(body_of(closure),
                   extend_table(new_entry(formals_of(closure), vals),
                                table_of(closure)))


# 原文的 atom? 是“非列表/非堆对象”；Python 里 symbol/字符串/数字/布尔都是原子。
def atom_p(x):
    return not is_list(x)


# 断言计数
itp_pass = 0
itp_fail = 0


def itp_check(ok, name, expected, actual):
    global itp_pass, itp_fail
    if ok:
        itp_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        itp_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def itp_summary():
    display("PASS: ")
    display(itp_pass)
    display("  FAIL: ")
    display(itp_fail)
    newline()


def run():
    global itp_pass, itp_fail
    itp_pass = 0
    itp_fail = 0

    display("The Little Schemer 书中给出的Scheme解释器：")
    newline()

    display("期望输出：31")
    newline()
    display("((lambda (x) (add1 x)) 30)=")
    itp_v31 = value([["lambda", ["x"], ["add1", "x"]], 30])
    display(itp_v31)
    newline()

    display("10!（期望输出3628000）=")
    itp_v10fact = value(
        [[["lambda", ["S"],
           [["lambda", ["x"], ["S", ["lambda", ["y"], [["x", "x"], "y"]]]],
            ["lambda", ["x"], ["S", ["lambda", ["y"], [["x", "x"], "y"]]]]]],
          ["lambda", ["f"],
           ["lambda", ["n"],
            ["cond", [["=", "n", 0], 1],
             ["else", ["*", "n", ["f", ["-", "n", 1]]]]]]]],
         10])
    display(itp_v10fact)
    newline()

    newline()
    newline()
    itp_check(itp_v31 == 31, "add1-30", 31, itp_v31)
    itp_check(itp_v10fact == 3628800, "factorial-10", 3628800, itp_v10fact)
    itp_summary()


if __name__ == "__main__":
    run()
