# Animac (C) vs QuickJS 性能基准测试报告

> 对照：QuickJS 2025-09-13，源码构建 `-O3`，默认 16 B `JSValue`，未启用 NaN boxing/LTO  
> 主机：AMD Ryzen 7 8745H，Ubuntu 24.04.4，Linux 7.0.0-31，GCC 13.3，16 核，约 13 GiB RAM  
> 计时：小型 C launcher，`CLOCK_MONOTONIC`，进程绑核 CPU 3；warmup 后交替顺序取中位数  
> 基准日期：2026-12-01

## 1. 对语言与引擎的理解

Animac 外形是 Scheme，语义接近早期 JavaScript：

- S 表达式、词法作用域、一等函数、闭包、`call/cc`、`dynamic-wind`、`syntax-rules`。
- 列表不是 cons 链，而是**连续序列容器**：`car`/`get_item` 索引访问，`cdr` 返回拷贝，`push`/`pop`/`set_item!` 原地修改。没有 `apply`、没有点对、没有对象字面量。
- 算术固定二元；`/`、`mod` 恒返回浮点；64 位宿主整数有效位约 59 位；只有 `#f` 为假。
- 自动尾调用优化；非尾递归桌面限制约 1024 帧。

引擎设计：

- 源码 → AST → 宏展开/ARN → IL 字节码；双栈 VM（操作数栈 + 调用帧栈）。
- 闭包采用编译期帧描述符 + 槽位寻址；变量绑定 `am_binding_t` 约 24 B/项。
- 统一内存池（桌面 CLI 默认 **256 MiB**），动态划分为 VM 工作区 + 用户堆区；handle 间接寻址；标记-清除 + 标记-压缩 GC。
- 值采用带低位标签的 64 位 TPV（实测列表元素约 8 B/个）；字符串为 `wchar_t`/Unicode 码点序列。
- CLI 固定执行：解析/链接/编译 → 模块 dump → PackBits 压缩/解压 → 清空 VM → 模块 load → runtime 执行。

QuickJS 是成熟的 ES 字节码解释器（无 JIT），引用计数 + 循环 GC；默认 16 B `JSValue`。两者都不是 JIT，适合对比“解释器/VM + 运行时”本身。

## 2. 基准设计

### 2.1 原则

1. 同一算法分别用 Animac Scheme 与 JavaScript 重写，保证输出结果完全一致。
2. 避开两门语言语义不同的地方：不使用负数 `mod`、不依赖 59 位以上整数、不使用对象字面量、不使用超过 1024 层的非尾递归。
3. 每个程序在内部用 `System.timestamp` / `Date.now` 计时，排除启动/编译；同时用外部墙钟统计整进程。
4. 峰值内存用 `/proc/<pid>/status` 的 `VmHWM`（常驻）与 `VmPeak`（虚拟），由小型 C launcher 在 `exec` 后轮询；内部存活内存用 Animac `System.memstat` + `System.gc`，QuickJS 用 `--std -d` + `std.gc()`。
5. 每项先 warmup 一次；正式测量 speed 7 次、memory 5 次、compile scaling 3 次，交替执行顺序，取中位数；进程绑定 CPU 3。

### 2.2 工作负载

| 名称 | 内容 | 主要观测 |
|---|---|---|
| arith | 10,000,000 次 while 整数累加 | 指令分发、整数算术、循环 |
| fib | 非尾递归 `fib(30)` | 函数调用/返回、参数绑定 |
| call | 3,000,000 次 `call1(inc, sum)` | 高阶/动态调用 |
| closure | 1,000,000 次创建并调用加法闭包 | 闭包分配 + 捕获变量读取 |
| array | 2,000,000 次 push + 顺序读取求和 | 数组/列表分配与索引 |
| sort | 50,000 个伪随机数原地快排 | 递归、索引、比较、写入 |
| table | 500,000 个数字键 set + get | 哈希表 |
| strscan | 2,000,000 次 `charCodeAt` | 字符串索引/内建调用 |
| churn | 200,000 次创建 10 元素小列表并求和 | 小对象分配 + GC/回收 |
| strconcat | 1,500 次 16 字符 `concat`（最终 24 KB） | 不可变字符串拼接 |
| compile | 3,000 个顶层函数定义 + 各调用一次 | 前端 + 模块 dump/load |
| empty | 空程序 | 启动、基线内存 |
| mem_array | 保留 3,000,000 元素列表 | 常驻/存活内存 |
| mem_hash | 保留 500,000 项 Table/Map | 常驻/存活内存 |
| mem_closure | 保留 100,000 个闭包 | 闭包对象内存 |
| mem_churn | 200,000 次小列表分配后 GC | 回收后存活内存 |

> 注：`churn` 用 `(cdr '(0))` 生成每次迭代的空列表，而不是 `(define a '())` + `push`。后者会把静态列表字面量的 static 标志传播到扩容后的列表，导致 GC 不回收。

## 3. 速度结果

中位内部耗时（`System.timestamp` / `Date.now`，ms）；`compile` 无内部计时，取整进程墙钟。

| 基准 | Animac | QuickJS | Animac 慢倍数 |
|---|---:|---:|---:|
| arith | 777 | 339 | 2.29× |
| fib | 1345 | 61 | **22.05×** |
| call | 1078 | 175 | 6.16× |
| closure | 404 | 190 | 2.13× |
| array | 739 | 222 | 3.33× |
| sort | 324 | 63 | 5.14× |
| table | 311 | 112 | 2.78× |
| strscan | 294 | 90 | 3.27× |
| churn | 400 | 212 | 1.89× |
| strconcat | 69 | <1 | 墙钟 **63.1×** |
| compile (3000 函数) | 183.2（墙钟） | 8.9（墙钟） | **20.6×** |

所有程序结果校验一致，7/7 或 5/5 成功。

### 3.1 编译/启动规模扩展

| 顶层函数数 | Animac 墙钟 ms | Animac RSS MB | QuickJS 墙钟 ms | QuickJS RSS MB |
|---:|---:|---:|---:|---:|
| 1,000 | 30.8 | 10.8 | 4.0 | 4.1 |
| 3,000 | 182.8 | 26.2 | 8.8 | 6.2 |
| 5,000 | 705.6 | 41.1 | 14.4 | 8.4 |
| 10,000 | **3,534.2** | **78.9** | 27.2 | 13.4 |

Animac 从 1k 到 10k 增长约 115×，明显超线性；QuickJS 约 6.8×，接近线性。该时间包含 CLI 固定路径的编译、模块 dump、PackBits 压缩/解压、VM reset、模块 load；10k 时模块 dump 已达 4.7 MB。

## 4. 空间结果

### 4.1 峰值常驻内存（VmHWM）与虚拟地址空间（VmPeak）

| 场景 | Animac RSS MB | QuickJS RSS MB | RSS 比 | Animac VmPeak MB | QuickJS VmPeak MB | VmPeak 比 |
|---|---:|---:|---:|---:|---:|---:|
| empty | 2.6 | 2.9 | 0.91× | **265.6** | 4.6 | **57.8×** |
| mem_array (3M) | 35.3 | 49.0 | **0.72×** | 265.6 | 59.6 | 4.45× |
| mem_hash (500k) | 35.1 | 43.2 | **0.81×** | 265.6 | 44.8 | 5.93× |
| mem_closure (100k) | **88.7** | 27.5 | **3.23×** | 272.1 | 29.7 | 9.16× |
| mem_churn (200k) | 3.5 | 2.9 | 1.22× | 265.6 | 4.7 | 56.2× |

### 4.2 GC 后内部存活内存

| 场景 | Animac heap + VM MB | QuickJS `memory used` MB | 说明 |
|---|---:|---:|---|
| mem_array | 32.07 | 45.86 | 3M 元素列表；Animac 更低 |
| mem_hash | 16.08 | n/a | QuickJS `-d` 未统计 Map 条目（仅 0.08 MB），不可比 |
| mem_closure | **70.87** | 13.05 | 100k 闭包；Animac 约 5.4× |
| mem_churn | 0.135 | 0.081 | 回收后均很小 |

## 5. 分析

### 5.1 速度

- **简单循环并不慢**：`arith` 仅 2.29×，说明 Animac 的字节码分发与整数算术在同类小型 VM 中是可用的。
- **函数调用/递归是最大短板**：`fib(30)` 慢 22×；`call` 慢 6.16×；`sort` 慢 5.14×。Animac 每次调用涉及闭包帧、槽位/绑定解析、帧栈操作；QuickJS 有更成熟的调用约定和局部变量槽优化。
- **闭包创建/调用**：`closure` 2.13×，差距小于纯递归；但保留大量闭包时（`mem_closure`）GC 扫描成本显著，墙钟约 15.7×。
- **数组/哈希/字符串扫描**：3× 左右；`churn` 1.89×；内存分配器与 GC 在小对象场景表现尚可。
- **字符串拼接**：QuickJS 的 `s += chunk` 利用 rope/优化，内部计时 0 ms（低于 1 ms 分辨率），Animac 69 ms；墙钟 63×。
- **编译规模**：小脚本启动与 QuickJS 接近（空程序均约 1.4 ms），但顶层定义数增大后 Animac 超线性，10k 函数慢 130×。

### 5.2 空间

- **固定 256 MiB 池是双刃剑**：空程序 VmPeak 265.6 MB，QuickJS 4.6 MB（57.8×）；但池按需分页，空程序 RSS 仅 2.6 MB。对嵌入式/受控环境这是可预测性优势，对桌面/多实例则是虚拟地址浪费。
- **平坦数据（数组/列表、哈希表）Animac 更省 RSS**：3M 元素 35.3 vs 49.0 MB；500k 哈希 35.1 vs 43.2 MB。原因包括 8 B 值 + 连续列表，而 QuickJS 默认 16 B JSValue。若 QuickJS 启用 NaN boxing，其元素内存会下降，本测试未启用。
- **闭包是内存弱项**：100k 闭包 Animac 88.7 MB RSS / 70.9 MB 存活，QuickJS 27.5 / 13.05 MB。按 100k 计，Animac 约 659 B/闭包，QuickJS 约 137 B/闭包。闭包帧按 `nslots + 8` 预留容量、每 binding 24 B，是主要成本。
- **字符串拼接的内存病态**：1,500 次拼接（最终 24 KB）峰值 RSS 134 MB；GC 后存活仅约 0.2 MB。分配器把近 128 MB 堆区都触碰了，碎片化严重。2,000 次拼接（最终 32 KB）直接 OOM：请求 213,912 B 连续块失败，allocator 报告已用 89,550,040 / 134,217,728 B，但进程 heap 仅约 0.2 MB；未触发压缩。
- **小对象 churn**：RSS 3.5 vs 2.9 MB，基本持平；GC 后存活仅 0.135 MB，说明回收有效。

### 5.3 额外观察

- **尾调用**：Animac 1,000,000 次尾递归 94 ms；QuickJS 同写法栈溢出。对于 Scheme 风格尾递归，Animac 有明确能力优势（未计入速度表，因为 QuickJS 不做 TCO，代码不可直接对等）。
- **静态列表字面量 + push 的 GC 行为**：`(define a '())` 后反复 `(set! a '())` + `push`，100k 轮后 heap_used 约 8.39 MB，`System.gc` 后仍为 8.39 MB；改用 `(cdr '(0))` 作为每轮空列表后，GC 后降到 6.8 KB。原因很可能是 `push` 扩容时静态标志被复制。这会让用户程序产生“看似垃圾却不可回收”的常驻内存，值得排查。
- **OOM 时进程退出码仍为 0**：`strconcat` 2,000 次 OOM 后 `main` 返回 0；CI/脚本不能只看退出码，需检查 `[Runtime] 内存耗尽(OOM)` 输出。

## 6. 公平性与局限

1. 这是手写微基准，不是标准测试套件；不能代表所有程序。
2. Animac 列表是连续容器，JS Array/Map 是不同数据结构；已尽量用相同的 push/get/set/索引语义，避免 `cdr` 拷贝类算法。
3. Animac 不支持 JS 对象字面量；哈希对比使用 `Table` vs `Map`，不是 JS object。
4. QuickJS 使用默认 16 B JSValue；未启用 `CONFIG_NAN_BOXING`。若启用，数组/哈希的常驻内存会明显下降。
5. QuickJS 不支持 TCO；尾递归只做能力观察，不放进速度表。
6. Animac CLI 每次都编译 + dump + 压缩 + load，墙钟包含这些；内部计时只覆盖用户代码。`compile` 场景本身就是前端路径，故用墙钟。
7. 计时使用毫秒分辨率；`strconcat` 的 QuickJS 内部值为 0，因此用墙钟比较。
8. CPU governor 为 powersave，绝对数字会随频率变化；已绑核、交替顺序、取 7 次中位数，相对结论稳定。
9. 内存 VmHWM/VmPeak 由 launcher 在 exec 后轮询 `/proc` 获得；对极短程序可能略低估峰值，但空程序结果与 `/usr/bin/time` 一致（约 3 MB RSS）。
10. QuickJS `-d` 的 `memory used` 对 Map 不可靠（500k 项仅报 0.08 MB），因此哈希场景以 RSS 为准。

## 7. 结论

- **速度**：Animac 在简单循环上已接近 QuickJS（2.3×）；主要差距在函数调用/递归（6–22×）、排序（5×）、编译大程序（20–130×）。若目标是日常脚本，调用密集和递归密集负载是主要瓶颈。
- **空间**：Animac 的 8 B 值 + 连续列表让平坦数据更省 RSS；但固定 256 MiB 虚拟池、闭包对象（约 659 B/个）和字符串拼接碎片化是三个明显问题。
- **优先优化建议**：
  1. 闭包帧：容量从 `nslots + 8` 收紧，binding 结构压缩（varid/type/flags 合并），或按闭包类型分池。
  2. 字符串：提供可变 string builder / rope，或至少在 `String.concat` 路径触发压缩；同时修复 allocator 碎片化（free-list 合并/按最大空闲块触发 compact）。
  3. 编译前端：定位 1k→10k 的超线性热点（scope/define 解析、标签/帧分析、模块 dump/load），把 CLI 的 dump/压缩/load 做成可选。
  4. 调用路径：为常见单参数/双参数闭包调用增加快速路径；减少每次调用的绑定/帧查找。
  5. 默认池大小：桌面 CLI 可按需配置（如 16/32/64 MiB），避免小脚本也占用 256 MiB 虚拟地址空间。
- **选型**：需要低 RSS、可预测内存、TCO/续体、嵌入式部署时，Animac 有优势；需要高调用性能、大程序编译速度、低虚拟占用时，QuickJS 明显更合适。
