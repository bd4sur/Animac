# 忠实移植自 test/shudu.scm —— 解数独（语言核心 + call/cc + 列表原位操作）
#
# 与原文一致：
#   - 保留原题目盘面、RANK=9、get_cell/set_cell/show 的原位读写；
#   - 保留 check（行/列/宫冲突检测）与 solve_shudu（逐格试数 + 回溯）的原算法；
#   - 保留全部 28 条断言（可解性 + 9 行 + 9 列 + 9 宫都是 1..9 的排列）；
#   - 保留原文的 import（List 模块）。
#
# 适配（逐条）：
# 1. call/cc 早退：check 用 (call/cc (lambda (ret) … (ret #f) … #t)) 提前返回，
#    solve_shudu 用 (ret #t)/(ret #f) 提前返回。Py-A 无一等续体，改为普通
#    `return False` / `return True`（控制流完全等价，且不再需要额外帧）。
# 2. 随机：原文用 (List.shuffle RANK)（内部 Math.random）打乱候选数顺序。
#    随机解无法在 CPython 与 ./main 间逐字节对齐，故用测试内确定性 LCG
#    （Lehmer，种子 20240630）实现同构的 Fisher–Yates 洗牌，保证可复现；
#    回溯求解算法本身不变。import List 仍保留（模块机制不变），只是不再依赖
#    其随机洗牌。
# 3. 原文只 define run 而不调用；按仓库约定在 __main__ 守卫下调用 run()。
from animac import *

import list as List
RANK = 9

board = [
    [1, 2, 3, 0, 0, 0, 0, 0, 0],
    [4, 5, 6, 0, 0, 0, 0, 0, 0],
    [7, 8, 9, 0, 0, 0, 0, 0, 0],
    [0, 0, 0, 1, 2, 3, 0, 0, 0],
    [0, 0, 0, 4, 5, 6, 0, 0, 0],
    [0, 0, 0, 7, 8, 9, 0, 0, 0],
    [0, 0, 0, 0, 0, 0, 1, 2, 3],
    [0, 0, 0, 0, 0, 0, 4, 5, 6],
    [0, 0, 0, 0, 0, 0, 7, 8, 9],
]

sdh_pass = 0
sdh_fail = 0


def get_cell(b, i, j):
    return get_item(get_item(b, i), j)


def set_cell(b, i, j, n):
    set_item(get_item(b, i), j, n)


def show(b):
    i = 0
    while i < RANK:
        display("\t")
        display(get_item(b, i))
        newline()
        i = i + 1


def check(b, i, j, n):
    # 原文：(call/cc (lambda (ret) ... (ret #f) ... #t))，此处用 return False 早退
    count = 0
    # 检查行
    while count < RANK:
        if get_cell(b, i, count) == n:
            return False
        count = count + 1
    # 检查列
    count = 0
    while count < RANK:
        if get_cell(b, count, j) == n:
            return False
        count = count + 1
    # 检查所在宫格
    if i < 3:
        row_from = 0
    elif i < 6:
        row_from = 3
    elif i < 9:
        row_from = 6
    else:
        return False
    if j < 3:
        col_from = 0
    elif j < 6:
        col_from = 3
    elif j < 9:
        col_from = 6
    else:
        return False
    count_i = row_from
    count_j = col_from
    while count_i < row_from + 3:
        count_j = col_from
        while count_j < col_from + 3:
            if get_cell(b, count_i, count_j) == n:
                return False
            count_j = count_j + 1
        count_i = count_i + 1
    return True


# 测试内确定性 LCG（Lehmer），替代 (List.shuffle RANK) 内部的 Math.random
sdh_seed = 20240630


def sdh_next():
    global sdh_seed
    sdh_seed = mod(sdh_seed * 48271, 2147483647)
    return sdh_seed


# 与 list.scm 的 shuffle 同构：Fisher–Yates，返回 [0, n) 的乱序列表
def sdh_shuffle(n):
    seq = []
    count = n - 1
    while count >= 0:
        seq = [count] + seq
        count = count - 1
    res = seq
    count = n - 1
    while count > 0:
        index = Math.floor(mod(sdh_next(), count + 1))
        temp = get_item(res, count)
        set_item(res, count, get_item(res, index))
        set_item(res, index, temp)
        count = count - 1
    return res


def solve_shudu(b):
    # 原文：(call/cc (lambda (ret) ... (ret #t)/(ret #f) ... #t))
    i = 0
    j = 0
    n = 0
    while i < RANK:
        j = 0
        while j < RANK:
            if 0 == get_cell(b, i, j):
                nlist = sdh_shuffle(RANK)   # [0,RANK) 的乱序列表
                n = 0
                while n < RANK:
                    rn = 1 + get_item(nlist, n)
                    if check(b, i, j, rn):
                        set_cell(b, i, j, rn)
                        if solve_shudu(b):
                            return True
                        set_cell(b, i, j, 0)
                    n = n + 1
                return False
            j = j + 1
        i = i + 1
    return True


def sdh_check(ok, name, idx, expected, actual):
    global sdh_pass, sdh_fail
    if ok:
        sdh_pass = sdh_pass + 1
        display("✅ PASS ")
        display(name)
        display(idx)
        newline()
    else:
        sdh_fail = sdh_fail + 1
        display("❌ FAIL ")
        display(name)
        display(idx)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def sdh_summary():
    display("PASS: ")
    display(sdh_pass)
    display("  FAIL: ")
    display(sdh_fail)
    newline()


# 解的有效性判定：每行/每列/每个 3x3 宫都必须是 1..9 的排列。
def sdh_has(x, lst):
    if len(lst) == 0:
        return False
    if x == lst[0]:
        return True
    return sdh_has(x, lst[1:])


def sdh_all_1to9(lst):
    return (sdh_has(1, lst) and sdh_has(2, lst) and sdh_has(3, lst)
            and sdh_has(4, lst) and sdh_has(5, lst) and sdh_has(6, lst)
            and sdh_has(7, lst) and sdh_has(8, lst) and sdh_has(9, lst))


def sdh_col_iter(b, i, j, acc):
    if i < 0:
        return acc
    return sdh_col_iter(b, i - 1, j, [get_item(get_item(b, i), j)] + acc)


def sdh_col(b, j):
    return sdh_col_iter(b, 8, j, [])


def sdh_block_j(b, bi, bj, i, j, acc):
    if j == 3:
        return acc
    return sdh_block_j(b, bi, bj, i, j + 1,
                       [get_item(get_item(b, bi * 3 + i), bj * 3 + j)] + acc)


def sdh_block_i(b, bi, bj, i, acc):
    if i == 3:
        return acc
    return sdh_block_i(b, bi, bj, i + 1, sdh_block_j(b, bi, bj, i, 0, acc))


def sdh_block(b, bi, bj):
    return sdh_block_i(b, bi, bj, 0, [])


def run():
    global sdh_pass, sdh_fail, board, sdh_seed
    sdh_pass = 0
    sdh_fail = 0
    sdh_seed = 20240630

    b = board
    display("解数独测试：")
    newline()
    display("  注意：因问题为随机生成，在有限内存下可能因VM区耗尽而失败，此为正常现象。")
    newline()
    display("是否有解？")
    sdh_solved = solve_shudu(b)
    if sdh_solved:
        display("有解，解为：")
        newline()
        show(b)
        newline()
    else:
        display("无解。")
        newline()

    sdh_check(sdh_solved, "shudu-solvable-", 0, True, sdh_solved)
    r = 0
    while r < 9:
        sdh_check(sdh_all_1to9(get_item(b, r)), "row-", r, True, sdh_all_1to9(get_item(b, r)))
        r = r + 1
    c = 0
    while c < 9:
        sdh_check(sdh_all_1to9(sdh_col(b, c)), "col-", c, True, sdh_all_1to9(sdh_col(b, c)))
        c = c + 1
    bi = 0
    while bi < 3:
        bj = 0
        while bj < 3:
            sdh_check(sdh_all_1to9(sdh_block(b, bi, bj)),
                      "block-", bi * 10 + bj,
                      True, sdh_all_1to9(sdh_block(b, bi, bj)))
            bj = bj + 1
        bi = bi + 1
    sdh_summary()


if __name__ == "__main__":
    run()
