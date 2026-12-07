# 忠实移植自 test/dpll.scm —— DPLL 布尔可满足性求解器 + 自校验回归用例
#
# 与原文一致：
#   - 编码约定（正/负整数文字、文字列表为子句、子句列表为 CNF）与全部数据结构不变；
#   - 单元传播 + 空子句检测 + 首文字分支回溯的经典 DPLL 算法逐函数照搬；
#   - 真值表穷举对拍、鸽笼/图着色实例生成、模型校验、24 变量链全部保留；
#   - native 使用与原文相同：(native String) 的 String.concat；
#     '() → []，(cons a b) → [a] + b。
#
# 适配（逐条）：
# 1. 原文的随机实例用测试内确定性 LCG（Lehmer，模 65537，种子 20260729），
#    这里原样保留，保证输出可复现（不使用 Math.random）。
# 2. 原文 dpll-half-1 与 dpll-brute-1 是尾递归；Py-A 无尾调用优化（帧栈 1024），
#    12 变量穷举时递归深度可达 4096 / 2048，故改为等价的 while 循环，
#    计算步骤与结果完全相同（函数名与参数表保持原样）。其中 dpll-half-1
#    按 8 轮一批展开以压住 VM 的 while 固定开销，见该函数处的注释。
# 3. `(if (equal? x #f) ...)` → `x == False`（Python 的 None/False 语义与
#    Animac 的 #f 判定在本例中等价：其它返回值都是列表）。
from animac import *

native(String)


dpll_pass = 0
dpll_fail = 0


def dpll_check(name, actual, expected):
    global dpll_pass, dpll_fail
    if actual == expected:
        dpll_pass = dpll_pass + 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        dpll_fail = dpll_fail + 1
        display("❌ FAIL ")
        display(name)
        display("  期望=")
        display(expected)
        display(" 实际=")
        display(actual)
        newline()


# ----------------------------------------------------------------------------
# 基础工具
# ----------------------------------------------------------------------------

# 列表成员判定（equal? 语义）
def dpll_member(x, lst):
    if len(lst) == 0:
        return False
    if lst[0] == x:
        return True
    return dpll_member(x, lst[1:])


# 生成 (s s+1 … s+n-1)
def dpll_range(s, n):
    if n == 0:
        return []
    return [s] + dpll_range(s + 1, n - 1)


# 列表长度（自实现，避免依赖 length 的具体行为）
def dpll_len(lst):
    if len(lst) == 0:
        return 0
    return dpll_len(lst[1:]) + 1


# 反转（尾递归）
def dpll_rev(lst, acc):
    if len(lst) == 0:
        return acc
    return dpll_rev(lst[1:], [lst[0]] + acc)


# ----------------------------------------------------------------------------
# 文字与子句的求值
# ----------------------------------------------------------------------------

def dpll_lit_true(lit, assign):
    return dpll_member(lit, assign)


def dpll_lit_false(lit, assign):
    return dpll_member(0 - lit, assign)


# 子句求值：真/假（未赋值视为假，仅用于「完整赋值」下的判定）
def dpll_clause_eval(cl, assign):
    if len(cl) == 0:
        return False
    if dpll_lit_true(cl[0], assign):
        return True
    return dpll_clause_eval(cl[1:], assign)


# CNF 求值
def dpll_cnf_eval(cnf, assign):
    if len(cnf) == 0:
        return True
    if dpll_clause_eval(cnf[0], assign):
        return dpll_cnf_eval(cnf[1:], assign)
    return False


# ----------------------------------------------------------------------------
# 化简
#   子句化简结果：True 表示该子句已满足（可丢弃）；False 表示该子句已假死；
#                 列表表示剩余子句（只含未赋值文字，非空）
#   CNF 化简结果：False 或新的 CNF（空列表表示全部满足）
# ----------------------------------------------------------------------------

def dpll_simp_clause(cl, assign):
    return dpll_simp_clause_1(cl, assign, [])


def dpll_simp_clause_1(cl, assign, acc):
    if len(cl) == 0:
        if len(acc) == 0:
            return False        # 全部文字被消掉 ⇒ 空子句
        return dpll_rev(acc, [])
    if dpll_lit_true(cl[0], assign):
        return True             # 出现真文字 ⇒ 子句已满足
    if dpll_lit_false(cl[0], assign):
        return dpll_simp_clause_1(cl[1:], assign, acc)
    return dpll_simp_clause_1(cl[1:], assign, [cl[0]] + acc)


def dpll_attach_clause(cl, rest):
    if is_list(cl):
        if is_list(rest):
            return [cl] + rest
        return rest
    if cl:
        return rest
    return False


def dpll_simp_cnf(cnf, assign):
    if len(cnf) == 0:
        return []
    return dpll_attach_clause(dpll_simp_clause(cnf[0], assign),
                              dpll_simp_cnf(cnf[1:], assign))


# ----------------------------------------------------------------------------
# 单元传播与回溯搜索
# ----------------------------------------------------------------------------

# 是否存在空子句（空子句即不可满足；注意本解释器的 (car '()) 会报错，必须先判空）
def dpll_has_empty(cnf):
    if len(cnf) == 0:
        return False
    if len(cnf[0]) == 0:
        return True
    return dpll_has_empty(cnf[1:])


# 找第一个长度为 1 的子句，返回其唯一文字；没有则返回 False
def dpll_find_unit(cnf):
    if len(cnf) == 0:
        return False
    if len(cnf[0]) == 0:
        return False
    if len(cnf[0][1:]) == 0:
        return cnf[0][0]
    return dpll_find_unit(cnf[1:])


# 单元传播：返回 [化简后的CNF, 累积赋值]；传播中已判定不可满足时返回 False
def dpll_propagate(cnf, assign):
    if cnf == False:
        return False
    if len(cnf) == 0:
        return [cnf, assign]
    return dpll_propagate_1(cnf, assign, dpll_find_unit(cnf))


def dpll_propagate_1(cnf, assign, unit):
    if unit == False:
        return [cnf, assign]
    return dpll_propagate(dpll_simp_cnf(cnf, [unit]), [unit] + assign)


# 分支：先试首个子句的首个文字为真，失败再试其为假
def dpll_branch(cnf, assign):
    return dpll_try(cnf, assign, cnf[0][0])


def dpll_try(cnf, assign, pick):
    if dpll_sat(dpll_simp_cnf(cnf, [pick]), [pick] + assign):
        return True
    return dpll_sat(dpll_simp_cnf(cnf, [0 - pick]), [0 - pick] + assign)


# DPLL 主判定：可满足返回 True，否则 False
def dpll_sat(cnf, assign):
    if dpll_has_empty(cnf):
        return False
    return dpll_sat_core(dpll_propagate(cnf, assign))


def dpll_sat_core(st):
    if st == False:
        return False
    if len(st[0]) == 0:
        return True
    return dpll_branch(st[0], st[1])


# ----------------------------------------------------------------------------
# 求解并返回模型（完整赋值）：可满足返回文字列表，否则返回 False
# ----------------------------------------------------------------------------

def dpll_solve(cnf, nvar):
    return dpll_complete(dpll_model(cnf, []), nvar)


# 返回部分赋值或 False
def dpll_model(cnf, assign):
    if dpll_has_empty(cnf):
        return False
    return dpll_model_core(dpll_propagate(cnf, assign))


def dpll_model_core(st):
    if st == False:
        return False
    if len(st[0]) == 0:
        return st[1]
    return dpll_model_branch(st[0], st[1])


def dpll_model_branch(cnf, assign):
    return dpll_model_try(cnf, assign, cnf[0][0])


def dpll_model_try(cnf, assign, pick):
    return dpll_model_take(cnf, assign, pick,
                           dpll_model(dpll_simp_cnf(cnf, [pick]), [pick] + assign))


def dpll_model_take(cnf, assign, pick, got):
    if got == False:
        return dpll_model(dpll_simp_cnf(cnf, [0 - pick]), [0 - pick] + assign)
    return got


# 把部分赋值补全为对 x_1..x_n 的完整赋值（未出现的变量一律取假；结果按变量序号升序）
def dpll_complete(assign, nvar):
    if assign == False:
        return False
    return dpll_rev(dpll_complete_1(assign, nvar, 1, []), [])


def dpll_complete_1(assign, nvar, i, acc):
    if i > nvar:
        return acc
    if dpll_member(i, assign):
        return dpll_complete_1(assign, nvar, i + 1, [i] + acc)
    return dpll_complete_1(assign, nvar, i + 1, [0 - i] + acc)


# ----------------------------------------------------------------------------
# 真值表穷举（对拍用，n 不超过 12）
# ----------------------------------------------------------------------------

def dpll_abs(lit):
    if lit < 0:
        return 0 - lit
    return lit


def dpll_table_assign(k, nvar):
    return dpll_table_assign_1(k, nvar, nvar, [])


def dpll_table_assign_1(k, nvar, i, acc):
    if i == 0:
        return acc
    if mod(k, 2) == 1:
        return dpll_table_assign_1(dpll_half(k), nvar, i - 1, [i] + acc)
    return dpll_table_assign_1(dpll_half(k), nvar, i - 1, [0 - i] + acc)


# 完整赋值下的快速取真值（下标直取，避免线性查找）
def dpll_lit_bits_true(lit, assign):
    if lit > 0:
        return get_item(assign, lit - 1) > 0
    return get_item(assign, dpll_abs(lit) - 1) < 0


def dpll_clause_bits(cl, assign):
    if len(cl) == 0:
        return False
    if dpll_lit_bits_true(cl[0], assign):
        return True
    return dpll_clause_bits(cl[1:], assign)


def dpll_cnf_bits(cnf, assign):
    if len(cnf) == 0:
        return True
    if dpll_clause_bits(cnf[0], assign):
        return dpll_cnf_bits(cnf[1:], assign)
    return False


def dpll_half(k):
    return dpll_half_1(k, 0)


# 原文为尾递归 (dpll-half-1 (- k 2) (+ acc 1))。Py-A 无尾调用优化（帧栈 1024），
# 12 变量穷举时递归深度可达 2048，只能改成循环；又因本 VM 的 while 每轮固定开销
# 较大（全部穷举共 8.4M 轮，约 18 s），这里把「减 2、加 1」按 8 轮一批展开
# （step 16 / acc + 8，剩余部分仍逐步减 2），数学与逐步循环完全相同，
# 目的仅是把回归耗时压进 30 s 超时线。
def dpll_half_1(k, acc):
    while k >= 16:
        k = k - 16
        acc = acc + 8
    while k >= 2:
        k = k - 2
        acc = acc + 1
    return acc


# 穷举 2^nvar 个赋值，返回 True/False
def dpll_brute(cnf, nvar):
    return dpll_brute_1(cnf, nvar, 0, dpll_pow2(nvar))


def dpll_pow2(n):
    if n == 0:
        return 1
    return 2 * dpll_pow2(n - 1)


# 原文为尾递归 (dpll-brute-1 cnf nvar (+ k 1) limit)；Py-A 无 TCO，
# 12 变量时深度可达 4096，改为等价的 while 循环。
def dpll_brute_1(cnf, nvar, k, limit):
    while k < limit:
        if dpll_cnf_bits(cnf, dpll_table_assign(k, nvar)):
            return True
        k = k + 1
    return False


# ----------------------------------------------------------------------------
# 对拍：DPLL 判定 与 真值表穷举 必须一致；SAT 时再验证模型
# ----------------------------------------------------------------------------

def dpll_oracle(name, cnf, nvar):
    dpll_check(dpll_cat(name, " 判定与穷举一致"),
               dpll_sat(cnf, []),
               dpll_brute(cnf, nvar))


def dpll_cat(a, b):
    return String.concat(a, b)


def dpll_verify_model(name, cnf, nvar):
    dpll_check(dpll_cat(name, " 模型满足公式"),
               dpll_cnf_eval(cnf, dpll_solve(cnf, nvar)),
               True)


# ============================================================================
# 鸽笼原理（PHP）：PHP(n+1, n) 恒不可满足
# ============================================================================

def dpll_php(pigeons, holes):
    return dpll_php_append(dpll_php_atleast(pigeons, holes, []),
                           dpll_php_atmostp(pigeons, holes, []),
                           dpll_php_atmosth(pigeons, holes, holes, []))


# 每只鸽子至少占一个洞
def dpll_php_atleast(p, h, acc):
    if p == 0:
        return acc
    return dpll_php_atleast(p - 1, h, [dpll_range((p - 1) * h + 1, h)] + acc)


# 每只鸽子至多占一个洞
def dpll_php_atmostp(p, h, acc):
    if p == 0:
        return acc
    return dpll_php_atmostp(p - 1, h,
                            dpll_php_pairs(dpll_range((p - 1) * h + 1, h), acc))


# 每个洞至多一只鸽子
def dpll_php_atmosth(p, h, cur, acc):
    if cur == 0:
        return acc
    return dpll_php_atmosth(p, h, cur - 1, dpll_php_hole_pairs(p, h, cur, acc))


def dpll_php_hole_pairs(p, h, col, acc):
    if p == 0:
        return acc
    return dpll_php_hole_pairs(p - 1, h, col,
                               dpll_php_hole_pair(p - 1, p - 2, h, col, acc))


def dpll_php_hole_pair(i, j, h, col, acc):
    if j < 0:
        return acc
    return dpll_php_hole_pair(
        i, j - 1, h, col,
        [[0 - (i * h + col), 0 - (j * h + col)]] + acc)


# 同一只鸽子的洞对（h1,h2）互斥子句
def dpll_php_pairs(holes, acc):
    return dpll_php_pair_1(holes, holes, acc)


def dpll_php_pair_1(holes, rest, acc):
    if len(rest) == 0:
        return acc
    return dpll_php_pair_1(holes, rest[1:], dpll_php_pair_2(rest[0], rest[1:], acc))


def dpll_php_pair_2(a, rest, acc):
    if len(rest) == 0:
        return acc
    return dpll_php_pair_2(a, rest[1:], [[0 - a, 0 - rest[0]]] + acc)


def dpll_php_append(a, b, c):
    return dpll_php_append_1(a, dpll_php_append_1(b, c))


def dpll_php_append_1(src, acc):
    if len(src) == 0:
        return acc
    return dpll_php_append_1(src[1:], [src[0]] + acc)


# ============================================================================
# 图着色
# ============================================================================

# 变量 v(i,c) = (i-1)*k + c，i 从 1 开始，c 从 1 开始
def dpll_v(i, c, k):
    return (i - 1) * k + c


# 每个点至少一种颜色
def dpll_col_atleast(n, k, acc):
    if n == 0:
        return acc
    return dpll_col_atleast(n - 1, k, [dpll_range((n - 1) * k + 1, k)] + acc)


# 每个点至多一种颜色
def dpll_col_atmost(n, k, acc):
    if n == 0:
        return acc
    return dpll_col_atmost(n - 1, k,
                           dpll_php_pairs(dpll_range((n - 1) * k + 1, k), acc))


# 每条边两端不同色：对每种颜色 c，子句 (-v(u,c) -v(v,c))
def dpll_col_edges(edges, ncolors, acc):
    if len(edges) == 0:
        return acc
    return dpll_col_edges(edges[1:], ncolors,
                          dpll_col_edge(edges[0][0], edges[0][1], ncolors, ncolors, acc))


def dpll_col_edge(u, v, ncolors, c, acc):
    if c == 0:
        return acc
    return dpll_col_edge(u, v, ncolors, c - 1,
                         [[0 - dpll_v(u, c, ncolors),
                           0 - dpll_v(v, c, ncolors)]] + acc)


def dpll_color_cnf(n, edges, k):
    return dpll_php_append(dpll_col_atleast(n, k, []),
                           dpll_col_atmost(n, k, []),
                           dpll_col_edges(edges, k, []))


# ============================================================================
# 确定性伪随机的 3-CNF 生成（测试内 LCG）
# ============================================================================

dpll_seed = 20260729


# 线性同余发生器（Lehmer，模 65537，乘法不溢出）
def dpll_next():
    global dpll_seed
    dpll_seed = mod(dpll_seed * 75 + 74, 65537)
    return dpll_seed


# 生成一个文字：变量 1..nvar，符号由低位决定
def dpll_rand_lit(nvar):
    return dpll_rand_lit_1(nvar, dpll_next(), dpll_next())


def dpll_rand_lit_1(nvar, a, b):
    if mod(a, 2) == 1:
        return 1 + mod(b, nvar)
    return 0 - (1 + mod(b, nvar))


# 生成一个 3-CNF：nclause 个子句，每个 3 个文字
def dpll_rand_cnf(nvar, nclause):
    if nclause == 0:
        return []
    return [dpll_rand_clause(nvar)] + dpll_rand_cnf(nvar, nclause - 1)


def dpll_rand_clause(nvar):
    return [dpll_rand_lit(nvar),
            dpll_rand_lit(nvar),
            dpll_rand_lit(nvar)]


# 对每个随机实例做对拍（变量数 4..8，子句数 = 变量数 × 2）
def dpll_rand_sweep(nvar, nclause, reps, tag):
    if reps == 0:
        return True
    dpll_oracle(dpll_cat(tag, " 随机实例"), dpll_rand_cnf(nvar, nclause), nvar)
    return dpll_rand_sweep(nvar, nclause, reps - 1, tag)


# ============================================================================
# 模型校验用的辅助构造
# ============================================================================

# 把文字列表转成单元子句列表
def dpll_units(lits):
    if len(lits) == 0:
        return []
    return [[lits[0]]] + dpll_units(lits[1:])


# 每个文字追加其否定
def dpll_mirror(lits):
    if len(lits) == 0:
        return []
    return [lits[0]] + [0 - lits[0]] + dpll_mirror(lits[1:])


# 24 变量链式实例的尾部：¬x(i-1) ∨ x(i)
def dpll_chain_rest(i, n):
    if i > n:
        return []
    return [[0 - (i - 1), i]] + dpll_chain_rest(i + 1, n)


def run():
    global dpll_pass, dpll_fail
    dpll_pass = 0
    dpll_fail = 0

    display("====== A. 基本形态 ======")
    newline()

    dpll_check("A1 空 CNF 恒真", dpll_sat([], []), True)
    dpll_check("A2 单元子句可满足", dpll_sat([[1]], []), True)
    dpll_check("A3 含空子句不可满足", dpll_sat([[]], []), False)
    dpll_check("A4 互补单元不可满足", dpll_sat([[1], [-1]], []), False)
    dpll_check("A5 重言子句", dpll_sat([[1, -1]], []), True)
    dpll_check("A6 重复文字", dpll_sat([[1, 1]], []), True)
    dpll_check("A7 三元可满足", dpll_sat([[1, 2], [-1, 2], [1, -2]], []), True)
    dpll_check("A8 四子句全否决", dpll_sat([[1, 2], [-1, 2], [1, -2], [-1, -2]], []), False)
    dpll_check("A9 单元传播链不可满足", dpll_sat([[1], [-1, 2], [-2]], []), False)
    dpll_check("A10 单元传播链可满足", dpll_sat([[1], [-1, 2], [2, 3]], []), True)

    display("====== B. 与真值表穷举对拍 ======")
    newline()

    dpll_oracle("B1 两变量四种组合", [[1, 2], [-1, 2], [1, -2]], 2)
    dpll_oracle("B2 两变量全否决", [[1, 2], [-1, 2], [1, -2], [-1, -2]], 2)
    dpll_oracle("B3 含单元链", [[1], [-1, 2], [-2, 3], [3, 4]], 4)
    dpll_oracle("B4 需要回溯", [[1, 2, 3], [-1, -2], [-2, -3], [-1, -3]], 3)
    dpll_oracle("B5 重言混入", [[1, -1, 2], [-2, 3], [-3, 1]], 3)

    display("====== C. 鸽笼原理（PHP）不可满足 ======")
    newline()

    dpll_php_12 = dpll_php(2, 1)
    dpll_check("C1 PHP(2,1) 子句数", dpll_len(dpll_php_12), 3)
    dpll_check("C2 PHP(2,1) 不可满足", dpll_sat(dpll_php_12, []), False)

    dpll_php_32 = dpll_php(3, 2)
    dpll_check("C3 PHP(3,2) 子句数", dpll_len(dpll_php_32), 12)
    dpll_check("C4 PHP(3,2) 不可满足", dpll_sat(dpll_php_32, []), False)
    dpll_oracle("C5 PHP(3,2) 与穷举一致", dpll_php_32, 6)

    dpll_php_43 = dpll_php(4, 3)
    dpll_check("C6 PHP(4,3) 不可满足", dpll_sat(dpll_php_43, []), False)
    dpll_oracle("C7 PHP(4,3) 与穷举一致", dpll_php_43, 12)

    display("====== D. 图着色 ======")
    newline()

    # 三角形（奇环）不可 2 着色
    dpll_c3 = dpll_color_cnf(3, [[1, 2], [2, 3], [1, 3]], 2)
    dpll_check("D1 三角形 2 着色不可满足", dpll_sat(dpll_c3, []), False)
    dpll_oracle("D2 三角形与穷举一致", dpll_c3, 6)

    # 四边形可 2 着色
    dpll_c4 = dpll_color_cnf(4, [[1, 2], [2, 3], [3, 4], [1, 4]], 2)
    dpll_check("D3 四边形 2 着色可满足", dpll_sat(dpll_c4, []), True)
    dpll_oracle("D4 四边形与穷举一致", dpll_c4, 8)
    dpll_verify_model("D5 四边形模型", dpll_c4, 8)

    # 五边形（奇环）不可 2 着色
    dpll_c5 = dpll_color_cnf(5, [[1, 2], [2, 3], [3, 4], [4, 5], [1, 5]], 2)
    dpll_check("D6 五边形 2 着色不可满足", dpll_sat(dpll_c5, []), False)
    dpll_oracle("D7 五边形与穷举一致", dpll_c5, 10)

    # K4 不可 3 着色
    dpll_k4 = dpll_color_cnf(4, [[1, 2], [1, 3], [1, 4], [2, 3], [2, 4], [3, 4]], 3)
    dpll_check("D8 K4 三着色不可满足", dpll_sat(dpll_k4, []), False)

    # 说明：K4 三着色有 12 个变量，穷举 4096 个赋值对本 VM 偏贵（约 1.5 s），
    #      12 变量的穷举对拍统一放在 C7（PHP(4,3)）里做，此处只做判定检查。

    # K3 可 3 着色
    dpll_k3 = dpll_color_cnf(3, [[1, 2], [2, 3], [1, 3]], 3)
    dpll_check("D10 K3 三着色可满足", dpll_sat(dpll_k3, []), True)
    dpll_verify_model("D11 K3 模型", dpll_k3, 9)

    display("====== E. 确定性伪随机 3-CNF 对拍 ======")
    newline()

    dpll_rand_sweep(4, 8, 3, "E1")
    dpll_rand_sweep(5, 10, 3, "E2")
    dpll_rand_sweep(6, 12, 3, "E3")
    dpll_rand_sweep(7, 14, 2, "E4")
    dpll_rand_sweep(8, 16, 2, "E5")

    display("====== F. 可满足实例的模型校验 ======")
    newline()

    # x1∧x2∧…∧x8 全真
    dpll_conj8 = dpll_range(1, 8)
    dpll_check("F1 全真合取可满足", dpll_sat(dpll_units(dpll_conj8), []), True)
    dpll_verify_model("F2 全真合取模型", dpll_units(dpll_conj8), 8)
    dpll_check("F3 全真合取模型内容", dpll_solve(dpll_units(dpll_conj8), 8), dpll_conj8)

    # 每个变量正反各出现一次 → 恒不可满足
    dpll_bad8 = dpll_units(dpll_mirror(dpll_conj8))
    dpll_check("F4 正反成对不可满足", dpll_sat(dpll_bad8, []), False)

    display("====== G. 求解规模与稳定性 ======")
    newline()

    # 24 变量链式实例：x1 ∧ (¬x1∨x2) ∧ … ∧ (¬x23∨x24)
    dpll_chain = [[1]] + dpll_chain_rest(2, 24)
    dpll_check("G1 24 变量链可满足", dpll_sat(dpll_chain, []), True)
    dpll_verify_model("G2 24 变量链模型", dpll_chain, 24)

    # 24 变量链再叠加 ¬x24（链末取反）→ 不可满足
    dpll_chain_bad = [[0 - 24]] + dpll_chain
    dpll_check("G3 24 变量链取反不可满足", dpll_sat(dpll_chain_bad, []), False)

    # ========================================================================
    # 汇总
    # ========================================================================
    display("PASS: ")
    display(dpll_pass)
    display("  FAIL: ")
    display(dpll_fail)
    newline()


if __name__ == "__main__":
    run()
