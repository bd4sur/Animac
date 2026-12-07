# Scheme 测试用例的 Python 忠实移植（Py-A + native + 模块）

本目录把 `test/*.scm` 中可移植的用例改写为 Python 子集（Py-A）**模块**。
文件名与参考 Scheme 文件**一一对应**（`big_int.scm` → `big_int.py`，
`fft.scm` → `fft.py`，……），导入时用 `import <文件名> as <Scheme 别名>`
保留原模块别名。保留原算法与模块结构，**通过 `native(...)` 与 `X.fn(...)`
调用 Animac 本地库**。每个用例同时满足：

1. `python3 <file>.py`（使用 `animac.py` shim）；
2. `./main <file>.py`（翻译到 Animac）；

两者输出**逐字节一致**（`./main` 的装载日志由 `testall_py.sh` 过滤）。

```bash
bash testall_py.sh                 # 仓库根目录；会自动预翻译所有模块
MAIN=./main_amalg bash testall_py.sh

./main test/py/scheme_ports/fft.py # 直接运行也可以：入口的 import 依赖会被
                                   # 自动翻译成同目录 <module>.scm（递归）
```

直接运行 `.py` 时，`main.c` 会读取翻译器记录的 import 列表，把同目录的
`<module>.py` 递归翻译成 `<module>.scm`（生成物留在源目录，已被 `.gitignore`
覆盖）；也可以用 `./main --py-translate a.py b.py` 显式预翻译。

## native 与模块的写法

```python
from animac import *          # 翻译时忽略；CPython 下提供 native 库 shim
native(Math)                  # 对应 Scheme 的 (native Math)
native(String)
native(Table)
import list as List           # 对应 (import List "list.scm")；文件名与 .scm 一致
import fft as FFT

display(String.charCodeAt(0, "0"))   # 参数顺序与 manual 一致（index 在前）
display(String.concat("a", "b"))
display(Math.sqrt(16))
t = Table.make()                      # 原生 Table（不是 Python dict）
Table.set(t, "k", 41)
display(Table.get(t, "k") + 1)
display(mod(7, 2)); display(pow(2, 8))
```

`animac.py` 是 CPython 侧 shim：实现 `Math/String/Table/System` 与伪内建
（`mod/pow/display/newline/length/push/pop/get_item/set_item/is_*`），
并刻意模仿 Animac 语义（`%g` 格式、C 的 round、fmod、59 位无符号位运算、
Table 缺键→None、空表显示为 `'()` 等）。**它只给 CPython 用，翻译器会忽略
`from animac import *`。**

## 已移植模块（27 个，共 459 条断言；另有集成运行器 `test.py`）

| 原 Scheme 用例 | Python 模块 | 断言 | native | import（Scheme 别名） |
|---|---|---:|---|---|
| `big_int.scm` | `big_int.py` | 1 | Math, String | FFT, List |
| `brainfuck.scm` | `brainfuck.py` | 1 | String | List |
| `calculator.scm` | `calculator.py` | 1 | Math, String | List |
| `calendar.scm` | `calendar.py` | 4 | — | — |
| `cas.scm` | `cas.py` | 3 | Math | — |
| `church_encoding.scm` | `church_encoding.py` | 3 | — | — |
| `closure_perf.scm` | `closure_perf.py` | 1 | Math | — |
| `closure_sem.scm` | `closure_sem.py` | 17 | — | — |
| `dpll.scm` | `dpll.py` | 52 | String | — |
| `factorial.scm` | `factorial.py` | 6 | — | — |
| `fft.scm` | `fft.py` | 2 | Math | List |
| `haruhi.scm` | `haruhi.py` | 0 | — | — |
| `huffman.scm` | `huffman.py` | 16 | Math, String, Table | — |
| `interpreter.scm` | `interpreter.py` | 2 | — | — |
| `json.scm` | `json.py` | 91 | Math, String, Table | — |
| `linalg.scm` | `linalg.py` | 35 | Math, String, System | — |
| `list.scm` | `list.py` | 20 | Math | — |
| `man_or_boy.scm` | `man_or_boy.py` | 3 | — | — |
| `miniprolog.scm` | `miniprolog.py` | 13 | String, Table | — |
| `minisql.scm` | `minisql.py` | 14 | Math, String, Table | — |
| `quicksort.scm` | `quicksort.py` | 1 | — | — |
| `quine.scm` | `quine.py` | 1 | — | — |
| `shudu.scm` | `shudu.py` | 28 | — | List |
| `stack_balance.scm` | `stack_balance.py` | 50 | System, Table | — |
| `test_math.scm` | `test_math.py` | 56 | Math | — |
| `test_table.scm` | `test_table.py` | 29 | Table | — |
| `tls.scm` | `tls.py` | 9 | — | — |

- 每个模块都提供 `run()` 与 `if __name__ == "__main__": run()`；`import` 时不产生输出。
- `test.py` 是 `test/test.scm` 的汇总运行器（`import big_int as BigInt` 等）：
  `import` 上述模块并逐个调用 `run()`，额外输出每个模块的 `✅ PASS <name>`（共 16 项）。
  原文的 memstat、异步 sleepsort、Coroutine/Generator/Quasiquote 因 Py-A 缺少
  `System` 定时器 / `call/cc` / 准引用而略去（见下表）。
- 文件名与 `test/*.scm` 一致；由于 Python 的 `list`/`json`/`calendar` 与内建/标准库
  同名，代码中一律使用 `import list as List`、`import json as JSON`、
  `import calendar as Calendar` 的形式，避免遮蔽。

## 未移植的 Scheme 用例

| 用例 | 原因 |
|---|---|
| `coroutine.scm` / `generator.scm` / `yinyang.scm` / `yinyang_cps.scm` | `call/cc`、一等续体 |
| `test_dw_*.scm`（12 个） | `dynamic-wind` |
| `test_fork.scm` / `test_ipc*.scm` / `test_kill_*.scm` / `test_exit*.scm` / `test_deadlock.scm` / `mpmc_pipeline.scm` | 虚拟机进程、FIFO、信号 |
| `test_timer_*.scm` / `sleepsort.scm` | 异步定时器 |
| `test_gc_static_alive.scm` / `test_gc_watermark.scm` / `test_strindex_weak.scm` / `test/gc_attack/*` | GC 水位、静态存活、字符串弱驻留 |
| `test_macro.scm` / `test_mec.scm` | `syntax-rules` 卫生宏 |
| `test_eval.scm` | `System.eval` 动态编译 |
| `builtin_arity.scm` / `errors_runtime.scm` / `test/errors/*` | 编译器诊断/运行期致命错误矩阵 |
| `quasiquote.scm` | 准引用语法 |
| `syntax_torture.scm` | 以 Animac 专有语义为主（typeof、string? 模式、元数、栈纪律、GC、准引用） |
| `test.scm` | 已由 `test.py` 汇总（去掉不可移植的异步/续体模块） |
| `blink.scm` / `llm*.scm` / `mlp.scm` / `llm_model.scm` | `File` / `LLM` 本地库 |

## 与原始 Scheme 实现的对拍（忠实性证据）

对原文定义了 `run` 的模块，用临时 Scheme 驱动
`(import Alias "x.scm") (Alias.run)` 运行原始实现，与本目录的 `.expected`
逐字节比较：

- **完全一致（13 个）**：`big_int`、`brainfuck`、`calculator`、`calendar`、
  `cas`、`church_encoding`、`factorial`、`fft`、`interpreter`、`man_or_boy`、
  `quicksort`、`quine`、`tls`。
- 有已记录适配的差异（3 个）：
  - `list`：布尔输出文本 `#t/#f` vs Python `True/False`（外加一个空行）；
  - `shudu`：随机数源改为测试内确定性 LCG（原实现用 `Math.random`）；
  - `stack_balance`：跳过 11 条依赖 `read/write`、`call/cc`、`dynamic-wind`、
    `System.clear_*/eval/kill` 的断言，并按 Py-A 的 None 表示调整了 `undefined?` 断言。

这 13 个模块的输出与原 Scheme 逐字节相同，说明算法、native 调用与模块结构
都得到了保留。

## 移植适配原则

- **算法不改**：big_int 走 FFT（`fft.py`/`list.py`），fft 用 `Math.cos/sin/PI`，
  json/minisql/huffman/miniprolog/test_table 用 `Table.*`，字符串处理用 `String.*`
  （不用 `ord/chr/切片/格式化` 替代 native 调用）。
- 仅做语言层映射：`car/cdr/cons` → 下标/切片/拼接，`cond` → `if/elif`，
  `#t/#f/#null` → `True/False/None`，symbol → `str`（无法区分处加注释）。
- `call/cc` 的非局部退出用返回标志/显式栈改写；无 TCO 的深尾递归改为 `while`
  （保持迭代次数与顺序）；随机算法用测试内确定性 LCG，且不输出随机值。
- 浮点不直接输出（Animac `%g` 且整值浮点不带 `.0`）；`(- 0 x)` 写成 `0 - x`
  以避免 CPython 的 `-0.0`；`Table.keys` 顺序不保证，输出/断言需要稳定时显式排序。
- 因 Py-A 缺失而跳过的断言逐条在文件头注释（closure_sem 4 条、stack_balance 11 条、
  linalg 1 条、test_table 2 条等）。

## 本轮（重做）发现并修复的翻译器问题

| # | 问题 | 修复 |
|---|---|---|
| 1 | 无 native 调用机制 | 新增 `native(X)` 伪调用与 `X.fn(...)`；模块头部自动发射 `(native X)`；成员名不改写；新增 CPython shim |
| 2 | 无伪内建/类型谓词 | 新增 `mod/pow/display/newline/length/push/pop/get_item/set_item` 与 `is_list/is_atom/is_number/is_null/is_string/is_undefined` |
| 3 | `None` 与 `#undefined` 不等（`Table.get` 缺键、`parseNumber` 失败） | `x is None`/`== None`/`!=` 发射 `%p_is_none`；变量间 `==` 对未知/None 类型改用 `%p_equal` |
| 4 | 尾返回分析误判（嵌套 if 的非尾 return） | 重写 `py_tail_ok`：非末尾 return 一律判为非尾 |
| 5 | 超过 1024 字符的格式化输出被截断（长字符串字面量赋值被丢弃） | `py_sb_appendf` 改为动态扩容重试 |
| 6 | shim 空表显示 `()`（Animac 为 `'()`）、`atom_to_string("x")` 返回 `#<object>` | shim 按 Animac 语义修正 |
| 7 | `match`/`case` 软关键字、未知类型切片、整数 `**` 精度、未知接收者方法等 | 已在上一轮修复，见 `doc/py2scm_design.md` |

## 仍存在的已知差异

- 浮点输出 `%g`（6 位有效数字，整值不带 `.0`）；`%`/`//` 对 >2^53 整数精度有限；
- 整数 59 位宽度；负数位运算与 Python 无限精度补码不同（shim 已按 Animac 59 位模拟）；
- `Table` 的 `1` 与 `1.0` 键在 shim 的 dict 中合并（Animac 区分）；
- 字典/Table 键序不保证（需要时显式排序）；
- 字符串键 ≤32；元组按列表表示；
- 递归深度上限（桌面 1024 帧），移植用例已控制规模；
- Animac 的闭包“快照 + set! 脏标记”语义与 Python 按变量捕获不同
  （`closure_sem` 的 I1-b 以 CPython 结果为准并注释）；
- 文件名与 `test/*.scm` 一致后，`json.py`/`calendar.py` 会遮蔽标准库同名模块；
  直接跑 CPython 时请在本目录运行（脚本目录优先），且确保无未捕获异常
  （异常钩子可能 import 标准库 `json`）。
