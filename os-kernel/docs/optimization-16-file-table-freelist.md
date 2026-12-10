# 内核优化记录 16：文件表有界空闲栈

日期：2026-11-30。基线：提交 `c97d1f1` 的 `src/fs/file.c` 与 `src/fs/file.h`；优化：当前工作树。构建和测试均在 WSL2 原生目录 `/root/OS_LAB-inode-index-work` 中完成，QEMU raw 镜像保持串行访问。

## 问题与目标

全局文件表固定包含 `NFILE = 65536` 个 `File`。原 `file_alloc()` 在 `ftable.lock` 下从槽位 0 开始线性扫描，直到找到 `ref == 0` 的空闲项；当大量前部槽位仍被占用时，一次分配也要反复检查整个已占用前缀。最后关闭路径已经在该锁下串行发布槽位生命周期，因此可以在不增加分配器对象或新锁的前提下消除重复扫描。

目标是把分配和最终关闭都变为 O(1)，同时保留 `NULL` 耗尽语义、引用计数语义、字段初始化、inode/pipe 清理顺序和现有锁顺序。官方 `cache_test`、`inode_test` 及其他用户测试均未修改。

## 设计与所有权

`File` 现有联合体在 `type == FD_NONE && ref == 0` 时没有活动使用者，本轮复用该空间保存 `next_free` 指针；`ftable` 只新增一个受同一 `ftable.lock` 保护的 `free` 头指针。每个 `File` 对象大小不增加，也不引入堆分配、二级锁或新的锁顺序。

初始化时把所有槽位正向串成空闲栈，使第一次分配仍返回槽位 0。分配只弹出栈顶并清空活动字段；最后关闭先保存 inode/pipe 清理对象，再把退休槽位压回栈顶。非最终关闭和 `file_dup()` 仍只减少或增加引用计数，不发布空闲槽位。栈满或耗尽都沿用原行为：容量固定，耗尽时立即返回 `NULL`，不保证返回最小索引。

实现位置：`src/fs/file.h:27-41`、`src/fs/file.c:50-83` 与 `src/fs/file.c:97-122`。

## 正确性验证

新增 `src/fs/bench/file_table_test.cpp`，直接调用真实 `file.c` 并通过桩文件隔离未执行的 console、页表和共享页路径：

- 一次分配全部 65,536 个槽位，验证唯一性、重复耗尽返回 `NULL`。
- 污染可访问状态、权限和偏移字段，关闭后重新分配，验证字段恢复为全新状态。
- 验证退休槽位按 LIFO 复用，且 `file_dup()` 延迟到最终关闭才重新发布。
- 以三种交错步长关闭全部槽位，再完整排空一次，验证没有丢失或重复节点。
- 8 线程各执行 5,000 次分配/使用/关闭，共 40,000 次分配，检查并发期间无重复活动指针；压力结束后再次排空全部 65,536 个槽位。

成功输出：

```text
file_table_exhaustion: capacity=65536 recycled=LIFO dup=delayed
file_table_drain: unique=65536 exhaustion=OK
file_table_concurrent: workers=8 rounds=5000 allocations=40000 duplicates=0 post_stress=65536
file_table_test: OK
```

同一测试在 `c97d1f1` 基线树上移除仅用于检查新字段的断言后按预期失败，证明测试能够识别旧实现的非 LIFO 复用行为，见 [基线失败日志](logs/file-table-baseline-test.log)。最终实现连续重复 20 次全部通过，见 [重复测试日志](logs/file-table-repeat.log)。严格 UBSan 下独立测试、普通文件 I/O、官方 inode 八项、官方缓存 23 项、22 点掉电注入、缓存交接测试和基准全部通过，见 [UBSan 日志](logs/file-table-ubsan.log)。

## 性能实验

以 `c97d1f1` 独立基线树和相同 Mock `-O1 + UBSan` 构建交替运行九轮，偶数轮反转执行顺序。准备阶段分配在计时区域外；测量包括单槽稳态回收、保留前 32,768 个槽位时的尾部回收，以及保留前 65,535 个槽位时的尾部回收。

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 单槽稳态回收 | 0.088 μs/op | 0.085 μs/op | 降低 3.41%，噪声范围 |
| 保留 32,768 个前部槽位 | 32.270 μs/op | 0.085 μs/op | 降低 99.74% |
| 保留 65,535 个前部槽位 | 64.639 μs/op | 0.084 μs/op | 降低 99.87% |

尾部收益来自确定性的前缀扫描消除；单槽稳态只有一次栈操作差异，因此不宣称其具有独立显著收益。该基准不涉及块设备，设备读写计数没有变化，也不代表磁盘带宽提升。九轮原始记录见 [A/B 日志](logs/file-table-ab.log)，逐项样本、中位数和变化率见 [统计结果](logs/file-table-ab-summary.log)。

## 边界与完整回归

固定容量意味着耗尽后仍直接返回 `NULL`，没有动态增长、批量预分配或最小空闲索引保证。`next_free` 只在退休且无引用时解释，分配入口会先清空该字段，避免活动 `File` 被误认为空闲节点；最后关闭在压栈后才执行使用已保存对象的清理操作，立即复用不会破坏清理。

`verify_all.sh` 已纳入 `file_table_test` 和三轮 `file_table_bench`，并检查耗尽、完整排空、并发唯一性、LIFO/dup 和成功标记。三轮门禁基准见 [门禁基准日志](logs/file-table-results.log)。本轮 [完整串行门禁](logs/file-table-full-gate.log) 返回 0，Lab1 三次、Lab2、Lab3、官方与独立文件系统测试及干净重建后的 `USERTESTS`、`MMAPTEST`、`SHELL_IO`、`CONSOLE_EOF` 四项标记均通过。
