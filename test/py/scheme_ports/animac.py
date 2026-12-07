"""Animac native 库的 CPython 侧 shim。

移植后的用例既可以由 `./main` 翻译执行，也可以直接由 CPython 执行：
- `from animac import *` 在翻译时被忽略；在 CPython 中提供 `native`、
  `Math/String/Table/System` 以及 `mod/pow/display/newline/length/push/pop/get_item/set_item`。
- 这里的实现刻意模仿 Animac 本地库的语义（`%g` 浮点格式、59 位无符号位运算、
  C 的 round、fmod 余数、Table 缺键返回 None 等），从而让两边的输出可逐字节比较。

本文件只给 CPython 用，**不要**用翻译器翻译它。
"""
import math

# ---- 伪声明 ----
def native(x):
    return x


def _f(x):
    """Animac 的 native 数值结果：NaN -> None；整值浮点按整数打印，这里直接归一化为 int。"""
    if isinstance(x, float):
        if math.isnan(x):
            return None
        if x == int(x) and abs(x) < 2 ** 53:
            return int(x)
        return x
    return x

# ---- 数字格式（Animac 的 display / atom_to_string） ----
def _num_str(x):
    if isinstance(x, bool):
        return "#t" if x else "#f"
    if x is None:
        return "#null"
    if isinstance(x, int):
        return str(x)
    if isinstance(x, float):
        return "%g" % x
    return "#<object>"

def _disp(x):
    if isinstance(x, str):
        return x
    if isinstance(x, list):
        if len(x) == 0:
            return "'()"
        return "(" + " ".join(_disp(v) for v in x) + ")"
    return _num_str(x)

def display(x):
    print(_disp(x), end="")

def newline():
    print()

# ---- 伪内建 ----
def mod(a, b):
    return _f(math.fmod(a, b))

def pow(a, b):  # noqa: A001 - 刻意遮蔽内建，匹配 Animac 的 (pow base exp)
    return _f(math.pow(a, b))

def _index(i):
    f = float(i)
    return int(math.floor(f + 0.5)) if f >= 0 else int(math.ceil(f - 0.5))

def length(x):
    return len(x)

def push(lst, v):
    lst.append(v)

def pop(lst):
    if len(lst) == 0:
        return None
    return lst.pop()

def get_item(lst, i):
    idx = _index(i)
    if idx < 0 or idx >= len(lst):
        return None
    return lst[idx]

def set_item(lst, i, v):
    lst[_index(i)] = v

def is_list(x):
    return isinstance(x, list)

def is_atom(x):
    return not isinstance(x, list) and not isinstance(x, str)

def is_number(x):
    return isinstance(x, (int, float)) and not isinstance(x, bool)

def is_null(x):
    return x is None or (isinstance(x, list) and len(x) == 0)

def is_string(x):
    return isinstance(x, str)

def is_undefined(x):
    return x is None

# ---- Math ----
_W = 59
_MASK = (1 << _W) - 1

def _u(x):
    return int(x) & _MASK

def _shift_n(n):
    n = _u(n)
    return _W if n >= _W else n

def _bit_shl(a, n):
    n = _shift_n(n)
    return 0 if n >= _W else (_u(a) << n) & _MASK

def _bit_ashr(a, n):
    a = _u(a)
    n = _shift_n(n)
    if n >= _W:
        n = _W - 1
    if n == 0:
        r = a
    elif a & (1 << (_W - 1)):
        r = (a >> n) | (~0 << (_W - n))
    else:
        r = a >> n
    return r & _MASK

def _bit_lshr(a, n):
    n = _shift_n(n)
    return 0 if n >= _W else _u(a) >> n

def _wrap1(fn):
    return staticmethod(lambda x: _f(fn(x)))

def _wrap2(fn):
    return staticmethod(lambda a, b: _f(fn(a, b)))

class _Math:
    PI = staticmethod(lambda: math.pi)
    pow = _wrap2(math.pow)
    sqrt = _wrap1(math.sqrt)
    exp = _wrap1(math.exp)
    log = _wrap1(math.log)
    log10 = _wrap1(math.log10)
    log2 = _wrap1(math.log2)
    sin = _wrap1(math.sin)
    cos = _wrap1(math.cos)
    tan = _wrap1(math.tan)
    atan = _wrap1(math.atan)
    atan2 = _wrap2(math.atan2)
    bit_and = staticmethod(lambda a, b: _u(a) & _u(b))
    bit_or = staticmethod(lambda a, b: _u(a) | _u(b))
    bit_xor = staticmethod(lambda a, b: _u(a) ^ _u(b))
    bit_not = staticmethod(lambda a: (~_u(a)) & _MASK)
    bit_shl = staticmethod(_bit_shl)
    bit_ashr = staticmethod(_bit_ashr)
    bit_lshr = staticmethod(_bit_lshr)
    floor = staticmethod(lambda x: int(math.floor(x)))
    ceil = staticmethod(lambda x: int(math.ceil(x)))
    round = staticmethod(lambda x: int(math.floor(x + 0.5)) if x >= 0 else int(math.ceil(x - 0.5)))
    to_fixed = staticmethod(lambda x, n: _f(round(x * (10 ** int(n))) / (10 ** int(n))))
    abs = staticmethod(lambda x: _f(abs(x)))
    random = staticmethod(lambda: __import__("random").random())

Math = _Math

# ---- String ----
def _atom_to_string(x):
    """Animac 的 String.atom_to_string：字符串返回自身副本，其余原子按格式，
    容器/闭包/Table 返回空串。"""
    if isinstance(x, str):
        return x
    if isinstance(x, (bool, int, float)) or x is None:
        return _num_str(x)
    return ""

class _String:
    length = staticmethod(lambda s: _f(len(s)))
    atom_to_string = staticmethod(_atom_to_string)
    concat = staticmethod(lambda a, b: a + b)
    charCodeAt = staticmethod(lambda i, s: ord(s[_index(i)]) if 0 <= _index(i) < len(s) else 0.0)
    fromCharCode = staticmethod(lambda c: chr(int(c)))
    slice = staticmethod(lambda s, a, b: s[int(a):int(b)])
    charAt = staticmethod(lambda s, i: s[_index(i)] if 0 <= _index(i) < len(s) else "")
    equals = staticmethod(lambda a, b: a == b)
    parseNumber = staticmethod(lambda s: _parse_number(s))

    def __getattr__(self, name):
        raise AttributeError(name)

def _parse_number(s):
    try:
        v = float(s)
        return v
    except (TypeError, ValueError):
        return None

String = _String

# ---- Table ----
class _Table:
    """与 Animac Table 对应的表：字符串/数字键，缺键返回 None。"""
    def __init__(self):
        self.d = {}

    @staticmethod
    def make():
        return _Table()

    @staticmethod
    def set(t, k, v):
        t.d[k] = v

    @staticmethod
    def get(t, k):
        return t.d.get(k)

    @staticmethod
    def contains(t, k):
        return k in t.d

    @staticmethod
    def delete(t, k):
        t.d.pop(k, None)

    @staticmethod
    def keys(t):
        return list(t.d.keys())

    @staticmethod
    def length(t):
        return _f(len(t.d))

Table = _Table

# ---- System ----
import time as _time

class _System:
    timestamp = staticmethod(lambda: _f(float(_time.time() * 1000)))
    memstat = staticmethod(lambda: [0, 0, 0, 0])
    gc = staticmethod(lambda: None)
    test = staticmethod(lambda x: x)
    exit = staticmethod(lambda: (_ for _ in ()).throw(SystemExit(0)))

System = _System
