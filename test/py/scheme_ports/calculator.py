# 忠实移植自 test/calculator.scm —— 中缀表达式解析器（词法 → 语法 → 求值）
#
# 原文头部：(native String) (native Math) (import List "list.scm")
# 这里一一对应：native(String)/native(Math)/import List，并且
#   * 所有字符串操作用 String.length/charAt/charCodeAt/slice/concat/equals/parseNumber，
#     不用 len()/下标/切片/ord/chr/float()；
#   * 所有数学函数用 Math.exp/log/sin/cos/tan/atan/floor/ceil（以及原生的 pow/mod）。
# 原文用 quasiquote 构造的词元/AST 用嵌套 Python list 表示，
# token 的 tag（'number/'operator/…）与符号用字符串表示（display 时一致）。
from animac import *

native(String)
native(Math)

import list as List
def lexer(expr):
    len = String.length(expr)

    def is_sep(ch):
        return (String.equals(ch, " ") or String.equals(ch, "\t")
                or String.equals(ch, "\n") or String.equals(ch, "\r"))

    def is_comma(ch):
        return String.equals(ch, ",")

    def is_operator(ch):
        return (String.equals(ch, "+") or String.equals(ch, "-")
                or String.equals(ch, "*") or String.equals(ch, "/")
                or String.equals(ch, "^") or String.equals(ch, "%")
                or String.equals(ch, "&") or String.equals(ch, "|")
                or String.equals(ch, "!") or String.equals(ch, "<")
                or String.equals(ch, ">") or String.equals(ch, "="))

    def is_digit(ch):
        return String.charCodeAt(0, ch) >= 48 and String.charCodeAt(0, ch) <= 57

    def is_letter(ch):
        return ((String.charCodeAt(0, ch) >= 97 and String.charCodeAt(0, ch) <= 122)
                or (String.charCodeAt(0, ch) >= 65 and String.charCodeAt(0, ch) <= 90)
                or String.charCodeAt(0, ch) == 95)

    def read_number(start):
        end = start
        has_decimal = False
        ch = 0
        while end < len:
            ch = String.charAt(expr, end)
            if is_digit(ch):
                end = end + 1
            elif String.equals(ch, "."):
                if has_decimal:
                    break
                has_decimal = True
                end = end + 1
            else:
                break
        return String.slice(expr, start, end)

    def read_identifier(start):
        end = start
        ch = 0
        if is_letter(String.charAt(expr, end)):
            end = start + 1
            while end < len and (is_letter(String.charAt(expr, end))
                                 or is_digit(String.charAt(expr, end))):
                end = end + 1
            return String.slice(expr, start, end)
        return False

    # 主体部分
    tokens = []
    is_prev_number = False
    num_start = 0
    sign = 0
    number = 0
    identifier = 0
    ch = 0
    index = 0
    while index < len:
        ch = String.charAt(expr, index)

        if is_sep(ch):
            index = index + 1
            continue

        if (is_digit(ch)
                or ((String.equals(ch, "-") or String.equals(ch, "+"))
                    and index + 1 < len
                    and not is_prev_number
                    and (is_digit(String.charAt(expr, index + 1))
                         or String.equals(String.charAt(expr, index + 1), ".")))):
            is_prev_number = True
            num_start = index
            if String.equals(ch, "-") or String.equals(ch, "+"):
                sign = ch
                index = index + 1
            else:
                sign = ""
                num_start = index
            number = read_number(index)
            tokens = List.append([index, "number", String.concat(sign, number)], tokens)
            index = index + String.length(number)
        elif is_operator(ch):
            is_prev_number = False
            tokens = List.append([index, "operator", ch], tokens)
            index = index + 1
        elif String.equals(ch, "(") or String.equals(ch, ")"):
            is_prev_number = String.equals(ch, ")")
            tokens = List.append([index, "bracket", ch], tokens)
            index = index + 1
        elif is_letter(ch):
            is_prev_number = False
            identifier = read_identifier(index)
            tokens = List.append([index, "identifier", identifier], tokens)
            index = index + String.length(identifier)
        elif is_comma(ch):
            is_prev_number = False
            tokens = List.append([index, "comma", ch], tokens)
            index = index + 1
        else:
            display("Unexpected character: ")
            display(ch)
            newline()
            break

    return tokens


def parser(tokens):
    index = 0

    def eat():
        nonlocal index
        ret = get_item(tokens, index)
        index = index + 1
        return ret

    def match(expected):
        if index < length(tokens):
            return String.equals(expected, get_item(get_item(tokens, index), 2))
        return False

    def is_number():
        return get_item(get_item(tokens, index), 1) == "number"

    def is_identifier():
        return get_item(get_item(tokens, index), 1) == "identifier"

    def parse_literal():
        if is_number() or is_identifier():
            return eat()
        display("Error @ <literal>")
        newline()
        return False

    def parse_primary():
        expr = 0
        func = 0
        if match("("):
            eat()
            expr = parse_expr()
            if match(")"):
                eat()
            else:
                display("Error @ <primary>: missing ')'")
                newline()
            return expr
        elif is_identifier():
            func = eat()
            if match("("):
                eat()
            else:
                display("Error @ <primary>: missing '('")
                newline()
            expr = parse_expr()
            if match(")"):
                eat()
            else:
                display("Error @ <primary>: missing ')'")
                newline()
            return [func, expr]
        else:
            return parse_literal()

    def parse_unaried():
        if match("!") or match("-"):
            op = eat()
            unaried = parse_unaried()
            return [op, unaried]
        return parse_primary()

    def parse_factor():
        unaried = parse_unaried()
        if match("^") or match("%"):
            op = eat()
            return [op, unaried, parse_factor()]
        return unaried

    def parse_term_tail(left):
        if match("*") or match("/"):
            op = eat()
            factor = parse_factor()
            new_left = [op, left, factor]
            return parse_term_tail(new_left)
        return left

    def parse_term():
        return parse_term_tail(parse_factor())

    def parse_expr_tail(left):
        if match("+") or match("-"):
            op = eat()
            term = parse_term()
            new_left = [op, left, term]
            return parse_expr_tail(new_left)
        return left

    def parse_expr():
        return parse_expr_tail(parse_term())

    def parse():
        ast = parse_expr()
        if index < length(tokens):
            display("Unexpected token '")
            display(get_item(tokens, index))
            display("'")
            newline()
            return False
        return ast

    return parse()


def type_of_token(token):
    # 原文 (atom? (get_item token 1))：字面量节点的 tag 是 symbol，应用节点是 list。
    # Python 里 symbol 就是 str，因此 tag 为 str 也按 atom 处理（见文件头说明）。
    tag = get_item(token, 1)
    if is_atom(tag) or is_string(tag):
        return tag
    return "application"


def eval(ast):
    tot = type_of_token(ast)
    if tot == "number":
        return String.parseNumber(get_item(ast, 2))
    if tot == "application":
        op = get_item(get_item(ast, 0), 2)
        left = get_item(ast, 1)
        right = get_item(ast, 2)
        if String.equals(op, "+"):
            return eval(left) + eval(right)
        if String.equals(op, "-"):
            # 区分一元和二元运算
            if is_undefined(right):
                return 0 - eval(left)
            return eval(left) - eval(right)
        if String.equals(op, "*"):
            return eval(left) * eval(right)
        if String.equals(op, "/"):
            return eval(left) / eval(right)
        if String.equals(op, "%"):
            return mod(eval(left), eval(right))
        if String.equals(op, "^"):
            return pow(eval(left), eval(right))
        if String.equals(op, "sqrt"):
            return pow(eval(left), 0.5)
        if String.equals(op, "exp"):
            return Math.exp(eval(left))
        if String.equals(op, "log"):
            return Math.log(eval(left))
        if String.equals(op, "sin"):
            return Math.sin(eval(left))
        if String.equals(op, "cos"):
            return Math.cos(eval(left))
        if String.equals(op, "tan"):
            return Math.tan(eval(left))
        if String.equals(op, "atan"):
            return Math.atan(eval(left))
        if String.equals(op, "floor"):
            return Math.floor(eval(left))
        if String.equals(op, "ceil"):
            return Math.ceil(eval(left))
        display("Unsupported operator")
        return False
    display("Unexpected item")


def show_tokens(tokens):
    if length(tokens) == 0:
        newline()
    else:
        display(get_item(tokens[0], 2))
        display(" | ")
        show_tokens(tokens[1:])


def show_ast(ast, level):
    if not is_list(ast):
        return False
    if is_number(get_item(ast, 0)):
        display(get_item(ast, 2))
    else:
        i = 0
        display("( ")
        show_ast(get_item(ast, 0), level + 1)
        display("\n  ")
        i = 0
        while i < level:
            display("  ")
            i = i + 1
        show_ast(get_item(ast, 1), level + 1)
        display("\n  ")
        i = 0
        while i < level:
            display("  ")
            i = i + 1
        show_ast(get_item(ast, 2), level + 1)
        display("\n")
        i = 0
        while i < level:
            display("  ")
            i = i + 1
        display(")")


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
calc_pass = 0
calc_fail = 0


def calc_check(ok, name):
    global calc_pass, calc_fail
    if ok:
        calc_pass = calc_pass + 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        calc_fail = calc_fail + 1
        display("❌ FAIL ")
        display(name)
        newline()


def calc_summary():
    display("PASS: ")
    display(calc_pass)
    display("  FAIL: ")
    display(calc_fail)
    newline()


def run():
    global calc_pass, calc_fail
    calc_pass = 0
    calc_fail = 0
    display("中缀表达式解析：")
    newline()

    expr = "1 +-2 * -(3.0 + -4 * (+5 + -(13 % 7) * -(7 + +8 * -9) / 2.5 + -sqrt(3.0^2)) / 4) - -5"
    display("表达式：")
    display(expr)
    newline()

    tokens = lexer(expr)
    display("词元序列：")
    newline()
    show_tokens(tokens)
    ast = parser(tokens)
    display("抽象语法树：")
    newline()
    # (show_ast ast 0)
    display(ast)
    newline()
    display("预期结果：320")
    newline()
    display("实际结果：")
    output = eval(ast)
    # 原文是 (display output)；output 来自 String.parseNumber（浮点），本表达式恰为 320。
    # 按任务要求用 Math.round 显示整值，避开浮点打印差异（断言仍用未取整的 output）。
    display(Math.round(output))
    newline()

    calc_check(output == 320, "calculator")
    calc_summary()

    newline()


if __name__ == "__main__":
    run()
