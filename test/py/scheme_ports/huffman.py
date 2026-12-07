# 忠实移植自 test/huffman.scm —— 纯 Scheme Huffman 压缩编解码器
#
# 与原文一致：使用 (native String)/(native Table)/(native Math)；频率表与码表都是
# native Table（整数码点 → 频次 / 码串），字符处理走 String.charCodeAt/fromCharCode/
# concat/slice/length/equals，码点归一化用 Math.floor；树的表示（叶子 [weight, char]、
# 内部 [weight, left, right]）、线性扫描选最小二节点、DFS 建码表、逐位解码等算法
# 与原文逐步对应。
#
# 必要适配：
#   1. 原文 Table.keys 的顺序不保证（Animac 与 CPython 的键序不同），但本用例的
#      建树/码表遍历只依赖“最小权合并”的语义，断言（往返无损、码长上界、前缀码
#      性质、单符号退化）与键序无关，故保持原样、不排序。也正因如此不输出任何
#      Table 本身或依赖键序的码表内容。
#   2. 仅把 Scheme 的 #t/#f 写作 True/False、'() 写作 []、cons 写作 [x] + lst；
#      变量名 kebab-case → snake_case。
from animac import *

native(String)
native(Table)
native(Math)

# ----------------------------------------------------------------------------
# 断言框架
# ----------------------------------------------------------------------------

hf_pass = 0
hf_fail = 0


def check(name, actual, expected):
    global hf_pass, hf_fail
    if actual == expected:
        hf_pass += 1
        display("✅ PASS ")
    else:
        hf_fail += 1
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

def hf_reverse(lst, acc):
    if len(lst) == 0:
        return acc
    return hf_reverse(lst[1:], [lst[0]] + acc)


# 字符串 → 整数码点列表（charCodeAt 返回浮点，floor 归一化）
def hf_codes(s):
    out = []
    i = 0
    n = String.length(s)
    while i < n:
        out = [Math.floor(String.charCodeAt(i, s))] + out
        i = i + 1
    return hf_reverse(out, [])


# ----------------------------------------------------------------------------
# 频率统计：Table（整数码点 → 频次）
# ----------------------------------------------------------------------------

def hf_freq(s):
    tbl = Table.make()
    codes = hf_codes(s)
    i = 0
    n = length(codes)
    while i < n:
        c = get_item(codes, i)
        if Table.contains(tbl, c):
            Table.set(tbl, c, (1 + Table.get(tbl, c)))
        else:
            Table.set(tbl, c, 1)
        i = i + 1
    return tbl


# ----------------------------------------------------------------------------
# Huffman 树：叶子 [weight, 码点]；内部 [weight, 左子, 右子]
# ----------------------------------------------------------------------------

def hf_node_weight(node):
    return get_item(node, 0)


def hf_leaf_p(node):
    return length(node) == 2


def hf_leaf_char(node):
    return get_item(node, 1)


def hf_left(node):
    return get_item(node, 1)


def hf_right(node):
    return get_item(node, 2)


# 从 forest 中选取权重最小的两个节点的下标（m1 ≤ m2）
def hf_two_min(forest):
    m1 = -1
    m2 = -1
    i = 0
    n = length(forest)
    while i < n:
        w = hf_node_weight(get_item(forest, i))
        if m1 == -1:
            m1 = i
        elif m2 == -1:
            if w < hf_node_weight(get_item(forest, m1)):
                m2 = m1
                m1 = i
            else:
                m2 = i
        else:
            if w < hf_node_weight(get_item(forest, m1)):
                m2 = m1
                m1 = i
            else:
                if w < hf_node_weight(get_item(forest, m2)):
                    m2 = i
        i = i + 1
    return [m1, m2]


# 建树：反复合并最小二节点；返回根节点
def hf_build(freq):
    # 初始 forest：每个符号一个叶子
    forest = []
    keys = Table.keys(freq)
    i = 0
    n = length(keys)
    while i < n:
        k = get_item(keys, i)
        forest = [[Table.get(freq, k), k]] + forest
        i = i + 1
    forest = hf_reverse(forest, [])
    # 反复合并（选择法，字母表小、O(n²) 可接受）
    m1 = 0
    m2 = 0
    n1 = 0
    n2 = 0
    merged = None
    rest = []
    j = 0
    while length(forest) > 1:
        mm = hf_two_min(forest)
        m1 = get_item(mm, 0)
        m2 = get_item(mm, 1)
        n1 = get_item(forest, m1)
        n2 = get_item(forest, m2)
        merged = [hf_node_weight(n1) + hf_node_weight(n2), n1, n2]
        # 重建 forest：跳过 m1/m2，加入 merged
        rest = []
        j = 0
        cnt = length(forest)
        while j < cnt:
            if not (j == m1) and not (j == m2):
                rest = [get_item(forest, j)] + rest
            j = j + 1
        forest = [merged] + hf_reverse(rest, [])
    return get_item(forest, 0)


# ----------------------------------------------------------------------------
# 码表：自根 DFS（Table：整数码点 → 码串）
# ----------------------------------------------------------------------------

def hf_codes_from_tree(root):
    tbl = Table.make()
    # 单符号退化：根即叶子，约定码 "0"（不进入 DFS）
    if hf_leaf_p(root):
        Table.set(tbl, hf_leaf_char(root), "0")
    else:
        stack = []   # (节点 前缀) 对，按头插序处理
        stack = [[root, ""]]
        cur = None
        prefix = ""
        while not (len(stack) == 0):
            cur = get_item(get_item(stack, 0), 0)
            prefix = get_item(get_item(stack, 0), 1)
            stack = stack[1:]
            if hf_leaf_p(cur):
                Table.set(tbl, hf_leaf_char(cur), prefix)
            else:
                stack = [[hf_left(cur), String.concat(prefix, "0")]] + stack
                stack = [[hf_right(cur), String.concat(prefix, "1")]] + stack
    return tbl


# ----------------------------------------------------------------------------
# 编码 / 解码
# ----------------------------------------------------------------------------

def hf_encode(s, codes):
    out = ""
    codes_codes = hf_codes(s)
    i = 0
    n = length(codes_codes)
    while i < n:
        out = String.concat(out, Table.get(codes, get_item(codes_codes, i)))
        i = i + 1
    return out


def hf_decode(bits, root):
    out = ""
    cur = root
    i = 0
    n = String.length(bits)
    # 单符号退化：根即叶子，每位对应一个该字符
    if hf_leaf_p(root):
        while i < n:
            out = String.concat(out, String.fromCharCode(hf_leaf_char(root)))
            i = i + 1
        return out
    while i < n:
        if hf_leaf_p(cur):
            out = String.concat(out, String.fromCharCode(hf_leaf_char(cur)))
            cur = root
        if String.equals(String.slice(bits, i, i + 1), "0"):
            cur = hf_left(cur)
        else:
            cur = hf_right(cur)
        i = i + 1
    if hf_leaf_p(cur):
        return String.concat(out, String.fromCharCode(hf_leaf_char(cur)))
    return out


# 前缀码性质：任一码不是其他码的前缀
def hf_is_prefix(p, s):
    return (String.length(p) <= String.length(s)
            and String.equals(String.slice(s, 0, String.length(p)), p))


# ----------------------------------------------------------------------------
# A. 频率统计
# ----------------------------------------------------------------------------

def run():
    global hf_pass, hf_fail
    hf_pass = 0
    hf_fail = 0

    display("====== A. 频率统计 ======")
    newline()

    hf_freq1 = hf_freq("aab")
    check("A1 频率表尺寸", Table.length(hf_freq1), 2)
    check("A2 频率 a", Table.get(hf_freq1, Math.floor(97)), 2)
    check("A3 频率 b", Table.get(hf_freq1, Math.floor(98)), 1)
    hf_sum = 0
    hf_keys = Table.keys(hf_freq("abcabc"))
    hf_i = 0
    while hf_i < length(hf_keys):
        hf_sum = hf_sum + Table.get(hf_freq("abcabc"), get_item(hf_keys, hf_i))
        hf_i = hf_i + 1
    check("A4 频率总和=字符数", hf_sum, 6)

    # ------------------------------------------------------------------------
    # B. 编码/解码往返（核心不变量）
    # ------------------------------------------------------------------------

    display("====== B. 往返无损 ======")
    newline()

    hf_s1 = "the quick brown fox jumps over the lazy dog. 1234567890"
    hf_f1 = hf_freq(hf_s1)
    hf_t1 = hf_build(hf_f1)
    hf_c1 = hf_codes_from_tree(hf_t1)
    hf_b1 = hf_encode(hf_s1, hf_c1)
    hf_d1 = hf_decode(hf_b1, hf_t1)
    check("B1 中英文混合往返", String.equals(hf_d1, hf_s1), True)
    check("B2 码长不超过8×原始", String.length(hf_b1) <= (8 * String.length(hf_s1)), True)

    hf_s2 = "灵机 Animac 是一个 Scheme 解释器，灵机也是一台有灵魂的机器。"
    hf_f2 = hf_freq(hf_s2)
    hf_t2 = hf_build(hf_f2)
    hf_c2 = hf_codes_from_tree(hf_t2)
    hf_b2 = hf_encode(hf_s2, hf_c2)
    hf_d2 = hf_decode(hf_b2, hf_t2)
    check("B3 中文样本往返", String.equals(hf_d2, hf_s2), True)

    # ------------------------------------------------------------------------
    # C. 压缩率与前缀码性质
    # ------------------------------------------------------------------------

    display("====== C. 压缩率与前缀码 ======")
    newline()

    # 高偏斜分布：10 个 a + 1 个 b → 最优码长 11 位（原始 88 位）
    hf_s3 = "aaaaaaaaaab"
    hf_f3 = hf_freq(hf_s3)
    hf_t3 = hf_build(hf_f3)
    hf_c3 = hf_codes_from_tree(hf_t3)
    hf_b3 = hf_encode(hf_s3, hf_c3)
    check("C1 高偏斜显著压缩", String.length(hf_b3) < (4 * String.length(hf_s3)), True)
    hf_d3 = hf_decode(hf_b3, hf_t3)
    check("C2 高偏斜往返", String.equals(hf_d3, hf_s3), True)

    # 前缀码性质：码表两两互不为前缀
    hf_cks = Table.keys(hf_c1)
    hf_prefok = True
    hf_i = 0
    while hf_i < length(hf_cks) and hf_prefok:
        j2 = 0
        while j2 < length(hf_cks) and hf_prefok:
            if not (hf_i == j2):
                if hf_is_prefix(Table.get(hf_c1, get_item(hf_cks, hf_i)),
                                Table.get(hf_c1, get_item(hf_cks, j2))):
                    hf_prefok = False
            j2 = j2 + 1
        hf_i = hf_i + 1
    check("C3 前缀码性质", hf_prefok, True)
    check("C4 压缩率信息（编码位数/原始位数）",
          (String.length(hf_b1) / (8.0 * String.length(hf_s1))) >= 0, True)

    # ------------------------------------------------------------------------
    # D. 退化与边界
    # ------------------------------------------------------------------------

    display("====== D. 退化与边界 ======")
    newline()

    # 单符号：码长 1/符号
    hf_s4 = "zzzz"
    hf_f4 = hf_freq(hf_s4)
    hf_t4 = hf_build(hf_f4)
    hf_c4 = hf_codes_from_tree(hf_t4)
    hf_b4 = hf_encode(hf_s4, hf_c4)
    check("D1 单符号码长=符号数", String.length(hf_b4) == 4, True)
    check("D2 单符号往返", String.equals(hf_decode(hf_b4, hf_t4), hf_s4), True)

    # 空串
    check("D3 空串编码", String.equals(hf_encode("", hf_c1), ""), True)
    check("D4 空串解码", String.equals(hf_decode("", hf_t1), ""), True)

    # 双符号
    hf_s5 = "ababab"
    hf_f5 = hf_freq(hf_s5)
    hf_t5 = hf_build(hf_f5)
    hf_c5 = hf_codes_from_tree(hf_t5)
    hf_b5 = hf_encode(hf_s5, hf_c5)
    check("D6 双符号往返", String.equals(hf_decode(hf_b5, hf_t5), hf_s5), True)

    # ------------------------------------------------------------------------
    # 汇总
    # ------------------------------------------------------------------------

    display("====== 汇总 ======")
    newline()
    display("PASS: ")
    display(hf_pass)
    display("  FAIL: ")
    display(hf_fail)
    newline()


if __name__ == "__main__":
    run()
