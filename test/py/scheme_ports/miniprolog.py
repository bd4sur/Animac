# 忠实移植自 test/miniprolog.scm —— 纯 Scheme 迷你 Prolog 求值器
#
# 与原文一致：使用 (native String)/(native Table)；知识库是 native Table
# （谓词名 → 事实/规则列表），合一用 walk（变量链解引用）+ unify（含复合项
# 逐元素），subst 为关联列表，求值是目标序列的 CPS 遍历，规则变量按展开深度
# 重命名（防捕获），深度上限 40。所有调试输出（[cp-...] 行）与断言保持原样。
#
# 必要适配：
#   1. 原文的断言/知识库查询写在顶层；模块机制要求 import 时无副作用，故全部
#      移入 run()（知识库 Table 在模块层创建，不产生输出）。run() 开头重置
#      PASS/FAIL 计数。
#   2. Scheme 的 symbol 与 Python str 统一用 str 表示（谓词名、变量名、字符串
#      值都是 str）；原文的 (eq? a b) 用于 symbol/字符串比较，Python 的 is 是
#      对象同一性（字符串不可靠），因此一律写作 == （值相等），语义与 eq? 一致。
#   3. '() → []、(cons a b) → [a] + b、#null → None、#t/#f → True/False；
#      kebab-case → snake_case。
#   4. 变量名 head 等保持原名；`v` 变量形式仍为 ["v", name]。
from animac import *

native(String)
native(Table)

# ----------------------------------------------------------------------------
# 断言框架
# ----------------------------------------------------------------------------

pl_pass = 0
pl_fail = 0


def check(name, actual, expected):
    global pl_pass, pl_fail
    if actual == expected:
        pl_pass += 1
        display("✅ PASS ")
    else:
        pl_fail += 1
        display("❌ FAIL ")
    display(name)
    if actual == expected:
        newline()
    else:
        display("  （期望 ")
        display(expected)
        display(" / 实际 ")
        display(actual)
        display("）")
        newline()


# ----------------------------------------------------------------------------
# 基础工具
# ----------------------------------------------------------------------------

def pl_reverse(lst, acc):
    if len(lst) == 0:
        return acc
    return pl_reverse(lst[1:], [lst[0]] + acc)


# 变量判定与访问：(v "名字")
def pl_var_p(t):
    return (is_list(t) and length(t) == 2 and get_item(t, 0) == "v"
            and String.atom_to_string(get_item(t, 1)))


def pl_var_name(t):
    return get_item(t, 1)


def pl_make_var(name):
    return ["v", name]


# ----------------------------------------------------------------------------
# subst：关联列表 (名 . 值)；walk 沿变量链解引用
# ----------------------------------------------------------------------------

def pl_lookup(name, subst):
    r = None
    i = 0
    n = length(subst)
    while i < n:
        pair = get_item(subst, i)
        if String.equals(get_item(pair, 0), name):
            r = get_item(pair, 1)
        i = i + 1
    return r


def pl_extend(name, val, subst):
    return [[name, val]] + subst


def pl_walk(t, subst):
    if pl_var_p(t):
        b = pl_lookup(pl_var_name(t), subst)
        if b == None:
            return t
        else:
            return pl_walk(b, subst)
    else:
        return t


# ----------------------------------------------------------------------------
# 合一
# ----------------------------------------------------------------------------

def pl_bind(var, val, subst):
    # 若 val 也是同名变量则不绑定（由 walk 保证不会出现）
    return pl_extend(pl_var_name(var), val, subst)


def pl_unify(a, b, subst):
    wa = pl_walk(a, subst)
    wb = pl_walk(b, subst)
    if pl_var_p(wa) and pl_var_p(wb) and String.equals(pl_var_name(wa), pl_var_name(wb)):
        return subst
    elif pl_var_p(wa):
        return pl_bind(wa, wb, subst)
    elif pl_var_p(wb):
        return pl_bind(wb, wa, subst)
    elif is_list(wa) and is_list(wb):
        if not (length(wa) == length(wb)):
            return False
        else:
            # 首元素（谓词名）为 symbol，其余逐元素合一
            if not (get_item(wa, 0) == get_item(wb, 0)):
                return False
            else:
                return pl_unify_list(wa, wb, 1, subst)
    else:
        if wa == wb:
            return subst
        else:
            return False


# 复合项逐元素合一（从下标 from 开始）
def pl_unify_list(a, b, from_, subst):
    if from_ >= length(a):
        return subst
    else:
        s2 = pl_unify(get_item(a, from_), get_item(b, from_), subst)
        if s2 == False:
            return False
        else:
            return pl_append([], pl_unify_list(a, b, from_ + 1, s2))


# ----------------------------------------------------------------------------
# 知识库
# ----------------------------------------------------------------------------

pl_facts = Table.make()
pl_rules = Table.make()


def pl_add_fact(fact):
    pred = get_item(fact, 0)
    if Table.contains(pl_facts, pred):
        Table.set(pl_facts, pred, [fact] + Table.get(pl_facts, pred))
    else:
        Table.set(pl_facts, pred, [fact])


def pl_add_rule(rule):
    pred = get_item(get_item(rule, 0), 0)
    if Table.contains(pl_rules, pred):
        Table.set(pl_rules, pred, [rule] + Table.get(pl_rules, pred))
    else:
        Table.set(pl_rules, pred, [rule])


# 列表拼接 a++b
def pl_append(a, b):
    ra = pl_reverse(a, [])
    out = b
    i = 0
    n = length(ra)
    while i < n:
        out = [get_item(ra, i)] + out
        i = i + 1
    return out


# 规则变量按展开深度重命名（防捕获）：(v "X") → (v "X@d")
def pl_rename(term, depth):
    if pl_var_p(term):
        return pl_make_var(String.concat(pl_var_name(term),
                                         String.concat("@", String.atom_to_string(depth))))
    else:
        if is_list(term):
            out = []
            i = 0
            n = length(term)
            while i < n:
                out = [pl_rename(get_item(term, i), depth)] + out
                i = i + 1
            return pl_reverse(out, [])
        else:
            return term


# ----------------------------------------------------------------------------
# 求值：CPS 遍历目标序列
#   pl-prove(goals, subst, depth, k)：全部满足时以最终 subst 调 k
# ----------------------------------------------------------------------------

pl_depth_limit = 40


# 遍历某谓词下的事实与规则
def pl_prove(goals, subst, depth, k):
    if depth > pl_depth_limit:
        return 0
    else:
        if is_null(goals):
            return k(subst)
        else:
            # 目标已在规则展开/查询时完成重命名，此处不再改名
            goal = get_item(goals, 0)
            rest = goals[1:]
            pred = get_item(goal, 0)
            display("[cp-pred]")
            display(pred)
            newline()
            display("[cp-pred-t]")
            display(pl_var_p(pred))
            newline()
            facts = None
            if Table.contains(pl_facts, pred):
                facts = Table.get(pl_facts, pred)
            else:
                facts = []
            return pl_try_facts(facts, 0, goal, subst, rest, depth, k)


# 逐条试事实，用尽后转规则
def pl_try_facts(facts, i, goal, subst, rest, depth, k):
    if i < length(facts):
        s2 = pl_unify(goal, get_item(facts, i), subst)
        if s2 == False:
            return pl_append([], pl_try_facts(facts, i + 1, goal, subst, rest, depth, k))
        else:
            # 每个匹配产生一条解路径；k 被调用后继续尝试后续事实（回溯）
            pl_prove(rest, s2, depth, k)
            return pl_append([], pl_try_facts(facts, i + 1, goal, subst, rest, depth, k))
    else:
        return pl_try_rules(pl_rules_for(get_item(goal, 0)), 0, goal, subst, rest, depth, k)


# 取某谓词的规则列表（无则空）
def pl_rules_for(pred):
    if Table.contains(pl_rules, pred):
        return Table.get(pl_rules, pred)
    else:
        return []


# 逐条试规则：头与目标合一，体目标接在 rest 前继续求值
def pl_try_rules(rules, i, goal, subst, rest, depth, k):
    if i < length(rules):
        rule = get_item(rules, i)
        renamed = pl_rename(rule, depth)
        head = get_item(renamed, 0)
        s2 = pl_unify(goal, head, subst)
        if s2 == False:
            return pl_append([], pl_try_rules(rules, i + 1, goal, subst, rest, depth, k))
        else:
            newgoals = []
            bi = 1
            bn = length(renamed)
            while bi < bn:
                newgoals = [get_item(renamed, bi)] + newgoals
                bi = bi + 1
            newgoals = pl_reverse(newgoals, [])
            allgoals = pl_append(newgoals, rest)
            pl_prove(allgoals, s2, depth + 1, k)
            return pl_append([], pl_try_rules(rules, i + 1, goal, subst, rest, depth, k))
    else:
        return 0


# ----------------------------------------------------------------------------
# 求解接口：pl-solve 返回解列表（每个解为最终 subst）
# ----------------------------------------------------------------------------

pl_solutions_tmp = []


def pl_solve(goal):
    global pl_solutions_tmp
    pl_solutions_tmp = []

    def k(s):
        global pl_solutions_tmp
        pl_solutions_tmp = [s] + pl_solutions_tmp

    pl_prove([goal], [], 0, k)
    return pl_solutions_tmp


# 从解中提取某变量的绑定值（walk 于最终 subst）
def pl_answer(varname, solution):
    return pl_walk(pl_make_var(varname), solution)


# ----------------------------------------------------------------------------
# 知识库：家族关系
# ----------------------------------------------------------------------------

def run():
    global pl_pass, pl_fail
    pl_pass = 0
    pl_fail = 0

    pl_add_fact(["parent", "tom", "bob"])
    pl_add_fact(["parent", "tom", "liz"])
    pl_add_fact(["parent", "bob", "ann"])
    pl_add_fact(["parent", "bob", "joe"])
    pl_add_fact(["parent", "ann", "kate"])

    pl_add_rule([["grandparent", ["v", "X"], ["v", "Z"]],
                 ["parent", ["v", "X"], ["v", "Y"]],
                 ["parent", ["v", "Y"], ["v", "Z"]]])
    display("[cp-r1]\n")
    pl_add_rule([["ancestor", ["v", "X"], ["v", "Y"]],
                 ["parent", ["v", "X"], ["v", "Y"]]])
    display("[cp-r2]\n")
    pl_add_rule([["ancestor", ["v", "X"], ["v", "Y"]],
                 ["parent", ["v", "X"], ["v", "Z"]],
                 ["ancestor", ["v", "Z"], ["v", "Y"]]])

    # ------------------------------------------------------------------------
    # A. 事实查询
    # ------------------------------------------------------------------------

    display("====== A. 事实查询 ======")
    newline()

    pl_r1 = pl_solve(["parent", "tom", ["v", "X"]])
    check("A1 parent(tom,X) 解数", length(pl_r1), 2)
    display("[cp-sub0]")
    display(get_item(pl_r1, 0))
    newline()
    display("[cp-a2-0]")
    display(pl_answer("X", get_item(pl_r1, 0)))
    newline()
    display("[cp-a2-1]")
    display(pl_answer("X", get_item(pl_r1, 1)))
    newline()
    check("A2 解含 bob", (String.equals(pl_answer("X", get_item(pl_r1, 0)), "bob")
                         or String.equals(pl_answer("X", get_item(pl_r1, 1)), "bob")), True)
    check("A3 解含 liz", (String.equals(pl_answer("X", get_item(pl_r1, 0)), "liz")
                         or String.equals(pl_answer("X", get_item(pl_r1, 1)), "liz")), True)
    pl_r2 = pl_solve(["parent", ["v", "X"], "bob"])
    check("A4 parent(X,bob) 解数", length(pl_r2), 1)
    check("A5 解为 tom", String.equals(pl_answer("X", get_item(pl_r2, 0)), "tom"), True)
    pl_r3 = pl_solve(["parent", "kate", ["v", "X"]])
    check("A6 无解查询", is_null(pl_r3), True)

    # ------------------------------------------------------------------------
    # B. 规则推导
    # ------------------------------------------------------------------------

    display("====== B. 规则推导 ======")
    newline()

    display("[cp-rules-n]")
    display(length(pl_rules_for("grandparent")))
    newline()
    pl_r4 = pl_solve(["grandparent", "tom", ["v", "X"]])
    check("B1 grandparent(tom,X) 解数", length(pl_r4), 2)
    check("B2 含 ann", (String.equals(pl_answer("X", get_item(pl_r4, 0)), "ann")
                       or String.equals(pl_answer("X", get_item(pl_r4, 1)), "ann")), True)
    check("B3 含 joe", (String.equals(pl_answer("X", get_item(pl_r4, 0)), "joe")
                       or String.equals(pl_answer("X", get_item(pl_r4, 1)), "joe")), True)

    # ------------------------------------------------------------------------
    # C. 递归规则（传递闭包）
    # ------------------------------------------------------------------------

    display("====== C. 递归规则 ======")
    newline()

    pl_rt = pl_solve(["parent", "tom", ["v", "Y"]])
    display("[cp-parent-tom-Y]")
    display(length(pl_rt))
    newline()
    pl_r5 = pl_solve(["ancestor", "tom", "kate"])
    check("C1 ancestor(tom,kate) 有解", not is_null(pl_r5), True)
    check("C2 解数", length(pl_r5), 1)
    pl_r6 = pl_solve(["ancestor", "kate", "tom"])
    check("C3 反向无解", is_null(pl_r6), True)
    pl_r7 = pl_solve(["ancestor", "tom", ["v", "X"]])
    check("C4 tom 全后代数（bob,liz,ann,joe,kate）", length(pl_r7), 5)

    # ------------------------------------------------------------------------
    # 汇总
    # ------------------------------------------------------------------------

    display("====== 汇总 ======")
    newline()
    display("PASS: ")
    display(pl_pass)
    display("  FAIL: ")
    display(pl_fail)
    newline()


if __name__ == "__main__":
    run()
