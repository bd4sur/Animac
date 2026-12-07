# Python → Animac 翻译器（py2scm）设计方案

*状态：设计稿（只读研究产物，未落地代码）*
*参考实现：`src/am_js2scm.c`（JS 子集 → Scheme 文本）*
*目标语言：`doc/manual.md`（Animac 2026 C 实现）*
*本文所有"实测"结论均在本机 `./main` 上复现，探针脚本见 §附录 C*

---

## 实现状态（2026-12）

本文的设计已按 M1–M3 落地（**未改动解释器核心**：`include/animac.h`、`src/am_*.c` 中的解析/编译/运行时均未修改）。

**新增/修改文件**

```
include/am_py2scm.h      翻译器公开 API（不登记进 animac.h，保持核心不动）
src/am_py2scm.c          翻译器实现（词法/语法/作用域/类型/发射 + 内联前奏）
（运行时前奏内联在 src/am_py2scm.c 的 PY_PRELUDE[] 数组中，见 §10.5）
test/py/*.py             23 个回归用例（含 imports/ 与 errors/）
testall_py.sh            Python 子集回归（与 CPython 生成的 .expected 逐字节比对）
main.c / Makefile        宿主集成：.py 入口、--py-translate、main_amalg 链接翻译器
```

**用法**

```bash
make                                    # 构建 ./main（src/*.c 自动纳入）
./main hello.py                         # 直接运行 Python 子集程序
./main --py-translate mod.py dep.py     # 项目模式：把依赖翻译为同名 .scm
./main app.py                           # app.py 中 import mod -> 同目录 mod.scm
bash testall_py.sh                      # 回归（可选 MAIN=./main_amalg 跑 amalg 形态）
```

**已实现（与本文一致）**：字面量（含三引号/raw/转义规范化/十六进制等）、全部算术/比较/位运算/逻辑、条件表达式、`if/elif/else`、`while`、`for-in`（range 双向、字符串、字典、未知可迭代）、`break/continue`、`def`/`lambda`/嵌套函数、`return`（尾返回直出 + 非尾返回标志方案）、`global/nonlocal`、列表/字典/切片/下标/成员测试、列表推导式（IIFE）、`import`/`from ... import`/`__name__`、`assert`、`del d[k]`、`print(sep=/end=)`、字符串/列表的 `*` 重复、方法子集（list: append/extend/pop；str: split/join/upper/lower/strip/lstrip/rstrip/startswith/endswith/find/replace；dict: get/keys/values/items/pop）、内建 `len/str/repr/int/float/bool/abs/min/max/sum/any/all/range`。

**与设计稿的差异（实现期修正，均有测试覆盖）**

1. **`def` 不走“提升 + set!”**：实测发现 Animac 中“`(define f #undefined)` 后 `(set! f (lambda ...))`”会让**自递归调用**得到错误结果（`fib(2)` 得 0；直接 `(define f (lambda ...))` 正常）。因此实现改为：**首次绑定即 `def` 的名字不进提升表，在 `def` 处直接 `(define f (lambda ...))`**；后续重定义/普通赋值才用 `set!`。见 §2 C19 与 §6.2。
2. `~x` 发射为 `(- (- 0 x) 1)`（Python 语义 `-x-1`），而非 `Math.bit_not`（后者是 59 位机器字宽，`~5` 会得到 576460752303423482）。
3. 字典字面量的**超长字符串字面量键在翻译期报错**；运行期构造的超长键仍由 `Table` 抛 VM 异常（`--py-check-keys` 运行期守卫尚未实现，`am_py_options_t.check_keys` 预留）。
4. 方法接收者类型未知时，发射“运行期类型检查 + `%p_abort("TypeError: method ...")`”，而不是编译期拒绝。
5. 前奏内联在 `src/am_py2scm.c` 的 `PY_PRELUDE[]` 行数组中（不单独放 `.scm`：`src/` 会被 `Makefile` 的 `$(wildcard src/*)` 当成目标文件送进链接器，实测 `ld: syntax error`；见 §10.5）。

**尚未实现（下一步）**：REPL `.py` 模式（需改 `am_repl.c`：语言模式枚举、前奏只出一次、`prior_toplevel` 传入）、f-string、`sorted/enumerate/zip/map/filter`、异常与生成器、类、`and/or` 的短路异常语义（无异常机制）、`while/for ... else`。

### 第二轮：Scheme 用例移植与翻译器加固（2026-12）

把 `test/*.scm` 中**可移植**的用例改写为 Python 子集，作为端到端回归。
（初版移植曾用替代算法绕开 native/模块，已在“第三轮”整体重做为
**忠实移植**；本节保留问题记录，最终数字以第三轮为准。）

- 位置：`test/py/scheme_ports/`（每个模块 `<Alias>.py` + `.expected`），清单、native/import
  对照与逐文件说明见 `test/py/scheme_ports/README.md`；
- 最终规模：**27 个忠实移植模块、459 条断言** + 集成运行器 `test.py`（汇总 16 个模块），
  全部与 CPython 输出逐字节一致；
- 运行：`bash testall_py.sh`（27 个模块 + 集成运行器 + 13 个原生用例 + 10 个错误路径 = 51 项，逐项 30s 超时）；
- 不可移植的用例（`call/cc`、`dynamic-wind`、进程/队列/定时器、GC/驻留、宏、
  `System.eval`、LLM、`File`、编译器诊断矩阵）在 README 中逐条列出原因。

移植过程中定位并修复的翻译器问题（均已回归覆盖）：

| # | 问题 | 修复 |
|---|---|---|
| 1 | `return [推导式]` 触发 `failed to add defines to scope`（作用域被收集两次） | 去重 |
| 2 | 顶层 `NAME = lambda ...` 走“提升 + `set!`”会破坏部分高阶闭包调用（C19 同类，影响面比自递归更广） | 首次绑定为 `NAME = lambda` 时直接 `(define NAME (lambda ...))` |
| 3 | 运行时对输出字符串**二次反转义**（`print("a\\nb")` 打出换行） | 前奏 `%p_out` 在 display 前翻倍反斜杠；所有输出经它 |
| 4 | `repr(str)` 不转义换行/引号/反斜杠 | 前奏 `%p_repr_str` 按 CPython 规则转义 |
| 5 | 多参数 `print` 边求值边输出，副作用顺序与 Python 不同 | 有副作用时用 IIFE 先求值全部实参 |
| 6 | `match`/`case` 被当硬关键字（Python 软关键字） | 移出关键字表 |
| 7 | 未知类型切片（参数切片）被拒绝 | `%p_slice_any` 运行期分派 |
| 8 | 整数 `**` 走浮点 `pow` 丢精度 | `%p_ipow`（整数快速幂）/`%p_pow_any` |
| 9 | 嵌套函数与模块级函数同名时误报元数 | 元数检查只针对未被内层作用域遮蔽的模块 `def` |
| 10 | `list()`、`[::-1]`、`s.split()`、`s.isdigit/isalpha/isspace`、`list.sort/reverse/insert/index/count`、`d.pop(k, default)` 缺失 | 对应内建/前奏助手/方法表项 |

仍未消除的差异（不改核心无法解决）：浮点 `%g` 输出、`%`/`//` 对 >2^53 整数的精度、
59 位整数宽度、字典迭代顺序与 `1`/`1.0` 键区分、字符串键 ≤32、元组按列表表示、
递归深度上限。

### 第三轮：native 库与模块机制（忠实移植）

为解决“移植用例绕开 native/模块、用自造算法替换原文”的问题，翻译器新增了
**本地库伪调用**与配套的 CPython shim，并把全部用例改为忠实移植。

**native 库的 Python 写法**（与 JS 翻译器的 `native(Math)` 伪调用一致）：

```python
from animac import *     # 翻译时忽略；CPython 下提供 Math/String/Table/System 的 shim
native(Math)             # 与 Scheme 的 (native Math) 一一对应
native(String)
import list as List      # 文件名与 test/list.scm 一致；as 保留 Scheme 别名
import fft as FFT

display(String.length("114514"))        # -> (display (String.length "114514"))
display(String.charCodeAt(0, "0"))      # 参数顺序与 manual 一致：index 在前
display(Math.sqrt(16))                  # -> (display (Math.sqrt 16))
t = Table.make()                        # 原生 Table（不是 Python dict）
Table.set(t, "k", 41)
display(Table.get(t, "k") + 1)
```

翻译器规则：

- `native(X)` 只登记库并发射 `(native X)` 声明（模块头部），不产生运行期代码；
  `X.fn(...)` 发射为 `(X.fn ...)`，成员名**不做**名字改写（native 过程名固定）。
- 已知库：`Math/String/Table/System/LLM/File`。若 `X` 被用户变量遮蔽，则按普通变量/方法调用处理。
- `from animac import *` / `import animac` 被忽略（`animac.py` 只给 CPython 用）。
- 新增伪内建（仅当名字未被绑定）：`mod`、`pow`、`display`（自动经 `%p_out`）、`newline`、
  `length`、`push`、`pop`、`get_item`、`set_item`（→ `set_item!`）、
  `is_list/is_atom/is_number/is_null/is_string/is_undefined`
  （→ `list?/atom?/number?/null?/%p_string?/undefined?`）。
- 类型推断补充 native 返回类型（`String.concat` 等 → STR、`Math.*` → NUM、
  `Table.keys` → LIST、`Table.contains` → BOOL…），保证后续仍能直出原生内建。
- **None 的桥接**：Python 的 `None` 同时对应 `#null` 与 `#undefined`（`Table.get` 缺键、
  越界 `get_item`、`String.parseNumber` 失败都返回 `#undefined`）。因此 `x is None`、
  `x == None`、`!=`/`is not` 发射为 `%p_is_none` 判定（`#null` 或 `#undefined`）。

**CPython shim**：`test/py/scheme_ports/animac.py` 用 Python 实现
`Math/String/Table/System` 与上述伪内建，刻意模仿 Animac 语义（`%g` 数字格式、
C 的 `round`、`fmod`、59 位无符号位运算、NaN→None、Table 缺键→None 等），
使同一份 `.py` 在 CPython 与 `./main` 下输出逐字节一致。

**忠实移植范式**（见 `test/py/scheme_ports/list.py`、`fft.py`、`big_int.py`）：

- 每个 `.scm` 模块 → 同名 `.py`（与参考文件一一对应；导入用 `import <file> as <Alias>`）：
  保留顶层定义、`run()` 与
  `if __name__ == "__main__": run()`；
- 原文的每个 `(native X)`、`(import A ...)`、`(X.f ...)` 都按原样保留；
  算法逐函数移植，**不得**用替代算法（例如 BigInt 必须走 FFT、FFT 必须用
  `Math.cos/sin/PI`、JSON/MiniSQL 必须用 `Table.*`）；
- 跨模块依赖由 `testall_py.sh` 先 `--py-translate` 成 `<Alias>.scm` 再运行；
- 断言与 PASS/FAIL 汇总保留；因 Py-A 缺失的能力（call/cc、dynamic-wind、
  fork/队列/定时器、宏、LLM、File、GC/驻留）逐条注释跳过。

**重做过程中额外修复的翻译器缺陷**

| # | 缺陷 | 修复 |
|---|---|---|
| 1 | 尾返回分析误判：嵌套 `if` 里的非尾 `return` 被当作直出模式，报“内部错误：直出模式下的非尾 return” | 重写 `py_tail_ok`：非末尾语句含 `return` 一律判为非尾；只有末尾 `return` 或末尾 `if`（递归检查分支）才直出 |
| 2 | `py_sb_appendf` 固定 1024 宽字符缓冲：超过 ~1013 字符的赋值（长字符串字面量）整条被截断/丢弃 | 改为动态扩容重试（malloc + vswprintf 循环） |
| 3 | `None` 与 `#undefined` 不等：`Table.get` 缺键、`String.parseNumber` 失败在 Animac 是 `#undefined`，Python 侧是 `None` | 新增 `%p_is_none`（`#null` 或 `#undefined`）用于 `x is None`/`== None`；变量间 `==`/`!=` 在操作数类型未知或为 None 时改用 `%p_equal`（两者视为相等） |
| 4 | CPython shim 空表显示为 `()`（Animac 为 `'()`），`String.atom_to_string("x")` 返回 `#<object>` | shim 按 Animac 语义修正（空表 `'()`、字符串返回自身、容器返回空串） |

**与原始 Scheme 实现对拍**：对原文定义了 `run` 的模块，用
`(import Alias "x.scm") (Alias.run)` 运行原实现，与移植的 `.expected` 比较：
13 个模块（big_int/brainfuck/calculator/calendar/cas/church_encoding/factorial/
fft/interpreter/man_or_boy/quicksort/quine/tls）**逐字节一致**；仅
list（布尔显示文本）、shudu（随机源）、stack_balance（跳过 11 条不可移植断言）
存在已记录的适配差异。

**直接运行的依赖解析**：`main.c` 在加载 `.py` 入口前调用翻译器的
`am_py_last_imports()`，把同目录的 `<module>.py` 递归翻译为 `<module>.scm`
（打印 `[Py] 自动翻译依赖: …`，生成物留在源目录；测试 runner 仍会预翻译并清理）。
因此 `./main fft.py` 这类直接运行不再需要手动预翻译；缺少依赖时给出
`[Py] 缺少依赖模块 'x.scm'：同目录也没有 x.py` 的明确诊断，而不是链接器断言。

**忠实性审计**（脚本化，可复核）：对 27 个模块逐一比对原 `.scm` 的

`(native X)` 集合与移植的 `native(X)` 集合完全一致；`(import A ...)` 均保留；
原文件使用的 `Math./String./Table./System.` 调用在移植中均存在；
每个模块都有 `run()` 与 `__main__` 守卫；native 声明不一致的模块数为 **0**。

---

## 0. 结论摘要

1. **可行，且不需要改动解释器内核。** 与 JS 翻译器相同，采取"Python 源码 → Animac Scheme 文本 → 现有前端"的机械翻译路线，只在 `main.c` / `am_repl.c` 增加 `.py` 入口。
2. **必须选子集。** Python 的对象模型（类、异常、生成器、任意可哈希键、属性协议）与 Animac 的运行时差距过大；本方案定义 **Py-A 子集**：过程式 + 一等函数 + 列表/字典 + 推导式 + 模块导入，覆盖"算法题 / 脚本 / 教学 / 解释器类程序"的绝大多数代码。
3. **三个语义硬点决定架构**：
   - Python 真值（0、`""`、`[]`、`{}`、`None` 为假）≠ Animac（仅 `#f` 为假）→ 所有条件按类型插入 `%p_truthy`；
   - Python `and/or` 返回操作数本身，Animac 的 `and/or` 恒返回布尔 → 值上下文用"临时变量 + `if`"重写，条件上下文才可用 Animac `and/or`；
   - Animac 无 `let`/`apply`/变参，且**同一 lambda 区域内重复 `define` 是解析错误** → 翻译器做**作用域分析 + 名字提升**（每个名字只 `define` 一次，其后全部 `set!`）。
4. **`return` 不能照搬 JS 翻译器的做法**（JS 版只是把表达式留在体末位，不是真正的提前返回）。本方案给出三档策略：尾返回直出（保 TCO）／返回标志 + 包装循环（正确、实测开销约 0.1µs/调用）／`call/cc` 逃逸（实测约 0.9µs/调用，仅在特殊场景使用）。
5. **动态类型的降级层是可控的。** 语言没有 `string?`/`table?`，但有全类型安全的 `string?` 技巧（`equal? v (String.atom_to_string v)`，仓库 `test/syntax_torture.scm` J 节已在用）；字典用 `('%p_dict <Table>)` 包一层即可获得可判定、可取空表长度的表示。据此可以实现 `len/getitem/truthy/str/in/+` 等动态助手，并用**静态类型推断**在多数位置直出原生内建，兼顾性能。
6. **踩坑清单已固化**（§2）：`'()` 常量可变、quasiquote 的 unquote 中的 `lambda` 不会变成闭包、`import` 需限定访问、多包一层 lambda 会隐藏模块导出、字符串键 ≤32 字符、数值只有 `%g` 输出、帧栈 1024 等。

---

## 1. 范围

### 1.1 子集定位：Py-A

设计目标：**"一段典型的 Python 3 脚本，不改动即可运行"**。判据：算法/数据结构/文本处理/教学示例类代码能跑；框架/库生态类代码（`numpy`、`asyncio`、异常驱动的控制流、类继承）不在范围内。

子集分层：

| 层 | 内容 | 交付阶段 |
|---|---|---|
| L0 核心 | 字面量、算术/比较/逻辑、赋值、`if/elif/else`、`while`、`for-in`、`break/continue`、`def/return`、`print/len/str/range/int/float/bool/abs/min/max/sum/any/all`、列表、字典 | M1–M2 |
| L1 常用 | 列表/字符串/字典常用方法、列表推导式、`import`/`from ... import`、`global/nonlocal`、`__name__`、`assert`、切片、f-string | M3 |
| L2 进阶 | 字典推导式、元组解包、链式赋值、`sorted/enumerate/zip`、`tuple` 化、`is` 语义完善 | M4 |
| 不在范围 | `class`、`try/except/finally`、`raise`、`with`、`yield`/生成器、`async/await`、装饰器、`match`、`*args/**kwargs`、默认参数、关键字实参（v1）、文件 I/O、`input()`、`sys.argv`、任意可哈希键、反射 | — |

### 1.2 明确支持（v1 清单）

**字面量与表达式**

- 整数（十进制/`0x`/`0o`/`0b`/下划线分隔）、浮点（含指数）、字符串（单/双/三引号、raw、常用转义、字面量拼接）、`True`/`False`/`None`、列表字面量、字典字面量、元组字面量（按列表实现）；
- 名字、模块成员 `mod.name`（仅模块限定，不做对象属性）、下标、切片（步长 1）、调用（仅位置实参）、一元 `+ - not ~`、二元 `+ - * / // % **`、比较 `== != < <= > >=`、链式比较、`in`/`not in`、`is`/`is not`、`and`/`or`、条件表达式 `a if c else b`、`lambda`、列表推导式；
- f-string（无格式说明符、无嵌套 `{}`、无 `=`）。

**语句**

- 表达式语句；单目标赋值、链式赋值 `a = b = e`、增强赋值（含下标目标 `d[k] += v`）；`if/elif/else`；`while`；`for x in <list/str/dict/range/未知>`；`break`；`continue`；`pass`；`return [e]`；`def`（仅位置形参，无默认值）；`global`/`nonlocal`；`import mod`、`import mod as m`、`from mod import f[, g]`；`assert`；
- 模块顶层 `if __name__ == "__main__":`（由翻译器注入 `__name__`，见 §8.8）。

**内建与库映射**：见 §11 总表。

### 1.3 明确不支持（编译期报错，附行号与迁移建议）

`class`/`try`/`except`/`finally`/`raise`/`with`/`yield`/`async`/`await`/装饰器/`match`/`*args`/`**kwargs`/默认参数/关键字实参/`del`/`global`+动态创建模块属性/`input`/`open`/`sys`/`os`/`globals`/`exec`/任意精度整数。完整清单见附录 B。

> 设计取舍：**宁可在翻译期明确拒绝，也不要在运行期给出静默错误结果**。所有不支持构造在词法/语法阶段就产生 `[Py] 不支持的构造 @ 行:列: ...` 诊断。

---

## 2. 目标语言约束与对策（全部实测）

| # | 约束（现象） | 证据 | 翻译器对策 |
|---|---|---|---|
| C1 | 只有 `#f` 为假；`0`/`""`/`'()`/`#null` 皆真 | manual §4.1；`(if 0 ...)` 走真分支 | 条件统一 `(%p_truthy e)`；布尔型表达式可直出 |
| C2 | `and`/`or` 恒返回 `#t`/`#f` | manual §4.2 | 值上下文用"临时变量 + `if`"；条件上下文才用 `and`/`or` |
| C3 | 无 `string?`/`table?`/`procedure?`；`typeof` 对一切堆对象返回 `"handle"` | manual §6.5 | 字符串判定 `(equal? v (String.atom_to_string v))`；字典用 `('%p_dict <Table>)` 包装 |
| C4 | `'()` 是共享常量，`push` 原地修改它 | 探针：`(define a '()) (push a 1)` 后另一处 `'()` 也变 | 累加器一律以**新鲜空表** `` `() `` 起步；列表字面量用 `cons` 链生成新表 |
| C5 | quasiquote 的 unquote 中若写 `lambda` 字面量，不会求值为闭包，而是留成数据 | `\`(,(lambda () 1))` 的 `car` 是列表 `(lambda () 1)`，调用报"目标对象类型错误" | 不用 quasiquote 生成含表达式的列表；统一 `(cons e (cons ... \`()))` |
| C6 | 内建过程名可被用户 `define` 遮蔽，且遮蔽后**同名调用**变成用户调用 | `(define length 1)` 后 `(length lst)` 运行期报错 | 与内建/关键字同名的 Python 标识符一律改名（§6.3） |
| C7 | 同一 lambda 区域内**重复 `define` 同名变量**是解析错误；两个 `while` 体内同名 `define` 亦然 | `[Parser Error] failed to add defines to scope` | 作用域分析 + 提升：每名只 `define` 一次，其余 `set!`；循环体不产生 `define` |
| C8 | 无 `let`/`apply`/`map`/`append`/`error`/异常/变参/`define` 函数糖 | manual §11 | 前奏用 `lambda` 立即调用（IIFE）代替 `let`；错误用 `display`+`System.exit` |
| C9 | `String.length`、`Table.length`、`Math.*` 返回浮点；无任何 float→int 转换 API | 实测 `(%p_float? (Math.floor 3.7))` 为真；`String.parseNumber "3"` 也是浮点 | 承认 int/float 表示不可逆，输出统一 `%p_num->str`（整值不带 `.0`）；`//`、`**` 结果按浮点处理 |
| C10 | 浮点输出为 `%g`（6 位有效数字）；`Math.to_fixed` 亦为 `%g` | 实测 `(/ 1 3)` → `0.333333` | 文档化为已知偏差；测试程序避免打印高精度浮点 |
| C11 | `Table` 字符串键必须驻留且 ≤32 字符；`1` 与 `1.0` 是不同键 | 实测 40 字符键 `Table.set` 运行期异常 | 字面量超长键**翻译期报错**；运行期构造的超长键仍是 VM 异常（运行期守卫未实现）；数字键不归一化（文档化偏差） |
| C12 | `import` 只能限定访问 `别名.名字`，导出"模块全部顶层 define"；**多包一层 lambda 后导出消失** | 探针：`mod2.scm` 内再包 `((lambda () (define g ...)))`，导入方链接失败 | 翻译器输出**不带外层包装**的顶层形式，由宿主包唯一一层；成员引用 `mod.f` → `%p_m_mod.<mangled-f>` |
| C13 | 宏不能跨模块导入导出 | manual §4.4 | 前奏只用普通 `define`，不用 `syntax-rules` |
| C14 | `call/cc` 捕获时逐字拷贝操作数栈/帧栈：500k 次调用总耗时 基线 73ms / 标志方案 122ms / `call/cc` 509ms | 探针 `bench2.scm` | 非尾返回优先用"返回标志 + 包装循环"，`call/cc` 仅作后备 |
| C15 | 非尾递归受帧栈限制（桌面 1024 帧） | manual §3.6 | 与 Python 默认递归上限 1000 恰好同量级；文档提示用尾递归/迭代 |
| C16 | 模块数 ≤32、禁止循环 import | manual §7 | 项目模式按文件生成 `.scm`，导入图必须是 DAG；超限给出链接期提示 |
| C17 | 静态 `opstack_depth` 随代码增长（内联前奏 + 附录 A demo：1642） | 实测 `Module loaded: opstack_depth=1642` | 前奏可按模块内联（默认，自包含）或抽成独立模块（`--py-prelude=external`，省内存但需随附文件） |
| C18 | 解释器核心用 amalgamation 合并；`static` 同名符号会重定义（如 `parse_term`） | `amalgamate.sh` 改名表 | 新翻译器的**所有 static 符号加 `py_` 前缀**，不改改名表 |
| C19 | **`define` 成 `#undefined` 再 `set!` 成 lambda 会破坏自递归**：`(define fib #undefined)` + `(set! fib (lambda (n) ... (fib ...)))` 时 `fib(2)=0`、`fib(3)=-3`；直接 `(define fib (lambda ...))` 正常 | 最小复现 `b5.scm`（§附录 C） | `def` 名不进提升表，首个 `def` 处直接 `define`；见 §6.2 |

---

## 3. 总体架构

### 3.1 管线

```
UTF-8 源文件 ──宿主解码──▶ wchar_t* 
    │
    ├─ py_lex      : 缩进感知词法 → token 流（含 INDENT/DEDENT/NEWLINE）
    ├─ py_parse    : 递归下降 + 优先级爬升 → AST（每节点带 line/col）
    ├─ py_resolve  : 作用域分析（locals/globals/nonlocals、名字改写、导入重写）
    ├─ py_infer    : 轻量类型推断（抽象解释到不动点；标注每个表达式类型）
    ├─ py_emit     : AST → Scheme 文本（前奏 + 模块体；临时名/hoist 管理）
    └─ 返回 wchar_t*（调用者 free）
```

与 JS 翻译器一致采取**文本输出**而非直接构造 AST：复用成熟的 parser/linker/compiler，翻译器与前端实现解耦，可用 `./main --py-translate f.py` 生成 f.scm 观察中间结果。代价是"生成码再解析"的额外开销（一次性，可接受），以及错误消息指向生成码——用 `; @line N` 注释行保留源行号对照。

### 3.2 文件与 API

新增两个文件（与 `am_js2scm.*` 对称）：

```
include/am_py2scm.h     公开 API
src/am_py2scm.c         实现（约 3500–4500 行，见 §15 拆分建议）
include/am_py_prelude.h 内联前奏文本（可选，见 §10.5）
```

```c
/* include/am_py2scm.h */
typedef struct {
    int  strict_types;                 /* 1: 未知类型不降级，直接编译错误 */
    int  external_prelude;             /* 1: 不内联前奏，假定 (import %p "...") 已就绪 */
    const wchar_t *module_name;        /* 写入 __name__；NULL → "main" */
    const wchar_t *const *prior_toplevel; /* REPL：历史已定义顶层名 */
    size_t prior_toplevel_count;
} am_py_options_t;

/* 把 Python 源码翻译为 Animac 模块体（不含外层 ((lambda () ...)) 包装）。
 * 失败返回 NULL，错误信息见 am_py_last_error()。返回串由 free() 释放。 */
wchar_t *am_py_to_scheme(const wchar_t *py_source);
wchar_t *am_py_to_scheme_ex(const wchar_t *py_source, const am_py_options_t *opt);

/* 最近一次错误的 UTF-32 消息（空串表示无错），每次翻译入口清空。 */
const wchar_t *am_py_last_error(void);

/* 本次翻译定义的顶层名字（供 REPL 累积 prior_toplevel）。 */
size_t am_py_last_toplevel(const wchar_t *const **names);
```

要点：

- **输出不带外层 lambda**（见 C12）；`main.c` 负责包 `((lambda () ...))`（与 `test_runtime_load_from_file` 现有路径一致）。
- 不在翻译期使用 `vm_alloc`：内部用分块 arena + `malloc`，翻译完一次性释放；生成的 Scheme 文本由调用者复制进 `vm_alloc`（与 `.js` 路径相同）。
- 错误走 `setjmp/longjmp` + 全局 `last_error`（与 `am_js2scm.c` 相同模式），并自行做 UTF-8 输出以兼容 newlib；后续可迁移到 `doc/AGENTS.md` 讨论的 `am_diag`。

### 3.3 与 `main.c` / REPL 集成

`main.c`：

```c
char *ext = strrchr(argv[1], '.');
if (ext && strcmp(ext, ".py") == 0) {
    wchar_t path_w[256]; am_mbstowcs(path_w, argv[1], 256);
    wchar_t *src = read_file_as_wstring(path_w);
    wchar_t *body = am_py_to_scheme(src);
    if (!body) {
        /* newlib 下不能直接 fwprintf 宽串：复用翻译器内部的 UTF-8 输出助手
           （am_js2scm.c 里的 js_err_fputws 同款）把 am_py_last_error() 打到 stderr */
        free(src);
        return 1;                      /* 不 assert：翻译错误是用户错误 */
    }
    /* 入口的 import 依赖：按 am_py_last_imports() 递归翻译同目录 <mod>.py -> <mod>.scm */
    if (py_ensure_dependencies(argv[1]) != 0) { ... return 1; }

    wchar_t *code = wrap_toplevel_lambda(body);   /* 宿主唯一一层包装 */
    free(src); free(body);
    test_runtime_load_from_wstring(code, argv[1]);
}
```

`am_repl.c`：把 `js_mode` 泛化为 `lang_mode { SCM, JS, PY }`，新增 `.py` / `.python` 指令：

- 提交时调用 `am_py_to_scheme_ex(accum, {module_name="__main__", prior_toplevel=ctx->py_names})`；
- **前奏只在会话首次成功提交时输出一次**（否则重放式会话会出现重复 `define` → `failed to add defines to scope`）；
- 历史已定义的名字走 `set!`（`prior_toplevel`），本次新名字走 `define`，从而支持交互式重定义函数；
- 提交后把 `am_py_last_toplevel()` 并入 `ctx->py_names`，`.reset` 清空；
- 续行判定：括号深度 + 末行以 `:` 结尾 + 是否处于缩进块内（现有 `repl_ctx_js_indent` 思路的 Python 版）。

### 3.4 与 JS 翻译器的关系

| 维度 | `am_js2scm.c` | py2scm（本方案） |
|---|---|---|
| 词法 | 换行直接变 `;`，括号深度免插分号 | 需要 INDENT/DEDENT 栈、隐式续行、三引号 |
| `return` | 只是"体末表达式"，**没有提前返回** | 三档策略，非尾返回正确跳出循环 |
| `&&`/`\|\|` | 直接映射 `and`/`or`（布尔化，丢操作数值） | 值上下文重写，保留操作数语义 |
| 列表字面量 | quasiquote + unquote（遇 lambda 元素失效） | `cons` 链（新表、无 quirk） |
| 作用域 | 无分析，`var` 直接 `define` | 分析 + 提升 + 改名，避免重复 define 与内建遮蔽 |
| 内存 | 每个节点 `malloc/free`，错误路径易泄漏 | 分块 arena，`longjmp` 时整块释放 |
| 输出包装 | 自带 `((lambda () ...))`，REPL 再剥离 | 不包装，模块导出依赖宿主唯一包装 |
| amalgamation | 已有 `parse_term` 改名项 | 所有 static 加 `py_` 前缀，零改名表改动 |

---

## 4. 词法设计

### 4.1 缩进 → INDENT / DEDENT

输入已是 `wchar_t`（UTF-32）。逐行处理：

1. 仅含空白与 `#` 注释的行 → 不产生任何 token（不触发 NEWLINE）；
2. 计算行首缩进：空格 +1，制表符补到下一个 8 的倍数（与 CPython tabstop=8 一致）。**只按展开后的列值比较**，不实现 CPython 那套"混用风格不一致"检查（同一文件混用 tab/空格时给出一次性警告，不报错）；
3. 与缩进栈顶比较：大于 → `INDENT`；等于 → 无；小于 → 连续 `DEDENT` 直到相等，若栈中无该值 → `缩进错误 @ 行:列`；
4. 逻辑行结束（括号深度为 0 且非反斜杠续行）→ `NEWLINE`；
5. 文件结束：补齐所有 `DEDENT`，再发 `EOF`；
6. 括号深度 > 0 时忽略 `NEWLINE`（隐式续行）；`\` + 换行同理（显式续行）。

### 4.2 token 集合

| 类别 | 内容 |
|---|---|
| `T_NAME` | 标识符（含 Unicode，接受 `iswalpha \|\| '_' \|\| >=0x80`，与 JS 翻译器一致） |
| `T_NUM` | 数字文本（已去下划线、已把 `0x/0o/0b` 转为十进制） |
| `T_STR` | 字符串**规范化为 UTF-32 码点序列**（见 4.3） |
| `T_FSTR` | f-string：`list<字面量段, 表达式 token 子流>` |
| `T_OP` | 全部运算符/定界符，携带文本（不做逐运算符枚举，Python 运算符太多） |
| `T_NEWLINE` / `T_INDENT` / `T_DEDENT` / `T_EOF` | 结构 token |

关键字用一张静态表（`False None True and as assert break class continue def del elif else except finally for from global if import in is lambda nonlocal not or pass raise return try while with yield async await match case`），命中即转 `T_KW`。`async/await/match/case/class/try/...` 在语法阶段直接报"不支持"。

### 4.3 数字与字符串

**数字**：`[0-9][0-9_]*`、`0[xXoObB]...`、浮点（`.`、`e/E`）。在翻译器内用 `wcstoll/wcstod` 校验并转成规范十进制文本输出；超过 59 位有效位（Animac 整数载荷）时给出**编译期警告**（溢出不做运行期检查，见 C9、manual §6.2.2）。

**字符串（关键实现细节）**：Animac 字符串只支持 `\" \\ \n \t \r` 五种转义，其余反斜杠序列原样保留。因此不能在 Python 源串到 Animac 串之间做"透传"，必须**先解码成码点，再按 Animac 规则重编码**：

- 支持 `\\ \' \" \n \t \r \0 \a \b \f \v \xHH \uHHHH \UHHHHHHHH`；`\N{...}`（Unicode 名称）不支持；
- 未知转义按 Python 语义保留反斜杠 + 字符；
- 输出时只对 `"`、`\`、换行、制表符、回车做转义，其余码点原样输出；
- 三引号与相邻字面量拼接（`"a" "b"`）在词法层合并；
- raw 字符串（`r"..."`）不做转义解码，但 `\"` 仍需特殊处理（Python raw 中反斜杠不能出现在结尾）。

**f-string**（v1 的受限形式）：扫描 `{`/`}`（`{{`/`}}` 转义），`{expr}` 内重新进入表达式词法；同一 f-string 拆成 `字面量段` 与 `表达式` 交替的序列；含 `:`（格式说明符）、`!r`、`{` 嵌套、`=` 的一律报"不支持的 f-string 形式"。

### 4.4 词法错误

沿用 JS 翻译器的风格，全部带 `行:列`：`词法错误 @ 12:5: 未终止的三引号字符串`。错误消息同时写入 `am_py_last_error()` 与 stderr（newlib 下用自写 UTF-8 编码器）。

---

## 5. 文法（Py-A v1，EBNF）

```ebnf
<module>      ::= { <stmt> } EOF
<stmt>        ::= <simple_stmt> NEWLINE
                | <compound_stmt>

<simple_stmt> ::= <expr_stmt> | <assert> | <pass> | <break> | <continue>
                | <return> | <import> | <from_import> | <global> | <nonlocal>
<expr_stmt>   ::= <test_list> { "=" <test_list> }            (* 目标：名字/下标 *)
                | <target> <augop> <test_list>
<target>      ::= NAME | <target> "[" <test_list> "]"
<augop>       ::= "+=" | "-=" | "*=" | "/=" | "//=" | "%=" | "**="
<return>      ::= "return" [ <test_list> ]
<assert>      ::= "assert" <test> [ "," <test> ]

<compound_stmt> ::= <if_stmt> | <while_stmt> | <for_stmt> | <funcdef>
<if_stmt>     ::= "if" <test> ":" <suite> { "elif" <test> ":" <suite> } [ "else" ":" <suite> ]
<while_stmt>  ::= "while" <test> ":" <suite>
<for_stmt>    ::= "for" NAME "in" <test_list> ":" <suite>
<funcdef>     ::= "def" NAME "(" [ <param> { "," <param> } ] ")" ":" <suite>
<param>       ::= NAME [ ":" <test> ]                         (* 注解忽略 *)
<suite>       ::= <simple_stmt> { ";" <simple_stmt> } NEWLINE  (* 单行形式 *)
                | NEWLINE INDENT <stmt>+ DEDENT                (* 块形式 *)

<test>        ::= <or_test> [ "if" <or_test> "else" <test> ]
<or_test>     ::= <and_test> { "or" <and_test> }
<and_test>    ::= <not_test> { "and" <not_test> }
<not_test>    ::= "not" <not_test> | <comparison>
<comparison>  ::= <bitor> { <comp_op> <bitor> }
<comp_op>     ::= "<" | ">" | "==" | ">=" | "<=" | "!=" | "in" | "not" "in" | "is" | "is" "not"
<bitor>       ::= <bitxor> { "|" <bitxor> }
<bitxor>      ::= <bitand> { "^" <bitand> }
<bitand>      ::= <shift> { "&" <shift> }
<shift>       ::= <arith> { ( "<<" | ">>" ) <arith> }
<arith>       ::= <term> { ( "+" | "-" ) <term> }
<term>        ::= <factor> { ( "*" | "/" | "//" | "%" ) <factor> }
<factor>      ::= ( "+" | "-" | "~" ) <factor> | <power>
<power>       ::= <atom> [ "**" <factor> ]                   (* 右结合 *)
<atom>        ::= NAME | <num> | <str> | <fstr> | "True" | "False" | "None"
                | "(" [ <test_list> ] ")" | "[" [ <list_items> ] "]" | "{" [ <dict_items> ] "}"
                | "lambda" [ <param> { "," <param> } ] ":" <test>
<atom_tail>   ::= "(" [ <test_list> ] ")" | "[" <subscript> "]" | "." NAME
<list_items>  ::= <test> { "," <test> } [ "," ] | <test> <comp_for>
<dict_items>  ::= <test> ":" <test> { "," <test> ":" <test> } [ "," ]
<comp_for>    ::= "for" NAME "in" <or_test> { "if" <or_test> }
<test_list>   ::= <test> { "," <test> } [ "," ]
<subscript>   ::= [ <test> ] ":" [ <test> ] [ ":" <test> ]
```

优先级与 CPython 一致（`not` 低于比较、`**` 右结合且高于一元负号）。解析器结构照 JS 版的"`parse_X_from(left)` 续算"模式，便于实现链式比较：`comparison` 节点保存 `(操作数1, [(op, 操作数2), ...])` 列表。

---

## 6. 作用域分析与名字改写

### 6.1 规则

对每个 `def`/`lambda`/模块体建立作用域：

1. **参数**：lambda 形参名，绑定在该 lambda 区域。
2. **局部变量集合 `locals`**：函数体内所有赋值目标（`x = ...`、`x += ...`、`for x in ...`、`x, y = ...`）中，**未被 `global`/`nonlocal` 声明**的名字。
3. **模块级变量集合 `globals`**：模块体赋值目标 + 所有 `global` 声明的名字（保证函数里 `global x; x = 1` 也能创建模块名）。
4. **`nonlocal`**：声明为自由变量（`set!` 到外层函数的绑定），不加入 `locals`。
5. 读取解析顺序：`locals` → 外层函数（自由变量）→ 模块 `globals` → 内建/前奏。**Python 的 "函数内只要赋值就是局部变量" 语义天然由第 2 条实现**（读取发生在赋值之前时得到 `#undefined`，而不是 `NameError`——文档化）。

### 6.2 提升（hoisting）：每个名字只 `define` 一次

由 C7，一个 lambda 区域内同名 `define` 出现两次就解析失败。因此对每个作用域：

- 在区域入口输出**一次** `(define <name> #undefined)`（参数除外，参数本身就是绑定）；
- **例外：首次绑定就是 `def` 的名字不提升**，在该 `def` 处直接 `(define f (lambda ...))`（C19：先 `define` 成 `#undefined` 再 `set!` 成 lambda 会破坏自递归）；同一名字的后续 `def`/赋值仍用 `set!`；
- 其余所有赋值（含 `for` 循环变量）都编译为 `(set! <name> <expr>)`；
- 循环体、`if` 分支内**不再产生任何 `define`**（顺带满足 `doc/AGENTS.md` "禁止在 while 循环体内 define" 的工程约定）；
- 临时变量（§9.2 的逻辑重写、§8.4 的循环游标、§8.6 的返回标志）也加入同一提升表，用 `%p_t0`、`%p_i1`、`%p_ret2` 等**全模块唯一**的名字，只 `define` 一次。

> 实测：`(define x 1) (define x 2)` 与两个循环体内同名 `define` 都会触发 `failed to add defines to scope`；而"入口 define + 后续 set!"完全正常。

### 6.3 名字改写（mangling）

必须改写三类名字（C6：用户 `define` 会遮蔽内建，导致生成码里的 `(length x)` 变成用户调用）：

1. **Animac 句法关键字**（28 个）：`lambda define set! let begin return ... _ if and or cond else for while break continue case do quote quasiquote unquote import native define-syntax let-syntax letrec-syntax syntax-rules`；
2. **37 个内建变量名**：`+ - * / mod pow not > < >= <= == eq? eqv? equal? null? undefined? atom? list? number? nan? typeof car cdr cons get_item set_item! push pop length display newline write read call/cc fork dynamic-wind`；
3. **前奏内部名**：以 `%p_` 开头者（Python 标识符不可能含 `%`，天然不冲突）。

改写函数：命中任一集合 → `%p_v_<原名>`；否则原样。要点：

- `%` 是 Animac 合法标识符字符（已实测 `%pre_len`、`%p_truthy` 可定义、可导出、可作形参）；
- 模块别名同理：`%p_m_<别名>`（Python 允许 `import native`、`import case` 这类模块名，会与关键字冲突）；
- 模块成员引用 `mod.f` → `%p_m_mod.<mangle(f)>`；**改写是名字的纯函数**，因此跨模块自动一致（模块 A 里的 `def length` 与 B 里的 `mod.length` 都变成 `%p_v_length`）；
- `_` 必须改写（`_` 是 Animac 保留关键字，而 Python 里 `_` 极常用）。

### 6.4 导入名字重写

| Python | 生成 |
|---|---|
| `import mod` | 模块头部 `(import %p_m_mod "mod.scm")`；`mod.f` → `%p_m_mod.<mangle(f)>` |
| `import mod as m` | `(import %p_m_m "mod.scm")`；`m.f` → `%p_m_m.<mangle(f)>` |
| `from mod import f, g` | `(import %p_m_mod "mod.scm")`；**在当前模块的引用处**把 `f` 重写为 `%p_m_mod.<mangle(f)>`（`f(...)` 调用、`f` 作值都适用） |
| `from mod import *` | 不支持 |

`from ... import` 的重写必须遵守词法作用域：若当前模块有同名局部/模块绑定，则按 Python 语义（导入名也是模块级绑定）优先导入名——实现上把导入名写进模块作用域的"别名表"，`locals`/`globals` 中的用户定义可覆盖之（Python 也允许后续重新赋值）。

路径约定：`mod.py` 与 `mod.scm` 同目录同名。存在 `import` 时翻译器会提示需要一并翻译依赖（`--py-project` 模式见 §13）。

---

## 7. 轻量类型推断

### 7.1 抽象域

```
TY = UNKNOWN | NONE | BOOL | INT | FLOAT | NUM | STR | LIST | DICT | FUNC | RANGE
join: x ⊔ x = x; INT ⊔ FLOAT = NUM; 其余不同 = UNKNOWN
```

### 7.2 规则（流不敏感，作用域内收敛到不动点）

- 字面量：int→`INT`、float→`FLOAT`、str→`STR`、`True/False`→`BOOL`、`None`→`NONE`、`[...]`→`LIST`、`{...}`→`DICT`、`lambda`/`def`→`FUNC`；
- 名字：该名在本作用域所有赋值的 join（`def f` 的初值 `FUNC`）；
- `+`：NUM×NUM→NUM（双 INT→INT）；STR×STR→STR；LIST×LIST→LIST；否则 UNKNOWN；
- `- *`：NUM×NUM→NUM；`/`→FLOAT；`// %`→NUM；`**`→FLOAT；
- `==`/`!=`/`<`…/`in`/`is`/`not`→`BOOL`；`and`/`or`/条件表达式→两侧 join；
- 调用：内建摘要（`len`→NUM、`str`→STR、`int/float`→NUM、`abs/min/max/sum/range`→NUM/LIST 等）；用户函数→对其所有 `return` 表达式 join 的**返回值摘要**；
- 下标：LIST→UNKNOWN（元素类型不做形状分析）、DICT→UNKNOWN、STR→STR；
- 方法调用按 §11 的表给出返回类型；
- 两遍或三遍迭代到不动点即可（函数摘要先收集、再传播）。

### 7.3 类型推断的用途

| 位置 | 类型已知 | 类型 UNKNOWN |
|---|---|---|
| 条件 | `BOOL` 直出；否则 `%p_truthy` | `%p_truthy` |
| `+` | `STR`→`String.concat`；`NUM`→`+`；`LIST`→`%p_list-concat` | `%p_add`（运行期分派） |
| `< <= > >=` | `NUM`→原生；`STR`→`%p_strcmp` | `%p_lt/le/gt/ge` |
| `len` | `LIST`→`length`；`STR`→`String.length`；`DICT`→`Table.length` | `%p_len` |
| `x[i]` | `LIST`→`get_item`（含负索引调整）；`STR`→`%p_str-index`；`DICT`→`Table.get` | `%p_getitem` |
| `for` 迭代源 | LIST/STR/DICT/RANGE 分别脱糖 | `%p_to_list` 后按 LIST |
| `print/str` | `STR`→原样；`NUM`→`%p_num->str` | `%p_str` |
| `in` | LIST/STR/DICT 直出 | `%p_in` |

### 7.4 未知类型的降级实现

`%p_add` 需要"字符串 / 数字 / 列表 / 字典"四路判定：

```scheme
(define %p_add (lambda (a b)
  (cond ((number? a) (+ a b))
        ((list? a) (if (%p_dict? a) #undefined (%p_list-concat a b)))
        ((%p_string? a) (String.concat a b))
        (else #undefined))))
```

在类型推断未知时的性能代价（`%p_string?` 会复制字符串）必须文档化；`--py-strict` 模式下未知分派直接报编译错误，便于性能敏感项目定位热点。

### 7.5 不允许的推断

不做"跨模块函数摘要"（模块独立翻译），因此跨模块调用的返回类型一律 `UNKNOWN`；不在同一模块内做流敏感/分支敏感分析。

---

## 8. 语句翻译

### 8.1 通用约定

- 语句序列 → 单个表达式序列：`{ s1 s2 ... }`（`begin`）或 lambda 体多表达式；序列的值取最后一个（语句位置的值一律丢弃）；
- 语句位置（值被丢弃）与值位置（需要结果）分开编译：`emit_effect(stmt)` 与 `emit_value(expr)`；
- 任何语句都可以出现在 `{}` 内；**生成码中的 `define` 只允许出现在 lambda 体/模块体的最外层**（§6.2）。

### 8.2 表达式语句、赋值、增强赋值

| Python | 生成 |
|---|---|
| `f(x)` | `(f x)`（值丢弃） |
| `x = e` | `(set! x e)` |
| `a = b = e` | `{ (set! %t0 e) (set! a %t0) (set! b %t0) }`（Python 从左到右赋目标；`e` 只求值一次） |
| `x += e` | `(set! x (%p_add x e))`（`-=`/`*=` 用 `-`/`*`；`/=` 用 `/`；`//=`、`%=` 用对应助手） |
| `d[k] += e` | `{ (set! %t0 d) (set! %t1 k) (%p_setitem! %t0 %t1 (%p_add (%p_getitem %t0 %t1) e)) }`（目标求值一次，与 Python 一致） |
| `a, b = e` | `{ (set! %t0 e) (set! a (%p_getitem %t0 0)) (set! b (%p_getitem %t0 1)) }`（L2） |

### 8.3 `if` / `while`

```python
if c:
    A
elif d:
    B
else:
    C
```
→
```scheme
(if (%p_truthy c) { A } (if (%p_truthy d) { B } { C }))
```

- 缺 `else` → 无假分支（值 `#undefined`，语句位置无影响）；
- 空体（只有 `pass`）→ `#undefined`；
- `while`：`(while (%p_truthy cond) { body... })`；`while` 的值为 `#undefined`；
- 条件为字面量/常量比较时可常数折叠（`while True` → `(while #t ...)`）。

### 8.4 `for` 脱糖（`continue` 正确性的关键）

Animac 没有 `for`，一律脱糖成 `while`。**统一模式：循环变量/游标在循环体开头赋值，推进也在开头**，这样裸 `continue`（跳到谓词）不会漏掉推进：

**列表（或未知类型先 `%p_to_list`）**

```scheme
(set! %p_cur0 0)
(set! %p_it0 <iterable>)
(while (< %p_cur0 (length %p_it0))
  { (set! x (get_item %p_it0 %p_cur0))
    (set! %p_cur0 (+ %p_cur0 1))
    <body> })
```

**`range(a, b, s)`（保证 args 只求值一次；双向）**

```scheme
(set! %p_cur0 a) (set! %p_end0 b) (set! %p_step0 s)
(while (if (> %p_step0 0) (< %p_cur0 %p_end0) (> %p_cur0 %p_end0))
  { (set! i %p_cur0)
    (set! %p_cur0 (+ %p_cur0 %p_step0))
    <body> })
```

**字符串**

```scheme
(set! %p_cur0 0) (set! %p_it0 s)
(while (< %p_cur0 (String.length %p_it0))
  { (set! ch (String.charAt %p_it0 %p_cur0))
    (set! %p_cur0 (+ %p_cur0 1))
    <body> })
```

**字典**：`(Table.keys tbl)` 得到键列表后按列表模式迭代（键序未定义，见 C11 与 manual §8.3）。

正确性论证：

- `continue` → 裸 `continue` → 跳回谓词。因为"赋值 + 推进"已在 body 开头执行，本轮的推进不会丢，下一轮从头开始 → 与 Python 的 `for` 完全一致；
- 用户在 body 里修改循环变量 `i` 或 `x`：下一轮会在开头被**重新赋值**覆盖 → 与 Python（迭代器自带状态）一致；
- `break` → 裸 `break`，跳出该 `while`（`compile_while` 的 `while_tag_stack` 只绑最内层循环，实测成立）；
- 迭代源表达式只求值一次（存 `%p_it0`）→ `for x in f():` 与 Python 一致；
- 迭代源为列表时按索引取元素（不复制）→ 迭代中途 `push` 扩展列表时行为与 Python 的索引式迭代一致（注意：删除元素时二者都"跳过一项"，不作特殊处理）。

### 8.5 `break` / `continue`

直接输出裸符号。前置条件由 Python 语法保证（`break`/`continue` 只能在循环内）。注意：

- 不得出现在 `while` 谓词中（Python 也不允许）；
- 在脱糖后的 `for` 里语义由 §8.4 保证；
- 若未来支持 `for ... else`，需要额外的"是否 break 过"标志（v2）。

### 8.6 `return`：三档策略

**策略 A（直出，优先）**——函数内所有 `return` 都处于**尾位置**时使用，保留 TCO：

尾位置定义：函数体最后一个语句；若该语句是 `if/elif/else`，则各分支体继承尾位置（递归定义）。`while`/`for` 体内**不是**尾位置。

```python
def classify(x):
    if x < 0:  return "neg"
    elif x == 0: return "zero"
    return "pos"
```
→
```scheme
(define classify
  (lambda (x) (if (< x 0) "neg" (if (equal? x 0) "zero" "pos"))))
```

函数体没有 `return`（或尾位置语句不是 `return`）时，整体值补 `#null`（Python 隐式返回 `None`）：

```python
def show(x):
    print(x)
```
→
```scheme
(define show (lambda (x) { <print 展开> #null }))
```

**策略 B（返回标志 + 包装循环，默认用于非尾返回）**：

```python
def first_neg(xs):
    for x in xs:
        if x < 0:
            return x
    return None
```
→
```scheme
(define first_neg
  (lambda (xs)
    (define %p_ret0 #null)          ; Python 隐式 None
    (define %p_retp0 #f)
    (define x #undefined) (define %p_cur0 #undefined) (define %p_it0 #undefined)
    (while #t
      (set! %p_cur0 0) (set! %p_it0 xs)
      (while (< %p_cur0 (length %p_it0))
        { (set! x (get_item %p_it0 %p_cur0))
          (set! %p_cur0 (+ %p_cur0 1))
          (if (< x 0) { (set! %p_ret0 x) (set! %p_retp0 #t) break }) })
      (if %p_retp0 break)           ; ← 守卫：把内层 break 传播到包装循环
      break)                        ; ← 正常走到函数体末尾
    %p_ret0))
```

守卫插入规则（简单且保证正确）：**凡子树上含 `return` 的 `if`/`while`/`for` 语句，编译完该语句后插入 `(if %p_retpN break)`**。理由：`return` 的 `break` 只能跳出"离它最近的那层循环"；若最近循环不是包装循环，就必须由外层逐级补守卫。允许出现少量死代码（当最近循环就是包装循环时守卫恒假），换取实现简单。

代价与取舍：

- 包装循环使"尾调用"变成非尾位置 → **策略 B 的函数失去 TCO**。因此只在存在非尾 `return` 时启用；`return f(x)`、`if c: return f(x) else: return g(x)` 仍然走策略 A；
- 每次调用多 2 条指令/语句级守卫，实测 500k 次调用多约 49ms（≈0.1µs/调用），远优于 `call/cc` 的 ≈0.9µs（且 `call/cc` 随栈深线性变差）；
- 语义上完全正确：`return` 可出现在任意嵌套循环/分支内（附录 A 的三重循环用例已与 CPython 对拍一致）。

**策略 C（`call/cc` 逃逸续延，可选）**：`(call/cc (lambda (k) body...))`，`return e` → `(k e)`。实现最简（无需分析尾位置、无需守卫），但每次调用都拷贝 VM 栈。建议仅作为"超大函数/深栈场景"的可选开关，或彻底不使用。

**v2 优化**：对"非尾返回但不在循环内"的函数，可用编译期 CPS（`return` 直接作为所在 `if` 分支的值，继承后续语句为续延）彻底消掉标志，代价是 C 实现复杂度上升；本文不要求 v1 实现。

### 8.7 `def` / `lambda` / 嵌套

```python
def add(a, b):
    return a + b
```
→
```scheme
(define add (lambda (a b) (+ a b)))
```

- `def` 名也走提升：模块级 `def f` 生成 `(set! f (lambda ...))`，函数名在定义前即存在（`#undefined`）；
- 嵌套 `def`：在函数体内 `(set! g (lambda ...))`，`g` 属于外层函数的 `locals` → 闭包捕获外层绑定，与 Python 一致；
- `lambda x: e` → `(lambda (x) e)`（无语句体）；
- `def` 与 `lambda` 形参不支持默认值/`*args`/`**kwargs`/仅关键字参数；调用点不支持关键字实参（v1）。默认参数的替代写法：`def f(a, b=None): if b is None: b = 0`；
- **同模块直接调用可做静态元数检查**：`f` 是已知的本模块 `def` 时，实参个数与形参不符在翻译期报错（比运行期"错误的调用目标/未定义"友好）。

### 8.8 `import` 与 `__name__`

- 每个翻译单元在模块体最前输出 `(define __name__ "<module_name>")`（入口文件传 `"__main__"`，被导入模块传模块名），从而：

```python
if __name__ == "__main__":
    main()
```
→
```scheme
(if (equal? __name__ "__main__") { (main) })
```

- `import` 语句不产生运行期代码（`import` 是编译期声明），在某个位置出现都可以；
- `from mod import f` 的重写见 §6.4；被导入模块的顶层语句在其加载时执行一次（与 Python 一致）；
- 循环 import 由 Animac 链接器拒绝（C16）。

### 8.9 `pass` / `assert`

- `pass` → `#undefined`；
- `assert cond[, msg]` → `(if (%p_truthy cond) #undefined (%p_abort "AssertionError: <msg>"))`，`%p_abort` 输出并 `System.exit`。

---

## 9. 表达式翻译

### 9.1 字面量

| Python | 生成 | 说明 |
|---|---|---|
| `42` / `0x2A` / `1_000` | `42` | 词法期转十进制 |
| `3.5` / `2e-5` | `3.5` / `2e-5` | 原样 |
| `"a\nb"` | `"a\nb"` | 词法期规范化 |
| `True` / `False` / `None` | `#t` / `#f` / `#null` | |
| `[]` | `` `() `` | **新鲜**空表（实测 `` `() `` 每次求值产生新对象，可安全 `push`） |
| `[a, b]` | `(cons a (cons b \`()))` | cons 链：新表，且避开 C5 的 quasiquote 陷阱 |
| `(a, b)` | 同列表 | 元组按列表实现（不可变性不检查） |
| `{k: v, ...}` | `((lambda (%p_d0) (Table.set (get_item %p_d0 1) k v) ... %p_d0) (%p_dict-new))` | IIFE 保证只求值一次、返回新字典 |
| `{}` | `(%p_dict-new)` | |

`Table.set` 的语义陷阱：**值 `#undefined` 等于删除键**（manual §8.3）。我们已把 `None` 映射为 `#null`，正常代码不会写入 `#undefined`；仅当表达式返回 `#undefined`（越界 `get_item` 等）时行为偏差，文档化。

### 9.2 逻辑：值上下文 vs 条件上下文

**条件上下文**（`if`/`while`/`assert`/推导式过滤/`and`/`or` 自身作为条件）只需要真值：

| Python | 条件上下文生成 |
|---|---|
| `a and b` | `(and (%p_truthy a) (%p_truthy b))`（Animac `and` 短路且返回布尔，正合需要） |
| `a or b` | `(or (%p_truthy a) (%p_truthy b))` |
| `not a` | `(not (%p_truthy a))` |
| `a < b < c`（`b` 是名字/字面量） | `(and (< a b) (< b c))` |
| `a < b < c`（`b` 有副作用） | `{ (set! %t0 a) (set! %t1 b) (and (< %t0 %t1) (< %t1 c)) }`（顺序 a→b→c，`c` 仍短路） |
| `x`（非布尔） | `(%p_truthy x)` |

**值上下文**（结果会被使用，Python 要求返回操作数本身）：

| Python | 值上下文生成 |
|---|---|
| `a and b` | `{ (set! %t0 a) (if (%p_truthy %t0) b %t0) }` |
| `a or b` | `{ (set! %t0 a) (if (%p_truthy %t0) %t0 b) }` |
| `a and b and c` | 右结合嵌套，共用一个作用域内的多个 `%tN` |
| `a < b < c` | `{ (set! %t0 a) (set! %t1 b) (if (< %t0 %t1) (< %t1 c) #f) }`（严格 a→b→c 求值；`b` 只求值一次） |
| `a if c else b` | `(if (%p_truthy c) a b)` |

优化：左操作数是"无副作用且可重复求值"的（名字、字面量）时省略临时变量，直接 `(if (%p_truthy a) b a)`。

> 与 JS 翻译器的差异：`a && b` 被直接映射成 `(and a b)` 会丢操作数值；本方案不会。

### 9.3 算术、比较、位运算

| Python | 生成 |
|---|---|
| `+` | 类型分派（§7.3）：`+` / `String.concat` / `%p_list-concat` / `%p_add` |
| `- *` | 原生 `-`/`*`（NUM；对非数字类型 Animac 与 Python 一样报错，无需助手） |
| `/` | `/`（恒浮点，与 Python 一致） |
| `//` | `(%p_floordiv a b)`（`Math.floor`，负数方向正确；结果浮点表示） |
| `%` | `(%p_mod a b)`（`a - b*floor(a/b)`，符号跟随除数，实测 `-7%3=2`、`7%-3=-2`） |
| `**` | `(pow a b)`（恒浮点） |
| 一元 `-x` | `(- 0 x)`；负数字面量在词法期折叠为 `-5` |
| `~x` | `(Math.bit_not x)`（机器字宽，文档化偏差） |
| `<< >> & \| ^` | `Math.bit_shl` / `bit_ashr` / `bit_and` / `bit_or` / `bit_xor` |
| `==` / `!=` | `(equal? a b)` / `(not (equal? a b))`（字符串按内容、列表深度、数字按值，与 Python 一致；**字典按包装对象身份**，文档化） |
| `< <= > >=` | NUM→原生；STR→`%p_strcmp` 比较；未知→`%p_lt/le/gt/ge` |
| `in` / `not in` | 类型直出或 `%p_in` / `(not (%p_in ...))` |
| `is None` / `is not None` | `(eq? x #null)` / `(not (eq? x #null))` |
| `is`（其他） | `(eq? x y)`（堆对象身份；立即值语义与 eq? 一致） |

> 注意 `==` 不能用 Animac 的 `==`（= `eqv?`，堆对象比身份），否则 `s1 == s2` 对内容相同的字符串会误判。

### 9.4 下标、切片、成员

| Python | 生成（类型已知时） | 未知时 |
|---|---|---|
| `lst[i]` | `(get_item lst (if (< i 0) (+ (length lst) i) i))`（`lst`/`i` 若含副作用，先落 `%tN` 各求值一次） | `(%p_getitem lst i)` |
| `s[i]` | `(%p_str-index s i)`（`String.charAt` 不支持负索引，需调整） | 同上 |
| `d[k]` | `(Table.get (get_item d 1) k)` | 同上 |
| `s[a:b]` | `(String.slice s a b)`（`String.slice` 支持负索引与截断，实测）；端点省略时补 `0` / `(String.length s)` | v1：无法静态确定 → 编译错误（v1.5 用 `%p_string?` 运行期分派） |
| `lst[a:b]` | `(%p_slice lst a b)`（`#undefined` 表示省略的端点） | `%p_slice` |
| `x[a:b:c]` | v1 不支持非 1 步长 | 报错 |

`x[i] = v` 类型已知：列表用 `set_item!`，字典用 `Table.set`；字符串赋值按 Python 语义是错误，编译期报错。

### 9.5 调用、方法、属性

- 直接调用：`f(a, b)` → `(f a b)`；`f` 是模块成员 → `(%p_m_mod.f a b)`；
- `obj.method(args)`：
  - 静态类型已知 → 查方法表（§10.4）直出 `(%p_m_<name> obj args...)`；
  - 类型未知 → v1 直接报错（"无法确定方法接收者类型"），并提示加类型标注注释或改用函数式写法；v2 再做 `%p_method_<name>` 运行期分派；
  - 未知方法名 → 编译期报错并列出支持的方法；
- 对象属性 `obj.attr`（非模块）：不支持（没有对象模型），报错；
- 模块属性赋值 `mod.x = v` → `(set! %p_m_mod.<mangle(x)> v)`（实测跨模块 `set!` 有效）；若模块中没有 `x` 则链接失败（不能动态新建属性）；
- 关键字实参：v1 不支持。**例外优化（v1.5）**：被调者是本模块已知 `def` 时，可在翻译期把关键字实参重排为位置实参并检查元数。

### 9.6 列表推导式（IIFE，顺带修正作用域）

```python
ys = [i * i for i in range(n) if i % 2 == 0]
```
→
```scheme
(set! ys
  ((lambda (%p_acc0)
     (define i #undefined) (define %p_cur0 #undefined) (define %p_step0 #undefined)
     (set! %p_cur0 0) (set! %p_step0 1)
     (while (if (> %p_step0 0) (< %p_cur0 n) (> %p_cur0 n))
       { (set! i %p_cur0)
         (set! %p_cur0 (+ %p_cur0 %p_step0))
         (if (equal? (%p_mod i 2) 0) (push %p_acc0 (* i i))) })
     %p_acc0)
   `()))
```

优点：

- 累加器 `%p_acc0` 是 IIFE 的形参 → 每次求值天然新鲜，不污染外层提升表；
- **循环变量 `i` 属于 IIFE 的 lambda 区域**，与 Python 3 "推导式有自己的作用域" 一致（推导式内赋值不影响外层同名变量）；
- 嵌套推导式/多 `for` 子句按书写顺序展开成嵌套 `while`；
- 推导式内引用外层变量 → lambda 闭包捕获 ✓。

字典推导式同理，累加器换成 `%p_dict-new` + `Table.set`；生成器表达式（`(x for x in ...)`）不支持（需要惰性迭代器）。

### 9.7 f-string（v1.5）

```python
f"x={x}, n={n+1}"
```
→
```scheme
(String.concat "x=" (String.concat (%p_str x) (String.concat ", n=" (%p_str (+ n 1)))))
```

若某段表达式静态类型为 STR，直接嵌入省掉 `%p_str`；`:` 格式说明符、`!r/!s/!a`、嵌套 `{}`、`=` 调试形式报"不支持"。

---

## 10. 运行时前奏（prelude）

前奏是**普通 `define`** 的集合（不用宏，规避 C13），由翻译器内联到每个模块体最前（见 §10.5）。以下代码已在本机 `./main` 上编译、运行、逐项验证（探针 `t20.scm`）。

```scheme
; ===== py2scm runtime prelude (v1) =====
(native Math)
(native String)
(native Table)
(native System)

; --- 1. 类型判定 -------------------------------------------------------------
; 全类型安全的 string?（仓库 test/syntax_torture.scm J 节同款技巧）
(define %p_string? (lambda (v) (equal? v (String.atom_to_string v))))
; 浮点表示判定：整数 v 满足 (/ v 1) 为浮点且表示不同 → eq? 为假
(define %p_float?  (lambda (v) (eq? v (/ v 1))))

; 字典 = ('%p_dict <Table>)。包装使"是否字典"可判定、空字典长度可安全取到
(define %p_dict? (lambda (v)
  (if (list? v)
      (if (== (length v) 2) (eq? (get_item v 0) '%p_dict) #f)
      #f)))
(define %p_dict-new (lambda () (cons '%p_dict (cons (Table.make) '()))))
(define %p_dict-tbl (lambda (d) (get_item d 1)))

; --- 2. 真值 ----------------------------------------------------------------
(define %p_falsy (lambda (v)
  (cond ((eq? v #f) #t)
        ((eq? v #null) #t)
        ((eq? v #undefined) #t)
        ((number? v) (== v 0))
        ((list? v) (if (%p_dict? v) (== (Table.length (%p_dict-tbl v)) 0) (== (length v) 0)))
        ((%p_string? v) (== (String.length v) 0))
        (else #f))))
(define %p_truthy (lambda (v) (not (%p_falsy v))))

; --- 3. len / 下标 / 切片 / 赋值 --------------------------------------------
(define %p_len (lambda (v)
  (cond ((list? v) (if (%p_dict? v) (Table.length (%p_dict-tbl v)) (length v)))
        ((%p_string? v) (String.length v))
        (else 0))))
(define %p_str-index (lambda (s i)
  (if (< i 0)
      (if (< (+ (String.length s) i) 0) "" (String.charAt s (+ (String.length s) i)))
      (String.charAt s i))))
(define %p_getitem (lambda (o k)
  (cond ((list? o) (if (%p_dict? o)
                        (Table.get (%p_dict-tbl o) k)
                        (if (< k 0) (get_item o (+ (length o) k)) (get_item o k))))
        ((%p_string? o) (%p_str-index o k))
        (else #undefined))))
(define %p_setitem! (lambda (o k v)
  (if (list? o)
      (if (%p_dict? o)
          (Table.set (%p_dict-tbl o) k v)
          (set_item! o (if (< k 0) (+ (length o) k) k) v))
      #undefined)))
(define %p_slice (lambda (l a b)
  (define n (length l)) (define out `())
  (if (undefined? a) (set! a 0))
  (if (undefined? b) (set! b n))
  (if (< a 0) (set! a (+ n a)))
  (if (< b 0) (set! b (+ n b)))
  (if (< a 0) (set! a 0)) (if (> a n) (set! a n))
  (if (< b 0) (set! b 0)) (if (> b n) (set! b n))
  (if (< b a) (set! b a))
  (while (< a b) (push out (get_item l a)) (set! a (+ a 1)))
  out))

; --- 4. 算术（Python 语义） --------------------------------------------------
(define %p_floordiv (lambda (a b) (Math.floor (/ a b))))
(define %p_mod (lambda (a b) (- a (* b (Math.floor (/ a b))))))
(define %p_int (lambda (x)
  (if (number? x) (if (< x 0) (Math.ceil x) (Math.floor x)) (String.parseNumber x))))
(define %p_float (lambda (x) (if (number? x) (/ x 1) (String.parseNumber x))))
(define %p_add (lambda (a b)
  (cond ((number? a) (+ a b))
        ((list? a) (if (%p_dict? a) #undefined (%p_list-concat a b)))
        ((%p_string? a) (String.concat a b))
        (else #undefined))))

; --- 5. 字符串比较 ----------------------------------------------------------
(define %p_strcmp (lambda (a b)
  (define ca 0) (define cb 0)
  (define na (String.length a)) (define nb (String.length b))
  (define n (if (< na nb) na nb)) (define i 0) (define r 0) (define done #f)
  (while (and (< i n) (not done))
    (set! ca (String.charCodeAt i a)) (set! cb (String.charCodeAt i b))
    (if (< ca cb) { (set! r (- 0 1)) (set! done #t) })
    (if (> ca cb) { (set! r 1) (set! done #t) })
    (set! i (+ i 1)))
  (if done r (if (< na nb) (- 0 1) (if (> na nb) 1 0)))))
(define %p_lt (lambda (a b) (if (number? a) (< a b) (< (%p_strcmp a b) 0))))
(define %p_le (lambda (a b) (if (number? a) (<= a b) (<= (%p_strcmp a b) 0))))
(define %p_gt (lambda (a b) (if (number? a) (> a b) (> (%p_strcmp a b) 0))))
(define %p_ge (lambda (a b) (if (number? a) (>= a b) (>= (%p_strcmp a b) 0))))

; --- 6. str / repr / 输出 ---------------------------------------------------
(define %p_num->str (lambda (n) (String.atom_to_string n)))   ; 整值不带 .0（见 §10.3）
(define %p_repr (lambda (v)
  (cond ((eq? v #t) "True") ((eq? v #f) "False")
        ((eq? v #null) "None") ((eq? v #undefined) "None")
        ((number? v) (%p_num->str v))
        ((list? v) (if (%p_dict? v) (%p_dict->str v) (%p_list->str v)))
        ((%p_string? v) (String.concat "\"" (String.concat v "\"")))
        (else "#<function>"))))
(define %p_str (lambda (v)
  (cond ((eq? v #t) "True") ((eq? v #f) "False")
        ((eq? v #null) "None") ((eq? v #undefined) "None")
        ((number? v) (%p_num->str v))
        ((list? v) (if (%p_dict? v) (%p_dict->str v) (%p_list->str v)))
        ((%p_string? v) v)
        (else "#<function>"))))
(define %p_list->str (lambda (l)
  (define i 0) (define out "[") (define n (length l))
  (while (< i n)
    (if (> i 0) (set! out (String.concat out ", ")))
    (set! out (String.concat out (%p_repr (get_item l i))))
    (set! i (+ i 1)))
  (String.concat out "]")))
(define %p_dict->str (lambda (d)
  (define ks (Table.keys (%p_dict-tbl d))) (define i 0) (define out "{")
  (define n (length ks))
  (while (< i n)
    (if (> i 0) (set! out (String.concat out ", ")))
    (set! out (String.concat out (%p_repr (get_item ks i))))
    (set! out (String.concat out ": "))
    (set! out (String.concat out (%p_repr (Table.get (%p_dict-tbl d) (get_item ks i)))))
    (set! i (+ i 1)))
  (String.concat out "}")))
(define %p_abort (lambda (msg) (display msg) (newline) (System.exit)))

; --- 7. 成员测试 / 列表运算 -------------------------------------------------
(define %p_list-contains (lambda (l x)
  (define i 0) (define found #f) (define n (length l))
  (while (and (< i n) (not found))
    (if (equal? (get_item l i) x) (set! found #t))
    (set! i (+ i 1)))
  found))
(define %p_str-contains (lambda (hay needle)
  (define n (String.length needle)) (define h (String.length hay))
  (define i 0) (define found #f)
  (while (and (<= (+ i n) h) (not found))
    (if (String.equals (String.slice hay i (+ i n)) needle) (set! found #t))
    (set! i (+ i 1)))
  found))
(define %p_in (lambda (x c)
  (cond ((list? c) (if (%p_dict? c) (Table.contains (%p_dict-tbl c) x) (%p_list-contains c x)))
        ((%p_string? c) (%p_str-contains c x))
        (else #f))))
(define %p_list-concat (lambda (a b)
  (define i 0) (define out `()) (define n (length a)) (define m (length b))
  (while (< i n) (push out (get_item a i)) (set! i (+ i 1)))
  (set! i 0)
  (while (< i m) (push out (get_item b i)) (set! i (+ i 1)))
  out))
(define %p_range (lambda (a b s)                       ; 表达式位置的 range：物化
  (define out `()) (define i a)
  (if (> s 0)
      (while (< i b) (push out i) (set! i (+ i s)))
      (while (> i b) (push out i) (set! i (+ i s))))
  out))
(define %p_to_list (lambda (v)                          ; 未知可迭代对象 → 列表
  (define out `()) (define i 0)
  (cond ((list? v) v)
        ((%p_string? v) { (while (< i (String.length v)) (push out (String.charAt v i)) (set! i (+ i 1)))
                          out })
        (else out))))

; --- 8. 常用内建 ------------------------------------------------------------
(define %p_min (lambda (a b) (if (< a b) a b)))
(define %p_max (lambda (a b) (if (> a b) a b)))
(define %p_sum (lambda (l)
  (define i 0) (define s 0) (define n (length l))
  (while (< i n) (set! s (+ s (get_item l i))) (set! i (+ i 1)))
  s))
(define %p_any (lambda (l)
  (define i 0) (define r #f) (define n (length l))
  (while (and (< i n) (not r)) (if (%p_truthy (get_item l i)) (set! r #t)) (set! i (+ i 1)))
  r))
(define %p_all (lambda (l)
  (define i 0) (define r #t) (define n (length l))
  (while (and (< i n) r) (if (%p_falsy (get_item l i)) (set! r #f)) (set! i (+ i 1)))
  r))

; --- 9. 方法（示例子集；L1 按同一模式扩展） --------------------------------
(define %p_m_append (lambda (l v) (push l v)))
(define %p_m_extend (lambda (l m)
  (define i 0) (define n (length m))
  (while (< i n) (push l (get_item m i)) (set! i (+ i 1)))
  #null))
(define %p_m_pop (lambda (l) (pop l)))
(define %p_m_join (lambda (sep l)
  (define i 0) (define out "") (define n (length l))
  (while (< i n)
    (if (> i 0) (set! out (String.concat out sep)))
    (set! out (String.concat out (get_item l i)))
    (set! i (+ i 1)))
  out))
(define %p_m_split (lambda (s sep)
  (define out `()) (define n 0) (define m 0) (define i 0) (define start 0)
  (set! n (String.length s)) (set! m (String.length sep))
  ; 空分隔符必须显式拒绝：否则推进量为 0，退化为死循环（实测）
  (if (== m 0) (%p_abort "ValueError: empty separator"))
  (while (<= (+ i m) n)
    (if (String.equals (String.slice s i (+ i m)) sep)
        { (push out (String.slice s start i)) (set! start (+ i m)) (set! i (+ i m)) }
        (set! i (+ i 1))))
  (push out (String.slice s start n))
  out))
(define %p_m_keys (lambda (d) (Table.keys (%p_dict-tbl d))))
(define %p_m_get (lambda (d k defv)
  (if (Table.contains (%p_dict-tbl d) k) (Table.get (%p_dict-tbl d) k) defv)))
```

### 10.1 关键技巧说明（供评审）

1. `%p_string?` 的完备性：`String.atom_to_string` 对字符串返回**内容副本**、对其他类型返回空串或类型不符的文本，因此 `equal?` 只有在"v 是字符串"时为真。空串也成立（副本与原文内容相同）。仓库测试已把该模式固化为 `st-string?`。
2. `%p_dict?` 为何必须包一层：`Table.length` 对**闭包/字符串**会运行期报错，而"非列表、非字符串的 handle" 无法与闭包区分（`typeof` 一律 `"handle"`）。包装成二元列表后，标签 `'%p_dict` + `length==2` 即可安全判定，且 `eq?` 对符号按拼写比较。
3. 真值分派顺序：先 `list?`，再用 `%p_dict?` 把"字典包装"与"普通列表"分开（前者取内层 `Table.length`，后者取 `length`）。若先判 `%p_dict?` 会多做一次 `length` 检查；若跳过 `%p_dict?` 直接取 `length`，空字典的 `length` 是 1（包装本身），会被误判为真。
4. 所有累加器以 `` `() `` 起步：`'()` 是共享常量，`push` 会污染全局；`` `() `` 每次求值新建（探针 `t7.scm`）。
5. 前奏函数互相引用依赖 Animac 的 `define` 提升（区域级可见），所以声明顺序无关。

### 10.2 字典表示与键限制

- 键类型：v1 限 **字符串（字面量且 ≤32 字符，或运行期构造的 ≤32 字符串）** 与数字；
- 若键是字面量且超长 → **翻译期报错**（能静态发现的就静态发现）；
- 运行期构造的超长键：默认**不做**每次字典操作都检查（`%p_string?` 会复制键，热路径不可接受），由 `Table` 在运行期抛 VM 异常；可选 `--py-check-keys` 在键位置插入 `(and (%p_string? k) (> (String.length k) 32))` 守卫并 `%p_abort "dict key too long (>32)"`，建议只在调试/测试期开启；
- 数字键按 Animac 表示区分（`1` 与 `1.0` 不同键）——与 Python 不一致，文档化；如需归一化，可在前奏加 `%p_key`（`"n:" + %p_num->str`），代价是浮点精度塌缩（`%g`）。
- 字典顺序：`Table.keys` 无保证 → `for k in d`、`print(d)` 的顺序可能与 CPython 不同，文档化并在黄金测试中规避。

### 10.3 数值语义

- `/` 恒浮点（与 Python 一致）；`//`、`%`、`**` 通过助手得到 Python 语义（结果仍是浮点表示，无法回转成 Animac 整数）；
- 输出策略：`%p_num->str` 用 `String.atom_to_string`，**整值浮点不带 `.0`**。因此 `print(4 / 2)` 输出 `2`（Python 是 `2.0`）——这是"整数打印不出 `.0`"的取舍；反向的取舍（整值一律补 `.0`）会让 `print(len("abc"))` 变成 `3.0`，更糟。文档化，并用 `--py-float-suffix` 提供开关；
- 浮点精度：`%g`（6 位有效数字），`print(0.1+0.2)` 输出 `0.3`（Python `0.30000000000000004`）；`print(1/3)` 输出 `0.333333`。文档化；黄金测试避开高精度浮点。

### 10.4 方法表（v1 建议）

| 接收者类型 | 方法 | 生成 | 备注 |
|---|---|---|---|
| list | `append(x)` | `(%p_m_append l x)` | 原地 push，返回 None |
| list | `extend(m)` | `(%p_m_extend l m)` | 原地 push 每个元素 |
| list | `pop()` | `(%p_m_pop l)` | 空表返回 `#undefined`（Python 抛 IndexError） |
| list | `insert(i,x)` | `(%p_m_insert l i x)` | 负索引调整，越界追加 |
| list | `index(x)` | `(%p_m_index l x)` | 未找到返回 `-1`（Python 抛 ValueError） |
| list | `count(x)` | `(%p_m_count l x)` | |
| list | `reverse()` | `(%p_m_reverse l)` | 原地反转（`set_item!` 交换） |
| list | `sort()` | `(%p_m_sort l)` | 仅数字，插入排序 O(n²)，v2 换快排 |
| str | `upper()/lower()` | `(%p_m_upper s)` | `charCodeAt`+`fromCharCode` |
| str | `strip()/lstrip()/rstrip()` | `(%p_m_strip s)` | 仅空格 | 
| str | `split(sep)` | `(%p_m_split s sep)` | `sep=None` 等价 `" "`（简化）；空分隔符按 ValueError 处理（`%p_abort`） |
| str | `join(lst)` | `(%p_m_join s lst)` | |
| str | `replace(a,b)` | `(%p_m_replace s a b)` | 全部替换 |
| str | `startswith/endswith(p)` | `(%p_m_startswith s p)` | 用 `String.slice` + `equals` |
| str | `find(p)` | `(%p_m_find s p)` | 未找到 `-1` |
| dict | `get(k[,d])` | `(%p_m_get d k d)` | 缺省实参补 `#null` |
| dict | `keys()/values()/items()` | `(%p_m_keys …)` | 返回**新列表**（Python 返回视图；文档化） |
| dict | `pop(k)` | `(%p_m_dpop d k)` | 不存在返回 `#undefined` |

方法名的翻译在静态类型已知时直出；未知类型 + 方法 → 编译期错误（提示 `--py-strict` 之外的迁移写法）。

### 10.5 前奏的存放与内联

- 默认**内联**：每个模块体最前输出前奏（自包含，`import` 语义不受影响）。代价：模块代码量、静态 `opstack_depth`（实测附录 A demo 达 1642）、每模块一份闭包；
- 可选 `--py-prelude=external`：翻译器只输出 `(import %p "%p_prelude.scm")`，并把前奏写成模块文件；调用变为 `(%p.%p_str …)`。省内存，但要求宿主随附该文件（无文件系统的嵌入式宿主不可用）；
- 前奏的"单一事实来源"就是 `src/am_py2scm.c` 里的 `static const wchar_t *const PY_PRELUDE[]`
  （一行 Scheme 源码 = 一个 `L"…"` 元素，`NULL` 结尾），由 `py_emit_prelude()` 逐行发射。
  这样翻译器是**单文件内聚**的：没有 `tools/` 目录、没有构建期代码生成、也不依赖 python3；
  不单独放 `.scm` 是因为 `Makefile` 的 `$(wildcard src/*)` 会把 `src/*.scm` 送进链接器
  （实测 `ld: syntax error`）。前奏自检：`./main --py-dump-prelude > /tmp/p.scm && ./main /tmp/p.scm`
  （`testall_py.sh` 已包含该检查），此外每个 `.py` 用例都会内联并编译整份前奏。

---

## 11. 内建映射总表

| Python | 生成 | 备注 |
|---|---|---|
| `print(...)` | `{ (display (%p_str a)) (display " ") … (newline) }` | 仅位置实参；`sep/end/file` 不支持 |
| `len(x)` | `length` / `String.length` / `Table.length` / `%p_len` | 按类型 |
| `str(x)` / `repr(x)` | `%p_str` / `%p_repr` | |
| `int(x)` | `(%p_int x)` | 数字截断（向零）；字符串 → `String.parseNumber`（浮点表示） |
| `float(x)` | `(%p_float x)` | |
| `bool(x)` | `(%p_truthy x)` | |
| `abs(x)` | `(Math.abs x)` | 返回浮点 |
| `min(a,b,…)` / `max(...)` | 二元折叠 `%p_min`/`%p_max` | v1 仅 2 参且仅数字（`<`/`>` 只能比数字），v2 支持多参/列表/字符串 |
| `sum(lst)` | `(%p_sum lst)` | 起始值 0；`sum(lst, start)` v2 |
| `range(...)` | 表达式位置 → `(%p_range a b s)`；`for` 头部 → 计数循环 | |
| `any/all(lst)` | `%p_any` / `%p_all` | |
| `enumerate/zip/sorted/reversed/map/filter` | v2 | |
| `isinstance/type/id/hash` | 不支持 | |
| `input/open` | 不支持 | 无 stdin/文件 API |
| `AssertionError`/异常类 | 不支持 | `assert` 编译为 abort |

---

## 12. 诊断

### 12.1 消息格式

```
[Py] 语法错误   @ 12:5: 期望 ':'，得到 NEWLINE
[Py] 缩进错误   @ 20:1: 缩进不匹配（栈顶 4，本行 2）
[Py] 不支持     @ 33:1: class 定义（Py-A 子集不支持；建议改为模块级函数 + 字典）
[Py] 名字错误   @ 41:9: 未定义的名字 'foo'（不是局部/模块/导入/内建）
[Py] 类型错误   @ 55:12: 无法确定方法 'append' 的接收者类型（改用列表字面量/显式循环，或用 --py-strict 全局定位未知点）
[Py] 字面量限制 @ 60:14: 字典字符串键长度 40 > 32（Animac Table 限制）
```

- 统一写入 `am_py_last_error()`（UTF-32，256 字符上限，与 JS 版一致）并同时 stderr 输出（自写 UTF-8 编码，兼容 newlib）；
- 错误分类前缀便于 grep 与测试（`[Py] 语法错误`、`[Py] 不支持` …）；
- 生成码中的换行/缩进保持与源语句同序，`--py-translate` 产出的 .scm 可读、便于对照源行（行号注释 `; @line N` 属 v2 增强，当前未发射）；
- 不做错误恢复：首个错误即返回 NULL（与 JS 版一致）；REPL 失败时清空累积缓冲，避免毒化后续输入（JS 版已修复该 bug，照抄其逻辑）。

### 12.2 运行期错误映射

| Animac 运行期现象 | 对应 Python 语义 | 处理 |
|---|---|---|
| 越界 `get_item` → `#undefined` | `IndexError` | 文档化：返回 None（可在 `--py-strict` 下插入显式检查） |
| `Table` 超长键 → VM 异常 | `TypeError`/正常运行 | 默认保留 VM 异常；`--py-check-keys` 下转为 `%p_abort` 明确消息 |
| 除零 → VM 异常 | `ZeroDivisionError` | 当前直接终止；v2 可用 `call/cc`+`dynamic-wind` 做 try/except |
| 非尾递归超帧栈 | `RecursionError` | 同量级（1024 vs 1000），消息不同 |

---

## 13. 测试方案

### 13.1 与 CPython 对拍（最强手段）

因为子集语义就是"Python 的语义"，**同一份 `.py` 分别用 `python3` 与 `./main` 运行，逐字节比对 stdout**：

```
test/py/<case>.py          用例（只用 Py-A 子集）
test/py/<case>.expected    python3 生成的黄金输出（提交入库）
testall_py.sh              翻译 + 运行 + diff（也做 CPython 复核）
```

对拍时必须规避的已知偏差（写进 runner 的"白名单"或直接不许出现在用例里）：浮点高精度输出、字典迭代顺序、`print(4/2)` 的 `.0`、`assert`/越界的异常文本。建议用例集以**整数输出为主**。

推荐用例：`fizzbuzz`、`factorial`（尾递归）、`fib`、`quicksort`（列表原地 set_item!）、`sieve`（嵌套循环 + continue）、`wordcount`（字典/字符串方法）、`bintree`（闭包/字典对象）、`matrix`（嵌套列表推导式）、`jsonish`（递归打印）、`state_machine`（global）、`early_return`（三重循环 + return，专门验证 §8.6 守卫）、`closure_counter`（循环闭包晚绑定）、`comprehension_scope`（Python 3 推导式作用域）。

### 13.2 单元测试矩阵

| 层 | 用例 |
|---|---|
| 词法 | 缩进栈（含 tab/空格混用）、显式续行、三引号、raw 串、`\x/\u`、f-string 简单形、hex/下划线数字、注释行不产生 NEWLINE |
| 解析 | 优先级/结合性表（`-2**2`、`2**-1`、`not a == b`、链式比较）、单行 suite（`if c: x = 1`）、`elif` 链、lambda 形参 |
| 作用域 | 参数被赋值（不得再 `define`）、`global`/`nonlocal`、嵌套 def 闭包、模块重定义（`def f` 两次 → 一次 define + set!） |
| 名字 | 关键字/内建同名变量（`begin`、`length`、`_`、`display`）、导入别名与成员改写 |
| 语句 | 每种 return 策略各 3 例、`for`+`continue`（含负步长 range）、嵌套循环 return、`d[k] += v` 目标只求值一次（副作用探针） |
| 表达式 | 真值表（`0 "" [] {} None`）、`and/or` 值语义、链式比较单次求值、`is None`、`/ // % **` 符号矩阵 |
| 前奏 | `./main src/am_py_prelude.scm` 编译通过；另备 `test/py_prelude_selftest.scm` 对每个助手写断言（沿用 `test/` 的 `check` 风格） |
| 错误路径 | `test/errors_py/*.py` 每文件一个不支持构造，断言非零退出且 stderr 含关键字（对齐 `testall_errors.sh` 的 `;; expect-stderr:` 约定） |
| 集成 | `.py` 直接被 `./main` 运行；`import` 两模块；REPL `.py` 多轮提交 + 重定义函数 + `.reset` |

### 13.3 回归接入

- 已落地 `testall_py.sh`：`test/py/*.py` 与 CPython 生成的 `.expected` 逐字节比对；`test/py/imports/` 先 `--py-translate` 依赖再运行；`test/py/errors/*.py` 断言非零退出且 stderr 含 `[Py]`；
- `test/py/scheme_ports/`：从 `test/*.scm` 移植的 27 个用例（486 条断言），与 CPython 对拍，清单见该目录 `README.md`；
- 用法：`bash testall_py.sh`（`MAIN=./main_amalg bash testall_py.sh` 可测 amalgamation 形态），共 50 项，逐项 30s 超时；
- 已加入 `doc/AGENTS.md` 的测试体系说明；
- 与 C/Amalgamation 双形态一致：翻译器同样编入 amalgamation（`include/animac.h` 登记 `am_py2scm.h`），`testall_amalg_py.sh` 跑同一批 `.py` 并逐字节比对（与现有 `testall_amalg.sh` 策略一致）；
- 测试用例里的断言前缀独立（如 `py_`），避免与其他用例槽位冲突（`doc/AGENTS.md` 的约定）。

---

## 14. 性能

### 14.1 成本来源与对策

| 来源 | 量级 | 对策 |
|---|---|---|
| 动态类型助手（`%p_truthy`/`%p_getitem`…） | 每次几次分支 + 可能一次字符串复制（`%p_string?`） | 类型推断直出；`--py-strict` 定位未知点；把 `%p_string?` 只用于"确实需要判字符串"的分支 |
| 列表迭代脱糖 | 每轮 2 次 `set!` + 1 次 `get_item` + `length` | 循环外提出 `length`？不行（列表可变，Python 语义要求每轮判长度）；可对"常量长度"的 range 特化 |
| `range` 循环 | 每轮 2 次比较（方向判断） | 步长为字面常量时在翻译期折叠方向条件（`(while (< cur end) …)`） |
| 非尾返回标志 | ~0.1µs/调用 + 每语句 2 条指令 | 尾返回直出；v2 用编译期 CPS 消除 |
| 前奏内联 | 每模块多几十 KB 码 + 静态 opstack（~1650） | `--py-prelude=external` |
| 文本再解析 | 与解释器前端同阶（一次性） | 可接受；`--py-cache` 后续可加 |

### 14.2 基准建议

沿用 `benchmark/` 的框架，新增 `benchmark/py/`：`fib(27)`、`loop_sum(1e6)`、`list_sort`、`string_build`、`dict_count`，与 `python3` 和手写 Scheme 三方对比，记录"生成码 vs 手写"的差距，作为类型推断与优化项的依据。

### 14.3 可选优化（按投入排序）

1. 类型推断直出（收益最大，已设计）；
2. `range` 方向常量化、`while` 条件取反合并；
3. `%p_string?` 快路径：先用 `(atom? v)` 排除立即值，减少对字符串的复制（字符串仍是必须复制的分支，无法避免）；
4. 局部 `length` 提升（需证明列表在循环内不被 `push/pop/set_item!`，比较保守，暂缓）；
5. 编译期 CPS 替代返回标志；
6. 内联 `%p_str`/`%p_add` 的常见二分（`number?` 先行）。

---

## 15. 实施计划

| 阶段 | 内容 | 交付物 | 估算 |
|---|---|---|---|
| M1 | 词法（缩进、字符串、数字）+ 表达式/赋值/print/if/while 的解析与发射；`main.c` `.py` 入口 | 可跑通 `hello`/`fizzbuzz` | ~1200 行 C |
| M2 | 作用域分析 + 提升 + 名字改写；`def`/`return`（A/B 两档）+ `for` 脱糖；前奏 v0 | 算法题用例集通过 | ~900 行 C |
| M3 | 类型推断 + 动态助手 + 方法表；`import`/`from-import`/`__name__`；列表推导式；诊断打磨 | 与 CPython 对拍通过 L0/L1 用例 | ~800 行 C + 前奏 300 行 |
| M4 | REPL `.py` 模式（prior_names、前奏只出一次）；`--py-strict`、`--py-dump-scheme`；黄金测试与 runner 接入 `testall.sh` 体系 | 双形态回归零差异 | ~300 行 C |
| M5 | 可选：f-string、切片、字典推导式、`sorted/enumerate`、前奏外置、性能基准 | 文档补充 | 迭代 |

代码组织建议（单文件即可，按节分隔；如需拆分，`py_lex/py_parse/py_resolve/py_emit`，但**所有 static 符号加 `py_` 前缀**，避免 `amalgamate.sh` 改名表变动）：

```
src/am_py2scm.c
  §1 arena / 错误 / 公共工具
  §2 词法
  §3 AST
  §4 解析
  §5 作用域与改名
  §6 类型推断
  §7 发射器（含语句/表达式/前奏注入）
  §8 顶层入口
```

---

## 16. 风险与未决问题

| # | 风险 | 影响 | 缓解 |
|---|---|---|---|
| R1 | `int`/`float` 表示不可互转（无 API 造整数） | 数值输出与 Python 有偏差；`//` 结果是浮点 | 文档化；建议未来给运行时加 `Math.to_int`/`Math.is_int`（很小的 native 补丁），或接受 |
| R2 | 无 `string?`/`table?` 原语，靠技巧判定 | `%p_string?` 每次复制字符串；`%p_dict?` 需包装 | 类型推断直出；建议运行时加 `string?`/`table?` 谓词（对翻译器收益很大） |
| R3 | `Table` 键 ≤32 字符、数字键 1≠1.0、键序不定 | 部分字典程序行为不同或因键长运行期失败 | 静态检查字面量键；`--py-check-keys` 可选守卫；文档化键序 |
| R4 | 同一区域重复 `define` 是解析错误 | 若提升遗漏会直接编译失败 | 提升表由作用域分析唯一生成；单元测试覆盖"参数同名赋值/多处赋值/REPL 重定义" |
| R5 | 非尾返回走标志方案后失去 TCO | 深递归 + 早退的代码可能超帧栈 | 尾返回直出；文档建议改写；v2 CPS |
| R6 | 无异常机制 | 无法翻译 `try/except`；错误即终止进程 | 明确不支持；v2 用 `call/cc`+`dynamic-wind`（仓库已有协程/generator 先例） |
| R7 | 模块不能导出宏、模块数 ≤32、禁止循环 import | 大型项目受限 | 前奏不用宏；项目模式校验 import DAG 并在超限时提示 |
| R8 | 数值常量折叠可能溢出 Animac 整数载荷 | 大整数静默错误 | 编译期警告；文档指向 `test/big_int.scm` 的现状 |
| R9 | 类型推断不跨模块 | 跨模块调用全走动态助手，性能与体积变差 | 文档建议热点放同模块；v2 可加摘要文件 |
| R10 | 文本输出 + 再解析使调试栈指向生成码 | 排查困难 | `--py-translate` 保存生成码；错误消息始终带 Python 源行号 |

**建议的运行时小补丁（可选，非本方案前置条件）**：`(string? v)`、`(table? v)`、`(Math.to_int x)`、`(Math.is_int x)`、`(String.split s sep)`。这五个原语能把前奏里的技巧与近似全部消掉，并让 `//`/`**`/`len` 的输出与 Python 完全对齐。工作量很小（各自几行 native + 注册表一行），但对翻译质量提升显著。

---

## 附录 A – 完整示例（已与 CPython 逐字节对拍）

### A.1 源程序 `demo.py`

```python
def fizzbuzz(n):
    out = []
    i = 1
    while i <= n:
        if i % 15 == 0:
            out.append("FizzBuzz")
        elif i % 3 == 0:
            out.append("Fizz")
        elif i % 5 == 0:
            out.append("Buzz")
        else:
            out.append(str(i))
        i += 1
    return out

def stats(xs):
    d = {"sum": 0, "count": 0, "max": None}
    for x in xs:
        d["sum"] += x
        d["count"] += 1
        if d["max"] is None or x > d["max"]:
            d["max"] = x
    return d

def squares(n):
    return [i * i for i in range(n) if i % 2 == 0]

def classify(x):
    if x < 0:
        return "neg"
    elif x == 0:
        return "zero"
    return "pos"

print(" ".join(fizzbuzz(15)))
s = stats([3, 1, 4, 1, 5, 9, 2, 6])
print(s["sum"], s["count"], s["max"])
print(squares(10))
for x in [-2, 0, 7]:
    print(x, classify(x))
```

CPython 输出：

```
1 2 Fizz 4 Buzz Fizz 7 8 Fizz Buzz 11 Fizz 13 14 FizzBuzz
31 8 9
[0, 4, 16, 36, 64]
-2 neg
0 zero
7 pos
```

### A.2 生成码

> 说明：为便于把整段代码直接喂给 `./main` 验证，这里用 `(import p "final_prelude.scm")` 引入前奏，因此助手写作 `p.%p_*`；正式输出会把前奏内联，并去掉 `p.` 限定（其余结构完全相同）。本文件已实际运行，输出与 CPython 逐字节一致。

```scheme
(import p "final_prelude.scm")
(native String)
(native Table)
(native Math)

; —— 模块提升表：s、x 与临时名各 define 一次 ——
(define s #undefined)
(define x #undefined)
(define %t0 #undefined)
(define %t1 #undefined)
(define %p_i1 #undefined)
(define %p_it1 #undefined)

(define fizzbuzz (lambda (n)                ; 策略 A：return out 是尾返回
  (define out #undefined) (define i #undefined)
  (set! out `())
  (set! i 1)
  (while (<= i n)
    { (if (equal? (p.%p_mod i 15) 0)
          (p.%p_m_append out "FizzBuzz")
          (if (equal? (p.%p_mod i 3) 0)
              (p.%p_m_append out "Fizz")
              (if (equal? (p.%p_mod i 5) 0)
                  (p.%p_m_append out "Buzz")
                  (p.%p_m_append out (p.%p_str i)))))
      (set! i (+ i 1)) })
  out))

(define stats (lambda (xs)                  ; 策略 A（唯一 return 在尾）+ 字典 IIFE
  (define d #undefined)
  (set! d ((lambda (%p_d0)
             (Table.set (get_item %p_d0 1) "sum" 0)
             (Table.set (get_item %p_d0 1) "count" 0)
             (Table.set (get_item %p_d0 1) "max" #null)
             %p_d0)
           (p.%p_dict-new)))
  (set! %p_i1 0)
  (set! %p_it1 xs)
  (while (< %p_i1 (length %p_it1))
    { (set! x (get_item %p_it1 %p_i1))
      (set! %p_i1 (+ %p_i1 1))
      ; d["sum"] += x ← 目标组件只求值一次
      (set! %t0 d) (set! %t1 "sum")
      (p.%p_setitem! %t0 %t1 (+ (p.%p_getitem %t0 %t1) x))
      (set! %t0 d) (set! %t1 "count")
      (p.%p_setitem! %t0 %t1 (+ (p.%p_getitem %t0 %t1) 1))
      ; 条件上下文：is None / > 都是 BOOL，直接用 and-or 短路
      (if (or (eq? (p.%p_getitem d "max") #null)
              (> x (p.%p_getitem d "max")))
          { (set! %t0 d) (set! %t1 "max")
            (p.%p_setitem! %t0 %t1 x) }) })
  d))

(define squares (lambda (n)                 ; 推导式 → IIFE（累加器新鲜、i 局部）
  ((lambda (%p_acc0)
     (define i #undefined)
     (define %p_cur0 #undefined) (define %p_step0 #undefined)
     (set! %p_cur0 0) (set! %p_step0 1)
     (while (if (> %p_step0 0) (< %p_cur0 n) (> %p_cur0 n))
       { (set! i %p_cur0)
         (set! %p_cur0 (+ %p_cur0 %p_step0))
         (if (equal? (p.%p_mod i 2) 0) (push %p_acc0 (* i i))) })
     %p_acc0)
   `())))

(define classify (lambda (x)                ; 策略 A：if/elif/else 全尾
  (if (< x 0) "neg" (if (equal? x 0) "zero" "pos"))))

(display (p.%p_str (p.%p_m_join " " (fizzbuzz 15)))) (newline)
(set! s (stats `(3 1 4 1 5 9 2 6)))
(display (p.%p_str (p.%p_getitem s "sum"))) (display " ")
(display (p.%p_str (p.%p_getitem s "count"))) (display " ")
(display (p.%p_str (p.%p_getitem s "max"))) (newline)
(display (p.%p_str (squares 10))) (newline)
(set! %p_i1 0)
(set! %p_it1 `(-2 0 7))
(while (< %p_i1 (length %p_it1))
  { (set! x (get_item %p_it1 %p_i1))
    (set! %p_i1 (+ %p_i1 1))
    (display (p.%p_str x)) (display " ")
    (display (p.%p_str (classify x))) (newline) })
```

`./main` 输出与 CPython **逐字节一致**（含 `-2 neg` 的空格分隔细节）。

### A.3 非尾返回示例（三重循环）

```python
def find(grid):
    for row in grid:
        for x in row:
            if x == 0:
                break
            if x < 0:
                return x
    return 0
```

策略 B 生成（`%p_ret0`/`%p_retp0` + 两级守卫），实测 `find([[1,2],[3,0,-9],[5]]) = 0`、`find([[1,2],[3,-9]]) = -9`，与 CPython 一致。要点：`return x` 的 `break` 退出内层 `while`；`(if %p_retp0 break)` 依次把控制流传播到外层与包装循环。

---

## 附录 B – 不支持清单与迁移建议

| 构造 | 处理 | 迁移建议 |
|---|---|---|
| `class` / 继承 / 属性 | 报错 | 用"函数 + 字典"模拟：`obj = {"x": 0}; obj["x"] += 1`；方法写成 `def obj_move(o, dx): ...` |
| `try/except/finally/raise` | 报错 | 改为返回值约定（`(ok, value)` 编码）或提前 `return` |
| `with` | 报错 | 展开为显式调用 |
| `yield` / 生成器表达式 | 报错 | 预先物化成列表；或改写为回调风格 |
| `async/await` | 报错 | 用 `System.set_timeout` 续延风格（示例见 `test/sleepsort.scm`） |
| 装饰器 | 报错 | 手工包装：`f = deco(f)` |
| `match` | 报错 | `if/elif` + `==` |
| `*args/**kwargs`、默认参数、关键字实参 | 报错 | 显式传 `None` 并在函数体判断；或改用列表/字典参数 |
| `del` | 报错 | 重建对象；字典可用 `Table.set k #undefined`（等价删除，`%p_setitem!` 已封装） |
| 超 32 字符的字典键 | 翻译期（字面量）/运行期（构造值）报错 | 缩短键或改用列表查找 |
| 任意对象作键/值比较 | 不支持 | 统一用字符串键 |
| `input()`/文件 I/O/`sys.argv`/`os` | 报错 | 数据内嵌为字面量或由宿主注入 |
| 大整数（>59 位） | 编译期警告，运行期静默溢出 | 用列表模拟任意精度（`test/big_int.scm` 思路） |

---

## 附录 C – 实测记录（探针）

所有探针均在仓库根目录用 `./main` 运行（脚本放 `/tmp`，不污染仓库）。落地时建议把它们整理进 `test/py/probe/`（命名如 `probe_truthy.scm`），以便复现本文的每条结论：

| 探针 | 结论 |
|---|---|
| `t1.scm` | `while`/`if`/`continue`/`break`、lambda 内 `define`、`{}` 表达式、`equal?` 字符串与列表、`Math.floor` |
| `t2.scm` | 顶层 `set!` 跨闭包、`begin` 内 `define`、`call/cc` 逃逸返回、10 万次尾递归 |
| `bench2.scm` | 500k 次调用：基线 73ms / 标志方案 122ms / `call/cc` 509ms |
| `t3.scm` | `%p_string?` 技巧对 12 种值的行为（仅字符串为真，含空串） |
| `t5.scm`/`t7.scm` | `'()` 被 `push` 污染（跨调用可见）；`` `() `` 每次求值新鲜 |
| `t6.scm` | `(cdr (cons #f '()))` 新鲜空表；`cons` 链可安全 `set_item!` |
| `dbg3/dbg4.scm` | quasiquote unquote 里的 `lambda`/`if` 不求值 → 必须用 `cons` 链 |
| `t8.scm` | `%p_float?` 判定整数/浮点；`Math.abs/floor/ceil/pow` 均返回浮点；`String.parseNumber` 返回浮点 |
| `t9.scm` | `equal? 1 1.0` 为真；`(if #f 1)` 为 `#undefined`；`%g` 输出 |
| `t21.scm` | `(if 0 …)`/`(if "" …)`/`(if '() …)` 均走真分支（C1） |
| `t12.scm` | 用户 `(define length 1)` 后 `(length lst)` 运行期报错 → 名字必须改写 |
| `t13/t14.scm` | 重复 `define`、两个循环体同名 `define` → `failed to add defines to scope` |
| `t15/t16/t17.scm` | 40 字符键运行期异常；数字键 `1`≠`1.0`；运行期短串键可用 |
| `t18.scm` | `(set! m.count 5)` 可跨模块修改成员 |
| `use.scm`/`mod.scm`/`mod2.scm` | `import` 限定访问、导出全部顶层 define；额外 lambda 包装会隐藏导出 |
| `t20.scm` | 前奏全量自检（字典、方法、切片、strcmp、int、sum/any/all、真值） |
| `demo.scm` | 附录 A.1/A.2 端到端：与 CPython 输出逐字节一致 |
| `b5.scm` | **C19**：`(define fib #undefined)`+`(set! fib (lambda ...))` 时 `fib(2)=0`、`fib(3)=-3`；`(define fib (lambda ...))` 时 1、2 |
| `q1..q5.py` | 实现期验证：快速排序/筛法/词频/嵌套 for 展平/字典自增赋值（q3 曾因方法分派的 `%p_string?` 格式化串未转义 `%` 而崩溃，已修正） |
| `newfeat.py` | `*` 重复、`print(sep=/end=)`、`del d[k]`、字符串比较、位运算 |
| `longkey.py` | 40 字符字典字面量键 → `[Py] 字典字符串键长度 40 > 32`，退出码 1 |
| `find.scm` | 附录 A.3 三重/双重循环 + `return` 守卫传播：`0`、`-9`，与 CPython 一致 |

---

*（本文为设计文档，不含任何代码改动。落地时建议先做 M1 的"垂直切片"——`print`/算术/`if` 跑通——再按 §15 推进，风险点集中在 §16 的 R1/R2/R4。）*
