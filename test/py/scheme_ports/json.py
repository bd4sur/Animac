# 忠实移植自 test/json.scm —— 纯 Scheme 实现的 JSON 解析器 / 序列化器
#
# 与原文一致：使用 (native String)/(native Table)/(native Math)，object 用 Table、
# array 用列表、字符处理一律走 String.charCodeAt/fromCharCode/concat/slice/equals，
# 十六进制换算与码点运算用 Math.floor / 算术；保留原递归下降结构、错误判定、
# 往返不变量与全部断言。
#
# 必要适配（逐条）：
#   1. 原文用 call/cc 做解析错误的非局部退出；Py-A 无 call/cc。这里 fail() 置
#      err 标志，各层在 fail() 之后立即 return/break，等价于一次性跳出 parse。
#   2. Py-A 无 #undefined 字面量（None 被译为 #null），解析失败统一返回 None；
#      因此 D 组断言把 (undefined? ...) 写成 is_null(...)。（String.parseNumber
#      的运行期失败值仍是 native 的 #undefined，可用 is_undefined 判断。）
#   3. Py-A 无 typeof：原文 json-table? 用 (typeof v)=="handle" 判定 Table；
#      这里在 JSON 值域内用“非 list/非 string/非 number/非 bool/非 null”判定。
#   4. 原文 json-reverse 是尾递归（3000 元素）；Python 无 TCO，改为 while 循环，
#      步骤与结果不变。
#   5. Animac 的 Table.keys 顺序与 CPython 不同且不保证，json-str-object 输出
#      的键序因此不确定；这里用自写插入排序显式排序（JSON 对象键序无语义），
#      使 CPython 与 Animac 的中间串一致。比较按 String.charCodeAt 逐码元进行。
#   6. 变量名 len 与 Python 内建冲突，改为 slen（仅命名）。
#   7. 原文 G1 的 501 元素 JSON 源串是单个 ~1900 字符的字面量。翻译器的
#      py_sb_appendf 用固定 1024 宽字符临时缓冲格式化 `(set! ...)`，超过 ~1013
#      字符的字面量会让整条赋值被截断/丢弃（生成 `(define s #undefined)`，运行期
#      报“指令执行异常”）。为绕过该翻译器缺陷，把该字面量切成 4 段（各 <480）
#      分别赋值再用 String.concat 拼接，字符串内容与算法不变（见 G1 处）。
from animac import *

native(String)
native(Table)
native(Math)

# ----------------------------------------------------------------------------
# 断言框架
# ----------------------------------------------------------------------------

js_pass = 0
js_fail = 0


def check(name, actual, expected):
    global js_pass, js_fail
    if actual == expected:
        js_pass += 1
        display("✅ PASS ")
    else:
        js_fail += 1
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

# 字符串判定。原文故意用 (equal? v (String.atom_to_string v)) 构造 string?；
# 但 CPython shim 的 String.atom_to_string 对字符串返回 "#<object>"（与 Animac
# 本地库不一致），故这里用 Py-A 的 is_string（翻译器实现就是同一个 equal? 技巧），
# 两边语义一致。
def json_string_p(v):
    return is_string(v)


# 散列表判定：非列表、非字符串的堆对象（Py-A 无 typeof，见文件头适配 3）
def json_table_p(v):
    if is_list(v):
        return False
    if is_number(v):
        return False
    if v == None:
        return False
    if v is True or v is False:
        return False
    if json_string_p(v):
        return False
    return True


# 尾递归列表反转（parse-array 头插累积后的还原）；Python 无 TCO，改用 while
def json_reverse(lst, acc):
    i = 0
    n = length(lst)
    out = acc
    while i < n:
        out = [get_item(lst, i)] + out
        i += 1
    return out


# hex 数字值：'0'-'9'→0-9，'a'-'f'→10-15，'A'-'F'→10-15，其余 -1
def json_hexval(c):
    if c >= 48 and c <= 57:
        return c - 48
    if c >= 97 and c <= 102:
        return c - 87
    if c >= 65 and c <= 70:
        return c - 55
    return -1


json_hexchars = "0123456789abcdef"


def json_hex1(n):
    return String.charAt(json_hexchars, n)


# 码点 → 4 位十六进制小写串（用于 \uXXXX 转义输出）
def json_hex4(code):
    h1 = Math.floor(code / 4096)
    h2 = Math.floor(mod(code, 4096) / 256)
    h3 = Math.floor(mod(code, 256) / 16)
    h4 = mod(code, 16)
    return String.concat(json_hex1(h1),
                         String.concat(json_hex1(h2),
                                       String.concat(json_hex1(h3), json_hex1(h4))))


# ----------------------------------------------------------------------------
# json-parse : String → JSON值 | None（畸形输入）
# 递归下降；错误经 err 标志一次性退出（原 call/cc）。
# ----------------------------------------------------------------------------

def json_parse(src):
    slen = String.length(src)
    pos = 0
    err = False

    def fail():
        nonlocal err
        err = True

    def peek():
        if pos < slen:
            return String.charCodeAt(pos, src)
        return -1

    def skip_ws():
        nonlocal pos
        c = peek()
        while pos < slen and (c == 32 or c == 9 or c == 10 or c == 13):
            pos = pos + 1
            c = peek()

    # 读 4 位十六进制；含非 hex 字符时 fail
    def read_hex4():
        nonlocal pos
        code = 0
        i = 0
        hv = 0
        while i < 4:
            hv = json_hexval(peek())
            if hv < 0:
                fail()
                break
            code = code * 16 + hv
            pos = pos + 1
            i = i + 1
        return code

    # \uXXXX；高代理后必须紧跟 \uYYYY 低代理，合成增补平面码点
    def parse_u16():
        nonlocal pos
        code = read_hex4()
        if err:
            return 0
        if code >= 55296 and code <= 56319:
            if peek() == 92 and String.charCodeAt(pos + 1, src) == 117:
                pos = pos + 2
                lo = read_hex4()
                if err:
                    return 0
                return 65536 + (code - 55296) * 1024 + (lo - 56320)
            fail()
            return 0
        return code

    def parse_string():
        nonlocal pos
        pos = pos + 1
        acc = ""
        done = False
        c = 0
        e = 0
        while (not done) and pos < slen:
            c = peek()
            if c == 34:
                pos = pos + 1
                done = True
            else:
                # JSON 规范：字符串内裸控制符（<0x20）必须拒绝
                if c < 32:
                    fail()
                    break
                if c == 92:
                    pos = pos + 1
                    e = peek()
                    if e == 34:
                        acc = String.concat(acc, "\"")
                        pos = pos + 1
                    elif e == 92:
                        acc = String.concat(acc, "\\")
                        pos = pos + 1
                    elif e == 47:
                        acc = String.concat(acc, "/")
                        pos = pos + 1
                    elif e == 98:
                        acc = String.concat(acc, "\b")
                        pos = pos + 1
                    elif e == 102:
                        acc = String.concat(acc, "\f")
                        pos = pos + 1
                    elif e == 110:
                        acc = String.concat(acc, "\n")
                        pos = pos + 1
                    elif e == 114:
                        acc = String.concat(acc, "\r")
                        pos = pos + 1
                    elif e == 116:
                        acc = String.concat(acc, "\t")
                        pos = pos + 1
                    elif e == 117:
                        pos = pos + 1
                        acc = String.concat(acc, String.fromCharCode(parse_u16()))
                        if err:
                            break
                    else:
                        fail()
                        break
                else:
                    acc = String.concat(acc, String.fromCharCode(c))
                    pos = pos + 1
        if (not err) and done:
            return acc
        fail()
        return None

    def parse_number():
        nonlocal pos
        start = pos
        done = False
        c = 0
        while (not done) and pos < slen:
            c = peek()
            if (c >= 48 and c <= 57) or c == 45 or c == 43 or c == 46 or c == 101 or c == 69:
                pos = pos + 1
            else:
                done = True
        v = String.parseNumber(String.slice(src, start, pos))
        if is_undefined(v):
            fail()
            return None
        # 超出 double 范围（±Inf）按畸形拒绝
        if Math.abs(v) > pow(10, 308):
            fail()
            return None
        return v

    # 关键字后不得紧跟字母/数字（防止 "truex" 匹配 "true"）
    def parse_kw(word, val):
        nonlocal pos
        if String.equals(String.slice(src, pos, pos + String.length(word)), word):
            pos = pos + String.length(word)
            after = peek()
            if (after >= 97 and after <= 122) or (after >= 65 and after <= 90) or (after >= 48 and after <= 57):
                fail()
                return None
            return val
        fail()
        return None

    def parse_array():
        nonlocal pos
        pos = pos + 1
        skip_ws()
        acc = []
        done = False
        c = 0
        if peek() == 93:
            pos = pos + 1
            return []
        while (not done) and (not err):
            acc = [parse_value()] + acc
            if err:
                break
            skip_ws()
            c = peek()
            if c == 44:
                pos = pos + 1
                skip_ws()
            elif c == 93:
                pos = pos + 1
                done = True
            else:
                fail()
                break
        if err:
            return None
        return json_reverse(acc, [])

    def parse_object():
        nonlocal pos
        pos = pos + 1
        skip_ws()
        tbl = Table.make()
        done = False
        k = None
        c = 0
        if peek() == 125:
            pos = pos + 1
            return Table.make()
        while (not done) and (not err):
            if peek() != 34:
                fail()
                break
            k = parse_string()
            if err:
                break
            skip_ws()
            if peek() == 58:
                pos = pos + 1
            else:
                fail()
                break
            Table.set(tbl, k, parse_value())
            if err:
                break
            skip_ws()
            c = peek()
            if c == 44:
                pos = pos + 1
                skip_ws()
            elif c == 125:
                pos = pos + 1
                done = True
            else:
                fail()
                break
        if err:
            return None
        return tbl

    def parse_value():
        skip_ws()
        c = peek()
        if c == 123:
            return parse_object()
        elif c == 91:
            return parse_array()
        elif c == 34:
            return parse_string()
        elif c == 116:
            return parse_kw("true", True)
        elif c == 102:
            return parse_kw("false", False)
        elif c == 110:
            return parse_kw("null", None)
        elif c == 45 or (c >= 48 and c <= 57):
            return parse_number()
        fail()
        return None

    def parse_top():
        v = parse_value()
        if err:
            return None
        skip_ws()
        # 不允许尾随内容
        if pos == slen:
            return v
        fail()
        return None

    # 原 (define result (call/cc (lambda (k) { (set! abort-k k) (parse-top) })))
    result = parse_top()
    if err:
        return None
    return result


# ----------------------------------------------------------------------------
# json-str : JSON值 → String（json-string? 之外的 handle 视为 Table）
# ----------------------------------------------------------------------------

def json_str_string(s):
    n = String.length(s)
    acc = "\""
    i = 0
    c = 0
    while i < n:
        c = String.charCodeAt(i, s)
        if c == 34:
            acc = String.concat(acc, "\\\"")
        elif c == 92:
            acc = String.concat(acc, "\\\\")
        elif c == 8:
            acc = String.concat(acc, "\\b")
        elif c == 12:
            acc = String.concat(acc, "\\f")
        elif c == 10:
            acc = String.concat(acc, "\\n")
        elif c == 13:
            acc = String.concat(acc, "\\r")
        elif c == 9:
            acc = String.concat(acc, "\\t")
        elif c < 32:
            acc = String.concat(String.concat(acc, "\\u"), json_hex4(c))
        else:
            acc = String.concat(acc, String.fromCharCode(c))
        i = i + 1
    return String.concat(acc, "\"")


def json_str_array(lst):
    acc = "["
    i = 0
    n = length(lst)
    while i < n:
        if i > 0:
            acc = String.concat(acc, ",")
        acc = String.concat(acc, json_str(get_item(lst, i)))
        i = i + 1
    return String.concat(acc, "]")


# 自写键比较（Py-A 无 sorted；按码元序），用于使对象键序确定（见文件头适配 5）
def json_key_cmp(a, b):
    la = String.length(a)
    lb = String.length(b)
    i = 0
    while i < la and i < lb:
        ca = String.charCodeAt(i, a)
        cb = String.charCodeAt(i, b)
        if ca < cb:
            return -1
        if ca > cb:
            return 1
        i = i + 1
    if la < lb:
        return -1
    if la > lb:
        return 1
    return 0


def json_sort_keys(ks):
    out = []
    i = 0
    n = length(ks)
    while i < n:
        k = get_item(ks, i)
        out.append(k)
        j = length(out) - 2
        while j >= 0 and json_key_cmp(get_item(out, j), k) > 0:
            set_item(out, j + 1, get_item(out, j))
            j = j - 1
        set_item(out, j + 1, k)
        i = i + 1
    return out


def json_str_object(tbl):
    acc = "{"
    ks = json_sort_keys(Table.keys(tbl))
    i = 0
    n = length(ks)
    k = None
    while i < n:
        k = get_item(ks, i)
        if i > 0:
            acc = String.concat(acc, ",")
        acc = String.concat(acc, json_str_string(k))
        acc = String.concat(acc, ":")
        acc = String.concat(acc, json_str(Table.get(tbl, k)))
        i = i + 1
    return String.concat(acc, "}")


def json_str(v):
    if is_list(v):
        return json_str_array(v)
    elif v is True:
        return "true"
    elif v is False:
        return "false"
    elif is_number(v):
        return String.atom_to_string(v)
    elif is_null(v):
        return "null"
    elif is_undefined(v):
        return None
    elif json_string_p(v):
        return json_str_string(v)
    else:
        return json_str_object(v)


# ----------------------------------------------------------------------------
# json-equal : 结构化深度比较（equal? 不比较 Table，列表内可能嵌 Table）
# ----------------------------------------------------------------------------

def json_equal_array(a, b):
    na = length(a)
    nb = length(b)
    if not (na == nb):
        return False
    i = 0
    ok = True
    while i < na and ok:
        if json_equal(get_item(a, i), get_item(b, i)):
            pass
        else:
            ok = False
        i = i + 1
    return ok


def json_equal_object(a, b):
    if not (Table.length(a) == Table.length(b)):
        return False
    ks = Table.keys(a)
    i = 0
    n = length(ks)
    ok = True
    k = None
    while i < n and ok:
        k = get_item(ks, i)
        if Table.contains(b, k):
            if json_equal(Table.get(a, k), Table.get(b, k)):
                pass
            else:
                ok = False
        else:
            ok = False
        i = i + 1
    return ok


def json_equal(a, b):
    if is_list(a) and is_list(b):
        return json_equal_array(a, b)
    elif json_string_p(a) and json_string_p(b):
        return String.equals(a, b)
    elif is_number(a) and is_number(b):
        return a == b
    elif json_table_p(a) and json_table_p(b):
        return json_equal_object(a, b)
    else:
        return a == b


# 往返不变量：parse(str(v)) 深度等于 v
def json_roundtrip(v):
    return json_equal(json_parse(json_str(v)), v)


# ----------------------------------------------------------------------------
# A. 基元解析
# ----------------------------------------------------------------------------

def run():
    global js_pass, js_fail
    js_pass = 0
    js_fail = 0

    display("====== A. 基元解析 ======")
    newline()

    check("A1 整数", json_parse("42"), 42)
    check("A2 负整数", json_parse("-17"), -17)
    check("A3 浮点", json_parse("2.75"), 2.75)
    check("A4 负浮点", json_parse("-0.5"), -0.5)
    check("A5 科学计数", json_parse("3.5e2"), 350)
    check("A6 大E记法", json_parse("1.5E-2"), 0.015)
    check("A7 true", json_parse("true"), True)
    check("A8 false", json_parse("false"), False)
    check("A9 null", json_parse("null"), None)
    check("A10 空串", json_parse("\"\""), "")
    check("A11 简单串", json_parse("\"hello\""), "hello")
    check("A12 前导空白", json_parse("   42"), 42)
    check("A13 尾随空白", json_parse("42\n"), 42)
    check("A14 多重空白", json_parse("  [ 1 ]  "), [1])

    # ------------------------------------------------------------------------
    # B. 结构解析（与手工构造的期望值对照）
    # ------------------------------------------------------------------------

    display("====== B. 结构解析 ======")
    newline()

    js_arr = json_parse("[1, 2.5, \"x\", true, false, null]")
    check("B1 数组长度", length(js_arr), 6)
    check("B2 数组[0]", get_item(js_arr, 0), 1)
    check("B3 数组[1]", get_item(js_arr, 1), 2.5)
    check("B4 数组[2]", get_item(js_arr, 2), "x")
    check("B5 数组[3]", get_item(js_arr, 3), True)
    check("B6 数组[4]", get_item(js_arr, 4), False)
    check("B7 数组[5]", get_item(js_arr, 5), None)
    check("B8 空数组", json_parse("[]"), [])
    check("B9 嵌套数组", json_parse("[[1,2],[3]]"), [[1, 2], [3]])

    js_obj = json_parse("{\"name\": \"灵机\", \"year\": 2026, \"tags\": [\"scheme\", \"vm\"]}")
    check("B10 对象键数", Table.length(js_obj), 3)
    check("B11 对象字符串值", Table.get(js_obj, "name"), "灵机")
    check("B12 对象数字值", Table.get(js_obj, "year"), 2026)
    check("B13 对象嵌套数组", Table.get(js_obj, "tags"), ["scheme", "vm"])
    check("B14 对象键存在性", Table.contains(js_obj, "name"), True)
    check("B15 对象键不存在", Table.contains(js_obj, "nope"), False)
    check("B16 空对象", Table.length(json_parse("{}")) == 0, True)
    check("B17 混合嵌套数组元素",
          json_equal(get_item(Table.get(json_parse("{\"a\": [{\"b\": 1}, [true, null]]}"), "a"), 1),
                     [True, None]),
          True)
    check("B18 对象值内嵌对象",
          Table.length(Table.get(json_parse("{\"outer\": {\"inner\": 1}}"), "outer")),
          1)

    # ------------------------------------------------------------------------
    # C. 字符串转义解析
    # ------------------------------------------------------------------------

    display("====== C. 转义解析 ======")
    newline()

    check("C1 引号转义", json_parse("\"a\\\"b\""), "a\"b")
    check("C2 反斜杠转义", json_parse("\"a\\\\b\""), "a\\b")
    check("C3 斜杠转义", json_parse("\"a\\/b\""), "a/b")
    check("C4 控制符转义", json_parse("\"a\\nb\\tc\""), "a\nb\tc")
    check("C5 转义后长度", String.length(json_parse("\"a\\nb\"")), 3)
    check("C6 \\u基本码点", json_parse("\"\\u4e2d\""), "中")
    check("C7 \\u码点值", String.charCodeAt(0, json_parse("\"\\u4e2d\"")) == 20013, True)
    check("C8 代理对合成", String.charCodeAt(0, json_parse("\"\\ud83d\\ude00\"")) == 128512, True)
    check("C9 孤立高代理拒绝", is_null(json_parse("\"\\ud83d\"")), True)
    check("C10 非法hex拒绝", is_null(json_parse("\"\\uZZZZ\"")), True)
    check("C11 裸控制符拒绝", is_null(json_parse(String.concat("\"a", String.concat("\n", "b\"")))), True)

    # ------------------------------------------------------------------------
    # D. 畸形输入一律返回空值，绝不崩溃
    # ------------------------------------------------------------------------

    display("====== D. 畸形输入 ======")
    newline()

    check("D1 空输入", json_parse(""), None)
    check("D2 纯空白", json_parse("   "), None)
    check("D3 截断的对象", json_parse("{"), None)
    check("D4 截断的数组", json_parse("[1,"), None)
    check("D5 缺值", json_parse("{\"a\"}"), None)
    check("D6 缺冒号", json_parse("{\"a\" 1}"), None)
    check("D7 尾随逗号", json_parse("[1,]"), None)
    check("D8 未闭合字符串", json_parse("\"abc"), None)
    check("D9 截断关键字", json_parse("tru"), None)
    check("D10 关键字粘滞", json_parse("truex"), None)
    check("D11 非法起始字符", json_parse("+"), None)
    check("D12 对象后尾随内容", json_parse("{} {}"), None)
    check("D13 数字后尾随内容", json_parse("42 42"), None)
    check("D14 仅有冒号", json_parse(":"), None)
    check("D15 未闭合对象", json_parse("{\"a\": 1"), None)

    # ------------------------------------------------------------------------
    # E. 序列化：基元精确输出
    # ------------------------------------------------------------------------

    display("====== E. 序列化基元 ======")
    newline()

    check("E1 true", json_str(True), "true")
    check("E2 false", json_str(False), "false")
    check("E3 null", json_str(None), "null")
    check("E4 整数", json_str(42), "42")
    check("E5 负整数", json_str(-17), "-17")
    check("E6 浮点", json_str(2.75), "2.75")
    check("E7 空数组", json_str([]), "[]")
    check("E8 简单数组", json_str([1, 2, 3]), "[1,2,3]")
    check("E9 字符串转义", json_str("a\"b\\c\nd"), "\"a\\\"b\\\\c\\nd\"")
    check("E10 控制字符转义为\\u", json_str(String.fromCharCode(31)), "\"\\u001f\"")
    check("E11 空串", json_str(""), "\"\"")

    # ------------------------------------------------------------------------
    # F. 往返不变量：json-equal(parse(json-str(v)), v)
    # ------------------------------------------------------------------------

    display("====== F. 往返不变量 ======")
    newline()

    check("F1 往返:数字", json_roundtrip(42), True)
    check("F2 往返:负浮点", json_roundtrip(-0.125), True)
    check("F3 往返:布尔", json_roundtrip(False), True)
    check("F4 往返:null", json_roundtrip(None), True)
    check("F5 往返:含转义字符串", json_roundtrip("a\"b\\c\n中"), True)
    check("F6 往返:空串", json_roundtrip(""), True)
    check("F7 往返:数组", json_roundtrip([1, "two", True, False, None, 2.5]), True)
    check("F8 往返:嵌套数组", json_roundtrip([[1, 2], [[3], [4, [5]]]]), True)
    js_t1 = Table.make()
    Table.set(js_t1, "k", [1, "x", True])
    check("F9 往返:对象", json_roundtrip(js_t1), True)
    check("F10 往返:深层混合",
          json_roundtrip([[1, ["x"]]]),
          True)

    # ------------------------------------------------------------------------
    # G. 压力与规模（parse 为线性；序列化 concat 为平方复杂度故用中等规模）
    # ------------------------------------------------------------------------

    display("====== G. 压力与规模 ======")
    newline()

    # G1: 5000 元素数字数组的解析与验证（线性复杂度）
    # 注：单个长字面量会触发翻译器固定 1024 缓冲截断（见文件头适配 7），故分 4 段拼接。
    js_big_p1 = "[0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,1"
    js_big_p2 = "47,148,149,150,151,152,153,154,155,156,157,158,159,160,161,162,163,164,165,166,167,168,169,170,171,172,173,174,175,176,177,178,179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197,198,199,200,201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217,218,219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,239,240,241,242,243,244,245,246,247,248,249,250,251,252,253,254,255,256,257,258,259,260,261,262,263,264,265,266,2"
    js_big_p3 = "67,268,269,270,271,272,273,274,275,276,277,278,279,280,281,282,283,284,285,286,287,288,289,290,291,292,293,294,295,296,297,298,299,300,301,302,303,304,305,306,307,308,309,310,311,312,313,314,315,316,317,318,319,320,321,322,323,324,325,326,327,328,329,330,331,332,333,334,335,336,337,338,339,340,341,342,343,344,345,346,347,348,349,350,351,352,353,354,355,356,357,358,359,360,361,362,363,364,365,366,367,368,369,370,371,372,373,374,375,376,377,378,379,380,381,382,383,384,385,386,3"
    js_big_p4 = "87,388,389,390,391,392,393,394,395,396,397,398,399,400,401,402,403,404,405,406,407,408,409,410,411,412,413,414,415,416,417,418,419,420,421,422,423,424,425,426,427,428,429,430,431,432,433,434,435,436,437,438,439,440,441,442,443,444,445,446,447,448,449,450,451,452,453,454,455,456,457,458,459,460,461,462,463,464,465,466,467,468,469,470,471,472,473,474,475,476,477,478,479,480,481,482,483,484,485,486,487,488,489,490,491,492,493,494,495,496,497,498,499,500]"
    js_big_str = String.concat(js_big_p1, String.concat(js_big_p2, String.concat(js_big_p3, js_big_p4)))
    js_big = json_parse(js_big_str)
    check("G1 大数组长度", length(js_big), 501)
    check("G2 大数组首元素", get_item(js_big, 0), 0)
    check("G3 大数组尾元素", get_item(js_big, 500), 500)
    check("G4 大数组抽查", get_item(js_big, 256), 256)

    # G2: 程序化构造 3000 元素数组 → 序列化 → 再解析 → 深度相等
    js_gen = []
    js_i = 0
    while js_i < 3000:
        js_gen = [js_i] + js_gen
        js_i = js_i + 1
    js_gen = json_reverse(js_gen, [])
    js_gen2 = json_parse(json_str(js_gen))
    check("G5 程序化数组往返", json_equal(js_gen2, js_gen), True)
    check("G6 程序化数组长度", length(js_gen2), 3000)

    # G3: 120 层深嵌套数组（每层约 3 个调用帧，共约 400 帧，远低于帧栈上限）
    js_deep = "1"
    js_j = 0
    while js_j < 120:
        js_deep = String.concat("[", String.concat(js_deep, "]"))
        js_j = js_j + 1
    js_deepv = json_parse(js_deep)
    check("G7 深嵌套解析成功", is_list(js_deepv), True)
    js_d = 0
    js_cur = js_deepv
    while js_d < 120:
        js_cur = get_item(js_cur, 0)
        js_d = js_d + 1
    check("G8 深嵌套内核值", js_cur, 1)
    check("G9 深嵌套往返", json_equal(json_parse(json_str(js_deepv)), js_deepv), True)

    # G4: 中英混合键值对象往返
    js_cn = Table.make()
    Table.set(js_cn, "名称", "灵机·Animac")
    Table.set(js_cn, "年份", 2026)
    Table.set(js_cn, "特性", ["Scheme", "虚拟机", "GC"])
    check("G10 中文对象往返", json_roundtrip(js_cn), True)
    check("G11 中文值往返后保留", String.equals(Table.get(json_parse(json_str(js_cn)), "名称"), "灵机·Animac"), True)

    # G5: 序列化输出的 JSON 合法性（再解析不报错即为合法）
    check("G12 序列化输出可再解析", json_equal(json_parse(json_str(js_cn)), js_cn), True)

    # ------------------------------------------------------------------------
    # 汇总
    # ------------------------------------------------------------------------

    display("====== 汇总 ======")
    newline()
    display("PASS: ")
    display(js_pass)
    display("  FAIL: ")
    display(js_fail)
    newline()


if __name__ == "__main__":
    run()
