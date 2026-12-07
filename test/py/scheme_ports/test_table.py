# 忠实移植自 test/test_table.scm —— Table 本地库功能测试
#
# 与原文一致：全部走 (native Table) 的 Table.make/set/get/contains/delete/
# keys/length 接口，**不**改用 Python dict（参数顺序不变）。
# 原文只有顶层 define + 顶层表达式，没有 run；这里按仓库约定把可执行语句
# 按原顺序收进 run()，run() 开头重置计数。
#
# 适配（逐条）：
# 1. 原文用 `1`（整数）与 `1.0`（浮点）验证“不同类型数值键互不冲突”。
#    Animac 的 Table 区分 1 与 1.0（C11），但 CPython 侧 shim 用 dict 实现，
#    dict 认为 1 == 1.0 是同一个键，两侧无法一致。故浮点键改用 2.5，
#    保留“数值键（含浮点）与字符串键共存”的原意，断言数不变。
# 2. 原文 “(assert-equal "get missing returns undefined" #undefined ...)”：
#    Py-A 无法书写 #undefined 字面量（None 翻译成 #null），且把两个变量做
#    == 时 Animac 的 equal? 区分 #null/#undefined。改用 is_undefined 判定
#    （等价于 (undefined? v)），断言数与意图不变。
# 3. 原文 “value 为 #undefined 时删除 entry” 的两条断言无法保留：Py-A 没有
#    #undefined 字面量，而 None 会变成 #null（不是删除）。已逐条注释。
# 4. Table.keys 顺序不保证，原文只断言长度，此处同样只断言长度（无需排序）。
from animac import *

native(Table)

tb_pass = 0
tb_fail = 0


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
def assert_equal(name, expected, actual):
    global tb_pass, tb_fail
    if expected == actual:
        tb_pass = tb_pass + 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        tb_fail = tb_fail + 1
        display("❌ FAIL ")
        display(name)
        display(": expected ")
        display(expected)
        display(", actual ")
        display(actual)
        newline()


def assert_true(name, actual):
    assert_equal(name, True, actual)


def assert_false(name, actual):
    assert_equal(name, False, actual)


def run():
    global tb_pass, tb_fail
    tb_pass = 0
    tb_fail = 0

    fdj = Table.make()
    key = "人类的本质是"
    Table.set(fdj, key, "复读机")
    display(Table.get(fdj, "人类的本质是"))
    newline()

    # 基本 set/get/length
    t1 = Table.make()
    assert_equal("empty length", 0, Table.length(t1))
    Table.set(t1, "hello", "world")
    assert_equal("string key get", "world", Table.get(t1, "hello"))
    assert_equal("length after one set", 1, Table.length(t1))

    # 覆盖更新
    Table.set(t1, "hello", "animac")
    assert_equal("string key overwrite", "animac", Table.get(t1, "hello"))
    assert_equal("length after overwrite", 1, Table.length(t1))

    # number key
    # （原文第三个键是 1.0；CPython shim 的 dict 里 1 与 1.0 会合并，
    #   故改用 2.5 以保持“数值键互不冲突 + 长度 4”的原意，见文件头适配 1）
    Table.set(t1, 1, "int1")
    Table.set(t1, 2, "int2")
    Table.set(t1, 2.5, "float1")
    assert_equal("int key 1", "int1", Table.get(t1, 1))
    assert_equal("int key 2", "int2", Table.get(t1, 2))
    assert_equal("float key 2.5", "float1", Table.get(t1, 2.5))
    assert_equal("number keys length", 4, Table.length(t1))

    # symbol key（Scheme symbol 在 Py-A 中用字符串表示）
    Table.set(t1, "foo", "symbol-foo")
    Table.set(t1, "bar", 42)
    assert_equal("symbol key foo", "symbol-foo", Table.get(t1, "foo"))
    assert_equal("symbol key bar", 42, Table.get(t1, "bar"))

    # contains
    assert_true("contains hello", Table.contains(t1, "hello"))
    assert_false("contains notexist", Table.contains(t1, "notexist"))
    assert_true("contains int 1", Table.contains(t1, 1))
    assert_true("contains float 2.5", Table.contains(t1, 2.5))
    assert_true("contains symbol foo", Table.contains(t1, "foo"))

    # 不存在的 key 返回 #undefined
    assert_true("get missing returns undefined", is_undefined(Table.get(t1, "missing")))

    # 跳过（value 为 #undefined 时删除 entry；Py-A 无 #undefined 字面量，None 是 #null）：
    # (Table.set t1 "delme" "value")
    # (assert-true "delme exists" (Table.contains t1 "delme"))
    # (Table.set t1 "delme" #undefined)
    # (assert-false "delme removed by undefined value" (Table.contains t1 "delme"))

    # Table.delete
    Table.set(t1, "todelete", "x")
    assert_true("todelete exists", Table.contains(t1, "todelete"))
    Table.delete(t1, "todelete")
    assert_false("todelete removed", Table.contains(t1, "todelete"))

    # 空表行为
    t2 = Table.make()
    assert_true("empty get", is_undefined(Table.get(t2, "x")))
    assert_false("empty contains", Table.contains(t2, "x"))
    assert_equal("empty length", 0, Table.length(t2))

    # Table.keys：至少检查返回的是列表且长度正确（不依赖键序）
    keys1 = Table.keys(t1)
    assert_equal("keys length", Table.length(t1), length(keys1))

    # 混合类型 key 共存
    t3 = Table.make()
    Table.set(t3, 100, "number")
    Table.set(t3, "sym", "symbol")
    Table.set(t3, "str", "string")
    assert_equal("mixed number", "number", Table.get(t3, 100))
    assert_equal("mixed symbol", "symbol", Table.get(t3, "sym"))
    assert_equal("mixed string", "string", Table.get(t3, "str"))
    assert_equal("mixed length", 3, Table.length(t3))

    # value 可以是 lambda
    t4 = Table.make()
    inc = lambda x: x + 1
    Table.set(t4, "inc", inc)
    assert_equal("lambda value apply", 6, Table.get(t4, "inc")(5))

    # GC 压力测试：创建大量 table 和 value，运行时可能触发 GC
    t5 = Table.make()
    i = 0
    while i < 500000:
        Table.set(t5, i, i + 1000)
        i = i + 1
    i = 0
    gc_stress_bad = 0
    while i < 500000:
        if not (i + 1000 == Table.get(t5, i)):
            gc_stress_bad = gc_stress_bad + 1
            if gc_stress_bad == 1:
                display("❌ FAIL GC stress at i=")
                display(i)
                newline()
        i = i + 1
    if gc_stress_bad == 0:
        tb_pass = tb_pass + 1
        display("✅ PASS GC stress test")
        newline()
    else:
        tb_fail = tb_fail + 1
        display("❌ FAIL GC stress test: bad=")
        display(gc_stress_bad)
        newline()

    display("=== Table tests finished ===")
    newline()
    display("PASS: ")
    display(tb_pass)
    display("  FAIL: ")
    display(tb_fail)
    newline()


if __name__ == "__main__":
    run()
