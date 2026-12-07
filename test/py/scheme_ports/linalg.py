# 忠实移植自 test/linalg.scm —— 纯 Scheme 数值线性代数库 + 自校验回归
#
# 与原文一致：
#   - 保留矩阵的“行列表”表示、全部算法步骤（部分主元高斯消元求行列式、
#     高斯-约当求逆、幂法求主特征值、先转置后点积的矩阵乘）与原地 set_item；
#   - native 使用与原文相同：(native Math) 的 Math.abs、(native String)、
#     (native System)（System.timestamp 性能段按任务要求删除）。
#
# 适配（逐条）：
# 1. 原文 G 段的 System.timestamp 计时只用于断言“乘法在有限时间内完成”
#    （G3）并打印耗时。Py-A 的计时不可复现、且耗时输出无法逐字节对齐，
#    故删除计时与 G3，只保留正确性断言 G1/G2（80×80 乘积的尺寸）。
# 2. 原文 while 循环体内的 define 是“同一 lambda 作用域内的重复 define”，
#    Py-A 里就是普通的局部赋值，语义一致；循环体在 Python 中用缩进表达。
# 3. `(if cond (set! ...) 0)` 里的 `0` 只是语句占位值，Py-A 用 if 语句表达。
# 4. `'()` → []，`cons` → 前置拼接，`la-reverse` 保持尾递归实现。
from animac import *

native(Math)
native(String)
native(System)


# ----------------------------------------------------------------------------
# 断言框架
# ----------------------------------------------------------------------------

la_pass = 0
la_fail = 0


def check(name, actual, expected):
    global la_pass, la_fail
    if actual == expected:
        la_pass = la_pass + 1
        display("✅ PASS ")
    else:
        la_fail = la_fail + 1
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


# 近似断言：actual 与 expected 的绝对差 < 1e-9
la_eps = pow(10, -9)


def check_near(name, actual, expected):
    global la_pass, la_fail
    diff = Math.abs(actual - expected)
    if diff < la_eps:
        la_pass = la_pass + 1
        display("✅ PASS ")
    else:
        la_fail = la_fail + 1
        display("❌ FAIL ")
    display(name)
    if diff < la_eps:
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

# 尾递归列表反转
def la_reverse(lst, acc):
    if len(lst) == 0:
        return acc
    return la_reverse(lst[1:], [lst[0]] + acc)


# n×n 单位阵
def la_identity(n):
    out = []
    i = 0
    j = 0
    row = []
    while i < n:
        row = []
        j = 0
        while j < n:
            if i == j:
                row = [1] + row
            else:
                row = [0] + row
            j = j + 1
        out = [la_reverse(row, [])] + out
        i = i + 1
    return la_reverse(out, [])


# r×c 零阵
def la_zero(r, c):
    out = []
    i = 0
    j = 0
    row = []
    while i < r:
        row = []
        j = 0
        while j < c:
            row = [0] + row
            j = j + 1
        out = [la_reverse(row, [])] + out
        i = i + 1
    return la_reverse(out, [])


# 深拷贝（新行对象，与原矩阵不共享任何行）
def la_copy(m):
    out = []
    i = 0
    n = length(m)
    j = 0
    nc = 0
    src = None
    row = []
    while i < n:
        src = get_item(m, i)
        row = []
        j = 0
        nc = length(src)
        while j < nc:
            row = [get_item(src, j)] + row
            j = j + 1
        out = [la_reverse(row, [])] + out
        i = i + 1
    return la_reverse(out, [])


def la_rows(m):
    return length(m)


def la_cols(m):
    return length(get_item(m, 0))


def la_ref(m, i, j):
    return get_item(get_item(m, i), j)


# 原地写：矩阵的行是堆对象，set_item 直接改行内元素
def la_set(m, i, j, v):
    set_item(get_item(m, i), j, v)


# 两矩阵逐元素最大绝对偏差（矩阵近似断言的核心）
def la_max_diff(a, b):
    md = 0
    d = 0
    i = 0
    j = 0
    n = la_rows(a)
    nc = la_cols(a)
    while i < n:
        j = 0
        while j < nc:
            d = Math.abs(la_ref(a, i, j) - la_ref(b, i, j))
            if d > md:
                md = d
            j = j + 1
        i = i + 1
    return md


# ----------------------------------------------------------------------------
# 运算
# ----------------------------------------------------------------------------

def la_add(a, b):
    out = []
    i = 0
    j = 0
    n = la_rows(a)
    nc = la_cols(a)
    row = []
    while i < n:
        row = []
        j = 0
        while j < nc:
            row = [la_ref(a, i, j) + la_ref(b, i, j)] + row
            j = j + 1
        out = [la_reverse(row, [])] + out
        i = i + 1
    return la_reverse(out, [])


def la_scale(k, m):
    out = []
    i = 0
    j = 0
    n = la_rows(m)
    nc = la_cols(m)
    row = []
    while i < n:
        row = []
        j = 0
        while j < nc:
            row = [k * la_ref(m, i, j)] + row
            j = j + 1
        out = [la_reverse(row, [])] + out
        i = i + 1
    return la_reverse(out, [])


def la_transpose(m):
    r = la_rows(m)
    c = la_cols(m)
    out = []
    i = 0
    j = 0
    row = []
    while j < c:
        row = []
        i = 0
        while i < r:
            row = [la_ref(m, i, j)] + row
            i = i + 1
        out = [la_reverse(row, [])] + out
        j = j + 1
    return la_reverse(out, [])


# 矩阵乘：先转置 b，使内积退化为两行的点积
def la_mul(a, b):
    bt = la_transpose(b)
    n = la_rows(a)
    p = la_rows(bt)
    kmax = la_cols(a)
    out = []
    i = 0
    j = 0
    k = 0
    s = 0
    ai = None
    bj = None
    row = []
    while i < n:
        ai = get_item(a, i)
        row = []
        j = 0
        while j < p:
            bj = get_item(bt, j)
            s = 0
            k = 0
            while k < kmax:
                s = s + get_item(ai, k) * get_item(bj, k)
                k = k + 1
            row = [s] + row
            j = j + 1
        out = [la_reverse(row, [])] + out
        i = i + 1
    return la_reverse(out, [])


# 矩阵 × 列向量
def la_mulvec(m, v):
    out = []
    i = 0
    j = 0
    s = 0
    n = la_rows(m)
    k = length(v)
    row = None
    while i < n:
        row = get_item(m, i)
        s = 0
        j = 0
        while j < k:
            s = s + get_item(row, j) * get_item(v, j)
            j = j + 1
        out = [s] + out
        i = i + 1
    return la_reverse(out, [])


# 向量数乘（幂法归一化用；la_scale 仅接受矩阵）
def la_scalev(k, v):
    out = []
    i = 0
    n = length(v)
    row = []
    while i < n:
        row = [k * get_item(v, i)] + row
        i = i + 1
    return la_reverse(row, [])


# ----------------------------------------------------------------------------
# 行列式（部分主元高斯消元，原地消元于副本；奇异返回 0）
# ----------------------------------------------------------------------------

def la_det(m):
    n = la_rows(m)
    a = la_copy(m)
    det = 1
    i = 0
    k = 0
    r = 0
    c = 0
    piv = 0
    pivv = 1
    factor = 0
    tmp = None
    singular = False
    while i < n and not singular:
        piv = i
        k = i + 1
        while k < n:
            if Math.abs(la_ref(a, k, i)) > Math.abs(la_ref(a, piv, i)):
                piv = k
            k = k + 1
        if Math.abs(la_ref(a, piv, i)) < pow(10, -15):
            singular = True
        else:
            if not (piv == i):
                tmp = get_item(a, piv)
                set_item(a, piv, get_item(a, i))
                set_item(a, i, tmp)
                det = 0 - det
            pivv = la_ref(a, i, i)
            det = det * pivv
            r = i + 1
            while r < n:
                factor = la_ref(a, r, i) / pivv
                c = i
                while c < n:
                    la_set(a, r, c, la_ref(a, r, c) - factor * la_ref(a, i, c))
                    c = c + 1
                r = r + 1
        i = i + 1
    if singular:
        return 0
    return det


# ----------------------------------------------------------------------------
# 逆（高斯-约当消元于 [A|I]；奇异返回 None（原文 #null））
# ----------------------------------------------------------------------------

def la_inverse(m):
    n = la_rows(m)
    a = la_copy(m)
    inv = la_identity(n)
    i = 0
    k = 0
    r = 0
    c = 0
    piv = 0
    pivv = 1
    factor = 0
    tmp = None
    tmpi = None
    singular = False
    while i < n and not singular:
        piv = i
        k = i + 1
        while k < n:
            if Math.abs(la_ref(a, k, i)) > Math.abs(la_ref(a, piv, i)):
                piv = k
            k = k + 1
        if Math.abs(la_ref(a, piv, i)) < pow(10, -15):
            singular = True
        else:
            if not (piv == i):
                tmp = get_item(a, piv)
                set_item(a, piv, get_item(a, i))
                set_item(a, i, tmp)
                tmpi = get_item(inv, piv)
                set_item(inv, piv, get_item(inv, i))
                set_item(inv, i, tmpi)
            pivv = la_ref(a, i, i)
            c = 0
            while c < n:
                la_set(a, i, c, la_ref(a, i, c) / pivv)
                la_set(inv, i, c, la_ref(inv, i, c) / pivv)
                c = c + 1
            r = 0
            while r < n:
                if not (r == i):
                    factor = la_ref(a, r, i)
                    c = 0
                    while c < n:
                        la_set(a, r, c, la_ref(a, r, c) - factor * la_ref(a, i, c))
                        la_set(inv, r, c, la_ref(inv, r, c) - factor * la_ref(inv, i, c))
                        c = c + 1
                r = r + 1
        i = i + 1
    if singular:
        return None
    return inv


# ----------------------------------------------------------------------------
# 幂法求主特征值（要求存在唯一模最大的实特征值）
# ----------------------------------------------------------------------------

def la_power_iteration(m, iters):
    n = la_rows(m)
    v = []
    w = []
    lam = 0
    mx = 0
    i = 0
    it = 0
    while i < n:
        v = [1] + v
        i = i + 1
    v = la_reverse(v, [])
    while it < iters:
        w = la_mulvec(m, v)
        mx = 0
        i = 0
        while i < n:
            if Math.abs(get_item(w, i)) > mx:
                mx = Math.abs(get_item(w, i))
            i = i + 1
        lam = mx
        v = la_scalev(1 / mx, w)
        it = it + 1
    return lam


def run():
    global la_pass, la_fail
    la_pass = 0
    la_fail = 0

    # ------------------------------------------------------------------------
    # A. 基础访问与构造
    # ------------------------------------------------------------------------

    display("====== A. 基础访问 ======")
    newline()

    la_a = [[1, 2], [3, 4]]
    check("A1 行数", la_rows(la_a), 2)
    check("A2 列数", la_cols(la_a), 2)
    check("A3 ref", la_ref(la_a, 1, 0), 3)
    la_set(la_a, 0, 0, 10)
    check("A4 set原地生效", la_ref(la_a, 0, 0), 10)
    check("A5 identity对角线", la_ref(la_identity(3), 1, 1), 1)
    check("A6 identity非对角线", la_ref(la_identity(3), 0, 1), 0)
    check("A7 zero尺寸", la_rows(la_zero(2, 5)), 2)
    la_set(la_a, 0, 0, 1)
    check("A9 原矩阵改回", la_ref(la_a, 0, 0), 1)

    # ------------------------------------------------------------------------
    # B. 转置 / 加法 / 数乘
    # ------------------------------------------------------------------------

    display("====== B. 转置与线性运算 ======")
    newline()

    check("B1 转置数值例",
          la_max_diff(la_transpose([[1, 2, 3], [4, 5, 6]]), [[1, 4], [2, 5], [3, 6]]), 0)
    check("B2 转置两次复原", la_max_diff(la_transpose(la_transpose(la_a)), la_a), 0)
    check("B3 加法数值例",
          la_max_diff(la_add([[1, 2], [3, 4]], [[10, 20], [30, 40]]),
                      [[11, 22], [33, 44]]), 0)
    check("B4 数乘数值例",
          la_max_diff(la_scale(2, [[1, -2], [3, 4]]), [[2, -4], [6, 8]]), 0)
    check("B5 单位阵乘法不变", la_max_diff(la_mul(la_a, la_identity(2)), la_a), 0)

    # ------------------------------------------------------------------------
    # C. 矩阵乘法
    # ------------------------------------------------------------------------

    display("====== C. 矩阵乘法 ======")
    newline()

    check("C1 2×2乘法数值例",
          la_max_diff(la_mul([[1, 2], [3, 4]], [[5, 6], [7, 8]]), [[19, 22], [43, 50]]), 0)
    check("C2 非方阵乘法 2×3·3×2",
          la_max_diff(la_mul([[1, 2, 3], [4, 5, 6]], [[7, 8], [9, 10], [11, 12]]),
                      [[58, 64], [139, 154]]), 0)
    check("C3 结合律 (AB)C=A(BC)",
          la_max_diff(
              la_mul(la_mul([[1, 2], [3, 4]], [[5, 6], [7, 8]]), [[9, 10], [11, 12]]),
              la_mul([[1, 2], [3, 4]],
                     la_mul([[5, 6], [7, 8]], [[9, 10], [11, 12]]))),
          0)
    check("C4 转置性质 (A·B)^T=B^T·A^T",
          la_max_diff(
              la_transpose(la_mul([[1, 2], [3, 4]], [[5, 6], [7, 8]])),
              la_mul(la_transpose([[5, 6], [7, 8]]), la_transpose([[1, 2], [3, 4]]))),
          0)
    la_v5 = la_mulvec([[1, 2], [3, 4]], [5, 6])
    check("C5 mulvec[0]", get_item(la_v5, 0), 17)
    check("C5b mulvec[1]", get_item(la_v5, 1), 39)

    # ------------------------------------------------------------------------
    # D. 行列式
    # ------------------------------------------------------------------------

    display("====== D. 行列式 ======")
    newline()

    check_near("D1 det[[1,2],[3,4]]=-2", la_det([[1, 2], [3, 4]]), -2)
    check_near("D2 det换行变号", la_det([[3, 4], [1, 2]]), 2)
    check_near("D3 det上三角=对角积", la_det([[2, 5, 7], [0, 3, 1], [0, 0, 2]]), 12)
    check_near("D4 det奇异矩阵=0", la_det([[1, 2], [2, 4]]), 0)
    check_near("D5 det 4×4",
               la_det([[2, 1, 0, 0], [1, 3, 1, 0], [0, 1, 4, 1], [0, 0, 1, 5]]), 85)

    # ------------------------------------------------------------------------
    # E. 逆与线性方程组求解
    # ------------------------------------------------------------------------

    display("====== E. 逆与求解 ======")
    newline()

    la_m = [[4, 7], [2, 6]]
    la_inv = la_inverse(la_m)
    check_near("E1 A·A⁻¹≈I", la_max_diff(la_mul(la_m, la_inv), la_identity(2)), 0)
    check_near("E2 A⁻¹·A≈I", la_max_diff(la_mul(la_inv, la_m), la_identity(2)), 0)
    check("E3 奇异矩阵逆为#null", is_null(la_inverse([[1, 2], [2, 4]])), True)

    # 解 Ax=b：x = A⁻¹·b；断言代回残差 < 1e-9
    la_b = [18, 22]
    la_x = la_mulvec(la_inv, la_b)
    la_r = la_mulvec(la_m, la_x)
    check_near("E4 解代回残差 x1", get_item(la_r, 0), 18)
    check_near("E5 解代回残差 x2", get_item(la_r, 1), 22)

    # Hilbert 4×4 病态矩阵：H[i][j]=1/(i+j+1)，条件数 ~1.5e4，考验 double 精度
    la_hm = []
    la_hi = 0
    la_hj = 0
    la_hrow = []
    while la_hi < 4:
        la_hrow = []
        la_hj = 0
        while la_hj < 4:
            la_hrow = [1 / (la_hi + la_hj + 1)] + la_hrow
            la_hj = la_hj + 1
        la_hm = [la_reverse(la_hrow, [])] + la_hm
        la_hi = la_hi + 1
    la_hm = la_reverse(la_hm, [])
    la_hinv = la_inverse(la_hm)
    check_near("E6 Hilbert4 A·A⁻¹≈I", la_max_diff(la_mul(la_hm, la_hinv), la_identity(4)), 0)

    # ------------------------------------------------------------------------
    # F. 幂法求主特征值
    # ------------------------------------------------------------------------

    display("====== F. 幂法 ======")
    newline()

    check_near("F1 幂法 diag(2,1)→2", la_power_iteration([[2, 0], [0, 1]], 64), 2)
    check_near("F2 幂法 diag(3,2,1)→3",
               la_power_iteration([[3, 0, 0], [0, 2, 0], [0, 0, 1]], 128), 3)
    check_near("F3 幂法 diag(1,5,2)→5",
               la_power_iteration([[1, 0, 0], [0, 5, 0], [0, 0, 2]], 128), 5)

    # ------------------------------------------------------------------------
    # G. 规模（原文另有 System.timestamp 计时与 G3 “乘法有限时间”断言，
    #    按任务要求删除；这里只保留规模正确性断言）
    # ------------------------------------------------------------------------

    display("====== G. 规模 ======")
    newline()

    # 程序化构造 80×80 矩阵：a[i][j] = 1 + ((i*7 + j*3) mod 5) * 0.25
    la_n = 80
    la_big = []
    la_bi = 0
    la_bj = 0
    la_brow = []
    while la_bi < la_n:
        la_brow = []
        la_bj = 0
        while la_bj < la_n:
            la_brow = [1 + 0.25 * mod(la_bi * 7 + la_bj * 3, 5)] + la_brow
            la_bj = la_bj + 1
        la_big = [la_reverse(la_brow, [])] + la_big
        la_bi = la_bi + 1
    la_big = la_reverse(la_big, [])
    check("G1 大矩阵尺寸", la_rows(la_big), 80)
    la_prod = la_mul(la_big, la_big)
    check("G2 乘积尺寸", la_rows(la_prod), 80)

    # ------------------------------------------------------------------------
    # 汇总
    # ------------------------------------------------------------------------

    display("====== 汇总 ======")
    newline()
    display("PASS: ")
    display(la_pass)
    display("  FAIL: ")
    display(la_fail)
    newline()


if __name__ == "__main__":
    run()
