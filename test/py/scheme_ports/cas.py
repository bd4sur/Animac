# 忠实移植自 test/cas.scm —— 简单 CAS：一元多项式求导 + 多项式化简 + 精确有理数除法
#
# 原文 (native Math)：这里每个 (Math.abs a) 都调用 Math.abs(a)（不改成 abs）。
# 原文没有 (import ...)。
# 表示约定：原文用 quote/cons 构造的 S 表达式用嵌套 Python list 表示，
# 符号（'x、'+、'-、'*、'lambda、'eint、'efrac、'quote …）用字符串表示
# （display 时与 Scheme symbol 打印一致）。
from animac import *

native(Math)


# ==========================================
# 辅助函数
# ==========================================

def cadr(lst):
    return lst[1]


def caddr(lst):
    return lst[2]


# Python 的 str 同时充当 symbol 与 string，所以 atom? 需要允许 str：
# Animac 里 (atom? "str") 为 #f，而 'x 是 atom；Python 无法区分二者。
def symbol(v):
    return (is_atom(v) or is_string(v)) and not is_number(v)


# Animac没有原生点对概念，挪用 pair? 来表达“非空表”的概念
def pair(lst):
    return is_list(lst) and length(lst) > 0


# ==========================================
# 一元多项式函数求导
# ==========================================

# 构造加/减法表达式，并进行基础的代数化简
def make_sum(a1, a2):
    if is_number(a1) and is_number(a2):
        return a1 + a2
    if is_number(a1) and a1 == 0:
        return a2
    if is_number(a2) and a2 == 0:
        return a1
    if a1 == a2:
        return ["*", a1, 2]
    return ["+", a1, a2]


def make_diff(a1, a2):
    if is_number(a1) and is_number(a2):
        return a1 - a2
    if is_number(a1) and a1 == 0:
        return ["-", 0, a2]
    if is_number(a2) and a2 == 0:
        return a1
    if a1 == a2:
        return 0
    return ["-", a1, a2]


# 构造乘法表达式，并进行基础的代数化简
def make_product(m1, m2):
    if (is_number(m1) and m1 == 0) or (is_number(m2) and m2 == 0):
        return 0
    if is_number(m1) and m1 == 1:
        return m2
    if is_number(m2) and m2 == 1:
        return m1
    if is_number(m1) and is_number(m2):
        return m1 * m2
    return ["*", m1, m2]


# 核心递归求导函数
def deriv(expr, v):
    # 1. 常数的导数为 0
    if is_number(expr):
        return 0
    # 2. 变量的导数：如果是求导变量则为 1，否则为 0
    if symbol(expr):
        if expr == v:
            return 1
        return 0
    # 3. 复合表达式的导数（假设均为二元操作符）
    if pair(expr):
        if expr[0] == "+":
            # 加法法则: (f + g)' = f' + g'
            return make_sum(deriv(cadr(expr), v), deriv(caddr(expr), v))
        if expr[0] == "-":
            # 减法法则: (f - g)' = f' - g'
            return make_diff(deriv(cadr(expr), v), deriv(caddr(expr), v))
        if expr[0] == "*":
            # 乘法法则: (f * g)' = f * g' + f' * g
            return make_sum(make_product(cadr(expr), deriv(caddr(expr), v)),
                            make_product(deriv(cadr(expr), v), caddr(expr)))
        return "unknown_operator"
    return "unknown_expr"


# 主入口函数 D：解析 lambda 结构并调用 deriv
def D(expr):
    return ["lambda", cadr(expr), deriv(caddr(expr), cadr(expr)[0])]


# ==========================================
# 多项式化简
# ==========================================

# 1. 多项式内部表示操作 (Alist: ((deg coeff) ...))

# 构建单项式内部表示 '(deg coeff)
def make_poly_term(deg, coeff):
    return [deg, coeff]


def poly_term_deg(term):
    return term[0]


def poly_term_coeff(term):
    return term[1]


# 将一个项插入到按降序排列的多项式中，并自动合并同类项
def insert_poly_term(term, poly):
    if length(poly) == 0:
        return [term]
    if poly_term_deg(term) == poly_term_deg(poly[0]):
        # 次数相同，系数相加。用 lambda 绑定新系数（与原文一致）
        return (lambda new_coeff:
                poly[1:] if new_coeff == 0
                else [make_poly_term(poly_term_deg(term), new_coeff)] + poly[1:])(
            poly_term_coeff(term) + poly_term_coeff(poly[0]))
    if poly_term_deg(term) > poly_term_deg(poly[0]):
        return [term] + poly
    return [poly[0]] + insert_poly_term(term, poly[1:])


# 多项式加法
def poly_add(p1, p2):
    if length(p2) == 0:
        return p1
    return poly_add(insert_poly_term(p2[0], p1), p2[1:])


# 多项式取负 (系数全部乘 -1)
def poly_neg(p):
    if length(p) == 0:
        return []
    return [make_poly_term(poly_term_deg(p[0]), 0 - poly_term_coeff(p[0]))] + poly_neg(p[1:])


# 单项式乘多项式
def mul_term_by_poly(term, poly):
    if length(poly) == 0:
        return []
    return insert_poly_term(
        make_poly_term(poly_term_deg(term) + poly_term_deg(poly[0]),
                       poly_term_coeff(term) * poly_term_coeff(poly[0])),
        mul_term_by_poly(term, poly[1:]))


# 多项式乘法
def poly_mul(p1, p2):
    if length(p1) == 0:
        return []
    return poly_add(mul_term_by_poly(p1[0], p2), poly_mul(p1[1:], p2))


# 2. 表达式解析器 (AST -> 内部多项式)
def expr_to_poly(expr):
    if is_number(expr):
        return [make_poly_term(0, expr)]
    if expr == "x":
        return [make_poly_term(1, 1)]
    if is_list(expr):
        if expr[0] == "+":
            return poly_add(expr_to_poly(cadr(expr)), expr_to_poly(caddr(expr)))
        if expr[0] == "-":
            # 区分一元减号 (- a) 和二元减号 (- a b)
            return (lambda rest:
                    poly_neg(expr_to_poly(cadr(expr))) if length(rest) == 0
                    else poly_add(expr_to_poly(cadr(expr)),
                                  poly_neg(expr_to_poly(caddr(expr)))))(expr[2:])
        if expr[0] == "*":
            return poly_mul(expr_to_poly(cadr(expr)), expr_to_poly(caddr(expr)))
        return []
    return []


# 3. 表达式重构器 (内部多项式 -> AST)

# 生成 x^n 的 AST 结构，例如 n=2 生成 (* x x)
def make_x_power(n):
    if n == 0:
        return 1
    if n == 1:
        return "x"
    return ["*", "x", make_x_power(n - 1)]


# 生成单项式 coeff * x^deg 的 AST
def make_monomial(deg, coeff):
    if deg == 0:
        return coeff
    if coeff == 1:
        return make_x_power(deg)
    # 统一使用乘法处理负系数，避免一元减号解析歧义
    if coeff == -1:
        return ["*", -1, make_x_power(deg)]
    return ["*", coeff, make_x_power(deg)]


# 将多个单项式用 + 连接起来
def sum_monomials(mons):
    if length(mons) == 0:
        return 0
    if length(mons[1:]) == 0:
        return mons[0]  # 只有一项时不需要 +
    return ["+", mons[0], sum_monomials(mons[1:])]


# 辅助遍历函数
def poly_to_expr_helper(poly):
    if length(poly) == 0:
        return []
    return [make_monomial(poly_term_deg(poly[0]), poly_term_coeff(poly[0]))] + \
        poly_to_expr_helper(poly[1:])


# 主重构函数
def poly_to_expr(poly):
    return sum_monomials(poly_to_expr_helper(poly))


# 主入口函数
def simplify(expr):
    return ["lambda", cadr(expr), poly_to_expr(expr_to_poly(caddr(expr)))]


# ==========================================
# 数值GCD
# ==========================================

def gcd(a, b):
    if b == 0:
        return Math.abs(a)
    return gcd(b, mod(a, b))


# ==========================================
# 精确数算术
# ==========================================

# 精确整数：v为int或者symbol
def make_eint(v):
    return ["eint", v]


def is_eint(e):
    return pair(e) and e[0] == "eint"


def eint_v(e):
    return e[1] if is_eint(e) else None


# 精确有理数：pq均为int
def make_efrac(p, q):
    return ["efrac", p, q]


def is_efrac(e):
    return pair(e) and e[0] == "efrac"


def efrac_p(e):
    return e[1] if is_efrac(e) else None


def efrac_q(e):
    return e[2] if is_efrac(e) else None


def simplify_efrac(e):
    d = gcd(efrac_p(e), efrac_q(e))
    return make_efrac(efrac_p(e) / d, efrac_q(e) / d)


# 精确实数：v为int、float或者symbol
def make_ereal(v):
    return ["ereal", v]


def is_ereal(e):
    return pair(e) and e[0] == "ereal"


def ereal_v(e):
    return e[1] if is_ereal(e) else None


# 特殊实数
epi = make_ereal("epi")
ee = make_ereal("ee")
enan = make_ereal("enan")
einfp = make_ereal("einfp")
einfn = make_ereal("einfn")


# 精确复数：ab为int、float或者symbol
def make_ecmpl(a, b):
    return ["ecmpl", a, b]


def is_ecmpl(e):
    return pair(e) and e[0] == "ecmpl"


def ecmpl_a(e):
    return e[1] if is_ecmpl(e) else None


def ecmpl_b(e):
    return e[2] if is_ecmpl(e) else None


# 特殊复数
ei = make_ecmpl(0, 1)


def make_real(v):
    # 原文 ediv_basic 的 ereal 分支调用了一个从未定义的 make_real（原文注释就是 stub），
    # 该分支在本用例中不可达；Py-A 翻译器要求名字有定义，故补一个同名 stub。
    return make_ereal(v)


# 精确数除法
def ediv_basic(ep, eq):
    if is_eint(ep) and is_eint(eq):
        return make_efrac(eint_v(ep), eint_v(eq))
    if is_efrac(ep) and is_eint(eq):
        return make_efrac(efrac_p(ep), efrac_q(ep) * eint_v(eq))
    if is_eint(ep) and is_efrac(eq):
        return make_efrac(eint_v(ep) * efrac_q(eq), efrac_p(eq))
    if is_efrac(ep) and is_efrac(eq):
        return make_efrac(efrac_p(ep) * efrac_q(eq), efrac_q(ep) * efrac_p(eq))
    if is_ereal(ep) or is_ereal(eq):
        # 原文此分支调用未定义的 make_real（stub），保活原样：仅在实参为 ereal 时才会走到
        return make_real(ereal_v(ep) / ereal_v(eq))  # stub
    return None


def ediv(ep, eq):
    return simplify_efrac(ediv_basic(ep, eq))


# ==========================================
# 入口
# ==========================================

# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
cas_pass = 0
cas_fail = 0


def cas_check(ok, name, expected, actual):
    global cas_pass, cas_fail
    if ok:
        cas_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        cas_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def cas_summary():
    display("PASS: ")
    display(cas_pass)
    display("  FAIL: ")
    display(cas_fail)
    newline()


def run():
    global cas_pass, cas_fail
    cas_pass = 0
    cas_fail = 0

    # d/dx[ x^3 - x^2 - (-2x) - 100 ] = 3x^2 - 2x + 2
    cas_d1 = simplify(D(["lambda", ["x"],
                         ["-",
                          ["-",
                           ["-", ["*", "x", ["*", "x", "x"]], ["*", "x", "x"]],
                           ["*", -2, "x"]],
                          100]]))
    display("d/dx[ x^3 - x^2 - (-2x) - 100 ] = ")
    display(cas_d1)
    newline()

    # d/dx[ -x - x^2 ] = -2x - 1
    cas_d2 = simplify(D(["lambda", ["x"],
                         ["-", ["-", 0, "x"], ["*", "x", "x"]]]))
    display("d/dx[ -x - x^2 ] = ")
    display(cas_d2)
    newline()

    display("(1919/810) / (114/514) = ")
    ep = ediv(make_eint(1919), make_eint(810))
    eq = ediv(make_eint(114), make_eint(514))
    cas_ed = ediv(ep, eq)
    display(cas_ed)
    newline()

    cas_check(cas_d1 == ["lambda", ["x"],
                         ["+", ["*", 3, ["*", "x", "x"]],
                          ["+", ["*", -2, "x"], 2]]],
              "derivative-cubic",
              ["lambda", ["x"],
               ["+", ["*", 3, ["*", "x", "x"]], ["+", ["*", -2, "x"], 2]]], cas_d1)
    cas_check(cas_d2 == ["lambda", ["x"], ["+", ["*", -2, "x"], -1]],
              "derivative-quadratic",
              ["lambda", ["x"], ["+", ["*", -2, "x"], -1]], cas_d2)
    cas_check(cas_ed[0] == "efrac" and cas_ed[1] == 25957 and cas_ed[2] == 2430,
              "rational-division", ["efrac", 25957, 2430], cas_ed)
    cas_summary()


if __name__ == "__main__":
    run()
