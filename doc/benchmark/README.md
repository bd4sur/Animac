# Animac 基准测试报告

本目录保存 Animac（C 实现）与两个非 JIT 解释器的对比测试报告：

- [Animac vs QuickJS 2025-09-13](./animac-vs-quickjs.md)
- [Animac vs Lua 4.0.1](./animac-vs-lua4.md)

根目录的 [`BENCHMARK_REPORTS.md`](../BENCHMARK_REPORTS.md) 提供同一份报告目录的顶层入口。

## 测试环境

| 项 | 值 |
|---|---|
| CPU | AMD Ryzen 7 8745H（16 核） |
| 内存 | 约 13 GiB |
| OS | Ubuntu 24.04.4 LTS，Linux 7.0.0-31 |
| 编译器 | GCC 13.3.0 |
| Animac 构建 | 仓库默认 `-O3` |
| QuickJS | 2025-09-13，源码构建 `-O3`，默认 16 B JSValue，未启用 NaN boxing/LTO |
| Lua | 4.0.1（Lua 5.0 寄存器式 VM 之前的最后一版，栈式 VM，非 LuaJIT），源码构建 `-O3` |
| 计时 | 小型 C launcher，`CLOCK_MONOTONIC`，进程绑核 CPU 3 |
| 统计 | warmup 后 speed 7 次、memory 5 次、compile scaling 3 次，交替顺序取中位数 |

## 关键结论摘要

| 维度 | 相对 QuickJS | 相对 Lua 4.0.1 |
|---|---|---|
| 简单循环 | 约 2.3× 慢 | 约 4.6× 慢 |
| 非尾递归 `fib(30)` | 约 22× 慢 | 约 18× 慢 |
| 高阶/动态调用 | 约 6× 慢 | 约 8× 慢 |
| 闭包创建/调用 | 约 2.1× 慢 | 约 5.9× 慢 |
| 顺序数组 | 约 3.3× 慢，但 RSS 更低 | 约 4.3× 慢，但 RSS 低约 6.9× |
| 哈希表 | 约 2.8× 慢，RSS 更低 | 约 5.3× 慢，RSS 接近 |
| 字符串扫描 | 约 3.3× 慢 | 约 3.9× 慢 |
| 字符串拼接 | 约 63× 慢（墙钟） | 约 31× 慢；RSS 约 134 MB vs 2.5 MB |
| 3000 函数编译 | 约 20.6× 慢 | 约 45× 慢 |
| 10000 函数编译 | 约 130× 慢 | 约 355× 慢 |
| 空程序 RSS / VmPeak | 2.6 MB / 265.6 MB vs 2.9 MB / 4.6 MB | 2.7 MB / 265.6 MB vs 0.9 MB / 3.6 MB |
| 10 万常驻闭包 RSS | 88.7 MB vs 27.5 MB | 88.7 MB vs 13.6 MB |

## 结论提纲

Animac 的主要问题不是“解释器循环太慢”，而是几个结构性/工程性选择：

1. **闭包同时充当活动记录**：每次普通调用都分配闭包对象、handle 并复制自由变量；这是 `fib`/高阶调用/排序慢一个数量级的主因，也是闭包 RSS 高的主因。
2. **native 调用每次解析名字**：`String.charCodeAt`、`Table.get/set`、`Math.*` 每次调用都做字符串解析、临时分配和线性查找。
3. **模块 dump 存在 O(n²)**：`am_heap_deep_dump` 逐 entry `realloc`；10k 函数编译 3.5 s，`perf` 显示 91.5% 在 `memmove`。
4. **字符串拼接 + 分配器碎片化**：24 KB 结果触碰 134 MB RSS；32 KB 结果 OOM；wstring 每字符 8 B。
5. **固定 256 MiB 池**：空程序 VmPeak 约 265.6 MB；RSS 按需分页，但虚拟地址空间固定。
6. **GC 全堆扫描**：为找 continuation/keepalive 多次 `am_map_keys`，闭包密集负载下成本明显。

反过来，Animac 也有真实优势：

- 平坦数据（连续 list）的 RSS 明显低于 QuickJS/Lua 4；
- TCO、multi-shot `call/cc`、`dynamic-wind` 是 Lua 4/QuickJS 不具备或做不全的能力；
- 自包含、可移植、Amalgamation、固定池可预测性适合嵌入式/教学/实验。

## 关于原始数据

本报告数据来自 2026-12-01 与 2026-12-03 的基准运行。当前仓库中原始 `benchmark/` 产物已不在；本目录保留 Markdown 报告与关键数据。若需重新实测，建议用当前 HEAD 重新生成用例并复跑（当前 HEAD 相对基准基线主要是宿主侧/String 格式化等非热点改动，但仍应以重测为准）。
