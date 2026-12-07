# 忠实移植自 test/quicksort.scm
# 原文没有 (native ...) 与 (import ...)：只有 filter/concat/partition/quicksort
# 四个递归函数，这里保留完整的递归结构与谓词方式（partition 仍接收 op）。
from animac import *


def filter(f, lst):
    if length(lst) == 0:
        return []
    if f(lst[0]):
        return [lst[0]] + filter(f, lst[1:])
    return filter(f, lst[1:])


def concat(a, b):
    if length(a) == 0:
        return b
    return [a[0]] + concat(a[1:], b)


def partition(op, pivot, array):
    return filter(lambda x: True if op(x, pivot) else False, array)


def quicksort(array):
    pivot = False
    if length(array) == 0 or length(array[1:]) == 0:
        return array
    pivot = array[0]
    return concat(quicksort(partition(lambda x, y: x < y, pivot, array)),
                  concat(partition(lambda x, y: x == y, pivot, array),
                         quicksort(partition(lambda x, y: x > y, pivot, array))))


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
qs_pass = 0
qs_fail = 0


def qs_check(ok, name, expected, actual):
    global qs_pass, qs_fail
    if ok:
        qs_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        qs_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def qs_summary():
    display("PASS: ")
    display(qs_pass)
    display("  FAIL: ")
    display(qs_fail)
    newline()


def run():
    global qs_pass, qs_fail
    qs_pass = 0
    qs_fail = 0
    display("快速排序：测试验证列表操作、if、and/or等特殊结构")
    newline()
    display("期望结果：(-3 -3 -2 -1 0 1 2 3 4 5 5 6 6 6 7 8 9)")
    newline()
    qs_out = quicksort([6, -3, 5, 9, -2, 6, 1, 7, -3, 5, 3, 0, 4, -1, 6, 8, 2])
    display("实际结果：")
    display(qs_out)
    newline()
    newline()
    qs_check(qs_out == [-3, -3, -2, -1, 0, 1, 2, 3, 4, 5, 5, 6, 6, 6, 7, 8, 9],
             "quicksort-sample",
             [-3, -3, -2, -1, 0, 1, 2, 3, 4, 5, 5, 6, 6, 6, 7, 8, 9], qs_out)
    qs_summary()


if __name__ == "__main__":
    run()
