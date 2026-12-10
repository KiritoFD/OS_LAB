# 内核优化记录 05：inode 分配滚动扫描提示

日期：2026-11-29。基线：提交 `2a5959c` 的 `src/fs/inode.c`；优化：当前工作树。所有编译和测试均在 WSL2 Ubuntu 24.04 原生目录 `/root/OS_LAB-inode-work` 中完成，QEMU raw 镜像保持串行访问。

## 问题

原 `inode_alloc()` 每次从 inode 1 开始，遍历 inode 表寻找第一个 `INODE_INVALID` 项。inode 项固定为 64 字节，每个 512 字节块容纳 8 项；表较大时，顺序创建文件需要反复获取并释放已占用的 inode 表块。该成本主要来自重复缓存映射与锁操作，不是名称查找或设备带宽。

本轮只优化扫描起点，不改变 inode 表格式、分配结果的有效性、文件系统事务或 inode 生命周期。

## 设计

新增进程内原子变量 `alloc_hint`，以 `num_inodes` 作为从 1 重新开始的回绕哨兵。每次分配：

1. 读取建议起点；哨兵转换为 1，其他值直接作为起点。
2. 按 inode 号递增扫描，每次最多检查 `num_inodes - 1` 个可分配项；到末尾后减去 `num_inodes - 1` 回绕，保证遍历完整且不重复。
3. 获取候选 inode 所在表块，在块锁仍持有时检查并占用空闲项。
4. 占用并同步后释放块，再用 compare-exchange 把扫描前观察到的旧提示推进为 `ino + 1`；CAS 失败说明并发释放已发布更低提示，此时保留并发提示。

最后一个链接释放时，inode 项已在缓存事务中置为空闲，随后用只降不升的 CAS 尝试把提示设为该 inode 号。这使尾部释放后的下一次分配能直接复用尾部，而不必回绕整个表。

提示使用 relaxed 原子操作，因为它只是性能建议，不参与 inode 所有权判断。inode 表仍是唯一权威状态；提示过期最多增加扫描，不能产生重复分配或漏分配。

## 并发不变量

- `cache->acquire()` 在检查和占用 inode 项期间一直持有对应 inode 表块的睡眠锁，因此不同 CPU 不能同时占用同一项。
- 原有每块睡眠锁已经提供检查与占用的互斥，不需要增加全局分配锁。实现过程中曾试验全局锁，基线并发测试通过后确认该锁冗余并移除；本轮没有修复或宣称修复重复分配缺陷。
- 分配推进提示使用预期旧值，避免覆盖扫描期间并发发布的更低释放提示。
- 释放路径只在空闲状态已进入缓存事务后降低提示；竞争分配要么观察到旧占用项，要么通过新提示找到已释放项。
- 扫描上限固定为可分配项总数，即使提示错误也不会无限循环；无空闲项仍按原行为报告并 panic。
- `init_inodes()` 重置提示，防止测试或重新挂载复用上一次状态。

## 正确性验证

官方 `src/fs/test/inode_test.cpp` 保持未修改。新增 `src/fs/bench/inode_alloc_test.cpp`，验证：

1. 分配最后一个 inode 后发布回绕哨兵。
2. 释放 `{2, 3, 37, 150, 298, 299}` 后，分配恰好复用该集合。
3. 复用的 inode 类型正确，`num_links`、`num_bytes` 和间接块指针均清零。
4. 四线程并发分配 510 个 inode，结果无重复。
5. 四线程并发释放后再次分配，存活集合与原集合完全一致。
6. 上述并发场景连续执行 8 轮。

单次测试输出 `inode_alloc_test: OK`，见 [inode-alloc-test.log](logs/inode-alloc-test.log)。官方测试结果见 [inode-official-test.log](logs/inode-official-test.log)。在 `-fsanitize=undefined -fno-sanitize-recover=all` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下，官方测试、独立正确性测试和基准全部通过，见 [inode-alloc-ubsan.log](logs/inode-alloc-ubsan.log)。最终实现连续重复 20 次并发测试，`runs=20 failures=0`，见 [inode-alloc-repeat.log](logs/inode-alloc-repeat.log)。

## 性能实验

新增 `src/fs/bench/inode_alloc_bench.cpp`，使用真实缓存路径并读取 Mock 设备计数器：

- `inode_alloc_sequential`：1024 项 inode 表中顺序分配 2–1023，共 1022 次。
- `inode_alloc_tail_reuse`：512 轮释放、置为已链接、重新分配最后一个 inode；每轮包含一次分配。
- `inode_alloc_full_scan`：释放 `{2, 512, 1023}` 后要求按该顺序精确复用；三轮结果作为高占用、少量空洞的对照。

基线与优化版使用同一基准源码和编译选项，在原生 WSL 文件系统交替运行五轮。五轮中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 顺序分配 1022 个 inode | 136.082 μs/op | 1.539 μs/op | 降低 98.87%，约 88.42 倍 |
| 尾部释放复用 | 281.714 μs/op | 6.128 μs/op | 降低 97.82%，约 45.97 倍 |
| 高占用表精确复用 | 139.176 μs/op | 93.961 μs/op | 降低 32.49%，约 1.48 倍 |

设备读从 64,367 降为 127、65,536 降为 0、192 降为 127；设备写分别为 4,088、6,144、12，优化前后均不变。读次数下降与缓存驻留和扫描路径一致；严格 UBSan 下的耗时不参与 A/B 中位数计算。

原始五轮记录见 [inode-alloc-ab.log](logs/inode-alloc-ab.log)，完整门禁中的三轮基准见 [optimization-inode-results.log](logs/optimization-inode-results.log)。这些结果说明滚动提示消除了重复扫描已占用前缀，不代表 inode 分配与设备写次数成比例下降。

## 边界与完整回归

高占用表只有少量空洞时仍可能需要扫描多个块，完整回绕是正确性所必需；本优化不承诺最坏情况变为 O(1)。提示不是持久化元数据，崩溃恢复后由 `init_inodes()` 重新初始化。高并发下并发提示可能使起点错过刚释放的较近候选，但不会跳过合法空闲项。

完整串行门禁已加入该正确性测试和基准，并在最终干净 Ninja 构建前重建 libc specs 与启动镜像，避免依赖旧构建目录。本轮 [inode-full-gate-final.log](logs/inode-full-gate-final.log) 通过 Lab1 三次、Lab2、Lab3、Lab5 23/23、Lab6 inode 八项、22 点掉电注入、块分配、目录扫描、inode 分配和 Final QEMU 回归。Final 标记为：

```text
USERTESTS: OK
MMAPTEST: OK
SHELL_IO: OK
CONSOLE_EOF: OK
```

Lab1 本轮三次 `Usage` 为 1184、1185、1186，均通过各自断言；该计数随压力分配布局变化，不把历史某一次的 1186 当作每轮固定值。
