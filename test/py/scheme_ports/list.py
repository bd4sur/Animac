# 忠实移植自 test/list.scm（通用列表库 + 自测 run）
# 与原文一致：使用 (native Math) 的 floor/random，保留 bubble_sort/heap_sort 等算法。
# 说明：Scheme 的 symbol 用 Python str 表示；字符串无法与 symbol 区分，
#       故 lat? 的“字符串不是原子”用例用 ["str", "b"] 标记表示 Scheme 字符串。
from animac import *

native(Math)


def is_atom(x):
    return not is_list(x)


def lat(lst):
    if len(lst) == 0:
        return True
    if is_atom(lst[0]):
        return lat(lst[1:])
    return False


def member(x, lst):
    i = 0
    while i < len(lst):
        if lst[i] == x:
            return True
        i += 1
    return False


def rember(a, lst):
    i = 0
    while i < len(lst):
        if lst[i] == a:
            return lst[:i] + lst[i + 1:]
        i += 1
    return lst


def delete_atom(a, lst):
    out = []
    i = 0
    while i < len(lst):
        if lst[i] != a:
            out.append(lst[i])
        i += 1
    return out


def firsts(lst):
    out = []
    i = 0
    while i < len(lst):
        x = lst[i]
        if is_list(x):
            out.append(x[0])
        else:
            out.append(x)
        i += 1
    return out


def insertR(new, old, lst):
    i = 0
    while i < len(lst):
        if lst[i] == old:
            return lst[:i + 1] + [new] + lst[i + 1:]
        i += 1
    return lst


def insertL(new, old, lst):
    i = 0
    while i < len(lst):
        if lst[i] == old:
            return lst[:i] + [new] + lst[i:]
        i += 1
    return lst


def subst(new, old, lst):
    i = 0
    while i < len(lst):
        if lst[i] == old:
            return lst[:i] + [new] + lst[i + 1:]
        i += 1
    return lst


def subst2(new, o1, o2, lst):
    i = 0
    while i < len(lst):
        if lst[i] == o1 or lst[i] == o2:
            return lst[:i] + [new] + lst[i + 1:]
        i += 1
    return lst


def list_set(lst, pos, new_value):
    out = []
    i = 0
    while i < len(lst):
        if i == pos:
            out.append(new_value)
        else:
            out.append(lst[i])
        i += 1
    return out


def map(lst, f):
    out = []
    i = 0
    while i < len(lst):
        push(out, f(get_item(lst, i)))
        i += 1
    return out


def filter(lst, p):
    out = []
    i = 0
    while i < len(lst):
        if p(get_item(lst, i)):
            push(out, get_item(lst, i))
        i += 1
    return out


def reduce(lst, f, init):
    i = 0
    acc = init
    while i < len(lst):
        acc = f(get_item(lst, i), acc)
        i += 1
    return acc


def ref(lst, index):
    return get_item(lst, index)


def append(x, lst):
    # list.scm 的 append：把 x 追加到列表尾部并返回新列表
    return lst + [x]


def concat(a, b):
    return a + b


def shuffle(n):
    seq = []
    count = n - 1
    while count >= 0:
        seq = [count] + seq
        count -= 1
    res = seq
    count = n - 1
    while count > 0:
        index = Math.floor(Math.random() * (count + 1))
        temp = get_item(res, count)
        set_item(res, count, get_item(res, index))
        set_item(res, index, temp)
        count -= 1
    return res


def bubble_sort(lst, compare):
    N = length(lst)
    i = 0
    while i < N - 1:
        swapped = False
        j = 0
        while j < (N - 1) - i:
            if compare(get_item(lst, j), get_item(lst, j + 1)):
                temp = get_item(lst, j)
                set_item(lst, j, get_item(lst, j + 1))
                set_item(lst, j + 1, temp)
                swapped = True
            j += 1
        if not swapped:
            break
        i += 1


def heap_sort(lst, compare):
    def heapify(l, cmp, size, root):
        max_i = root
        left = root * 2 + 1
        right = root * 2 + 2
        if left < size and cmp(get_item(l, left), get_item(l, max_i)):
            max_i = left
        if right < size and cmp(get_item(l, right), get_item(l, max_i)):
            max_i = right
        if max_i != root:
            temp = get_item(l, root)
            set_item(l, root, get_item(l, max_i))
            set_item(l, max_i, temp)
            heapify(l, cmp, size, max_i)

    N = length(lst)
    i = int(Math.floor(N / 2)) - 1
    while i >= 0:
        heapify(lst, compare, N, i)
        i -= 1
    i = N - 1
    while i > 0:
        temp = get_item(lst, 0)
        set_item(lst, 0, get_item(lst, i))
        set_item(lst, i, temp)
        heapify(lst, compare, i, 0)
        i -= 1


lk_pass = 0
lk_fail = 0


def lk_check(ok, name, expected, actual):
    global lk_pass, lk_fail
    if ok:
        lk_pass += 1
        display("✅ PASS " + name)
        newline()
    else:
        lk_fail += 1
        display("❌ FAIL " + name + "  expected=" + str(expected) + " actual=" + str(actual))
        newline()


def run():
    global lk_pass, lk_fail
    lk_pass = 0
    lk_fail = 0
    display("通用列表操作测试（其中大多数是 The Little Schemer 书中的练习题）")
    newline()

    display("lat? 测试")
    newline()
    display("期望输出：#t #f #f")
    newline()
    display("实际输出：")
    display(lat([1, 2, 3, "a", "b"]))
    display(" ")
    display(lat([1, 2, 3, "a", ["str", "b"]]))
    display(" ")
    display(lat([1, [2], 3, ["a", "b"]]))
    newline()

    display("member? 测试")
    newline()
    display("期望输出：#t #f")
    newline()
    display("实际输出：")
    display(member("a", [1, 2, 3, "a", "b"]))
    display(" ")
    display(member("c", [1, 2, 3, "a", "b"]))
    newline()

    display("rember 测试")
    newline()
    display("期望输出：(1 2 3 b a 4 5 6)")
    newline()
    display("实际输出：")
    display(rember("a", [1, 2, 3, "a", "b", "a", 4, 5, 6]))
    newline()
    display("期望输出：(1 2 3 b 4 5 6)")
    newline()
    display("实际输出：")
    display(rember("a", [1, 2, 3, "b", 4, 5, 6]))
    newline()

    display("delete_atom 测试")
    newline()
    display("期望输出：(1 2 3 b 4 5 6)")
    newline()
    display("实际输出：")
    display(delete_atom("a", [1, 2, 3, "a", "b", "a", 4, 5, 6]))
    newline()

    display("firsts 测试")
    newline()
    display("期望输出：(1 (3) b 4)")
    newline()
    display("实际输出：")
    display(firsts([[1, 2], [[3], "a"], ["b", ["a"]], [4, 5, 6]]))
    newline()

    display("insertR 测试")
    newline()
    display("期望输出：(1 2 a hello 3 a)")
    newline()
    display("实际输出：")
    display(insertR("hello", "a", [1, 2, "a", 3, "a"]))
    newline()

    display("insertL 测试")
    newline()
    display("期望输出：(1 2 hello a 3 a)")
    newline()
    display("实际输出：")
    display(insertL("hello", "a", [1, 2, "a", 3, "a"]))
    newline()

    display("subst 测试")
    newline()
    display("期望输出：(1 2 hello 3 a)")
    newline()
    display("实际输出：")
    display(subst("hello", "a", [1, 2, "a", 3, "a"]))
    newline()

    display("subst2 测试")
    newline()
    display("期望输出：(1 2 hello a)")
    newline()
    display("实际输出：")
    display(subst2("hello", "a", 3, [1, 2, 3, "a"]))
    newline()

    display("list_set 测试")
    newline()
    display("期望输出：(10 2 3 4) (1 20 3 4) (1 2 30 4) (1 2 3 40)")
    newline()
    display("实际输出：")
    display(list_set([1, 2, 3, 4], 0, 10))
    display(" ")
    display(list_set([1, 2, 3, 4], 1, 20))
    display(" ")
    display(list_set([1, 2, 3, 4], 2, 30))
    display(" ")
    display(list_set([1, 2, 3, 4], 3, 40))
    newline()

    display("shuffle 测试")
    newline()
    display("实际输出（随机，仅显示长度）：")
    display(length(shuffle(10)))
    newline()

    display("bubble_sort 测试")
    newline()
    display("期望输出：(-3 -3 -2 -1 0 1 2 3 4 5 5 6 6 6 7 8 9)")
    newline()
    array = [6, -3, 5, 9, -2, 6, 1, 7, -3, 5, 3, 0, 4, -1, 6, 8, 2]
    bubble_sort(array, lambda x, y: x > y)
    display("实际输出：")
    display(array)
    newline()

    display("heap_sort 测试")
    newline()
    display("期望输出：(-3 -3 -2 -1 0 1 2 3 4 5 5 6 6 6 7 8 9)")
    newline()
    array = [6, -3, 5, 9, -2, 6, 1, 7, -3, 5, 3, 0, 4, -1, 6, 8, 2]
    heap_sort(array, lambda x, y: x > y)
    display("实际输出：")
    display(array)
    newline()

    sorted_ref = [-3, -3, -2, -1, 0, 1, 2, 3, 4, 5, 5, 6, 6, 6, 7, 8, 9]
    lk_check(lat([1, 2, 3, "a", "b"]), "lat?-atoms", True, lat([1, 2, 3, "a", "b"]))
    lk_check(not lat([1, 2, 3, "a", ["str", "b"]]), "lat?-string", False,
             lat([1, 2, 3, "a", ["str", "b"]]))
    lk_check(not lat([1, [2], 3, ["a", "b"]]), "lat?-nested", False,
             lat([1, [2], 3, ["a", "b"]]))
    lk_check(member("a", [1, 2, 3, "a", "b"]), "member?-hit", True,
             member("a", [1, 2, 3, "a", "b"]))
    lk_check(not member("c", [1, 2, 3, "a", "b"]), "member?-miss", False,
             member("c", [1, 2, 3, "a", "b"]))
    lk_check(rember("a", [1, 2, 3, "a", "b", "a", 4, 5, 6]) == [1, 2, 3, "b", "a", 4, 5, 6],
             "rember-first", [1, 2, 3, "b", "a", 4, 5, 6],
             rember("a", [1, 2, 3, "a", "b", "a", 4, 5, 6]))
    lk_check(rember("a", [1, 2, 3, "b", 4, 5, 6]) == [1, 2, 3, "b", 4, 5, 6],
             "rember-none", [1, 2, 3, "b", 4, 5, 6], rember("a", [1, 2, 3, "b", 4, 5, 6]))
    lk_check(delete_atom("a", [1, 2, 3, "a", "b", "a", 4, 5, 6]) == [1, 2, 3, "b", 4, 5, 6],
             "delete_atom-all", [1, 2, 3, "b", 4, 5, 6],
             delete_atom("a", [1, 2, 3, "a", "b", "a", 4, 5, 6]))
    lk_check(firsts([[1, 2], [[3], "a"], ["b", ["a"]], [4, 5, 6]]) == [1, [3], "b", 4],
             "firsts", [1, [3], "b", 4], firsts([[1, 2], [[3], "a"], ["b", ["a"]], [4, 5, 6]]))
    lk_check(insertR("hello", "a", [1, 2, "a", 3, "a"]) == [1, 2, "a", "hello", 3, "a"],
             "insertR", [1, 2, "a", "hello", 3, "a"], insertR("hello", "a", [1, 2, "a", 3, "a"]))
    lk_check(insertL("hello", "a", [1, 2, "a", 3, "a"]) == [1, 2, "hello", "a", 3, "a"],
             "insertL", [1, 2, "hello", "a", 3, "a"], insertL("hello", "a", [1, 2, "a", 3, "a"]))
    lk_check(subst("hello", "a", [1, 2, "a", 3, "a"]) == [1, 2, "hello", 3, "a"],
             "subst", [1, 2, "hello", 3, "a"], subst("hello", "a", [1, 2, "a", 3, "a"]))
    lk_check(subst2("hello", "a", 3, [1, 2, 3, "a"]) == [1, 2, "hello", "a"],
             "subst2", [1, 2, "hello", "a"], subst2("hello", "a", 3, [1, 2, 3, "a"]))
    lk_check(list_set([1, 2, 3, 4], 0, 10) == [10, 2, 3, 4], "list_set-0", [10, 2, 3, 4],
             list_set([1, 2, 3, 4], 0, 10))
    lk_check(list_set([1, 2, 3, 4], 1, 20) == [1, 20, 3, 4], "list_set-1", [1, 20, 3, 4],
             list_set([1, 2, 3, 4], 1, 20))
    lk_check(list_set([1, 2, 3, 4], 2, 30) == [1, 2, 30, 4], "list_set-2", [1, 2, 30, 4],
             list_set([1, 2, 3, 4], 2, 30))
    lk_check(list_set([1, 2, 3, 4], 3, 40) == [1, 2, 3, 40], "list_set-3", [1, 2, 3, 40],
             list_set([1, 2, 3, 4], 3, 40))
    lk_check(length(shuffle(10)) == 10, "shuffle-length", 10, length(shuffle(10)))
    lk_check(array == sorted_ref, "heap_sort", sorted_ref, array)
    lk_b = [6, -3, 5, 9, -2, 6, 1, 7, -3, 5, 3, 0, 4, -1, 6, 8, 2]
    bubble_sort(lk_b, lambda x, y: x > y)
    lk_check(lk_b == sorted_ref, "bubble_sort", sorted_ref, lk_b)
    display("PASS: " + str(lk_pass) + "  FAIL: " + str(lk_fail))
    newline()
    newline()


if __name__ == "__main__":
    run()
